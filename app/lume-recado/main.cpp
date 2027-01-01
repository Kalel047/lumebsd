// SPDX-License-Identifier: BSD-2-Clause
//
// lume-recado: o mensageiro do LumeBSD (o Recado). Como o BBM do
// BlackBerry, cada pessoa tem um PIN e conversa com os contatos sem número
// de telefone; diferente dele, nenhum servidor lê as mensagens, e elas
// andam por onde der:
//
//   - na rede local (Wi-Fi ou cabo, com ou sem internet), direto entre as
//     máquinas, que se acham sozinhas;
//   - pela internet, por um correio (um lume-recado --correio numa máquina
//     que a internet alcança: guarda os envelopes até o destino buscar);
//   - de mão em mão: os contatos carregam os envelopes dos outros
//     (cifrados) e os entregam quando encontram o destino ou o correio;
//   - pelo rádio LoRa (915 MHz, sem licença): os recados curtos vão longe,
//     sem internet nem rede (veja lora.h).
//
// E as chamadas de voz, na rede local, direto entre as duas máquinas, com o
// som cifrado de ponta a ponta (veja voz.h).
//
// A criptografia e os formatos estão em ../comum/recado.h. Qt sem moc.
//
//   lume-recado                     a janela
//   lume-recado --servir            o serviço (entra com a sessão)
//   lume-recado --correio [PORTA]   um correio (para pôr numa máquina que
//                                   a internet alcança)
//   lume-recado pin | cartao | contatos | conversa PIN | enviar PIN TEXTO
//   lume-recado adicionar CARTAO | aceitar PIN | remover PIN | nome NOME
//   lume-recado perto [SEGUNDOS] | adicionar-perto PIN
//   lume-recado correio [ENDEREÇO:PORTA CARTÃO-DO-CORREIO | nenhum]
//   lume-recado ser-correio [PORTA | nao] | sincronizar | estado
//   lume-recado ligar PIN | atender | recusar | desligar | mudo [sim|nao] | chamada
//   lume-recado lora [DISPOSITIVO [VELOCIDADE [TAXA [USO]]] | nao]
//   lume-recado --autoteste         confere a criptografia

#include "../comum/qr.h"
#include "../comum/recado.h"
#include "lora.h"
#include "voz.h"

#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QUrl>
#include <QDesktopServices>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHostAddress>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocalServer>
#include <QLockFile>
#include <QLocalSocket>
#include <QMessageBox>
#include <QNetworkInterface>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScrollBar>
#include <QSet>
#include <QSocketNotifier>
#include <QSplitter>
#include <QStandardPaths>
#include <QStyleFactory>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTextBrowser>
#include <QTimer>
#include <QUdpSocket>
#include <QVBoxLayout>

#include <csignal>
#include <functional>
#include <cstdio>
#include <map>
#include <memory>

#include <sys/stat.h>
#include <unistd.h>

using namespace recado;

namespace {

constexpr quint16 PORTA_REDE = 47211;    // TCP, entre as máquinas da rede local
constexpr quint16 PORTA_ANUNCIO = 47210; // UDP, o anúncio
constexpr quint16 PORTA_CORREIO = 47212; // TCP, o correio
constexpr qint64 MAX_CARREGADO = 50LL * 1024 * 1024; // o que um contato carrega dos outros
constexpr qint64 MAX_CAIXA = 50LL * 1024 * 1024;     // a caixa de cada um no correio
constexpr int MAX_POR_DIA = 5000;                    // envelopes por remetente, no correio

QString hex(const QByteArray &b) { return QString::fromLatin1(b.toHex()); }
QByteArray dehex(const QString &s) { return QByteArray::fromHex(s.toLatin1()); }
QString b64(const QByteArray &b) { return QString::fromLatin1(b.toBase64()); }
QByteArray deb64(const QJsonValue &v) { return QByteArray::fromBase64(v.toString().toLatin1()); }
qint64 agora() { return QDateTime::currentSecsSinceEpoch(); }
qint64 agoraMs() { return QDateTime::currentMSecsSinceEpoch(); }

void diz(const char *fmt, const QString &s = {})
{
	if (qEnvironmentVariableIsSet("LUME_RECADO_DEPURAR"))
		fprintf(stderr, "lume-recado[%d]: %s\n", int(getpid()), qPrintable(QString::fromUtf8(fmt).arg(s)));
}

QString pastaBase(bool correio)
{
	const QString e = qEnvironmentVariable(correio ? "LUME_RECADO_CORREIO_DIR" : "LUME_RECADO_DIR");
	if (!e.isEmpty())
		return QDir(e).absolutePath(); // o socket do controle quer o caminho inteiro
	return QDir::homePath() + (correio ? "/.local/share/lume/recado-correio" : "/.local/share/lume/recado");
}

bool gravar(const QString &caminho, const QByteArray &dados, bool secreto = false)
{
	QSaveFile f(caminho);
	if (!f.open(QIODevice::WriteOnly))
		return false;
	if (secreto)
		f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
	f.write(dados);
	return f.commit();
}

QByteArray ler(const QString &caminho)
{
	QFile f(caminho);
	return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

quint16 portaEnv(const char *nome, quint16 padrao)
{
	const int p = qEnvironmentVariableIntValue(nome);
	return p > 0 && p < 65536 ? quint16(p) : padrao;
}

// --- a identidade ------------------------------------------------------------

struct MinhaEntrega {
	Par par;
	Entrega e;
};

struct Identidade {
	QString pasta;
	Par ed;
	QByteArray id;
	QList<MinhaEntrega> entregas; // a última é a atual

	bool carregar(const QString &p, QString *erro)
	{
		pasta = p;
		QDir().mkpath(pasta);
		::chmod(QFile::encodeName(pasta).constData(), 0700);
		const QString arq = pasta + "/identidade";
		QByteArray s = ler(arq);
		if (s.isEmpty()) {
			ed = gerarAssinatura();
			if (!gravar(arq, ed.secreta, true)) {
				*erro = "não gravou " + arq;
				return false;
			}
		} else {
			ed.secreta = s;
			ed.publica = publicaDe(EVP_PKEY_ED25519, s);
			if (!ed.valido()) {
				*erro = arq + " com defeito";
				return false;
			}
		}
		id = idDe(ed.publica);
		const QJsonArray a = QJsonDocument::fromJson(ler(pasta + "/entregas.json")).array();
		for (const QJsonValue &v : a) {
			const QJsonObject o = v.toObject();
			MinhaEntrega m;
			m.par.secreta = deb64(o["secreta"]);
			m.par.publica = publicaDe(EVP_PKEY_X25519, m.par.secreta);
			m.e.publica = m.par.publica;
			m.e.desde = qint64(o["desde"].toDouble());
			m.e.assinatura = deb64(o["assinatura"]);
			if (m.par.valido() && conferir(ed.publica, Entrega::paraAssinar(m.e.publica, m.e.desde), m.e.assinatura))
				entregas.append(m);
		}
		girar();
		return true;
	}

	// A chave de entrega troca toda semana; as velhas somem em 90 dias.
	void girar()
	{
		const qint64 t = agora();
		bool mudou = false;
		if (entregas.isEmpty() || t - entregas.last().e.desde >= TROCA_CHAVE) {
			MinhaEntrega m;
			m.par = gerarTroca();
			m.e.publica = m.par.publica;
			m.e.desde = t;
			m.e.assinatura = assinar(ed.secreta, Entrega::paraAssinar(m.e.publica, m.e.desde));
			entregas.append(m);
			mudou = true;
		}
		while (entregas.size() > 1 && t - entregas.first().e.desde > GUARDA_CHAVE + TROCA_CHAVE) {
			entregas.removeFirst();
			mudou = true;
		}
		if (mudou) {
			QJsonArray a;
			for (const MinhaEntrega &m : entregas)
				a.append(QJsonObject{{"secreta", b64(m.par.secreta)}, {"desde", double(m.e.desde)},
						     {"assinatura", b64(m.e.assinatura)}});
			gravar(pasta + "/entregas.json", QJsonDocument(a).toJson(), true);
		}
	}

	const Entrega &atual() const { return entregas.last().e; }

	const MinhaEntrega *entregaPorId(const QByteArray &cid) const
	{
		for (const MinhaEntrega &m : entregas)
			if (m.e.id() == cid)
				return &m;
		return nullptr;
	}
};

// --- os contatos e as conversas ----------------------------------------------

struct Contato {
	QByteArray ed, id;
	QString nome, correio;
	QByteArray correioEd;
	Entrega entrega;
	bool pendente = false; // chegou sem ser adicionado: falta aceitar
	bool soGrupo = false;  // não é contato: só está num grupo comigo
	QString endereco;      // onde foi visto na rede local (ip:porta)
	qint64 visto = 0;      // quando (s)
	qint64 sincronizado = 0;
	QString pin() const { return pinDe(id); }
	bool perto() const { return visto > 0 && agora() - visto < 90; }
};

struct Linha {
	QString id; // da mensagem (hex; num arquivo, o id do arquivo)
	bool minha = false;
	QString texto;     // o texto, ou o nome do arquivo
	qint64 quando = 0; // ms
	QString estado;    // as minhas: saiu, enviada, entregue; as dos outros:
			   // recebida, recebendo (um arquivo pela metade); aviso
	QString autor;     // num grupo: o PIN de quem mandou
	QString arquivo;   // o caminho do arquivo (mandado ou recebido)
	qint64 tamanho = 0;
	int pedacos = 0, chegaram = 0; // um arquivo chegando
	QStringList envs, pendentes;   // as minhas: os envelopes, e os que ainda não saíram
	QStringList entreguesA;        // num grupo: quem já recebeu
	int total = 1;                 // para quantos foi

	QJsonObject json() const
	{
		QJsonObject o{{"id", id}, {"minha", minha}, {"texto", texto}, {"quando", double(quando)}, {"estado", estado}};
		if (!autor.isEmpty())
			o["autor"] = autor;
		if (!arquivo.isEmpty())
			o["arquivo"] = arquivo, o["tamanho"] = double(tamanho);
		if (pedacos)
			o["pedacos"] = pedacos, o["chegaram"] = chegaram;
		if (!envs.isEmpty())
			o["envs"] = QJsonArray::fromStringList(envs);
		if (!pendentes.isEmpty())
			o["pendentes"] = QJsonArray::fromStringList(pendentes);
		if (!entreguesA.isEmpty())
			o["entregues_a"] = QJsonArray::fromStringList(entreguesA);
		if (total != 1)
			o["total"] = total;
		return o;
	}
	static QStringList lista(const QJsonValue &v)
	{
		QStringList l;
		for (const QJsonValue &x : v.toArray())
			l.append(x.toString());
		return l;
	}
	static Linha deJson(const QJsonObject &x)
	{
		Linha l;
		l.id = x["id"].toString();
		l.minha = x["minha"].toBool();
		l.texto = x["texto"].toString();
		l.quando = qint64(x["quando"].toDouble());
		l.estado = x["estado"].toString();
		l.autor = x["autor"].toString();
		l.arquivo = x["arquivo"].toString();
		l.tamanho = qint64(x["tamanho"].toDouble());
		l.pedacos = x["pedacos"].toInt();
		l.chegaram = x["chegaram"].toInt();
		l.envs = lista(x["envs"]);
		l.pendentes = lista(x["pendentes"]);
		l.entreguesA = lista(x["entregues_a"]);
		l.total = x["total"].toInt(1);
		// As conversas da 2.11: um envelope só.
		const QString e = x["envelope"].toString();
		if (!e.isEmpty() && l.envs.isEmpty()) {
			l.envs = {e};
			if (l.estado == "saiu")
				l.pendentes = {e};
		}
		return l;
	}
};

// Um grupo: o administrador (quem criou) muda os membros; todo mundo
// manda para todo mundo (um envelope para cada um).
struct Grupo {
	QByteArray id, admin; // admin: a Ed
	QString nome;
	quint64 versao = 0;
	QList<QByteArray> membros; // os ids, comigo
	bool fora = false;         // saí ou fui tirado
	QString pin() const { return "G" + QString::fromLatin1(id.left(4).toHex().toUpper()); }
};

// Um arquivo chegando em pedaços.
struct Chegando {
	QByteArray arquivo, remetente, grupo, sha;
	QString nome;
	qint64 tamanho = 0;
	quint32 total = 0;
	QSet<quint32> tem;
};

// Um envelope que a máquina guarda: os dela esperando entrega e os que
// carrega para outros.
struct Guardado {
	QByteArray dados, id, destino;
	qint64 expira = 0;
	bool meu = false;
	QSet<QByteArray> comQuem; // as Ed que já o têm (não oferecer de novo)
};

// --- o estado do serviço -------------------------------------------------------

class Sessao;

class Servico
{
public:
	Identidade eu;
	QString nome;
	QString meuCorreio;     // "endereço:porta"
	QByteArray meuCorreioEd;
	quint16 portaCorreioServida = 0; // ser correio dos outros (0: não)
	std::map<QByteArray, Contato> contatos; // por id
	std::map<QByteArray, QList<Linha>> conversas;
	std::map<QByteArray, Guardado> guardados; // por id do envelope
	std::map<QByteArray, Grupo> grupos;       // por id (16)
	std::map<QByteArray, Chegando> chegando;  // os arquivos chegando, por id
	QList<Mensagem> adiadas; // de grupos que ainda não conheço (esperam a informação)
	QHash<QByteArray, qint64> vistosMsg, vistosEnv; // id -> até quando lembrar
	qint64 visivelAte = 0;
	struct Perto {
		Cartao cartao;
		QByteArray bytes;
		QString endereco;
		qint64 visto = 0;
	};
	std::map<QByteArray, Perto> pessoasPerto; // por id (o modo visível)

	// O correio (o deste processo, se servir): as caixas por id do destino.
	struct Caixa {
		std::map<QByteArray, QByteArray> envelopes; // id -> dados
		qint64 bytes = 0;
	};
	std::map<QByteArray, Caixa> caixas;
	QHash<QByteArray, QPair<qint64, int>> enviosPorDia; // Ed do remetente -> (dia, quantos)
	bool soCorreio = false; // lume-recado --correio

	// A chamada de voz (uma por vez).
	struct Chamada {
		QByteArray id, contato; // contato: o id
		QString estado;         // chamando, tocando, em-curso (vazio: nenhuma)
		bool euChamei = false, tocandoLa = false;
		Sessao *sessao = nullptr; // o canal da chamada
		QByteArray minhaChave, outraChave;
		int udp = -1;
		quint16 outraPorta = 0;
		qint64 desde = 0, atendida = 0; // ms
		std::unique_ptr<voz::Midia> midia;
		QString entrada, saida;
	} chamada;
	QTimer relogioChamada;
	QString ligar(Contato &c);
	void tratarVoz(Sessao *s, const QByteArray &d);
	void vozPronta(Sessao *s);
	void mandarVoz(int pedido, const QByteArray &resto = {});
	QString atender();
	void comecarMidia();
	void encerrarChamada(const QString &porque, int avisarOutro);
	void sessaoDaChamadaCaiu();
	QJsonObject estadoChamada();

	// O rádio LoRa.
	struct Radio {
		QString dispositivo;
		int velocidade = 9600, taxa = 2400, uso = 10; // bit/s da serial, bit/s no ar, % do tempo
		int fd = -1;
		QSocketNotifier *notif = nullptr;
		lora::Leitor leitor;
		lora::Montador montador;
		QList<QByteArray> fila;   // os quadros esperando a vez
		qint64 janela = 0;        // o começo da hora contada (ms)
		qint64 noAr = 0;          // ms no ar nesta hora
		QHash<QByteArray, QPair<qint64, int>> tentativas; // envelope -> (a última, quantas)
		int quadrosMandados = 0, quadrosRecebidos = 0, recebidos = 0, entregues = 0;
		QString erro;
		QTimer envio;
	} radio;
	bool ligarRadio(QString *erro);
	void desligarRadio();
	void lerRadio();
	void radioPreparar();
	void radioMandar();
	void tratarQuadroRadio(const QByteArray &q);
	void entreguePeloRadio(const QByteArray &id);
	QJsonObject estadoRadio() const;

	QTcpServer rede, correioServidor;
	QUdpSocket anuncio;
	quint16 portaRede = 0, portaAnuncio = 0;
	QLocalServer controle;
	QList<QLocalSocket *> ouvintes;
	QTimer relogio;
	QList<Sessao *> sessoes;
	std::unique_ptr<QLockFile> trava; // um serviço por pasta

	bool iniciar(QString *erro);
	bool iniciarCorreio(quint16 porta, QString *erro);
	void salvarContatos();
	void salvarConversa(const QByteArray &id);
	void salvarGuardados();
	void carregar();
	QString cartaoTexto() const;
	QByteArray cartaoBytes() const;
	void avisar(const QJsonObject &ev);
	void anunciar();
	void lerAnuncios();
	void sincronizarTudo(bool forcado);
	void conectarPar(Contato &c);
	void conectarCorreio(const QString &endereco, const QByteArray &ed, bool fica);
	qint64 tentouCorreio = 0;
	void novaSessao(QTcpSocket *s, bool cliente, int papel, const QByteArray &esperado);
	QString enviar(const QByteArray &destinoId, Tipo tipo, const QByteArray &dados, const QString &texto);
	QString selarPara(const QByteArray &destinoId, Tipo tipo, const QByteArray &dados, QString *env);
	QString enviarTexto(const QByteArray &conversa, const QString &texto);
	QString enviarArquivo(const QByteArray &conversa, const QString &caminho);
	QList<QByteArray> destinos(const QByteArray &conversa, QString *erro);
	void mandarInfoGrupo(const Grupo &g, const QList<QByteArray> &para);
	void salvarGrupos();
	void avisoNaConversa(const QByteArray &conversa, const QString &texto);
	void tratarPedaco(const Mensagem &m, const Contato &c);
	void tratarInfoGrupo(const Mensagem &m);
	Grupo *grupoPorPin(const QString &pin);
	QString nomeDe(const QByteArray &id);
	QString pastaArquivos() const;
	void receberEnvelope(const QByteArray &env, const QByteArray &deQuem, bool *guardou);
	void aceitarDeCorreio(const QByteArray &env, const QByteArray &remetenteEd, bool *guardou);
	void tratarMensagem(const Mensagem &m);
	Contato *contatoPorPin(const QString &pin);
	QJsonObject comando(const QJsonObject &c);
	void limpar();
	~Servico();
	void fecharTudo()
	{
		// Os sockets da janela morrem com o servidor local: sem os avisos
		// deles na lista que já foi.
		for (QLocalSocket *s : ouvintes)
			s->disconnect();
		ouvintes.clear();
	}
	bool ehContato(const QByteArray &ed) const
	{
		// Um pedido (pendente) ainda não é: não conversa pela rede local
		// nem carrega os envelopes dos outros.
		auto i = contatos.find(idDe(ed));
		return i != contatos.end() && !i->second.pendente && !i->second.soGrupo;
	}
};

// --- uma conversa entre máquinas ----------------------------------------------
//
// Os dois lados fazem o mesmo: dizem o que têm (TENHO), pedem o que querem
// (QUERO), mandam o pedido e dizem FIM; cada envelope guardado é respondido
// com RECEBI. Quando os dois disseram FIM e tudo o que foi mandado foi
// recebido, a conexão fecha.

enum Papel { PAR = 0, CORREIO_CLIENTE = 1, CORREIO_SERVIDOR = 2 };

class Sessao
{
public:
	Servico *sv;
	QTcpSocket *sock;
	Canal canal;
	int papel;
	bool cliente;
	QByteArray esperado; // a Ed que o cliente espera do outro lado
	QByteArray outroEd, outroId;
	bool mandeiFim = false, recebiFim = false, pronta = false;
	bool fica = false; // a conexão com o meu correio fica aberta (ele avisa)
	bool chamada = false; // o canal de uma chamada de voz (fica aberto)
	QSet<QByteArray> esperandoRecebi;
	QTimer limite, ping;

	Sessao(Servico *s, QTcpSocket *so, bool cli, int p, const QByteArray &esp)
		: sv(s), sock(so), canal(cli ? Canal::CLIENTE : Canal::SERVIDOR, s->eu.ed.secreta, s->eu.ed.publica),
		  papel(p), cliente(cli), esperado(esp)
	{
		limite.setSingleShot(true);
		limite.start(30000);
		// Na conexão que fica, de 4 em 4 minutos um TENHO (o que houver,
		// ou nada): mantém o caminho aberto nos roteadores.
		QObject::connect(&ping, &QTimer::timeout, sock, [this] { mandarTenho(); });
		QObject::connect(&limite, &QTimer::timeout, sock, [this] { fechar("tempo esgotado"); });
		QObject::connect(sock, &QTcpSocket::readyRead, sock, [this] { chegou(); });
		QObject::connect(sock, &QTcpSocket::disconnected, sock, [this] { fechar({}); });
		QObject::connect(sock, &QAbstractSocket::errorOccurred, sock, [this] { fechar(sock->errorString()); });
		if (cliente)
			QObject::connect(sock, &QTcpSocket::connected, sock, [this] { sock->write(canal.comecar()); });
	}

	void fechar(const QString &porque)
	{
		if (!sock)
			return;
		if (!porque.isEmpty())
			diz("sessão: %1", porque);
		QTcpSocket *s = sock;
		sock = nullptr;
		limite.stop();
		ping.stop();
		// A conexão com o meu correio caiu: tenta de novo em uns 10 s.
		if (fica && cliente && papel == CORREIO_CLIENTE)
			sv->tentouCorreio = agora() - 50;
		if (sv->chamada.sessao == this)
			sv->sessaoDaChamadaCaiu();
		s->disconnect();
		s->close();
		s->deleteLater();
		sv->sessoes.removeAll(this);
		delete this;
	}

	void mandar(Quadro q, const QByteArray &dados)
	{
		if (sock)
			sock->write(canal.quadro(QByteArray(1, char(q)) + dados));
	}

	void chegou()
	{
		QList<QByteArray> msgs;
		const QByteArray resp = canal.receber(sock->readAll(), &msgs);
		if (!resp.isEmpty())
			sock->write(resp);
		if (canal.estado() == Canal::FALHOU)
			return fechar(canal.erro());
		if (canal.estado() == Canal::PRONTO && !pronta) {
			pronta = true;
			outroEd = canal.outroEd();
			outroId = idDe(outroEd);
			if (!esperado.isEmpty() && !iguais(esperado, outroEd))
				return fechar("a outra ponta não é quem devia");
			if (papel == PAR && !cliente && !sv->ehContato(outroEd) && sv->visivelAte < agora())
				return fechar("não é um contato");
			if (papel == CORREIO_SERVIDOR)
				sv->caixas[outroId]; // quem conecta ganha uma caixa
			if (fica) {
				limite.stop();
				ping.start(240000);
			}
			mandarTenho();
			if (chamada)
				sv->vozPronta(this);
		}
		// O correio espera o cliente (o dono da caixa pode ficar conectado).
		if (papel == CORREIO_SERVIDOR && pronta)
			limite.start(600000);
		for (const QByteArray &m : msgs) {
			if (!sock)
				return;
			tratar(m);
		}
		talvezFechar();
	}

	QList<const Guardado *> paraOferecer()
	{
		QList<const Guardado *> l;
		const qint64 t = agora();
		for (auto &[id, g] : sv->guardados) {
			if (g.expira < t || g.comQuem.contains(outroEd))
				continue;
			if (papel == PAR) {
				l.append(&g); // o destino ou mais um que carrega
			} else if (papel == CORREIO_CLIENTE) {
				// Só os que vão para quem usa este correio.
				auto c = sv->contatos.find(g.destino);
				if (c != sv->contatos.end() && iguais(c->second.correioEd, outroEd))
					l.append(&g);
			}
		}
		return l;
	}

	// soNovos: só se houver o que ainda não foi oferecido nesta conexão (a
	// conexão que fica com o correio não manda um TENHO a cada volta do
	// relógio; o de 4 em 4 minutos manda tudo de novo).
	void mandarTenho(bool soNovos = false)
	{
		QByteArray b;
		bool novo = false;
		if (papel == CORREIO_SERVIDOR) {
			for (auto &[id, dados] : sv->caixas[outroId].envelopes)
				b += id + outroId;
		} else {
			for (const Guardado *g : paraOferecer()) {
				b += g->id + g->destino;
				if (!oferecidos.contains(g->id)) {
					oferecidos.insert(g->id);
					novo = true;
				}
			}
		}
		if (soNovos && !novo)
			return;
		mandar(Q_TENHO, b);
	}
	QSet<QByteArray> oferecidos;

	bool quero(const QByteArray &id, const QByteArray &destino)
	{
		if (sv->vistosEnv.contains(id) || sv->guardados.count(id))
			return false;
		if (papel == CORREIO_SERVIDOR) {
			auto c = sv->caixas.find(destino);
			return c != sv->caixas.end() && c->second.bytes < MAX_CAIXA && !c->second.envelopes.count(id);
		}
		if (destino == sv->eu.id)
			return true;
		if (papel == CORREIO_CLIENTE)
			return false; // do correio, só os meus
		qint64 carregado = 0;
		for (auto &[i, g] : sv->guardados)
			if (!g.meu)
				carregado += g.dados.size();
		return carregado < MAX_CARREGADO;
	}

	void tratar(const QByteArray &m)
	{
		if (m.isEmpty())
			return;
		const Quadro q = Quadro(quint8(m[0]));
		const QByteArray d = m.mid(1);
		switch (q) {
		case Q_TENHO: {
			QByteArray pedido, jaTenho;
			for (int p = 0; p + 48 <= d.size(); p += 48) {
				const QByteArray id = d.mid(p, 16), destino = d.mid(p + 16, 32);
				if (quero(id, destino))
					pedido += id;
				else if (papel != CORREIO_SERVIDOR && destino == sv->eu.id && sv->vistosEnv.contains(id))
					jaTenho += id; // já chegou por outro caminho: pode apagar
			}
			if (!jaTenho.isEmpty())
				mandar(Q_RECEBI, jaTenho);
			mandar(Q_QUERO, pedido);
			break;
		}
		case Q_QUERO:
			for (int p = 0; p + 16 <= d.size(); p += 16) {
				const QByteArray id = d.mid(p, 16);
				QByteArray env;
				if (papel == CORREIO_SERVIDOR) {
					auto &cx = sv->caixas[outroId].envelopes;
					auto i = cx.find(id);
					if (i != cx.end())
						env = i->second;
				} else {
					auto i = sv->guardados.find(id);
					if (i != sv->guardados.end())
						env = i->second.dados;
				}
				if (!env.isEmpty()) {
					mandar(Q_ENVELOPE, env);
					esperandoRecebi.insert(id);
				}
			}
			mandar(Q_FIM, {});
			mandeiFim = true;
			break;
		case Q_ENVELOPE: {
			if (!pareceEnvelope(d))
				break;
			bool guardou = false;
			if (papel == CORREIO_SERVIDOR)
				sv->aceitarDeCorreio(d, outroEd, &guardou);
			else
				sv->receberEnvelope(d, outroEd, &guardou);
			if (guardou)
				mandar(Q_RECEBI, idEnvelope(d));
			diz("envelope para %1", pinDe(destinoDe(d)) + (papel == CORREIO_CLIENTE ? " (do correio)" : "") +
						      (guardou ? "" : " recusado"));
			break;
		}
		case Q_RECEBI:
			for (int p = 0; p + 16 <= d.size(); p += 16) {
				const QByteArray id = d.mid(p, 16);
				esperandoRecebi.remove(id);
				recebeu(id);
			}
			break;
		case Q_FIM:
			recebiFim = true;
			break;
		case Q_VOZ:
			if (papel == PAR)
				sv->tratarVoz(this, d);
			break;
		default:
			break;
		}
	}

	// O outro lado guardou um envelope que eu mandei.
	void recebeu(const QByteArray &id)
	{
		if (papel == CORREIO_SERVIDOR) {
			auto &cx = sv->caixas[outroId];
			auto i = cx.envelopes.find(id);
			if (i != cx.envelopes.end()) {
				// Entregue: quem ainda o carrega não o deixa de novo.
				sv->vistosEnv[id] = expiraDe(i->second);
				cx.bytes -= i->second.size();
				QFile::remove(sv->eu.pasta + "/caixas/" + hex(outroId) + "/" + hex(id));
				cx.envelopes.erase(i);
			}
			return;
		}
		auto i = sv->guardados.find(id);
		if (i == sv->guardados.end())
			return;
		Guardado &g = i->second;
		g.comQuem.insert(outroEd);
		if (g.meu) {
			// Saiu da máquina: o correio ou um contato tem; quando todos
			// os envelopes de uma mensagem saíram, ✓.
			const QString h = hex(id);
			for (auto &[cid, linhas] : sv->conversas)
				for (Linha &l : linhas)
					if (l.minha && l.pendentes.removeAll(h)) {
						if (l.pendentes.isEmpty() && l.estado == "saiu")
							l.estado = "enviada";
						sv->salvarConversa(cid);
						sv->avisar({{"evento", "mudou"}});
					}
		}
		if (g.destino == outroId) {
			// Chegou ao destino: não carrega mais.
			sv->vistosEnv[id] = g.expira;
			sv->guardados.erase(i);
		}
		sv->salvarGuardados();
	}

	void talvezFechar()
	{
		// Quem fecha é o cliente (o servidor espera ele ir embora).
		if (!cliente || fica)
			return;
		if (sock && mandeiFim && recebiFim && esperandoRecebi.isEmpty()) {
			if (papel == PAR) {
				auto c = sv->contatos.find(outroId);
				if (c != sv->contatos.end())
					c->second.sincronizado = agora();
			}
			// Dá tempo ao outro lado de ler os últimos RECEBI.
			sock->flush();
			QTcpSocket *s = sock;
			QTimer::singleShot(300, s, [this, s] {
				if (sock == s && !fica) // (pode ter virado a que fica)
					fechar({});
			});
		}
	}
};

// --- o serviço -------------------------------------------------------------------

Servico::~Servico()
{
	fecharTudo();
	chamada.midia.reset();
	chamada.sessao = nullptr;
	chamada.estado.clear();
	desligarRadio();
	while (!sessoes.isEmpty())
		sessoes.first()->fechar({});
}

QString Servico::cartaoTexto() const { return Cartao::texto(cartaoBytes()); }

QByteArray Servico::cartaoBytes() const
{
	Cartao c;
	c.ed = eu.ed.publica;
	c.entrega = eu.atual();
	c.nome = nome;
	c.correio = meuCorreio;
	c.correioEd = meuCorreioEd;
	return c.bytes(eu.ed.secreta);
}

void Servico::carregar()
{
	const QJsonObject p = QJsonDocument::fromJson(ler(eu.pasta + "/perfil.json")).object();
	nome = p["nome"].toString();
	if (nome.isEmpty()) {
		nome = qEnvironmentVariable("USER");
		if (nome.isEmpty())
			nome = "Sem nome";
	}
	meuCorreio = p["correio"].toString();
	meuCorreioEd = deb64(p["correio_ed"]);
	portaCorreioServida = quint16(p["ser_correio"].toInt());
	const QJsonObject lo = p["lora"].toObject();
	radio.dispositivo = lo["dispositivo"].toString();
	radio.velocidade = lo["velocidade"].toInt(9600);
	radio.taxa = lo["taxa"].toInt(2400);
	radio.uso = lo["uso"].toInt(10);
	for (const QJsonValue &v : QJsonDocument::fromJson(ler(eu.pasta + "/contatos.json")).array()) {
		const QJsonObject o = v.toObject();
		Contato c;
		c.ed = deb64(o["ed"]);
		if (c.ed.size() != 32)
			continue;
		c.id = idDe(c.ed);
		c.nome = o["nome"].toString();
		c.correio = o["correio"].toString();
		c.correioEd = deb64(o["correio_ed"]);
		c.pendente = o["pendente"].toBool();
		c.soGrupo = o["so_grupo"].toBool();
		c.endereco = o["endereco"].toString();
		bool ok = false;
		c.entrega = Entrega::ler(deb64(o["entrega"]), 0, c.ed, &ok);
		if (!ok)
			continue;
		contatos[c.id] = c;
	}
	for (const QJsonValue &v : QJsonDocument::fromJson(ler(eu.pasta + "/grupos.json")).array()) {
		const QJsonObject o = v.toObject();
		Grupo g;
		g.id = deb64(o["id"]);
		if (g.id.size() != 16)
			continue;
		g.admin = deb64(o["admin"]);
		g.nome = o["nome"].toString();
		g.versao = quint64(o["versao"].toDouble());
		g.fora = o["fora"].toBool();
		for (const QJsonValue &m : o["membros"].toArray())
			g.membros.append(deb64(m));
		grupos[g.id] = g;
	}
	// As conversas: uma por contato e uma por grupo.
	QList<QByteArray> ids;
	for (auto &[id, c] : contatos)
		ids.append(id);
	for (auto &[id, g] : grupos)
		ids.append(id);
	for (const QByteArray &id : ids) {
		QList<Linha> &ls = conversas[id];
		for (const QByteArray &l : ler(eu.pasta + "/conversas/" + hex(id) + ".jsonl").split('\n')) {
			const QJsonObject x = QJsonDocument::fromJson(l).object();
			if (!x.isEmpty())
				ls.append(Linha::deJson(x));
		}
	}
	// Os arquivos chegando.
	QDir ch(eu.pasta + "/chegando");
	for (const QString &n : ch.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
		const QJsonObject o = QJsonDocument::fromJson(ler(ch.filePath(n) + "/meta.json")).object();
		Chegando c;
		c.arquivo = dehex(n);
		c.remetente = deb64(o["remetente"]);
		c.grupo = deb64(o["grupo"]);
		c.sha = deb64(o["sha"]);
		c.nome = o["nome"].toString();
		c.tamanho = qint64(o["tamanho"].toDouble());
		c.total = quint32(o["total"].toInt());
		for (const QString &f : QDir(ch.filePath(n)).entryList(QDir::Files))
			if (f != "meta.json")
				c.tem.insert(f.toUInt());
		if (c.arquivo.size() == 16 && c.total)
			chegando[c.arquivo] = c;
	}
	const QJsonObject vis = QJsonDocument::fromJson(ler(eu.pasta + "/vistos.json")).object();
	const QJsonObject vm = vis["msg"].toObject();
	for (auto it = vm.begin(); it != vm.end(); ++it)
		vistosMsg[dehex(it.key())] = qint64(it.value().toDouble());
	const QJsonObject ve = vis["env"].toObject();
	for (auto it = ve.begin(); it != ve.end(); ++it)
		vistosEnv[dehex(it.key())] = qint64(it.value().toDouble());
	QDir d(eu.pasta + "/envelopes");
	const QJsonObject meta = QJsonDocument::fromJson(ler(eu.pasta + "/envelopes.json")).object();
	for (const QString &n : d.entryList(QDir::Files)) {
		Guardado g;
		g.dados = ler(d.filePath(n));
		if (!pareceEnvelope(g.dados))
			continue;
		g.id = idEnvelope(g.dados);
		g.destino = destinoDe(g.dados);
		g.expira = expiraDe(g.dados);
		const QJsonObject m = meta[n].toObject();
		g.meu = m["meu"].toBool();
		for (const QJsonValue &q : m["com"].toArray())
			g.comQuem.insert(deb64(q));
		guardados[g.id] = g;
	}
	// O correio: as caixas.
	QDir cx(eu.pasta + "/caixas");
	for (const QString &dest : cx.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
		Caixa &c = caixas[dehex(dest)];
		QDir dd(cx.filePath(dest));
		for (const QString &n : dd.entryList(QDir::Files)) {
			QByteArray e = ler(dd.filePath(n));
			if (pareceEnvelope(e) && expiraDe(e) > agora()) {
				c.bytes += e.size();
				c.envelopes[dehex(n)] = e;
			} else {
				QFile::remove(dd.filePath(n));
			}
		}
	}
}

void Servico::salvarContatos()
{
	QJsonArray a;
	for (auto &[id, c] : contatos)
		a.append(QJsonObject{{"ed", b64(c.ed)}, {"nome", c.nome}, {"correio", c.correio},
				     {"correio_ed", b64(c.correioEd)}, {"pendente", c.pendente}, {"so_grupo", c.soGrupo},
				     {"endereco", c.endereco}, {"entrega", b64(c.entrega.bytes())}});
	gravar(eu.pasta + "/contatos.json", QJsonDocument(a).toJson(), true);
	QJsonObject p{{"nome", nome}, {"correio", meuCorreio}, {"correio_ed", b64(meuCorreioEd)},
		      {"ser_correio", int(portaCorreioServida)}};
	if (!radio.dispositivo.isEmpty())
		p["lora"] = QJsonObject{{"dispositivo", radio.dispositivo}, {"velocidade", radio.velocidade},
					{"taxa", radio.taxa}, {"uso", radio.uso}};
	gravar(eu.pasta + "/perfil.json", QJsonDocument(p).toJson(), true);
}

void Servico::salvarConversa(const QByteArray &id)
{
	QDir().mkpath(eu.pasta + "/conversas");
	QByteArray b;
	for (const Linha &l : conversas[id])
		b += QJsonDocument(l.json()).toJson(QJsonDocument::Compact) + '\n';
	gravar(eu.pasta + "/conversas/" + hex(id) + ".jsonl", b, true);
}

void Servico::salvarGrupos()
{
	QJsonArray a;
	for (auto &[id, g] : grupos) {
		QJsonArray m;
		for (const QByteArray &x : g.membros)
			m.append(b64(x));
		a.append(QJsonObject{{"id", b64(g.id)}, {"admin", b64(g.admin)}, {"nome", g.nome},
				     {"versao", double(g.versao)}, {"fora", g.fora}, {"membros", m}});
	}
	gravar(eu.pasta + "/grupos.json", QJsonDocument(a).toJson(), true);
}

void Servico::salvarGuardados()
{
	QDir().mkpath(eu.pasta + "/envelopes");
	QJsonObject meta;
	QSet<QString> ficam;
	for (auto &[id, g] : guardados) {
		const QString n = hex(id);
		ficam.insert(n);
		const QString arq = eu.pasta + "/envelopes/" + n;
		if (!QFile::exists(arq))
			gravar(arq, g.dados, true);
		QJsonArray com;
		for (const QByteArray &q : g.comQuem)
			com.append(b64(q));
		meta[n] = QJsonObject{{"meu", g.meu}, {"com", com}};
	}
	QDir d(eu.pasta + "/envelopes");
	for (const QString &n : d.entryList(QDir::Files))
		if (!ficam.contains(n))
			d.remove(n);
	gravar(eu.pasta + "/envelopes.json", QJsonDocument(meta).toJson(QJsonDocument::Compact), true);
	QJsonObject vm, ve;
	for (auto it = vistosMsg.begin(); it != vistosMsg.end(); ++it)
		vm[hex(it.key())] = double(it.value());
	for (auto it = vistosEnv.begin(); it != vistosEnv.end(); ++it)
		ve[hex(it.key())] = double(it.value());
	gravar(eu.pasta + "/vistos.json", QJsonDocument(QJsonObject{{"msg", vm}, {"env", ve}}).toJson(QJsonDocument::Compact), true);
}

// Tira o que venceu: os envelopes, os vistos, as chaves de entrega velhas,
// as pessoas que já não estão por perto.
void Servico::limpar()
{
	const qint64 t = agora();
	bool mudou = false;
	for (auto i = guardados.begin(); i != guardados.end();) {
		if (i->second.expira < t) {
			i = guardados.erase(i);
			mudou = true;
		} else {
			++i;
		}
	}
	for (auto *h : {&vistosMsg, &vistosEnv})
		for (auto i = h->begin(); i != h->end();)
			i = i.value() < t ? h->erase(i) : std::next(i);
	for (auto &[dest, cx] : caixas)
		for (auto i = cx.envelopes.begin(); i != cx.envelopes.end();) {
			if (expiraDe(i->second) < t) {
				cx.bytes -= i->second.size();
				QFile::remove(eu.pasta + "/caixas/" + hex(dest) + "/" + hex(i->first));
				i = cx.envelopes.erase(i);
			} else {
				++i;
			}
		}
	for (int i = adiadas.size() - 1; i >= 0; i--)
		if (adiadas[i].quando / 1000 < t - 86400)
			adiadas.removeAt(i);
	for (auto i = pessoasPerto.begin(); i != pessoasPerto.end();)
		i = t - i->second.visto > 60 || visivelAte < t ? pessoasPerto.erase(i) : std::next(i);
	const QByteArray antes = eu.atual().publica;
	eu.girar();
	if (mudou)
		salvarGuardados();
	if (antes != eu.atual().publica) {
		// A chave nova vai junto da próxima mensagem; o perfil, a quem
		// tem correio, para os envelopes deles não irem para a velha.
		for (auto &[id, c] : contatos)
			if (!c.pendente)
				enviar(id, PERFIL, cartaoBytes(), {});
	}
}

void Servico::avisar(const QJsonObject &ev)
{
	const QByteArray l = QJsonDocument(ev).toJson(QJsonDocument::Compact) + '\n';
	for (QLocalSocket *s : ouvintes)
		s->write(l);
}

Contato *Servico::contatoPorPin(const QString &pin)
{
	const QString p = pin.trimmed().toUpper();
	if (p.isEmpty())
		return nullptr;
	for (auto &[id, c] : contatos)
		if (!c.soGrupo && (c.pin() == p || hex(c.id).toUpper() == p))
			return &c;
	return nullptr;
}

Grupo *Servico::grupoPorPin(const QString &pin)
{
	const QString p = pin.trimmed().toUpper();
	for (auto &[id, g] : grupos)
		if (g.pin() == p || "G" + hex(id).toUpper() == p)
			return &g;
	return nullptr;
}

// Sela e guarda uma mensagem para uma pessoa (um contato ou alguém de um
// grupo); devolve o erro, ou vazio, e o id do envelope.
QString Servico::selarPara(const QByteArray &destinoId, Tipo tipo, const QByteArray &dados, QString *envId)
{
	auto it = contatos.find(destinoId);
	if (it == contatos.end())
		return "não é um contato";
	Contato &c = it->second;
	const QByteArray env = selarEnvelope(eu.ed.secreta, eu.ed.publica, eu.atual(), c.ed, c.entrega, tipo,
					     aleatorio(ID_MSG), dados, agoraMs());
	if (env.isEmpty() || env.size() > MAX_ENVELOPE)
		return "não selou a mensagem";
	Guardado g;
	g.dados = env;
	g.id = idEnvelope(env);
	g.destino = c.id;
	g.expira = expiraDe(env);
	g.meu = true;
	guardados[g.id] = g;
	if (envId)
		*envId = hex(g.id);
	return {};
}

// As mensagens de controle (ENTREGUE, PERFIL) para uma pessoa.
QString Servico::enviar(const QByteArray &destinoId, Tipo tipo, const QByteArray &dados, const QString &texto)
{
	if (tipo == TEXTO)
		return enviarTexto(destinoId, texto);
	const QString e = selarPara(destinoId, tipo, dados, nullptr);
	if (!e.isEmpty())
		return e;
	salvarGuardados();
	QTimer::singleShot(0, [this] { sincronizarTudo(true); });
	return {};
}

// Para quem vai o que se escreve numa conversa: o contato, ou os outros
// membros do grupo.
QList<QByteArray> Servico::destinos(const QByteArray &conversa, QString *erro)
{
	if (conversa.size() == 16) {
		auto g = grupos.find(conversa);
		if (g == grupos.end()) {
			*erro = "grupo desconhecido";
			return {};
		}
		if (g->second.fora) {
			*erro = "você não está mais neste grupo";
			return {};
		}
		QList<QByteArray> l;
		for (const QByteArray &m : g->second.membros)
			if (m != eu.id && contatos.count(m))
				l.append(m);
		if (l.isEmpty())
			*erro = "o grupo não tem mais ninguém";
		return l;
	}
	if (!contatos.count(conversa)) {
		*erro = "não é um contato";
		return {};
	}
	return {conversa};
}

QString Servico::enviarTexto(const QByteArray &conversa, const QString &texto)
{
	QString e;
	const QList<QByteArray> para = destinos(conversa, &e);
	if (para.isEmpty())
		return e;
	const QByteArray idMsg = aleatorio(ID_MSG);
	const bool grupo = conversa.size() == 16;
	Linha l;
	l.id = hex(idMsg);
	l.minha = true;
	l.texto = texto;
	l.quando = agoraMs();
	l.estado = "saiu";
	l.total = para.size();
	for (const QByteArray &d : para) {
		// O mesmo id da mensagem para todos: o ✓✓ de cada um volta com ele.
		auto it = contatos.find(d);
		const QByteArray dados = grupo ? conversa + texto.toUtf8() : texto.toUtf8();
		const QByteArray env = selarEnvelope(eu.ed.secreta, eu.ed.publica, eu.atual(), it->second.ed,
						     it->second.entrega, grupo ? GRUPO_TEXTO : TEXTO, idMsg, dados, agoraMs());
		if (env.isEmpty() || env.size() > MAX_ENVELOPE)
			return "não selou a mensagem";
		Guardado g;
		g.dados = env;
		g.id = idEnvelope(env);
		g.destino = d;
		g.expira = expiraDe(env);
		g.meu = true;
		guardados[g.id] = g;
		l.envs.append(hex(g.id));
	}
	l.pendentes = l.envs;
	conversas[conversa].append(l);
	salvarGuardados();
	salvarConversa(conversa);
	avisar({{"evento", "mudou"}});
	QTimer::singleShot(0, [this] { sincronizarTudo(true); });
	return {};
}

// Um arquivo, em pedaços de 48 KB, um envelope cada (para cada destino).
QString Servico::enviarArquivo(const QByteArray &conversa, const QString &caminho)
{
	QString e;
	const QList<QByteArray> para = destinos(conversa, &e);
	if (para.isEmpty())
		return e;
	QFile f(caminho);
	if (!f.open(QIODevice::ReadOnly))
		return "não abriu " + caminho;
	if (f.size() > MAX_ARQUIVO)
		return "o arquivo passa de 20 MB";
	if (f.size() * para.size() > 60LL * 1024 * 1024)
		return "grande demais para tantas pessoas (até 60 MB no total)";
	const QByteArray tudo = f.readAll();
	Pedaco p;
	p.grupo = conversa.size() == 16 ? conversa : QByteArray(16, '\0');
	p.arquivo = aleatorio(16);
	p.tamanho = tudo.size();
	p.sha = sha256(tudo);
	p.nome = QFileInfo(caminho).fileName();
	p.total = quint32(qMax<qint64>(1, (p.tamanho + PEDACO - 1) / PEDACO));
	Linha l;
	l.id = hex(p.arquivo);
	l.minha = true;
	l.texto = p.nome;
	l.arquivo = QFileInfo(caminho).absoluteFilePath();
	l.tamanho = p.tamanho;
	l.quando = agoraMs();
	l.estado = "saiu";
	l.total = para.size();
	for (const QByteArray &d : para)
		for (quint32 i = 0; i < p.total; i++) {
			p.indice = i;
			p.bytes = tudo.mid(int(i) * PEDACO, PEDACO);
			QString env;
			const QString erro = selarPara(d, ARQUIVO, p.serializar(), &env);
			if (!erro.isEmpty())
				return erro;
			l.envs.append(env);
		}
	l.pendentes = l.envs;
	conversas[conversa].append(l);
	salvarGuardados();
	salvarConversa(conversa);
	avisar({{"evento", "mudou"}});
	QTimer::singleShot(0, [this] { sincronizarTudo(true); });
	return {};
}

QString Servico::nomeDe(const QByteArray &id)
{
	if (id == eu.id)
		return nome;
	auto c = contatos.find(id);
	return c != contatos.end() ? c->second.nome : pinDe(id);
}

QString Servico::pastaArquivos() const
{
	QString p = qEnvironmentVariable("LUME_RECADO_DOWNLOADS");
	if (p.isEmpty()) {
		p = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
		if (p.isEmpty())
			p = QDir::homePath() + "/Downloads";
		p += "/Recado";
	}
	return p;
}

void Servico::avisoNaConversa(const QByteArray &conversa, const QString &texto)
{
	Linha l;
	l.id = hex(aleatorio(16));
	l.texto = texto;
	l.quando = agoraMs();
	l.estado = "aviso";
	conversas[conversa].append(l);
	salvarConversa(conversa);
}

void Servico::mandarInfoGrupo(const Grupo &g, const QList<QByteArray> &para)
{
	InfoGrupo info;
	info.id = g.id;
	info.admin = g.admin;
	info.versao = g.versao;
	info.nome = g.nome;
	for (const QByteArray &m : g.membros) {
		Membro x;
		if (m == eu.id) {
			x.ed = eu.ed.publica;
			x.entrega = eu.atual();
			x.nome = nome;
			x.correio = meuCorreio;
			x.correioEd = meuCorreioEd;
		} else {
			auto c = contatos.find(m);
			if (c == contatos.end())
				continue;
			x.ed = c->second.ed;
			x.entrega = c->second.entrega;
			x.nome = c->second.nome;
			x.correio = c->second.correio;
			x.correioEd = c->second.correioEd;
		}
		info.membros.append(x);
	}
	const QByteArray dados = info.serializar();
	for (const QByteArray &d : para)
		if (d != eu.id)
			selarPara(d, GRUPO, dados, nullptr);
	salvarGuardados();
	QTimer::singleShot(0, [this] { sincronizarTudo(true); });
}

// A informação de um grupo: só vale a do administrador, e só se for mais
// nova; um grupo novo só de quem é contato.
void Servico::tratarInfoGrupo(const Mensagem &m)
{
	bool ok = false;
	const InfoGrupo info = InfoGrupo::ler(m.dados, &ok);
	if (!ok || !iguais(info.admin, m.remetente))
		return;
	auto it = grupos.find(info.id);
	const bool novo = it == grupos.end();
	if (novo && !ehContato(m.remetente))
		return;
	if (!novo && (!iguais(it->second.admin, info.admin) || info.versao <= it->second.versao))
		return;
	bool euDentro = false;
	QList<QByteArray> ids;
	for (const Membro &x : info.membros) {
		const QByteArray id = idDe(x.ed);
		ids.append(id);
		if (id == eu.id) {
			euDentro = true;
			continue;
		}
		Contato &c = contatos[id];
		if (c.ed.isEmpty()) {
			c.ed = x.ed;
			c.id = id;
			c.soGrupo = true;
		}
		if (c.soGrupo) {
			c.nome = x.nome.isEmpty() ? pinDe(id) : x.nome;
			c.correio = x.correio;
			c.correioEd = x.correioEd;
		}
		if (x.entrega.desde > c.entrega.desde || c.entrega.publica.isEmpty())
			c.entrega = x.entrega;
	}
	if (novo && !euDentro)
		return;
	Grupo antes = novo ? Grupo() : it->second;
	Grupo &g = grupos[info.id];
	g.id = info.id;
	g.admin = info.admin;
	g.nome = info.nome;
	g.versao = info.versao;
	g.membros = ids;
	const QString quem = nomeDe(idDe(m.remetente));
	if (novo) {
		avisoNaConversa(g.id, quem + " criou o grupo " + g.nome);
	} else if (!euDentro) {
		g.fora = true;
		avisoNaConversa(g.id, quem + " tirou você do grupo");
	} else {
		for (const QByteArray &x : ids)
			if (!antes.membros.contains(x))
				avisoNaConversa(g.id, quem + " pôs " + nomeDe(x) + " no grupo");
		for (const QByteArray &x : antes.membros)
			if (!ids.contains(x))
				avisoNaConversa(g.id, quem + " tirou " + nomeDe(x) + " do grupo");
		if (antes.nome != g.nome)
			avisoNaConversa(g.id, quem + " mudou o nome do grupo para " + g.nome);
	}
	salvarGrupos();
	salvarContatos();
	avisar({{"evento", "mudou"}});
	// As mensagens que chegaram antes da informação.
	const QList<Mensagem> ad = adiadas;
	adiadas.clear();
	for (const Mensagem &a : ad)
		tratarMensagem(a);
}

// Um pedaço de arquivo: guarda; com todos, junta, confere e põe na pasta.
void Servico::tratarPedaco(const Mensagem &m, const Contato &c)
{
	bool ok = false;
	const Pedaco p = Pedaco::ler(m.dados, &ok);
	if (!ok)
		return;
	const bool grupo = !iguais(p.grupo, QByteArray(16, '\0'));
	const QByteArray conversa = grupo ? p.grupo : c.id;
	if (grupo) {
		auto g = grupos.find(p.grupo);
		if (g == grupos.end() || !g->second.membros.contains(c.id) || g->second.fora)
			return;
	}
	Chegando &ch = chegando[p.arquivo];
	const QString pasta = eu.pasta + "/chegando/" + hex(p.arquivo);
	if (ch.total == 0) {
		ch.arquivo = p.arquivo;
		ch.remetente = c.id;
		ch.grupo = grupo ? p.grupo : QByteArray();
		ch.sha = p.sha;
		ch.nome = p.nome;
		ch.tamanho = p.tamanho;
		ch.total = p.total;
		QDir().mkpath(pasta);
		gravar(pasta + "/meta.json",
		       QJsonDocument(QJsonObject{{"remetente", b64(ch.remetente)}, {"grupo", b64(ch.grupo)},
						 {"sha", b64(ch.sha)}, {"nome", ch.nome}, {"tamanho", double(ch.tamanho)},
						 {"total", int(ch.total)}}).toJson(), true);
		Linha l;
		l.id = hex(p.arquivo);
		l.texto = p.nome;
		l.tamanho = p.tamanho;
		l.quando = m.quando;
		l.estado = "recebendo";
		l.pedacos = int(p.total);
		if (grupo)
			l.autor = c.pin();
		conversas[conversa].append(l);
	}
	diz("pedaço %1", QString("%1/%2 de %3 (%4)").arg(p.indice + 1).arg(p.total).arg(p.nome, c.pin()));
	if (ch.remetente != c.id || ch.sha != p.sha || ch.total != p.total || ch.tem.contains(p.indice))
		return;
	gravar(pasta + "/" + QString::number(p.indice), p.bytes, true);
	ch.tem.insert(p.indice);
	Linha *linha = nullptr;
	for (Linha &l : conversas[conversa])
		if (l.id == hex(p.arquivo) && !l.minha)
			linha = &l;
	if (linha)
		linha->chegaram = ch.tem.size();
	if (quint32(ch.tem.size()) == ch.total) {
		QByteArray tudo;
		for (quint32 i = 0; i < ch.total; i++)
			tudo += ler(pasta + "/" + QString::number(i));
		QDir(pasta).removeRecursively();
		const Chegando fim = ch;
		chegando.erase(p.arquivo);
		if (tudo.size() != fim.tamanho || sha256(tudo) != fim.sha) {
			diz("o arquivo %1 chegou com defeito", fim.nome);
			if (linha)
				linha->estado = "defeito";
		} else {
			// O nome, sem caminho nem truques, numa pasta só dos recados.
			QString n = QFileInfo(fim.nome).fileName();
			n.remove(QRegularExpression("[\\x00-\\x1f/\\\\]"));
			while (n.startsWith('.'))
				n.remove(0, 1);
			if (n.isEmpty())
				n = "arquivo";
			n = n.left(120);
			QDir().mkpath(pastaArquivos());
			QString destino = pastaArquivos() + "/" + n;
			const QFileInfo fi(n);
			for (int i = 2; QFile::exists(destino); i++)
				destino = pastaArquivos() + "/" + fi.completeBaseName() + QString(" (%1)").arg(i) +
					  (fi.suffix().isEmpty() ? QString() : "." + fi.suffix());
			gravar(destino, tudo);
			if (linha) {
				linha->estado = "recebida";
				linha->arquivo = destino;
			}
			enviar(c.id, ENTREGUE, p.arquivo, {});
			avisar({{"evento", "mensagem"}, {"pin", c.pin()}, {"nome", c.nome}, {"texto", "📎 " + n}});
		}
	}
	salvarConversa(conversa);
	avisar({{"evento", "mudou"}});
}

void Servico::tratarMensagem(const Mensagem &m)
{
	const QByteArray rid = idDe(m.remetente);
	if (vistosMsg.contains(m.id))
		return;
	auto it = contatos.find(rid);
	QByteArray gid; // o grupo da mensagem, se for de um
	if (m.tipo == GRUPO_TEXTO || m.tipo == GRUPO_SAIR ||
	    (m.tipo == ARQUIVO && !iguais(m.dados.left(16), QByteArray(16, '\0'))))
		gid = m.dados.left(16);
	if (!gid.isEmpty() && (it == contatos.end() || !grupos.count(gid))) {
		// De um grupo (ou de alguém dele) que ainda não conheço: a
		// informação vem por outro caminho; espera um dia.
		if (adiadas.size() < 500)
			adiadas.append(m);
		return;
	}
	if (it == contatos.end()) {
		// Alguém que ainda não está nos contatos: entra como pedido
		// (pendente), e a pessoa decide.
		if (m.tipo != TEXTO && m.tipo != PERFIL)
			return;
		Contato c;
		c.ed = m.remetente;
		c.id = rid;
		c.nome = c.pin();
		c.pendente = true;
		c.entrega = m.entregaRemetente;
		it = contatos.emplace(rid, c).first;
	}
	vistosMsg[m.id] = agora() + VALIDADE + 86400;
	Contato &c = it->second;
	if (m.entregaRemetente.desde > c.entrega.desde)
		c.entrega = m.entregaRemetente;
	if (c.soGrupo && m.tipo == TEXTO) {
		// Alguém de um grupo falando a dois: vira um pedido.
		c.soGrupo = false;
		c.pendente = true;
	}
	auto notificar = [&](const QString &titulo, const QString &t) {
		if (!qEnvironmentVariableIsSet("LUME_RECADO_SEM_AVISO") && !QStandardPaths::findExecutable("notify-send").isEmpty())
			QProcess::startDetached("notify-send", {"-a", "Recado", "-i", "lume-recado", titulo, t.left(200)});
	};
	if (m.tipo == TEXTO || m.tipo == GRUPO_TEXTO) {
		const bool grupo = m.tipo == GRUPO_TEXTO;
		const QByteArray conversa = grupo ? m.dados.left(16) : rid;
		if (grupo) {
			const Grupo &g = grupos[conversa];
			if (!g.membros.contains(rid) || g.fora)
				return;
		}
		const QString t = QString::fromUtf8(m.dados.mid(grupo ? 16 : 0).left(MAX_TEXTO));
		Linha l;
		l.id = hex(m.id);
		l.texto = t;
		l.quando = m.quando;
		l.estado = "recebida";
		if (grupo)
			l.autor = c.pin();
		conversas[conversa].append(l);
		salvarConversa(conversa);
		// Diz que chegou (✓✓ do outro lado).
		enviar(rid, ENTREGUE, m.id, {});
		const QString titulo = grupo ? c.nome + " em " + grupos[conversa].nome : c.nome;
		avisar({{"evento", "mensagem"}, {"pin", grupo ? grupos[conversa].pin() : c.pin()}, {"nome", titulo}, {"texto", t}});
		notificar(titulo, t);
	} else if (m.tipo == ARQUIVO) {
		tratarPedaco(m, c);
	} else if (m.tipo == GRUPO) {
		tratarInfoGrupo(m);
	} else if (m.tipo == GRUPO_SAIR) {
		auto g = grupos.find(m.dados.left(16));
		if (g != grupos.end() && g->second.membros.removeAll(rid)) {
			avisoNaConversa(g->first, c.nome + " saiu do grupo");
			salvarGrupos();
			avisar({{"evento", "mudou"}});
		}
	} else if (m.tipo == ENTREGUE) {
		for (int p = 0; p + 16 <= m.dados.size(); p += 16) {
			const QString id = hex(m.dados.mid(p, 16));
			for (auto &[cid, linhas] : conversas) {
				if (cid != rid && !(cid.size() == 16 && grupos.count(cid) && grupos[cid].membros.contains(rid)))
					continue;
				bool mudou = false;
				for (Linha &l : linhas) {
					if (!l.minha || l.id != id || l.entreguesA.contains(c.pin()))
						continue;
					l.entreguesA.append(c.pin());
					if (l.entreguesA.size() >= l.total)
						l.estado = "entregue";
					mudou = true;
					// Chegou: os envelopes dele não precisam mais andar.
					for (const QString &e : l.envs) {
						auto g = guardados.find(dehex(e));
						if (g != guardados.end() && g->second.destino == rid) {
							vistosEnv[g->first] = g->second.expira;
							l.pendentes.removeAll(e);
							guardados.erase(g);
						}
					}
					if (l.pendentes.isEmpty() && l.estado == "saiu")
						l.estado = "enviada";
				}
				if (mudou) {
					salvarGuardados();
					salvarConversa(cid);
					avisar({{"evento", "mudou"}});
				}
			}
		}
	} else if (m.tipo == PERFIL) {
		bool ok = false;
		const Cartao k = Cartao::ler(m.dados, &ok);
		if (ok && iguais(k.ed, m.remetente)) {
			if (!k.nome.isEmpty())
				c.nome = k.nome;
			c.correio = k.correio;
			c.correioEd = k.correioEd;
			if (k.entrega.desde > c.entrega.desde)
				c.entrega = k.entrega;
		}
		avisar({{"evento", "mudou"}});
	}
	salvarContatos();
}

// Um envelope que chegou de um contato (pela rede local) ou do correio.
void Servico::receberEnvelope(const QByteArray &env, const QByteArray &deQuem, bool *guardou)
{
	*guardou = false;
	const QByteArray id = idEnvelope(env), destino = destinoDe(env);
	const qint64 exp = expiraDe(env);
	if (exp < agora() || exp > agora() + VALIDADE + 86400)
		return;
	if (destino == eu.id) {
		*guardou = true;
		vistosEnv[id] = exp;
		const MinhaEntrega *e = eu.entregaPorId(env.mid(35, 8));
		bool ok = false;
		const Mensagem m = e ? abrirEnvelope(env, e->par.secreta, e->par.publica, &ok) : Mensagem();
		if (ok)
			tratarMensagem(m);
		else
			diz("envelope para mim que não abre (chave %1)", hex(env.mid(35, 8)));
		salvarGuardados();
		return;
	}
	// De passagem: carrega para entregar adiante.
	if (guardados.count(id) || vistosEnv.contains(id)) {
		*guardou = true;
		return;
	}
	Guardado g;
	g.dados = env;
	g.id = id;
	g.destino = destino;
	g.expira = exp;
	g.comQuem.insert(deQuem);
	guardados[id] = g;
	*guardou = true;
	salvarGuardados();
	diz("carregando um envelope para %1", pinDe(destino));
	QTimer::singleShot(0, [this] { sincronizarTudo(false); });
}

// O correio: guarda na caixa do destino.
void Servico::aceitarDeCorreio(const QByteArray &env, const QByteArray &remetenteEd, bool *guardou)
{
	*guardou = false;
	const QByteArray id = idEnvelope(env), destino = destinoDe(env);
	const qint64 exp = expiraDe(env);
	if (exp < agora() || exp > agora() + VALIDADE + 86400)
		return;
	auto c = caixas.find(destino);
	if (c == caixas.end() || c->second.bytes + env.size() > MAX_CAIXA)
		return;
	const qint64 dia = agora() / 86400;
	auto &cont = enviosPorDia[remetenteEd];
	if (cont.first != dia)
		cont = {dia, 0};
	if (++cont.second > MAX_POR_DIA)
		return;
	if (!c->second.envelopes.count(id)) {
		const QString pasta = eu.pasta + "/caixas/" + hex(destino);
		QDir().mkpath(pasta);
		if (!gravar(pasta + "/" + hex(id), env, true))
			return;
		c->second.envelopes[id] = env;
		c->second.bytes += env.size();
	}
	*guardou = true;
	diz("correio: um envelope para %1", pinDe(destino));
	// O dono está conectado: avisa já.
	for (Sessao *x : sessoes)
		if (x->papel == CORREIO_SERVIDOR && x->pronta && x->outroId == destino) {
			diz("correio: avisando %1", pinDe(destino));
			Sessao *y = x;
			// (A sessão pode fechar antes: confere que ainda existe.)
			QTimer::singleShot(0, y->sock, [this, y] {
				if (sessoes.contains(y) && y->sock)
					y->mandarTenho();
			});
		}
}

void Servico::novaSessao(QTcpSocket *s, bool cliente, int papel, const QByteArray &esperado)
{
	auto *x = new Sessao(this, s, cliente, papel, esperado);
	sessoes.append(x);
}

void Servico::conectarPar(Contato &c)
{
	const int dp = c.endereco.lastIndexOf(':');
	if (dp < 0)
		return;
	for (Sessao *x : sessoes)
		if (x->papel == PAR && (x->outroId == c.id || x->esperado == c.ed))
			return; // já está conversando
	auto *s = new QTcpSocket;
	novaSessao(s, true, PAR, c.ed);
	s->connectToHost(c.endereco.left(dp), quint16(c.endereco.mid(dp + 1).toUInt()));
	c.sincronizado = agora();
}

void Servico::conectarCorreio(const QString &endereco, const QByteArray &ed, bool fica)
{
	const int dp = endereco.lastIndexOf(':');
	if (dp < 0 || ed.size() != 32)
		return;
	for (Sessao *x : sessoes)
		if (x->papel == CORREIO_CLIENTE && x->esperado == ed) {
			// Uma conexão de passagem com o mesmo correio (aberta para
			// deixar envelopes de um contato, antes de ele ser o meu): vira
			// a que fica.
			if (fica && !x->fica) {
				x->fica = true;
				x->sock->setSocketOption(QAbstractSocket::KeepAliveOption, 1);
				if (x->pronta) {
					x->limite.stop();
					x->ping.start(240000);
				}
			}
			if (x->pronta)
				x->mandarTenho(true); // o que houver de novo
			return;
		}
	auto *s = new QTcpSocket;
	novaSessao(s, true, CORREIO_CLIENTE, ed);
	sessoes.last()->fica = fica;
	if (fica)
		s->setSocketOption(QAbstractSocket::KeepAliveOption, 1);
	QString host = endereco.left(dp);
	if (host.startsWith('[') && host.endsWith(']'))
		host = host.mid(1, host.size() - 2);
	s->connectToHost(host, quint16(endereco.mid(dp + 1).toUInt()));
}

// Conversa com quem dá: os contatos por perto e os correios (o meu, para
// buscar; os dos contatos, para deixar).
void Servico::sincronizarTudo(bool forcado)
{
	if (soCorreio)
		return;
	const qint64 t = agora();
	bool temCarga = false;
	for (auto &[id, g] : guardados)
		if (g.expira > t)
			temCarga = true;
	for (auto &[id, c] : contatos) {
		if (!c.perto() || c.pendente || c.soGrupo)
			continue;
		// Com quem está perto: logo que tem algo, e de minuto em minuto.
		if (forcado || t - c.sincronizado >= 60 || (temCarga && t - c.sincronizado >= 5))
			conectarPar(c);
	}
	// O meu correio: uma conexão que fica (ele avisa quando chega algo);
	// se caiu, tenta de novo a cada minuto.
	if (!meuCorreio.isEmpty()) {
		bool aberta = false;
		for (Sessao *x : sessoes)
			aberta |= x->papel == CORREIO_CLIENTE && x->fica;
		if (aberta || forcado || t - tentouCorreio >= 60) {
			if (!aberta)
				tentouCorreio = t;
			conectarCorreio(meuCorreio, meuCorreioEd, true);
		}
	}
	QSet<QByteArray> correios;
	for (auto &[id, g] : guardados) {
		auto c = contatos.find(g.destino);
		if (c == contatos.end() || c->second.correio.isEmpty() || g.comQuem.contains(c->second.correioEd) ||
		    correios.contains(c->second.correioEd) || iguais(c->second.correioEd, meuCorreioEd))
			continue;
		correios.insert(c->second.correioEd);
		conectarCorreio(c->second.correio, c->second.correioEd, false);
	}
	// Os envelopes para quem usa o mesmo correio que eu vão na conexão com
	// ele (paraOferecer olha o correio do destino).
}

// --- as chamadas de voz -------------------------------------------------------
//
// O canal da chamada é uma sessão do Recado entre os dois (a do chamador fica
// aberta até o fim). Os pedidos (Q_VOZ): pedido (1) | a chamada (16) | ...
//   CONVIDAR  chave (32) | porta UDP (2)      do chamador
//   TOCANDO                                   a chamada chegou, está tocando
//   ATENDER   chave (32) | porta UDP (2)      de quem atende
//   RECUSAR | DESLIGAR | OCUPADO

enum PedidoVoz : uint8_t { V_CONVIDAR = 1, V_TOCANDO = 2, V_ATENDER = 3, V_RECUSAR = 4, V_DESLIGAR = 5, V_OCUPADO = 6 };

QString duracao(qint64 ms)
{
	const qint64 s = ms / 1000;
	return s >= 3600 ? QString("%1:%2:%3").arg(s / 3600).arg((s / 60) % 60, 2, 10, QChar('0')).arg(s % 60, 2, 10, QChar('0'))
			 : QString("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QChar('0'));
}

void notificar(const QString &titulo, const QString &texto, bool urgente = false)
{
	if (!qEnvironmentVariableIsSet("LUME_RECADO_SEM_AVISO") && !QStandardPaths::findExecutable("notify-send").isEmpty())
		QProcess::startDetached("notify-send", {"-a", "Recado", "-i", "lume-recado", "-u", urgente ? "critical" : "normal",
							 titulo, texto.left(200)});
}

void Servico::mandarVoz(int pedido, const QByteArray &resto)
{
	if (chamada.sessao && chamada.sessao->sock && chamada.sessao->pronta)
		chamada.sessao->mandar(Q_VOZ, QByteArray(1, char(pedido)) + chamada.id + resto);
}

QString Servico::ligar(Contato &c)
{
	if (!chamada.estado.isEmpty())
		return "já há uma chamada";
	if (!c.perto() || c.endereco.lastIndexOf(':') < 0)
		return c.nome + " não está na rede local (a chamada de voz é só na rede local)";
	const int dp = c.endereco.lastIndexOf(':');
	chamada = {};
	chamada.id = aleatorio(16);
	chamada.contato = c.id;
	chamada.euChamei = true;
	chamada.minhaChave = aleatorio(32);
	chamada.estado = "chamando";
	chamada.desde = agoraMs();
	// O canal: uma sessão com o contato, que fica aberta.
	auto *s = new QTcpSocket;
	novaSessao(s, true, PAR, c.ed);
	Sessao *x = sessoes.last();
	x->fica = true;
	x->chamada = true;
	chamada.sessao = x;
	s->connectToHost(c.endereco.left(dp), quint16(c.endereco.mid(dp + 1).toUInt()));
	relogioChamada.start(1000);
	diz("ligando para %1", c.nome);
	avisar({{"evento", "chamada"}});
	return {};
}

// A sessão do chamador ficou pronta: o convite.
void Servico::vozPronta(Sessao *s)
{
	if (chamada.sessao != s || !chamada.euChamei || chamada.estado != "chamando" || chamada.udp >= 0)
		return;
	quint16 porta = 0;
	const bool v6 = s->sock->peerAddress().protocol() == QAbstractSocket::IPv6Protocol &&
			!s->sock->peerAddress().toIPv4Address();
	chamada.udp = voz::abrirUdp(v6, &porta);
	if (chamada.udp < 0)
		return encerrarChamada("sem porta para o som", 4);
	mandarVoz(V_CONVIDAR, chamada.minhaChave + char(porta >> 8) + char(porta & 0xff));
}

void Servico::tratarVoz(Sessao *s, const QByteArray &d)
{
	if (d.size() < 17)
		return;
	const int pedido = quint8(d[0]);
	const QByteArray id = d.mid(1, 16), resto = d.mid(17);
	if (pedido == V_CONVIDAR) {
		if (resto.size() < 34 || !ehContato(s->outroEd))
			return;
		if (!chamada.estado.isEmpty()) {
			// Ocupado (com outra chamada): diz, e não mexe na que há.
			s->mandar(Q_VOZ, QByteArray(1, char(V_OCUPADO)) + id);
			return;
		}
		chamada = {};
		chamada.id = id;
		chamada.contato = s->outroId;
		chamada.outraChave = resto.left(32);
		chamada.outraPorta = quint16((quint8(resto[32]) << 8) | quint8(resto[33]));
		chamada.estado = "tocando";
		chamada.desde = agoraMs();
		chamada.sessao = s;
		s->chamada = true;
		s->fica = true;
		s->limite.stop();
		mandarVoz(V_TOCANDO);
		relogioChamada.start(1000);
		const QString quem = nomeDe(s->outroId);
		diz("%1 está ligando", quem);
		avisar({{"evento", "chamada"}});
		notificar(quem + " está ligando", "Abra o Recado para atender.", true);
		return;
	}
	if (chamada.estado.isEmpty() || id != chamada.id || chamada.sessao != s)
		return;
	if (pedido == V_TOCANDO && chamada.euChamei) {
		chamada.tocandoLa = true;
		avisar({{"evento", "chamada"}});
	} else if (pedido == V_ATENDER && chamada.euChamei && chamada.estado == "chamando") {
		if (resto.size() < 34)
			return;
		chamada.outraChave = resto.left(32);
		chamada.outraPorta = quint16((quint8(resto[32]) << 8) | quint8(resto[33]));
		comecarMidia();
	} else if (pedido == V_RECUSAR) {
		encerrarChamada("recusada", 0);
	} else if (pedido == V_OCUPADO) {
		encerrarChamada("ocupado", 0);
	} else if (pedido == V_DESLIGAR) {
		encerrarChamada("desligada", 0);
	}
}

QString Servico::atender()
{
	if (chamada.estado != "tocando" || chamada.euChamei || !chamada.sessao || !chamada.sessao->sock)
		return "nenhuma chamada tocando";
	quint16 porta = 0;
	const QHostAddress a = chamada.sessao->sock->peerAddress();
	chamada.udp = voz::abrirUdp(a.protocol() == QAbstractSocket::IPv6Protocol && !a.toIPv4Address(), &porta);
	if (chamada.udp < 0)
		return "sem porta para o som";
	chamada.minhaChave = aleatorio(32);
	mandarVoz(V_ATENDER, chamada.minhaChave + char(porta >> 8) + char(porta & 0xff));
	comecarMidia();
	return {};
}

void Servico::comecarMidia()
{
	if (!chamada.sessao || !chamada.sessao->sock || chamada.udp < 0)
		return encerrarChamada("a conexão caiu", 4);
	QHostAddress a = chamada.sessao->sock->peerAddress();
	sockaddr_storage o{};
	socklen_t t = 0;
	bool ok = false;
	const quint32 v4 = a.toIPv4Address(&ok);
	if (ok && v4) {
		// O socket UDP é IPv4 quando o outro lado é IPv4.
		auto *e = reinterpret_cast<sockaddr_in *>(&o);
		e->sin_family = AF_INET;
		e->sin_port = htons(chamada.outraPorta);
		e->sin_addr.s_addr = htonl(v4);
		t = sizeof(sockaddr_in);
	} else {
		auto *e = reinterpret_cast<sockaddr_in6 *>(&o);
		e->sin6_family = AF_INET6;
		e->sin6_port = htons(chamada.outraPorta);
		const Q_IPV6ADDR x = a.toIPv6Address();
		memcpy(&e->sin6_addr, &x, 16);
		e->sin6_scope_id = a.scopeId().toUInt();
		t = sizeof(sockaddr_in6);
	}
	const auto k = chamada.euChamei ? voz::chaves(chamada.id, chamada.minhaChave, chamada.outraChave)
					: voz::chaves(chamada.id, chamada.outraChave, chamada.minhaChave);
	std::string ce, cs;
	auto entrada = voz::abrirEntrada(&ce);
	auto saida = voz::abrirSaida(&cs);
	chamada.entrada = QString::fromStdString(ce);
	chamada.saida = QString::fromStdString(cs);
	chamada.midia = std::make_unique<voz::Midia>(chamada.udp, o, t, chamada.id,
						     chamada.euChamei ? k.first : k.second,
						     chamada.euChamei ? k.second : k.first, std::move(entrada), std::move(saida));
	chamada.udp = -1; // agora é da mídia
	chamada.estado = "em-curso";
	chamada.atendida = agoraMs();
	diz("chamada em curso: %1", chamada.entrada + " -> " + chamada.saida);
	avisar({{"evento", "chamada"}});
}

// avisarOutro: 0 não; um pedido (V_RECUSAR, V_DESLIGAR) para mandar antes.
void Servico::encerrarChamada(const QString &porque, int avisarOutro)
{
	if (chamada.estado.isEmpty())
		return;
	if (avisarOutro == 3 || avisarOutro == 4)
		mandarVoz(avisarOutro == 3 ? V_RECUSAR : V_DESLIGAR);
	const QByteArray conversa = chamada.contato;
	QString linha;
	if (chamada.atendida)
		linha = (chamada.euChamei ? "Você ligou · " : "Chamada recebida · ") + duracao(agoraMs() - chamada.atendida);
	else if (chamada.euChamei)
		linha = "Você ligou · " + porque;
	else
		linha = porque == "recusada" ? QString("Chamada recusada") : QString("Chamada perdida");
	if (!chamada.atendida && !chamada.euChamei && porque != "recusada")
		notificar("Chamada perdida", nomeDe(conversa));
	chamada.midia.reset(); // (espera a thread do som e fecha o UDP)
	if (chamada.udp >= 0)
		close(chamada.udp);
	Sessao *x = chamada.sessao;
	chamada = {};
	relogioChamada.stop();
	if (x && sessoes.contains(x)) {
		x->chamada = false;
		x->fica = false;
		// Quem chamou fecha o canal (dá tempo de o último pedido sair).
		if (x->cliente && x->sock) {
			x->sock->flush();
			QTcpSocket *so = x->sock;
			QTimer::singleShot(300, so, [this, x] {
				if (sessoes.contains(x))
					x->fechar({});
			});
		} else if (x->sock) {
			x->limite.start(30000);
		}
	}
	avisoNaConversa(conversa, linha);
	diz("chamada: %1", porque);
	avisar({{"evento", "chamada"}});
	avisar({{"evento", "mudou"}});
}

void Servico::sessaoDaChamadaCaiu()
{
	chamada.sessao = nullptr;
	// O som pode seguir um pouco sem o canal; sem ele, a chamada acaba.
	QTimer::singleShot(0, &relogioChamada, [this] {
		encerrarChamada(chamada.atendida ? "a conexão caiu" : "não completou", 0);
	});
}

QJsonObject Servico::estadoChamada()
{
	if (chamada.estado.isEmpty())
		return {{"ok", true}, {"estado", ""}};
	QJsonObject r{{"ok", true}, {"estado", chamada.estado}, {"pin", pinDe(chamada.contato)},
		      {"nome", nomeDe(chamada.contato)}, {"eu_chamei", chamada.euChamei},
		      {"tocando_la", chamada.tocandoLa}};
	if (chamada.midia) {
		const voz::Midia &m = *chamada.midia;
		r["duracao"] = duracao(agoraMs() - chamada.atendida);
		r["mudo"] = bool(m.mudo);
		r["enviados"] = double(m.enviados.load());
		r["recebidos"] = double(m.recebidos.load());
		r["perdidos"] = double(m.perdidos.load());
		r["recusados"] = double(m.recusados.load());
		r["atraso_ms"] = m.atrasoMs();
		r["nivel_entrada"] = double(m.nivelEntrada.load());
		r["nivel_saida"] = double(m.nivelSaida.load());
		r["entrada"] = chamada.entrada;
		r["saida"] = chamada.saida;
	}
	return r;
}

// --- o rádio LoRa ----------------------------------------------------------------

bool Servico::ligarRadio(QString *erro)
{
	desligarRadio();
	radio.fd = lora::abrirSerial(radio.dispositivo, radio.velocidade, erro);
	if (radio.fd < 0) {
		radio.erro = *erro;
		return false;
	}
	radio.erro.clear();
	radio.notif = new QSocketNotifier(radio.fd, QSocketNotifier::Read);
	QObject::connect(radio.notif, &QSocketNotifier::activated, radio.notif, [this] { lerRadio(); });
	radio.janela = agoraMs();
	radio.noAr = 0;
	diz("o rádio: %1", radio.dispositivo);
	return true;
}

void Servico::desligarRadio()
{
	delete radio.notif;
	radio.notif = nullptr;
	if (radio.fd >= 0)
		close(radio.fd);
	radio.fd = -1;
	radio.fila.clear();
	radio.envio.stop();
}

void Servico::lerRadio()
{
	char b[4096];
	for (;;) {
		const ssize_t n = read(radio.fd, b, sizeof b);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0) {
			if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
				// O rádio saiu da USB: tenta abrir de novo no próximo ciclo.
				radio.erro = n == 0 ? QString("o rádio fechou") : QString::fromLocal8Bit(strerror(errno));
				diz("o rádio: %1", radio.erro);
				desligarRadio();
			}
			return;
		}
		for (const QByteArray &q : radio.leitor.dar(QByteArray(b, int(n)))) {
			radio.quadrosRecebidos++;
			tratarQuadroRadio(q);
		}
	}
}

// Escolhe o que mandar pelo rádio: os meus envelopes pequenos, para
// contatos fora da rede local, que ninguém ainda levou; um de cada vez,
// e de novo a cada 5 minutos (até 6 vezes) enquanto o "recebi" não vem.
void Servico::radioPreparar()
{
	if (radio.dispositivo.isEmpty())
		return;
	if (radio.fd < 0) {
		QString e;
		if (!ligarRadio(&e))
			return;
	}
	if (!radio.fila.isEmpty() || radio.envio.isActive())
		return;
	const qint64 t = agoraMs();
	const int msRepetir = qEnvironmentVariableIntValue("LUME_RECADO_LORA_REPETIR");
	const qint64 repetir = msRepetir > 0 ? msRepetir : 300000;
	const Guardado *melhor = nullptr;
	for (auto &[id, g] : guardados) {
		if (!g.meu || g.expira * 1000 < t || g.dados.size() > lora::MAX_ENVELOPE || !g.comQuem.isEmpty())
			continue;
		auto c = contatos.find(g.destino);
		if (c == contatos.end() || c->second.perto())
			continue;
		const auto tt = radio.tentativas.value(id, {0, 0});
		if (tt.second >= 6 || (tt.second > 0 && t - tt.first < repetir))
			continue;
		// O mais antigo primeiro (a ordem da conversa).
		if (!melhor || g.expira < melhor->expira)
			melhor = &g;
	}
	if (!melhor)
		return;
	auto &tt = radio.tentativas[melhor->id];
	tt = {t, tt.second + 1};
	radio.fila += lora::pedacos(melhor->dados, melhor->id);
	diz("o rádio: um envelope para %1", pinDe(melhor->destino) + QString(" (%1 bytes, vez %2)").arg(melhor->dados.size()).arg(tt.second));
	radioMandar();
}

// Um quadro, se o rádio está livre e a hora ainda tem tempo no ar.
void Servico::radioMandar()
{
	if (radio.fd < 0 || radio.fila.isEmpty())
		return;
	const qint64 t = agoraMs();
	if (t - radio.janela >= 3600000) {
		radio.janela = t;
		radio.noAr = 0;
	}
	const QByteArray q = radio.fila.first();
	const int ar = lora::tempoNoAr(q.size(), radio.taxa);
	if (radio.noAr + ar > qint64(radio.uso) * 36000) {
		// Passou do tempo no ar desta hora: espera a próxima.
		radio.envio.start(int(qMin<qint64>(3600000 - (t - radio.janela) + 100, 600000)));
		return;
	}
	const ssize_t n = write(radio.fd, q.constData(), size_t(q.size()));
	if (n != q.size()) {
		// O rádio não aceitou agora: tenta daqui a pouco.
		radio.envio.start(200);
		return;
	}
	radio.fila.removeFirst();
	radio.noAr += ar;
	radio.quadrosMandados++;
	// O próximo depois deste sair do ar, mais um intervalo ao acaso (dois
	// rádios que começam juntos não se pisam toda vez).
	radio.envio.start(ar + 40 + int(quint8(aleatorio(1)[0])) % 160);
}

void Servico::tratarQuadroRadio(const QByteArray &q)
{
	const char tipo = q[3];
	if (tipo == lora::TIPO_PEDACO) {
		const QByteArray env = radio.montador.dar(q, agora());
		if (env.isEmpty() || !pareceEnvelope(env) || destinoDe(env) != eu.id)
			return; // (os dos outros não: o rádio não leva de mão em mão)
		const QByteArray id = idEnvelope(env);
		if (id.left(8) != q.mid(4, 8))
			return;
		bool guardou = vistosEnv.contains(id);
		if (!guardou)
			receberEnvelope(env, {}, &guardou);
		if (!guardou)
			return;
		radio.recebidos++;
		// O recebi, assinado (antes de tudo o que está na fila).
		const QByteArray sig = assinar(eu.ed.secreta, QByteArray("lume-recado lora recebi") + id);
		radio.fila.prepend(lora::slip(lora::quadro(lora::TIPO_RECEBI, id + sig)));
		diz("o rádio: chegou um envelope (%1 bytes)", QString::number(env.size()));
		if (!radio.envio.isActive())
			radioMandar();
	} else if (tipo == lora::TIPO_RECEBI && q.size() == 4 + 16 + 64) {
		const QByteArray id = q.mid(4, 16), sig = q.mid(20, 64);
		auto g = guardados.find(id);
		if (g == guardados.end() || !g->second.meu)
			return;
		auto c = contatos.find(g->second.destino);
		if (c == contatos.end() || !conferir(c->second.ed, QByteArray("lume-recado lora recebi") + id, sig))
			return;
		entreguePeloRadio(id);
	}
}

// O destino disse (assinado) que recebeu: saiu (✓), e não vai mais.
void Servico::entreguePeloRadio(const QByteArray &id)
{
	auto i = guardados.find(id);
	if (i == guardados.end())
		return;
	const QString h = hex(id);
	for (auto &[cid, linhas] : conversas)
		for (Linha &l : linhas)
			if (l.minha && l.pendentes.removeAll(h)) {
				if (l.pendentes.isEmpty() && l.estado == "saiu")
					l.estado = "enviada";
				salvarConversa(cid);
			}
	vistosEnv[id] = i->second.expira;
	guardados.erase(i);
	radio.tentativas.remove(id);
	radio.entregues++;
	// (Se a fila ainda tem pedaços dele, que saiam: o outro já tem; tanto faz.)
	salvarGuardados();
	avisar({{"evento", "mudou"}});
	diz("o rádio: entregue %1", h);
	QTimer::singleShot(0, &radio.envio, [this] { radioPreparar(); });
}

QJsonObject Servico::estadoRadio() const
{
	if (radio.dispositivo.isEmpty())
		return {{"ok", true}, {"dispositivo", ""}};
	int esperando = 0;
	for (auto &[id, g] : guardados)
		if (g.meu && g.dados.size() <= lora::MAX_ENVELOPE && radio.tentativas.contains(id))
			esperando++;
	return {{"ok", true}, {"dispositivo", radio.dispositivo}, {"aberto", radio.fd >= 0}, {"falha", radio.erro},
		{"velocidade", radio.velocidade}, {"taxa", radio.taxa}, {"uso", radio.uso},
		{"no_ar_ms", double(radio.noAr)}, {"quadros_mandados", radio.quadrosMandados},
		{"quadros_recebidos", radio.quadrosRecebidos}, {"quadros_ruins", radio.leitor.ruins},
		{"recebidos", radio.recebidos}, {"entregues", radio.entregues}, {"esperando", esperando},
		{"fila", int(radio.fila.size())}};
}

// --- o anúncio na rede local ----------------------------------------------------
//
//   "LRA1" | marca do dia (16) | porta TCP (2) | visível (1) [| cartão]

QList<QPair<QHostAddress, quint16>> destinosAnuncio(quint16 porta)
{
	QList<QPair<QHostAddress, quint16>> l;
	const QString e = qEnvironmentVariable("LUME_RECADO_ANUNCIO");
	if (!e.isEmpty()) {
		for (const QString &x : e.split(',', Qt::SkipEmptyParts)) {
			const int dp = x.lastIndexOf(':');
			l.append({QHostAddress(x.left(dp)), quint16(x.mid(dp + 1).toUInt())});
		}
		return l;
	}
	for (const QNetworkInterface &i : QNetworkInterface::allInterfaces()) {
		if (!(i.flags() & QNetworkInterface::IsUp) || (i.flags() & QNetworkInterface::IsLoopBack))
			continue;
		for (const QNetworkAddressEntry &a : i.addressEntries())
			if (a.ip().protocol() == QAbstractSocket::IPv4Protocol && !a.broadcast().isNull())
				l.append({a.broadcast(), porta});
	}
	return l;
}

void Servico::anunciar()
{
	if (soCorreio)
		return;
	const qint64 dia = agora() / 86400;
	const bool visivel = visivelAte >= agora();
	QByteArray b = "LRA1";
	b += marcaDoDia(eu.id, dia);
	b += char(portaRede >> 8);
	b += char(portaRede & 0xff);
	b += char(visivel ? 1 : 0);
	if (visivel)
		b += cartaoBytes();
	for (auto &[a, p] : destinosAnuncio(PORTA_ANUNCIO))
		anuncio.writeDatagram(b, a, p);
}

void Servico::lerAnuncios()
{
	while (anuncio.hasPendingDatagrams()) {
		QHostAddress de;
		quint16 portaDe = 0;
		QByteArray b(int(anuncio.pendingDatagramSize()), '\0');
		anuncio.readDatagram(b.data(), b.size(), &de, &portaDe);
		if (b.size() < 23 || !b.startsWith("LRA1"))
			continue;
		const QByteArray marca = b.mid(4, 16);
		const quint16 porta = quint16((quint8(b[20]) << 8) | quint8(b[21]));
		const bool visivel = b[22] == 1;
		QHostAddress ip(de.toIPv4Address() ? QHostAddress(de.toIPv4Address()) : de);
		const QString endereco = ip.toString() + ":" + QString::number(porta);
		const qint64 dia = agora() / 86400;
		if (marca == marcaDoDia(eu.id, dia))
			continue; // eu mesmo
		for (auto &[id, c] : contatos) {
			if (c.pendente || c.soGrupo || (marca != marcaDoDia(id, dia) && marca != marcaDoDia(id, dia - 1)))
				continue;
			const bool novo = !c.perto() || c.endereco != endereco;
			c.endereco = endereco;
			c.visto = agora();
			if (novo) {
				diz("%1 está perto", c.nome + " " + endereco);
				avisar({{"evento", "mudou"}});
				salvarContatos();
				QTimer::singleShot(0, [this] { sincronizarTudo(false); });
			}
		}
		if (visivel && visivelAte >= agora()) {
			bool ok = false;
			const QByteArray cb = b.mid(23);
			const Cartao k = Cartao::ler(cb, &ok);
			if (ok && k.id() != eu.id) {
				const bool novo = !pessoasPerto.count(k.id());
				pessoasPerto[k.id()] = {k, cb, endereco, agora()};
				if (novo)
					avisar({{"evento", "mudou"}});
			}
		}
	}
}

bool Servico::iniciarCorreio(quint16 porta, QString *erro)
{
	QObject::connect(&correioServidor, &QTcpServer::newConnection, &correioServidor, [this] {
		while (QTcpSocket *s = correioServidor.nextPendingConnection())
			novaSessao(s, false, CORREIO_SERVIDOR, {});
	});
	if (!correioServidor.listen(QHostAddress::Any, porta)) {
		*erro = QString("a porta %1 do correio: %2").arg(porta).arg(correioServidor.errorString());
		return false;
	}
	return true;
}

bool Servico::iniciar(QString *erro)
{
	trava = std::make_unique<QLockFile>(eu.pasta + "/servico.trava");
	trava->setStaleLockTime(0);
	if (!trava->tryLock(100)) {
		*erro = "o serviço já está rodando (" + eu.pasta + ")";
		return false;
	}
	carregar();
	if (portaCorreioServida && !iniciarCorreio(portaCorreioServida, erro))
		return false;
	// A rede local: a porta TCP (ou a próxima livre) e o anúncio.
	quint16 p = portaEnv("LUME_RECADO_PORTA", PORTA_REDE);
	QObject::connect(&rede, &QTcpServer::newConnection, &rede, [this] {
		while (QTcpSocket *s = rede.nextPendingConnection())
			novaSessao(s, false, PAR, {});
	});
	// (Outra pessoa na mesma máquina fica com a próxima; a do correio, não.)
	for (int i = 0; i < 20; i++)
		if (quint16(p + i) != PORTA_CORREIO && rede.listen(QHostAddress::Any, quint16(p + i)))
			break;
	if (!rede.isListening()) {
		*erro = "nenhuma porta livre para a rede local";
		return false;
	}
	portaRede = rede.serverPort();
	portaAnuncio = portaEnv("LUME_RECADO_UDP", PORTA_ANUNCIO);
	if (!anuncio.bind(QHostAddress::AnyIPv4, portaAnuncio, QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint))
		diz("sem o anúncio na porta %1", QString::number(portaAnuncio));
	QObject::connect(&anuncio, &QUdpSocket::readyRead, &anuncio, [this] { lerAnuncios(); });
	// O controle: a janela e a linha de comando.
	const QString cs = eu.pasta + "/controle";
	QLocalServer::removeServer(cs);
	controle.setSocketOptions(QLocalServer::UserAccessOption);
	if (!controle.listen(cs)) {
		*erro = cs + ": " + controle.errorString();
		return false;
	}
	QObject::connect(&controle, &QLocalServer::newConnection, &controle, [this] {
		while (QLocalSocket *s = controle.nextPendingConnection()) {
			ouvintes.append(s);
			QObject::connect(s, &QLocalSocket::disconnected, s, [this, s] {
				ouvintes.removeAll(s);
				s->deleteLater();
			});
			QObject::connect(s, &QLocalSocket::readyRead, s, [this, s] {
				while (s->canReadLine()) {
					const QJsonObject c = QJsonDocument::fromJson(s->readLine()).object();
					s->write(QJsonDocument(comando(c)).toJson(QJsonDocument::Compact) + '\n');
				}
			});
		}
	});
	const int ms = qEnvironmentVariableIntValue("LUME_RECADO_INTERVALO");
	relogio.start(ms > 0 ? ms : 15000);
	QObject::connect(&relogio, &QTimer::timeout, &relogio, [this] {
		limpar();
		anunciar();
		sincronizarTudo(false);
		radioPreparar();
	});
	// A chamada: sem som do outro lado por 15 s, caiu; ninguém atendeu em 45 s.
	QObject::connect(&relogioChamada, &QTimer::timeout, &relogioChamada, [this] {
		if (chamada.estado.isEmpty())
			return relogioChamada.stop();
		const qint64 t = agoraMs();
		if (chamada.estado != "em-curso" && t - chamada.desde > 45000)
			return encerrarChamada(chamada.euChamei ? "ninguém atendeu" : "perdida", 4);
		if (chamada.midia && t - chamada.atendida > 15000 &&
		    voz::agoraNs() - chamada.midia->ultimoPacoteNs.load() > 15000000000LL)
			return encerrarChamada("o som não chegou", 4);
		avisar({{"evento", "chamada"}});
	});
	// O rádio: um quadro por vez, no ritmo dele.
	radio.envio.setSingleShot(true);
	QObject::connect(&radio.envio, &QTimer::timeout, &radio.envio, [this] { radioMandar(); });
	if (!radio.dispositivo.isEmpty()) {
		QString e;
		if (!ligarRadio(&e))
			diz("o rádio: %1", e);
	}
	QTimer::singleShot(200, [this] {
		limpar();
		anunciar();
		sincronizarTudo(true);
	});
	diz("pronto: PIN %1", pinDe(eu.id) + " porta " + QString::number(portaRede));
	return true;
}

// --- o controle --------------------------------------------------------------------

QJsonObject Servico::comando(const QJsonObject &c)
{
	const QString cmd = c["cmd"].toString();
	auto erro = [](const QString &e) { return QJsonObject{{"erro", e}}; };
	if (cmd == "estado") {
		QJsonArray perto;
		for (auto &[id, p] : pessoasPerto)
			perto.append(QJsonObject{{"pin", pinDe(id)}, {"nome", p.cartao.nome}, {"endereco", p.endereco},
						 {"numero", numeroSeguranca(eu.id, id)}, {"contato", contatos.count(id) > 0}});
		int carregando = 0, esperando = 0;
		for (auto &[id, g] : guardados)
			(g.meu ? esperando : carregando)++;
		return {{"ok", true}, {"pin", pinDe(eu.id)}, {"nome", nome}, {"cartao", cartaoTexto()},
			{"correio", meuCorreio}, {"ser_correio", int(portaCorreioServida)},
			{"cartao_correio", portaCorreioServida ? cartaoCorreio(eu.ed.publica) : QString()},
			{"visivel", qMax<qint64>(0, visivelAte - agora())}, {"perto", perto}, {"porta", int(portaRede)},
			{"carregando", carregando}, {"esperando", esperando}, {"chamada", estadoChamada()},
			{"lora", estadoRadio()}};
	}
	if (cmd == "contatos") {
		QJsonArray a;
		auto ultima = [](const QList<Linha> &ls) {
			for (int i = ls.size() - 1; i >= 0; i--)
				if (ls[i].estado != "aviso")
					return ls[i].arquivo.isEmpty() && ls[i].estado != "recebendo" ? ls[i].texto : "📎 " + ls[i].texto;
			return QString();
		};
		auto quando = [](const QList<Linha> &ls) { return ls.isEmpty() ? 0.0 : double(ls.last().quando); };
		for (auto &[id, k] : contatos) {
			if (k.soGrupo)
				continue;
			const QList<Linha> &ls = conversas[id];
			a.append(QJsonObject{{"pin", k.pin()}, {"nome", k.nome}, {"pendente", k.pendente}, {"perto", k.perto()},
					     {"correio", k.correio}, {"numero", numeroSeguranca(eu.id, id)},
					     {"ultima", ultima(ls)}, {"quando", quando(ls)}});
		}
		for (auto &[id, g] : grupos) {
			const QList<Linha> &ls = conversas[id];
			a.append(QJsonObject{{"pin", g.pin()}, {"nome", g.nome}, {"grupo", true}, {"fora", g.fora},
					     {"membros", int(g.membros.size())}, {"ultima", ultima(ls)}, {"quando", quando(ls)}});
		}
		return {{"ok", true}, {"contatos", a}};
	}
	if (cmd == "conversa") {
		const QString pin = c["pin"].toString();
		QByteArray cid;
		QJsonObject r{{"ok", true}};
		if (Grupo *g = grupoPorPin(pin)) {
			cid = g->id;
			QJsonArray ms;
			for (const QByteArray &m : g->membros)
				ms.append(QJsonObject{{"pin", pinDe(m)}, {"nome", nomeDe(m)}, {"eu", m == eu.id},
						      {"admin", m == idDe(g->admin)}, {"contato", m != eu.id && ehContato(contatos[m].ed)}});
			r["grupo"] = true;
			r["nome"] = g->nome;
			r["pin"] = g->pin();
			r["membros"] = ms;
			r["admin"] = iguais(g->admin, eu.ed.publica);
			r["fora"] = g->fora;
		} else if (Contato *k = contatoPorPin(pin)) {
			cid = k->id;
			r["nome"] = k->nome;
			r["pin"] = k->pin();
			r["pendente"] = k->pendente;
			r["numero"] = numeroSeguranca(eu.id, k->id);
			r["perto"] = k->perto();
		} else {
			return erro("PIN desconhecido");
		}
		QJsonArray a;
		for (const Linha &l : conversas[cid]) {
			QJsonObject o = l.json();
			o.remove("envs");
			o.remove("pendentes");
			if (!l.autor.isEmpty()) {
				QString n = l.autor;
				for (auto &[id, k] : contatos)
					if (k.pin() == l.autor)
						n = k.nome;
				o["autor_nome"] = n;
			}
			o["entregues"] = int(l.entreguesA.size());
			a.append(o);
		}
		r["mensagens"] = a;
		return r;
	}
	if (cmd == "enviar" || cmd == "enviar-arquivo") {
		const QString pin = c["pin"].toString();
		QByteArray cid;
		if (Grupo *g = grupoPorPin(pin)) {
			cid = g->id;
		} else if (Contato *k = contatoPorPin(pin)) {
			cid = k->id;
			if (k->pendente) {
				k->pendente = false; // responder é aceitar
				salvarContatos();
			}
		} else {
			return erro("PIN desconhecido");
		}
		QString e;
		if (cmd == "enviar") {
			const QString t = c["texto"].toString();
			if (t.trimmed().isEmpty() || t.toUtf8().size() > MAX_TEXTO)
				return erro("mensagem vazia ou grande demais");
			e = enviarTexto(cid, t);
		} else {
			e = enviarArquivo(cid, c["caminho"].toString());
		}
		return e.isEmpty() ? QJsonObject{{"ok", true}} : erro(e);
	}
	if (cmd == "grupo-criar") {
		const QString n = c["nome"].toString().trimmed();
		if (n.isEmpty() || n.toUtf8().size() > 64)
			return erro("o grupo precisa de um nome (até 64 letras)");
		Grupo g;
		g.id = aleatorio(16);
		g.admin = eu.ed.publica;
		g.nome = n;
		g.versao = 1;
		g.membros.append(eu.id);
		for (const QJsonValue &v : c["pins"].toArray()) {
			Contato *k = contatoPorPin(v.toString());
			if (!k || k->pendente)
				return erro("não é um contato: " + v.toString());
			if (!g.membros.contains(k->id))
				g.membros.append(k->id);
		}
		if (g.membros.size() < 2 || g.membros.size() > MAX_MEMBROS)
			return erro("um grupo tem de 2 a 50 pessoas");
		grupos[g.id] = g;
		avisoNaConversa(g.id, "Você criou o grupo " + n);
		salvarGrupos();
		mandarInfoGrupo(g, g.membros);
		avisar({{"evento", "mudou"}});
		return {{"ok", true}, {"pin", g.pin()}};
	}
	if (cmd == "grupo-mudar" || cmd == "grupo-sair") {
		Grupo *g = grupoPorPin(c["pin"].toString());
		if (!g)
			return erro("grupo desconhecido");
		if (g->fora)
			return erro("você não está mais neste grupo");
		if (cmd == "grupo-sair") {
			for (const QByteArray &m : g->membros)
				if (m != eu.id)
					selarPara(m, GRUPO_SAIR, g->id, nullptr);
			g->membros.removeAll(eu.id);
			g->fora = true;
			avisoNaConversa(g->id, "Você saiu do grupo");
		} else {
			if (!iguais(g->admin, eu.ed.publica))
				return erro("só quem criou o grupo muda os membros");
			const QList<QByteArray> antes = g->membros;
			for (const QJsonValue &v : c["adicionar"].toArray()) {
				Contato *k = contatoPorPin(v.toString());
				if (!k || k->pendente)
					return erro("não é um contato: " + v.toString());
				if (!g->membros.contains(k->id)) {
					g->membros.append(k->id);
					avisoNaConversa(g->id, "Você pôs " + k->nome + " no grupo");
				}
			}
			for (const QJsonValue &v : c["tirar"].toArray()) {
				QByteArray alvo;
				for (const QByteArray &m : g->membros)
					if (pinDe(m) == v.toString().trimmed().toUpper() && m != eu.id)
						alvo = m;
				if (alvo.isEmpty())
					return erro("não está no grupo: " + v.toString());
				g->membros.removeAll(alvo);
				avisoNaConversa(g->id, "Você tirou " + nomeDe(alvo) + " do grupo");
			}
			if (!c["nome"].toString().trimmed().isEmpty())
				g->nome = c["nome"].toString().trimmed().left(64);
			if (g->membros.size() > MAX_MEMBROS)
				return erro("um grupo tem até 50 pessoas");
			g->versao++;
			// Os de antes e os de agora (quem saiu fica sabendo).
			QList<QByteArray> para = g->membros;
			for (const QByteArray &m : antes)
				if (!para.contains(m))
					para.append(m);
			mandarInfoGrupo(*g, para);
		}
		salvarGrupos();
		salvarGuardados();
		avisar({{"evento", "mudou"}});
		QTimer::singleShot(0, [this] { sincronizarTudo(true); });
		return {{"ok", true}};
	}
	if (cmd == "grupos") {
		QJsonArray a;
		for (auto &[id, g] : grupos)
			a.append(QJsonObject{{"pin", g.pin()}, {"nome", g.nome}, {"membros", int(g.membros.size())},
					     {"admin", iguais(g.admin, eu.ed.publica)}, {"fora", g.fora}});
		return {{"ok", true}, {"grupos", a}};
	}
	if (cmd == "adicionar" || cmd == "adicionar-perto") {
		QByteArray cb;
		if (cmd == "adicionar") {
			cb = Cartao::deTexto(c["cartao"].toString());
		} else {
			const QString pin = c["pin"].toString().trimmed().toUpper();
			for (auto &[id, p] : pessoasPerto)
				if (pinDe(id) == pin)
					cb = p.bytes;
		}
		bool ok = false;
		const Cartao k = Cartao::ler(cb, &ok);
		if (!ok)
			return erro(cmd == "adicionar" ? "cartão inválido" : "ninguém com esse PIN por perto");
		if (k.id() == eu.id)
			return erro("é o seu próprio cartão");
		Contato &n = contatos[k.id()];
		const bool novo = n.ed.isEmpty() || n.soGrupo; // alguém de um grupo vira contato
		n.soGrupo = false;
		n.ed = k.ed;
		n.id = k.id();
		n.nome = k.nome.isEmpty() ? pinDe(n.id) : k.nome;
		n.correio = k.correio;
		n.correioEd = k.correioEd;
		if (k.entrega.desde > n.entrega.desde || n.entrega.publica.isEmpty())
			n.entrega = k.entrega;
		n.pendente = false;
		auto pp = pessoasPerto.find(k.id());
		if (pp != pessoasPerto.end()) {
			n.endereco = pp->second.endereco;
			n.visto = agora();
		}
		salvarContatos();
		// O meu cartão vai para ele (o nome, a chave e o correio).
		if (novo)
			enviar(n.id, PERFIL, cartaoBytes(), {});
		avisar({{"evento", "mudou"}});
		return {{"ok", true}, {"pin", n.pin()}, {"nome", n.nome}, {"numero", numeroSeguranca(eu.id, n.id)}};
	}
	if (cmd == "aceitar" || cmd == "remover") {
		Contato *k = contatoPorPin(c["pin"].toString());
		if (!k)
			return erro("PIN desconhecido");
		if (cmd == "aceitar") {
			k->pendente = false;
			enviar(k->id, PERFIL, cartaoBytes(), {});
		} else {
			const QByteArray id = k->id;
			contatos.erase(id);
			conversas.erase(id);
			QFile::remove(eu.pasta + "/conversas/" + hex(id) + ".jsonl");
		}
		salvarContatos();
		avisar({{"evento", "mudou"}});
		return {{"ok", true}};
	}
	if (cmd == "nome") {
		const QString n = c["nome"].toString().trimmed();
		if (n.isEmpty() || n.toUtf8().size() > 64)
			return erro("nome vazio ou longo demais");
		nome = n;
		salvarContatos();
		for (auto &[id, k] : contatos)
			if (!k.pendente)
				enviar(id, PERFIL, cartaoBytes(), {});
		return {{"ok", true}};
	}
	if (cmd == "correio") {
		const QString end = c["endereco"].toString().trimmed();
		if (end.isEmpty() || end == "nenhum") {
			meuCorreio.clear();
			meuCorreioEd.clear();
		} else {
			const QByteArray ed = deCartaoCorreio(c["cartao"].toString());
			if (ed.isEmpty() || end.lastIndexOf(':') < 1)
				return erro("use: ENDEREÇO:PORTA e o cartão do correio (LUME-CORREIO:...)");
			meuCorreio = end;
			meuCorreioEd = ed;
		}
		salvarContatos();
		for (auto &[id, k] : contatos)
			if (!k.pendente)
				enviar(id, PERFIL, cartaoBytes(), {});
		return {{"ok", true}};
	}
	if (cmd == "ser-correio") {
		const int p = c["porta"].toInt();
		correioServidor.close();
		portaCorreioServida = 0;
		if (p > 0) {
			QString e;
			if (!iniciarCorreio(quint16(p), &e))
				return erro(e);
			portaCorreioServida = quint16(p);
		}
		salvarContatos();
		return {{"ok", true}, {"cartao_correio", p > 0 ? cartaoCorreio(eu.ed.publica) : QString()}};
	}
	if (cmd == "visivel") {
		const int s = qBound(0, c["segundos"].toInt(), 600);
		visivelAte = s > 0 ? agora() + s : 0;
		if (!s)
			pessoasPerto.clear();
		anunciar();
		return {{"ok", true}};
	}
	if (cmd == "sincronizar") {
		anunciar();
		sincronizarTudo(true);
		radioPreparar();
		return {{"ok", true}};
	}
	if (cmd == "ligar") {
		Contato *k = contatoPorPin(c["pin"].toString());
		if (!k || k->pendente || k->soGrupo)
			return erro("não é um contato");
		const QString e = ligar(*k);
		if (!e.isEmpty())
			return erro(e);
		return estadoChamada();
	}
	if (cmd == "atender") {
		const QString e = atender();
		if (!e.isEmpty())
			return erro(e);
		return estadoChamada();
	}
	if (cmd == "recusar" || cmd == "desligar") {
		if (chamada.estado.isEmpty())
			return erro("nenhuma chamada");
		encerrarChamada(cmd == "recusar" && chamada.estado == "tocando" ? "recusada" : "desligada",
				cmd == "recusar" && chamada.estado == "tocando" ? 3 : 4);
		return {{"ok", true}};
	}
	if (cmd == "mudo") {
		if (!chamada.midia)
			return erro("nenhuma chamada em curso");
		chamada.midia->mudo = c["mudo"].toBool(!chamada.midia->mudo);
		return estadoChamada();
	}
	if (cmd == "chamada")
		return estadoChamada();
	if (cmd == "lora") {
		if (c.contains("dispositivo")) {
			const QString d = c["dispositivo"].toString();
			desligarRadio();
			radio.dispositivo = d == "nao" || d == "não" ? QString() : d;
			radio.velocidade = c["velocidade"].toInt(9600);
			radio.taxa = qBound(100, c["taxa"].toInt(2400), 1000000);
			radio.uso = qBound(1, c["uso"].toInt(10), 100);
			salvarContatos();
			if (!radio.dispositivo.isEmpty()) {
				QString e;
				if (!ligarRadio(&e))
					return erro(e);
				radioPreparar();
			}
		}
		return estadoRadio();
	}
	return erro("comando desconhecido: " + cmd);
}

// --- o cliente do controle (a janela e a linha de comando) -------------------------

class Controle
{
public:
	QLocalSocket s;
	std::function<void(const QJsonObject &)> aoEvento;
	bool pedindo = false; // pedir() lê as linhas; o ouvinte espera

	bool conectar(bool subir)
	{
		const QString cs = pastaBase(false) + "/controle";
		s.connectToServer(cs);
		if (s.waitForConnected(500))
			return true;
		if (!subir || qEnvironmentVariableIsSet("LUME_RECADO_NAO_SUBIR"))
			return false;
		// Sobe o serviço e espera.
		QProcess::startDetached(QCoreApplication::applicationFilePath(), {"--servir"});
		for (int i = 0; i < 50; i++) {
			QThread_msleep(100);
			s.connectToServer(cs);
			if (s.waitForConnected(200))
				return true;
		}
		return false;
	}
	static void QThread_msleep(int ms) { usleep(useconds_t(ms) * 1000); }

	// Um pedido, esperando a resposta (os eventos que chegarem no meio vão
	// para aoEvento).
	QJsonObject pedir(const QJsonObject &c)
	{
		pedindo = true;
		struct Fim {
			bool &p;
			~Fim() { p = false; }
		} fim{pedindo};
		s.write(QJsonDocument(c).toJson(QJsonDocument::Compact) + '\n');
		s.flush();
		QElapsedTimer t;
		t.start();
		while (t.elapsed() < 10000) {
			while (s.canReadLine()) {
				const QJsonObject o = QJsonDocument::fromJson(s.readLine()).object();
				if (o.contains("evento")) {
					if (aoEvento)
						aoEvento(o);
				} else {
					return o;
				}
			}
			if (!s.waitForReadyRead(200) && s.state() != QLocalSocket::ConnectedState)
				break;
		}
		return {{"erro", "o serviço não respondeu"}};
	}

	void ouvir()
	{
		QObject::connect(&s, &QLocalSocket::readyRead, &s, [this] {
			while (!pedindo && s.canReadLine()) {
				const QJsonObject o = QJsonDocument::fromJson(s.readLine()).object();
				if (o.contains("evento") && aoEvento)
					aoEvento(o);
			}
		});
	}
};

// --- o QR do cartão ------------------------------------------------------------------

QImage qrImagem(const qr::Codigo &q, int escala)
{
	const int borda = 4, lado = (q.tamanho + 2 * borda) * escala;
	QImage img(lado, lado, QImage::Format_RGB32);
	img.fill(Qt::white);
	QPainter p(&img);
	p.setPen(Qt::NoPen);
	p.setBrush(Qt::black);
	for (int y = 0; y < q.tamanho; y++)
		for (int x = 0; x < q.tamanho; x++)
			if (q.escuro(x, y))
				p.drawRect((x + borda) * escala, (y + borda) * escala, escala, escala);
	return img;
}

// Meio bloco por módulo na vertical (▀ ▄ █): cabe num terminal comum.
QString qrTerminal(const qr::Codigo &q)
{
	const int b = 2, n = q.tamanho + 2 * b;
	auto e = [&](int x, int y) {
		x -= b;
		y -= b;
		return x >= 0 && y >= 0 && x < q.tamanho && y < q.tamanho && q.escuro(x, y);
	};
	QString s;
	for (int y = 0; y < n; y += 2) {
		for (int x = 0; x < n; x++) {
			// Claro no escuro do terminal: o "escuro" do QR sai em branco
			// de fundo invertido, então desenhamos o claro.
			const bool c = !e(x, y), d = !e(x, y + 1) && y + 1 < n;
			s += c && d ? QChar(0x2588) : c ? QChar(0x2580) : d ? QChar(0x2584) : QChar(' ');
		}
		s += '\n';
	}
	return s;
}

// --- a janela ---------------------------------------------------------------------

struct Cores {
	bool noite = false;
	QColor papel, tinta, cartao, fio, apagado, acento, minha;
};
Cores cores_;

void aparencia(QApplication &app)
{
	Cores &c = cores_;
	c.noite = app.palette().color(QPalette::Window).lightness() < 128 || qEnvironmentVariable("LUME_TEMA") == "escuro";
	c.papel = c.noite ? QColor(0x1e, 0x1d, 0x1b) : QColor(0xef, 0xea, 0xdf);
	c.tinta = c.noite ? QColor(0xde, 0xda, 0xd0) : QColor(0x1c, 0x1b, 0x19);
	c.cartao = c.noite ? QColor(0x27, 0x26, 0x23) : QColor(0xf6, 0xf2, 0xe9);
	c.fio = c.noite ? QColor(0x45, 0x42, 0x3c) : QColor(0xc4, 0xbd, 0xad);
	c.apagado = c.noite ? QColor(0x9a, 0x94, 0x88) : QColor(0x5d, 0x59, 0x50);
	c.acento = QColor(0x2f, 0x4b, 0x6e);
	c.minha = c.noite ? QColor(0x2a, 0x36, 0x46) : QColor(0xdc, 0xe4, 0xee);
	app.setStyle(QStyleFactory::create("Fusion"));
	QPalette pal;
	pal.setColor(QPalette::Window, c.papel);
	pal.setColor(QPalette::Base, c.cartao);
	pal.setColor(QPalette::AlternateBase, c.papel);
	pal.setColor(QPalette::Button, c.papel);
	for (auto r : {QPalette::WindowText, QPalette::ButtonText, QPalette::Text})
		pal.setColor(r, c.tinta);
	pal.setColor(QPalette::PlaceholderText, c.apagado);
	pal.setColor(QPalette::Highlight, c.acento);
	pal.setColor(QPalette::HighlightedText, QColor(0xf6, 0xf2, 0xe9));
	app.setPalette(pal);
}

QString hora(qint64 ms)
{
	const QDateTime d = QDateTime::fromMSecsSinceEpoch(ms);
	return d.date() == QDate::currentDate() ? d.toString("HH:mm") : d.toString("dd/MM HH:mm");
}

QString escapar(const QString &t) { return t.toHtmlEscaped().replace('\n', "<br>"); }

class Janela : public QWidget
{
public:
	Controle ctl;
	QListWidget lista;
	QTextBrowser conversa;
	QLineEdit campo;
	QPushButton enviar{"Enviar"}, adicionar{"Adicionar"}, meu{"Meu PIN"}, anexar{"Anexar…"},
		grupoNovo{"Novo grupo"}, membrosB{"Membros…"};
	QWidget pedido; // antes dos filhos dele (que morrem primeiro)
	QLabel titulo, rodape, pedidoTexto;
	QPushButton aceitar{"Aceitar"}, recusar{"Recusar"};
	// A chamada de voz: o botão de ligar e a barra da chamada.
	QPushButton ligarB{"Ligar"};
	QWidget barra; // antes dos filhos dela
	QLabel barraTexto;
	QPushButton atenderB{"Atender"}, recusarB{"Recusar"}, desligarB{"Desligar"}, mudoB{"Mudo"};
	QTimer relogioBarra;
	QString atual; // PIN da conversa aberta
	QJsonObject estado;

	Janela()
	{
		setWindowTitle("Recado (experimental)");
		resize(900, 600);
		auto *raiz = new QHBoxLayout(this);
		raiz->setContentsMargins(0, 0, 0, 0);
		auto *div = new QSplitter;
		raiz->addWidget(div);
		auto *esq = new QWidget;
		auto *le = new QVBoxLayout(esq);
		auto *topo = new QHBoxLayout;
		topo->addWidget(&meu);
		topo->addWidget(&adicionar);
		topo->addWidget(&grupoNovo);
		le->addLayout(topo);
		le->addWidget(&lista);
		rodape.setWordWrap(true);
		rodape.setStyleSheet(QString("color:%1").arg(cores_.apagado.name()));
		le->addWidget(&rodape);
		auto *dir = new QWidget;
		auto *ld = new QVBoxLayout(dir);
		titulo.setTextFormat(Qt::RichText);
		auto *lt = new QHBoxLayout;
		lt->addWidget(&titulo, 1);
		lt->addWidget(&ligarB, 0, Qt::AlignTop);
		lt->addWidget(&membrosB, 0, Qt::AlignTop);
		membrosB.hide();
		ligarB.hide();
		ligarB.setToolTip("Uma chamada de voz (na rede local)");
		ld->addLayout(lt);
		// Um pedido: alguém que não está nos contatos mandou um recado.
		auto *lp = new QHBoxLayout(&pedido);
		lp->setContentsMargins(0, 0, 0, 0);
		pedidoTexto.setWordWrap(true);
		lp->addWidget(&pedidoTexto, 1);
		lp->addWidget(&aceitar);
		lp->addWidget(&recusar);
		pedido.hide();
		ld->addWidget(&pedido);
		auto *lb = new QHBoxLayout(&barra);
		lb->setContentsMargins(8, 6, 8, 6);
		barraTexto.setWordWrap(true);
		lb->addWidget(&barraTexto, 1);
		for (QPushButton *b : {&atenderB, &recusarB, &mudoB, &desligarB})
			lb->addWidget(b);
		mudoB.setCheckable(true);
		barra.setObjectName("barraChamada");
		barra.setStyleSheet(QString("#barraChamada { border: 2px solid %1; }").arg(cores_.tinta.name()));
		barra.hide();
		ld->addWidget(&barra);
		QObject::connect(&ligarB, &QPushButton::clicked, &ligarB, [this] {
			const QJsonObject r = ctl.pedir({{"cmd", "ligar"}, {"pin", atual}});
			if (r.contains("erro"))
				QMessageBox::information(this, "Recado", r["erro"].toString());
			atualizarChamada();
		});
		QObject::connect(&atenderB, &QPushButton::clicked, &atenderB, [this] {
			ctl.pedir({{"cmd", "atender"}});
			atualizarChamada();
		});
		QObject::connect(&recusarB, &QPushButton::clicked, &recusarB, [this] {
			ctl.pedir({{"cmd", "recusar"}});
			atualizarChamada();
		});
		QObject::connect(&desligarB, &QPushButton::clicked, &desligarB, [this] {
			ctl.pedir({{"cmd", "desligar"}});
			atualizarChamada();
		});
		QObject::connect(&mudoB, &QPushButton::clicked, &mudoB, [this](bool m) {
			ctl.pedir({{"cmd", "mudo"}, {"mudo", m}});
			atualizarChamada();
		});
		QObject::connect(&relogioBarra, &QTimer::timeout, &relogioBarra, [this] { atualizarChamada(); });
		QObject::connect(&aceitar, &QPushButton::clicked, &aceitar, [this] {
			ctl.pedir({{"cmd", "aceitar"}, {"pin", atual}});
			atualizar();
		});
		QObject::connect(&recusar, &QPushButton::clicked, &recusar, [this] {
			if (QMessageBox::question(this, "Recado", "Recusar e apagar este pedido?") != QMessageBox::Yes)
				return;
			ctl.pedir({{"cmd", "remover"}, {"pin", atual}});
			atual.clear();
			atualizar();
		});
		conversa.setOpenLinks(false);
		ld->addWidget(&conversa, 1);
		auto *baixo = new QHBoxLayout;
		campo.setPlaceholderText("Escreva um recado");
		baixo->addWidget(&anexar);
		baixo->addWidget(&campo, 1);
		baixo->addWidget(&enviar);
		ld->addLayout(baixo);
		div->addWidget(esq);
		div->addWidget(dir);
		div->setSizes({300, 600});
		lista.setIconSize(QSize(12, 12));

		QObject::connect(&lista, &QListWidget::currentItemChanged, &lista, [this](QListWidgetItem *i) {
			atual = i ? i->data(Qt::UserRole).toString() : QString();
			mostrarConversa();
		});
		QObject::connect(&enviar, &QPushButton::clicked, &enviar, [this] { mandar(); });
		QObject::connect(&campo, &QLineEdit::returnPressed, &campo, [this] { mandar(); });
		QObject::connect(&adicionar, &QPushButton::clicked, &adicionar, [this] { dialogoAdicionar(); });
		QObject::connect(&meu, &QPushButton::clicked, &meu, [this] { dialogoMeu(); });
		QObject::connect(&anexar, &QPushButton::clicked, &anexar, [this] { mandarArquivo(); });
		QObject::connect(&grupoNovo, &QPushButton::clicked, &grupoNovo, [this] { dialogoGrupo(); });
		QObject::connect(&membrosB, &QPushButton::clicked, &membrosB, [this] { dialogoMembros(); });
		// Os arquivos da conversa abrem com o programa de cada um.
		QObject::connect(&conversa, &QTextBrowser::anchorClicked, &conversa,
				 [](const QUrl &u) { QDesktopServices::openUrl(u); });
		ctl.aoEvento = [this](const QJsonObject &e) {
			if (e["evento"].toString() == "chamada")
				QTimer::singleShot(0, this, [this] { atualizarChamada(); });
			else
				QTimer::singleShot(0, this, [this] { atualizar(); });
		};
	}

	bool comecar()
	{
		if (!ctl.conectar(true))
			return false;
		atualizar();
		ctl.ouvir();
		auto *t = new QTimer(this);
		QObject::connect(t, &QTimer::timeout, this, [this] { atualizar(); });
		t->start(5000);
		return true;
	}

	void atualizar()
	{
		estado = ctl.pedir({{"cmd", "estado"}});
		const QJsonArray cs = ctl.pedir({{"cmd", "contatos"}})["contatos"].toArray();
		const QString antes = atual;
		lista.blockSignals(true);
		lista.clear();
		QList<QJsonObject> ord;
		for (const QJsonValue &v : cs)
			ord.append(v.toObject());
		std::sort(ord.begin(), ord.end(), [](const QJsonObject &a, const QJsonObject &b) {
			return a["quando"].toDouble() > b["quando"].toDouble();
		});
		for (const QJsonObject &o : ord) {
			QString t = o["nome"].toString();
			if (o["pendente"].toBool())
				t += "  (pedido novo)";
			const QString ult = o["ultima"].toString().left(40).replace('\n', ' ');
			if (!ult.isEmpty())
				t += "\n" + ult;
			auto *it = new QListWidgetItem(t);
			it->setData(Qt::UserRole, o["pin"].toString());
			const bool grupo = o["grupo"].toBool();
			it->setToolTip(grupo ? QString("Grupo %1 · %2 pessoas").arg(o["pin"].toString()).arg(o["membros"].toInt())
					     : "PIN " + o["pin"].toString() + "\nNúmero de segurança: " + o["numero"].toString());
			QPixmap px(12, 12);
			px.fill(Qt::transparent);
			QPainter p(&px);
			p.setRenderHint(QPainter::Antialiasing);
			p.setPen(Qt::NoPen);
			p.setBrush(grupo ? cores_.acento : o["perto"].toBool() ? QColor(0x3d, 0x8b, 0x4f) : cores_.fio);
			if (grupo)
				p.drawRect(2, 2, 8, 8); // um grupo: um quadrado
			else
				p.drawEllipse(2, 2, 8, 8);
			p.end();
			it->setIcon(QIcon(px));
			lista.addItem(it);
			if (o["pin"].toString() == antes)
				lista.setCurrentItem(it);
		}
		lista.blockSignals(false);
		QString r = "Seu PIN: <b>" + estado["pin"].toString() + "</b>";
		const QString correio = estado["correio"].toString();
		r += correio.isEmpty() ? QString(" · só na rede local") : " · correio " + correio.toHtmlEscaped();
		const int carregando = estado["carregando"].toInt();
		if (carregando)
			r += QString(" · levando %1 recado(s) de outros").arg(carregando);
		rodape.setText(r);
		mostrarConversa();
		atualizarChamada();
	}

	// A barra da chamada: quem, o tempo, e os botões de cada momento.
	void atualizarChamada()
	{
		const QJsonObject c = ctl.pedir({{"cmd", "chamada"}});
		const QString e = c["estado"].toString();
		barra.setVisible(!e.isEmpty());
		ligarB.setEnabled(e.isEmpty());
		if (e.isEmpty()) {
			relogioBarra.stop();
			return;
		}
		if (!relogioBarra.isActive())
			relogioBarra.start(1000);
		const QString nome = c["nome"].toString().toHtmlEscaped();
		atenderB.setVisible(e == "tocando");
		recusarB.setVisible(e == "tocando");
		desligarB.setVisible(e != "tocando");
		mudoB.setVisible(e == "em-curso");
		mudoB.setChecked(c["mudo"].toBool());
		if (e == "tocando") {
			barraTexto.setText("<b>" + nome + "</b> está ligando");
			// Quem está ligando chama a atenção (a janela vem para a frente).
			if (!isActiveWindow()) {
				show();
				raise();
				activateWindow();
			}
		} else if (e == "chamando") {
			barraTexto.setText((c["tocando_la"].toBool() ? "Tocando para <b>" : "Chamando <b>") + nome + "</b>…");
		} else {
			const qint64 perdidos = qint64(c["perdidos"].toDouble()), recebidos = qint64(c["recebidos"].toDouble());
			QString q;
			if (recebidos > 50 && perdidos * 20 > recebidos)
				q = " · a rede está falhando";
			barraTexto.setText("Em chamada com <b>" + nome + "</b> · " + c["duracao"].toString() +
					   (c["mudo"].toBool() ? " · mudo" : "") + q);
		}
	}

	void mostrarConversa()
	{
		if (atual.isEmpty()) {
			titulo.setText("<h3>Recado</h3>");
			conversa.setHtml(QString("<p style='color:%1'>Escolha uma conversa, ou <b>Adicionar</b> para "
						 "trocar cartões com alguém.</p>").arg(cores_.apagado.name()));
			campo.setEnabled(false);
			pedido.hide();
			ligarB.hide();
			return;
		}
		const QJsonObject c = ctl.pedir({{"cmd", "conversa"}, {"pin", atual}});
		const bool grupo = c["grupo"].toBool();
		pedido.setVisible(c["pendente"].toBool());
		pedidoTexto.setText("Esta pessoa ainda não está nos seus contatos. Se a conhece, aceite (e confiram o "
				    "número de segurança: " + c["numero"].toString() + ").");
		membrosB.setVisible(grupo);
		ligarB.setVisible(!grupo && !c["pendente"].toBool() && c["perto"].toBool());
		QString sub = "PIN " + c["pin"].toString();
		if (grupo) {
			QStringList ms;
			for (const QJsonValue &v : c["membros"].toArray())
				ms.append(v.toObject()["eu"].toBool() ? QString("você") : v.toObject()["nome"].toString());
			sub = ms.join(", ").toHtmlEscaped();
		}
		titulo.setText("<h3>" + c["nome"].toString().toHtmlEscaped() + "</h3><span style='color:" +
			       cores_.apagado.name() + "'>" + sub + "</span>");
		QString h = "<table width='100%' cellspacing='6'>";
		for (const QJsonValue &v : c["mensagens"].toArray()) {
			const QJsonObject m = v.toObject();
			const bool minha = m["minha"].toBool();
			const QString e = m["estado"].toString();
			if (e == "aviso") {
				h += QString("<tr><td align='center'><span style='color:%1; font-size:small'>%2</span></td></tr>")
					     .arg(cores_.apagado.name(), escapar(m["texto"].toString()));
				continue;
			}
			QString marca;
			if (minha) {
				marca = e == "entregue" ? " ✓✓" : e == "enviada" ? " ✓" : " ◷";
				if (m["total"].toInt(1) > 1 && e != "entregue")
					marca += QString(" %1 de %2").arg(m["entregues"].toInt()).arg(m["total"].toInt());
			}
			QString corpo = escapar(m["texto"].toString());
			const QString arq = m["arquivo"].toString();
			const qint64 tam = qint64(m["tamanho"].toDouble());
			if (!arq.isEmpty() || e == "recebendo" || e == "defeito") {
				const QString kb = tam >= 1024 * 1024 ? QString::number(tam / 1048576.0, 'f', 1) + " MB"
								      : QString::number((tam + 1023) / 1024) + " KB";
				if (e == "recebendo") {
					corpo = "📎 " + corpo + " · " + kb + QString(" · chegando (%1%)")
						.arg(m["pedacos"].toInt() ? 100 * m["chegaram"].toInt() / m["pedacos"].toInt() : 0);
				} else if (e == "defeito") {
					corpo = "📎 " + corpo + " · chegou com defeito";
				} else {
					const QString url = QUrl::fromLocalFile(arq).toString().toHtmlEscaped();
					const QString suf = QFileInfo(arq).suffix().toLower();
					corpo = QString("<a href='%1'>📎 %2</a> · %3").arg(url, corpo, kb);
					if (QStringList{"png", "jpg", "jpeg", "gif", "webp", "bmp"}.contains(suf) && QFile::exists(arq))
						corpo = QString("<a href='%1'><img src='%1' width='240'></a><br>").arg(url) + corpo;
				}
			}
			if (grupo && !minha && !m["autor_nome"].toString().isEmpty())
				corpo = "<b>" + m["autor_nome"].toString().toHtmlEscaped() + "</b><br>" + corpo;
			h += QString("<tr><td align='%1'><table cellpadding='8' style='background:%2'><tr><td>%3"
				     "<br><span style='color:%4; font-size:small'>%5%6</span></td></tr></table></td></tr>")
				     .arg(minha ? "right" : "left", minha ? cores_.minha.name() : cores_.cartao.name(), corpo,
					  cores_.apagado.name(), hora(qint64(m["quando"].toDouble())), marca);
		}
		h += "</table>";
		conversa.setHtml(h);
		// (De novo depois que as imagens entram no desenho.)
		conversa.verticalScrollBar()->setValue(conversa.verticalScrollBar()->maximum());
		QTimer::singleShot(50, &conversa, [this] { conversa.verticalScrollBar()->setValue(conversa.verticalScrollBar()->maximum()); });
		const bool fora = c["fora"].toBool();
		campo.setEnabled(!fora);
		anexar.setEnabled(!fora);
		campo.setPlaceholderText(fora ? "Você não está mais neste grupo" : "Escreva um recado");
	}

	void mandarArquivo()
	{
		if (atual.isEmpty())
			return;
		const QString f = QFileDialog::getOpenFileName(this, "Mandar um arquivo (até 20 MB)");
		if (f.isEmpty())
			return;
		const QJsonObject r = ctl.pedir({{"cmd", "enviar-arquivo"}, {"pin", atual}, {"caminho", f}});
		if (r.contains("erro"))
			QMessageBox::warning(this, "Recado", r["erro"].toString());
		atualizar();
	}

	// Escolher contatos (para um grupo novo ou para pôr num grupo).
	QStringList escolherContatos(const QString &titulo, QLineEdit *nome, const QSet<QString> &fora)
	{
		QDialog d(this);
		d.setWindowTitle(titulo);
		auto *l = new QVBoxLayout(&d);
		if (nome) {
			l->addWidget(new QLabel("O nome do grupo:"));
			nome->setParent(&d);
			l->addWidget(nome);
		}
		l->addWidget(new QLabel("Quem entra (só os seus contatos):"));
		auto *lista2 = new QListWidget;
		for (const QJsonValue &v : ctl.pedir({{"cmd", "contatos"}})["contatos"].toArray()) {
			const QJsonObject o = v.toObject();
			if (o["grupo"].toBool() || o["pendente"].toBool() || fora.contains(o["pin"].toString()))
				continue;
			auto *it = new QListWidgetItem(o["nome"].toString() + "  (PIN " + o["pin"].toString() + ")");
			it->setData(Qt::UserRole, o["pin"].toString());
			it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
			it->setCheckState(Qt::Unchecked);
			lista2->addItem(it);
		}
		l->addWidget(lista2);
		auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
		QObject::connect(bb, &QDialogButtonBox::accepted, &d, &QDialog::accept);
		QObject::connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
		l->addWidget(bb);
		QStringList pins;
		if (d.exec() == QDialog::Accepted)
			for (int i = 0; i < lista2->count(); i++)
				if (lista2->item(i)->checkState() == Qt::Checked)
					pins.append(lista2->item(i)->data(Qt::UserRole).toString());
		if (nome)
			nome->setParent(nullptr);
		return pins;
	}

	void dialogoGrupo()
	{
		QLineEdit nome;
		nome.setPlaceholderText("por exemplo, 3º ano B");
		const QStringList pins = escolherContatos("Novo grupo", &nome, {});
		if (pins.isEmpty())
			return;
		const QJsonObject r = ctl.pedir({{"cmd", "grupo-criar"}, {"nome", nome.text()}, {"pins", QJsonArray::fromStringList(pins)}});
		if (r.contains("erro")) {
			QMessageBox::warning(this, "Recado", r["erro"].toString());
			return;
		}
		atual = r["pin"].toString();
		atualizar();
	}

	void dialogoMembros()
	{
		const QJsonObject c = ctl.pedir({{"cmd", "conversa"}, {"pin", atual}});
		const bool admin = c["admin"].toBool(), fora = c["fora"].toBool();
		QDialog d(this);
		d.setWindowTitle("Membros de " + c["nome"].toString());
		auto *l = new QVBoxLayout(&d);
		auto *ms = new QListWidget;
		QSet<QString> dentro;
		for (const QJsonValue &v : c["membros"].toArray()) {
			const QJsonObject o = v.toObject();
			dentro.insert(o["pin"].toString());
			auto *it = new QListWidgetItem((o["eu"].toBool() ? QString("Você") : o["nome"].toString()) + "  (PIN " +
						       o["pin"].toString() + ")" + (o["admin"].toBool() ? "  · criou o grupo" : ""));
			it->setData(Qt::UserRole, o["pin"].toString());
			ms->addItem(it);
		}
		l->addWidget(ms);
		auto *bts = new QHBoxLayout;
		auto *por = new QPushButton("Pôr pessoas…"), *tirar = new QPushButton("Tirar quem está selecionado"),
		     *sair = new QPushButton("Sair do grupo");
		por->setEnabled(admin && !fora);
		tirar->setEnabled(admin && !fora);
		sair->setEnabled(!fora);
		bts->addWidget(por);
		bts->addWidget(tirar);
		bts->addWidget(sair);
		l->addLayout(bts);
		if (!admin)
			l->addWidget(new QLabel("Só quem criou o grupo põe e tira pessoas."));
		auto *bb = new QDialogButtonBox(QDialogButtonBox::Close);
		QObject::connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
		l->addWidget(bb);
		auto feito = [&](const QJsonObject &r) {
			if (r.contains("erro"))
				QMessageBox::warning(&d, "Recado", r["erro"].toString());
			d.accept();
		};
		QObject::connect(por, &QPushButton::clicked, &d, [&] {
			const QStringList p = escolherContatos("Pôr no grupo", nullptr, dentro);
			if (!p.isEmpty())
				feito(ctl.pedir({{"cmd", "grupo-mudar"}, {"pin", atual}, {"adicionar", QJsonArray::fromStringList(p)}}));
		});
		QObject::connect(tirar, &QPushButton::clicked, &d, [&] {
			if (ms->currentItem())
				feito(ctl.pedir({{"cmd", "grupo-mudar"}, {"pin", atual},
						 {"tirar", QJsonArray{ms->currentItem()->data(Qt::UserRole).toString()}}}));
		});
		QObject::connect(sair, &QPushButton::clicked, &d, [&] {
			if (QMessageBox::question(&d, "Recado", "Sair do grupo?") == QMessageBox::Yes)
				feito(ctl.pedir({{"cmd", "grupo-sair"}, {"pin", atual}}));
		});
		d.exec();
		atualizar();
	}

	void mandar()
	{
		const QString t = campo.text();
		if (atual.isEmpty() || t.trimmed().isEmpty())
			return;
		const QJsonObject r = ctl.pedir({{"cmd", "enviar"}, {"pin", atual}, {"texto", t}});
		if (r.contains("erro")) {
			QMessageBox::warning(this, "Recado", r["erro"].toString());
			return;
		}
		campo.clear();
		atualizar();
	}

	void dialogoMeu()
	{
		const QJsonObject e = ctl.pedir({{"cmd", "estado"}});
		QDialog d(this);
		d.setWindowTitle("Meu PIN");
		auto *l = new QVBoxLayout(&d);
		auto *pin = new QLabel("<h2>PIN " + e["pin"].toString() + "</h2>" + e["nome"].toString().toHtmlEscaped());
		l->addWidget(pin);
		l->addWidget(new QLabel("O seu cartão (mande a quem vai falar com você; confiram juntos o número de "
					"segurança):"));
		auto *cart = new QPlainTextEdit(e["cartao"].toString());
		cart->setReadOnly(true);
		cart->setMaximumHeight(70);
		// O cartão em QR: para outro computador ler pela câmera, ou para
		// imprimir.
		const qr::Codigo q = qr::Codigo::gerar(e["cartao"].toString().toLatin1());
		const QImage img = qrImagem(q, 4);
		auto *qrl = new QLabel;
		qrl->setPixmap(QPixmap::fromImage(img));
		qrl->setAlignment(Qt::AlignCenter);
		l->addWidget(qrl);
		l->addWidget(cart);
		auto *bts = new QHBoxLayout;
		auto *salvarQr = new QPushButton("Salvar o QR…");
		bts->addWidget(salvarQr);
		QObject::connect(salvarQr, &QPushButton::clicked, &d, [&] {
			const QString f = QFileDialog::getSaveFileName(&d, "Salvar o QR do cartão", QDir::homePath() + "/recado-" +
								       e["pin"].toString() + ".png", "PNG (*.png)");
			if (!f.isEmpty())
				qrImagem(q, 10).save(f);
		});
		auto *copiar = new QPushButton("Copiar o cartão");
		auto *nomeB = new QPushButton("Mudar o nome");
		auto *correioB = new QPushButton("Correio…");
		bts->addWidget(copiar);
		bts->addWidget(nomeB);
		bts->addWidget(correioB);
		l->addLayout(bts);
		QObject::connect(copiar, &QPushButton::clicked, &d, [&] { QApplication::clipboard()->setText(cart->toPlainText()); });
		QObject::connect(nomeB, &QPushButton::clicked, &d, [&] {
			bool ok = false;
			const QString n = QInputDialog::getText(&d, "Recado", "O seu nome:", QLineEdit::Normal, e["nome"].toString(), &ok);
			if (ok)
				ctl.pedir({{"cmd", "nome"}, {"nome", n}});
		});
		QObject::connect(correioB, &QPushButton::clicked, &d, [&] { dialogoCorreio(); });
		auto *ok = new QDialogButtonBox(QDialogButtonBox::Close);
		QObject::connect(ok, &QDialogButtonBox::rejected, &d, &QDialog::reject);
		l->addWidget(ok);
		d.exec();
		atualizar();
	}

	void dialogoCorreio()
	{
		QDialog d(this);
		d.setWindowTitle("Correio");
		auto *l = new QVBoxLayout(&d);
		auto *txt = new QLabel("Sem correio, o Recado anda pela rede local e de mão em mão (os contatos levam).\n"
				       "Com um correio (um computador que a internet alcança, com o Recado), os recados\n"
				       "chegam pela internet também. O correio guarda os recados cifrados: não os lê.");
		l->addWidget(txt);
		auto *end = new QLineEdit(estado["correio"].toString());
		end->setPlaceholderText("endereço:porta (por exemplo, correio.minhaescola.org:47212)");
		auto *cart = new QLineEdit;
		cart->setPlaceholderText("o cartão do correio (LUME-CORREIO:...)");
		l->addWidget(end);
		l->addWidget(cart);
		auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
		QObject::connect(bb, &QDialogButtonBox::accepted, &d, &QDialog::accept);
		QObject::connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
		l->addWidget(bb);
		if (d.exec() != QDialog::Accepted)
			return;
		const QJsonObject r = ctl.pedir({{"cmd", "correio"}, {"endereco", end->text().isEmpty() ? "nenhum" : end->text()},
						 {"cartao", cart->text()}});
		if (r.contains("erro"))
			QMessageBox::warning(this, "Recado", r["erro"].toString());
	}

	void dialogoAdicionar()
	{
		QDialog d(this);
		d.setWindowTitle("Adicionar um contato");
		auto *l = new QVBoxLayout(&d);
		l->addWidget(new QLabel("<b>Por perto</b>: os dois abrem esta janela na mesma rede; cada um escolhe o outro "
					"e confere o número de segurança (tem de ser igual nas duas telas)."));
		auto *perto = new QListWidget;
		l->addWidget(perto);
		auto *addPerto = new QPushButton("Adicionar quem está selecionado");
		l->addWidget(addPerto);
		l->addWidget(new QLabel("<b>Pelo cartão</b>: cole o cartão que a pessoa mandou (LUME-RECADO:...)."));
		auto *cart = new QPlainTextEdit;
		cart->setMaximumHeight(80);
		l->addWidget(cart);
		auto *addCart = new QPushButton("Adicionar pelo cartão");
		auto *lerQr = new QPushButton("Ler um QR pela câmera"), *qrFoto = new QPushButton("Ler o QR de uma foto…");
		auto *lb = new QHBoxLayout;
		lb->addWidget(addCart, 1);
		lb->addWidget(lerQr);
		lb->addWidget(qrFoto);
		l->addLayout(lb);
		// Ler o QR é com o zbar (pkg install zbar), quando houver.
		const QString zcam = QStandardPaths::findExecutable("zbarcam"), zimg = QStandardPaths::findExecutable("zbarimg");
		lerQr->setEnabled(!zcam.isEmpty());
		qrFoto->setEnabled(!zimg.isEmpty());
		if (zcam.isEmpty() || zimg.isEmpty())
			lerQr->setToolTip("Para ler QR, instale o zbar: doas pkg install zbar");
		auto lido = [&](QProcess &p) {
			const QString t = QString::fromLatin1(p.readAllStandardOutput()).trimmed().section('\n', 0, 0);
			if (t.startsWith("LUME-RECADO:"))
				cart->setPlainText(t);
			else
				QMessageBox::information(&d, "Recado", "Não achei um cartão do Recado no QR.");
		};
		QObject::connect(lerQr, &QPushButton::clicked, &d, [&] {
			QProcess p;
			p.start(zcam, {"--raw", "-1", "-q"});
			p.waitForFinished(60000);
			lido(p);
		});
		QObject::connect(qrFoto, &QPushButton::clicked, &d, [&] {
			const QString f = QFileDialog::getOpenFileName(&d, "A foto do QR", QDir::homePath(), "Imagens (*.png *.jpg *.jpeg)");
			if (f.isEmpty())
				return;
			QProcess p;
			p.start(zimg, {"--raw", "-q", f});
			p.waitForFinished(20000);
			lido(p);
		});
		auto *bb = new QDialogButtonBox(QDialogButtonBox::Close);
		QObject::connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
		l->addWidget(bb);
		ctl.pedir({{"cmd", "visivel"}, {"segundos", 300}});
		auto encher = [&] {
			const QString sel = perto->currentItem() ? perto->currentItem()->data(Qt::UserRole).toString() : QString();
			perto->clear();
			for (const QJsonValue &v : ctl.pedir({{"cmd", "estado"}})["perto"].toArray()) {
				const QJsonObject o = v.toObject();
				auto *it = new QListWidgetItem(o["nome"].toString() + "  (PIN " + o["pin"].toString() + ")\n" +
							       "número de segurança: " + o["numero"].toString() +
							       (o["contato"].toBool() ? "  · já é contato" : ""));
				it->setData(Qt::UserRole, o["pin"].toString());
				perto->addItem(it);
				if (o["pin"].toString() == sel)
					perto->setCurrentItem(it);
			}
		};
		encher();
		QTimer t;
		QObject::connect(&t, &QTimer::timeout, &d, encher);
		t.start(2000);
		auto pronto = [&](const QJsonObject &r) {
			if (r.contains("erro")) {
				QMessageBox::warning(&d, "Recado", r["erro"].toString());
				return;
			}
			QMessageBox::information(&d, "Recado",
						 r["nome"].toString() + " (PIN " + r["pin"].toString() + ") é um contato.\n\n"
						 "Confiram o número de segurança (igual nas duas telas):\n" + r["numero"].toString());
			atual = r["pin"].toString();
		};
		QObject::connect(addPerto, &QPushButton::clicked, &d, [&] {
			if (perto->currentItem())
				pronto(ctl.pedir({{"cmd", "adicionar-perto"}, {"pin", perto->currentItem()->data(Qt::UserRole).toString()}}));
		});
		QObject::connect(addCart, &QPushButton::clicked, &d, [&] { pronto(ctl.pedir({{"cmd", "adicionar"}, {"cartao", cart->toPlainText()}})); });
		d.exec();
		ctl.pedir({{"cmd", "visivel"}, {"segundos", 0}});
		atualizar();
	}
};

// --- o autoteste -----------------------------------------------------------------------

int autoteste()
{
	int falhas = 0;
	auto confere = [&](bool c, const char *o) {
		printf("%s %s\n", c ? "ok   " : "FALHA", o);
		falhas += !c;
	};
	const Par a = gerarAssinatura(), b = gerarAssinatura();
	confere(publicaDe(EVP_PKEY_ED25519, a.secreta) == a.publica, "a pública sai da secreta");
	const QByteArray sig = assinar(a.secreta, "texto");
	confere(conferir(a.publica, "texto", sig), "a assinatura confere");
	confere(!conferir(a.publica, "textO", sig), "a assinatura não confere com outro texto");
	confere(!conferir(b.publica, "texto", sig), "nem com outra chave");
	const Par x = gerarTroca(), y = gerarTroca();
	confere(trocar(x.secreta, y.publica) == trocar(y.secreta, x.publica), "o X25519 dá o mesmo segredo");
	confere(trocar(x.secreta, QByteArray(32, '\0')).isEmpty(), "o X25519 recusa o ponto zero");
	// O vetor do RFC 8439, 2.8.2 (ChaCha20-Poly1305).
	const QByteArray k = QByteArray::fromHex("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f");
	const QByteArray n = QByteArray::fromHex("070000004041424344454647");
	const QByteArray aad = QByteArray::fromHex("50515253c0c1c2c3c4c5c6c7");
	const QByteArray msg = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
	const QByteArray s = selar(k, n, aad, msg);
	confere(s.right(16).toHex() == "1ae10b594f09e26a7e902ecbd0600691", "ChaCha20-Poly1305 bate com o RFC 8439");
	bool ok = false;
	confere(abrir(k, n, aad, s, &ok) == msg && ok, "e abre");
	QByteArray s2 = s;
	s2[5] = char(s2[5] ^ 1);
	abrir(k, n, aad, s2, &ok);
	confere(!ok, "um bit mexido não abre");
	// O vetor do RFC 5869, A.1 (HKDF-SHA256).
	confere(hkdf(QByteArray(22, '\x0b'), QByteArray::fromHex("000102030405060708090a0b0c"),
		     QByteArray::fromHex("f0f1f2f3f4f5f6f7f8f9"), 42).toHex() ==
			"3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865",
		"HKDF bate com o RFC 5869");
	// O vetor do RFC 7748, 6.1 (X25519).
	confere(trocar(QByteArray::fromHex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a"),
		       QByteArray::fromHex("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f"))
			.toHex() == "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742",
		"X25519 bate com o RFC 7748");
	// O vetor do RFC 8032, 7.1, teste 1 (Ed25519, mensagem vazia).
	const QByteArray sk1 = QByteArray::fromHex("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60");
	confere(publicaDe(EVP_PKEY_ED25519, sk1).toHex() == "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a",
		"Ed25519 (a pública) bate com o RFC 8032");
	confere(assinar(sk1, {}).toHex().startsWith("e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"),
		"Ed25519 (a assinatura) bate com o RFC 8032");
	// O envelope.
	Par ea = gerarTroca(), eb = gerarTroca();
	Entrega entA{ea.publica, agora(), {}}, entB{eb.publica, agora(), {}};
	entA.assinatura = assinar(a.secreta, Entrega::paraAssinar(entA.publica, entA.desde));
	entB.assinatura = assinar(b.secreta, Entrega::paraAssinar(entB.publica, entB.desde));
	const QByteArray idm = aleatorio(16);
	const QByteArray env = selarEnvelope(a.secreta, a.publica, entA, b.publica, entB, TEXTO, idm, "olá, B", agoraMs());
	confere(destinoDe(env) == idDe(b.publica), "o envelope diz o destino");
	confere(!env.contains("olá"), "e não mostra o texto");
	const Mensagem m = abrirEnvelope(env, eb.secreta, eb.publica, &ok);
	confere(ok && m.dados == "olá, B" && m.remetente == a.publica && m.id == idm, "o destino abre e sabe quem mandou");
	abrirEnvelope(env, ea.secreta, ea.publica, &ok);
	confere(!ok, "outra chave não abre");
	QByteArray env2 = env;
	env2[10] = char(env2[10] ^ 1);
	abrirEnvelope(env2, eb.secreta, eb.publica, &ok);
	confere(!ok, "o cabeçalho mexido não abre");
	// Um remetente que tenta se passar por outro (assina com a dele, diz a de A).
	{
		QByteArray falso = selarEnvelope(b.secreta, a.publica, entB, b.publica, entB, TEXTO, idm, "sou A", agoraMs());
		abrirEnvelope(falso, eb.secreta, eb.publica, &ok);
		confere(!ok, "não dá para mandar em nome de outro");
	}
	// O cartão.
	Cartao c{a.publica, entA, "Ana", "correio.exemplo:47212", b.publica};
	const QByteArray cb = c.bytes(a.secreta);
	const Cartao c2 = Cartao::ler(Cartao::deTexto(Cartao::texto(cb)), &ok);
	confere(ok && c2.nome == "Ana" && c2.correio == c.correio && c2.correioEd == b.publica, "o cartão vai e volta");
	QByteArray cb2 = cb;
	cb2[40] = char(cb2[40] ^ 1);
	Cartao::ler(cb2, &ok);
	confere(!ok, "o cartão mexido não vale");
	confere(numeroSeguranca(idDe(a.publica), idDe(b.publica)) == numeroSeguranca(idDe(b.publica), idDe(a.publica)),
		"o número de segurança é o mesmo nas duas pontas");
	// O canal.
	Canal cli(Canal::CLIENTE, a.secreta, a.publica), srv(Canal::SERVIDOR, b.secreta, b.publica);
	QList<QByteArray> rc, rs;
	QByteArray p1 = srv.receber(cli.comecar(), &rs);
	QByteArray p2 = cli.receber(p1, &rc);
	srv.receber(p2 + cli.quadro("oi do cliente"), &rs);
	cli.receber(srv.quadro("oi do servidor"), &rc);
	confere(cli.estado() == Canal::PRONTO && srv.estado() == Canal::PRONTO, "o canal fica pronto");
	confere(cli.outroEd() == b.publica && srv.outroEd() == a.publica, "cada ponta sabe quem é a outra");
	confere(rs.value(0) == "oi do cliente" && rc.value(0) == "oi do servidor", "os quadros passam");
	QByteArray q = cli.quadro("x");
	q[6] = char(q[6] ^ 1);
	srv.receber(q, &rs);
	confere(srv.estado() == Canal::FALHOU, "um quadro mexido derruba o canal");
	// Os pedaços de arquivo e a informação de grupo.
	{
		Pedaco pd;
		pd.grupo = QByteArray(16, '\0');
		pd.arquivo = aleatorio(16);
		pd.tamanho = 100000;
		pd.total = 3;
		pd.indice = 2;
		pd.sha = sha256("x");
		pd.nome = "relatório.pdf";
		pd.bytes = QByteArray(100000 - 2 * PEDACO, 'a');
		const Pedaco p2 = Pedaco::ler(pd.serializar(), &ok);
		confere(ok && p2.nome == pd.nome && p2.bytes == pd.bytes && p2.indice == 2, "o pedaço de arquivo vai e volta");
		pd.total = 9;
		Pedaco::ler(pd.serializar(), &ok);
		confere(!ok, "um pedaço com a conta errada não vale");
		InfoGrupo g;
		g.id = aleatorio(16);
		g.admin = a.publica;
		g.versao = 3;
		g.nome = "Turma";
		g.membros = {{a.publica, entA, "Ana", {}, {}}, {b.publica, entB, "Bia", "correio:47212", b.publica}};
		const InfoGrupo g2 = InfoGrupo::ler(g.serializar(), &ok);
		confere(ok && g2.membros.size() == 2 && g2.membros[1].correio == "correio:47212" && g2.versao == 3,
			"a informação do grupo vai e volta");
		g.membros[1].entrega = entA; // a chave de outro: o administrador não inventa
		InfoGrupo::ler(g.serializar(), &ok);
		confere(!ok, "a chave de entrega de um membro tem de ser assinada por ele");
	}
	// O QR: um vetor conhecido não cabe aqui, mas a capacidade e o formato sim.
	{
		const qr::Codigo q = qr::Codigo::gerar(QByteArray(400, 'A'));
		confere(q.valido() && q.tamanho == q.versao * 4 + 17, "o QR de 400 bytes cabe");
	}
	printf("%s\n", falhas ? "autoteste: FALHOU" : "autoteste: tudo certo");
	return falhas ? 1 : 0;
}

// --- a linha de comando ------------------------------------------------------------

int linhaDeComando(const QStringList &a)
{
	Controle ctl;
	const QString cmd = a[1];
	if (!ctl.conectar(true)) {
		fprintf(stderr, "lume-recado: o serviço não subiu\n");
		return 1;
	}
	QJsonObject pedido{{"cmd", cmd}};
	auto falta = [&](int n) {
		if (a.size() < n) {
			fprintf(stderr, "lume-recado: faltou um argumento (veja man lume-recado)\n");
			exit(2);
		}
	};
	auto pins = [&](int de) {
		QJsonArray l;
		for (const QString &x : a.mid(de))
			l.append(x);
		return l;
	};
	if (cmd == "pin" || cmd == "cartao" || cmd == "estado" || cmd == "qr")
		pedido["cmd"] = "estado";
	else if (cmd == "enviar-arquivo")
		falta(4), pedido["pin"] = a[2], pedido["caminho"] = QFileInfo(a[3]).absoluteFilePath();
	else if (cmd == "grupo-criar")
		falta(4), pedido["nome"] = a[2], pedido["pins"] = pins(3);
	else if (cmd == "grupo-adicionar" || cmd == "grupo-tirar")
		falta(4), pedido["cmd"] = "grupo-mudar", pedido["pin"] = a[2],
			  pedido[cmd == "grupo-adicionar" ? "adicionar" : "tirar"] = pins(3);
	else if (cmd == "grupo-nome")
		falta(4), pedido["cmd"] = "grupo-mudar", pedido["pin"] = a[2], pedido["nome"] = a.mid(3).join(' ');
	else if (cmd == "grupo-sair")
		falta(3), pedido["pin"] = a[2];
	else if (cmd == "conversa" || cmd == "aceitar" || cmd == "remover" || cmd == "adicionar-perto")
		falta(3), pedido["pin"] = a[2];
	else if (cmd == "enviar")
		falta(4), pedido["pin"] = a[2], pedido["texto"] = a.mid(3).join(' ');
	else if (cmd == "adicionar")
		falta(3), pedido["cartao"] = a[2];
	else if (cmd == "nome")
		falta(3), pedido["nome"] = a.mid(2).join(' ');
	else if (cmd == "correio") {
		if (a.size() == 2)
			pedido["cmd"] = "estado";
		else
			pedido["endereco"] = a[2], pedido["cartao"] = a.value(3);
	} else if (cmd == "ser-correio")
		falta(3), pedido["porta"] = a[2] == "nao" || a[2] == "não" ? 0 : a[2].toInt();
	else if (cmd == "perto")
		pedido["cmd"] = "visivel", pedido["segundos"] = a.size() > 2 ? a[2].toInt() : 120;
	else if (cmd == "ligar")
		falta(3), pedido["pin"] = a[2];
	else if (cmd == "mudo" && a.size() > 2)
		pedido["mudo"] = a[2] == "sim";
	else if (cmd == "lora" && a.size() > 2) {
		pedido["dispositivo"] = a[2];
		if (a.size() > 3)
			pedido["velocidade"] = a[3].toInt();
		if (a.size() > 4)
			pedido["taxa"] = a[4].toInt();
		if (a.size() > 5)
			pedido["uso"] = a[5].toInt();
	}
	const QJsonObject r = ctl.pedir(pedido);
	if (r.contains("erro")) {
		fprintf(stderr, "lume-recado: %s\n", qPrintable(r["erro"].toString()));
		return 1;
	}
	auto out = [](const QString &s) { printf("%s\n", qPrintable(s)); };
	auto mostrarChamada = [&](const QJsonObject &c) {
		const QString e = c["estado"].toString();
		if (e.isEmpty())
			return out("nenhuma chamada");
		if (e == "chamando")
			return out("chamando " + c["nome"].toString() + (c["tocando_la"].toBool() ? " (tocando lá)" : ""));
		if (e == "tocando")
			return out(c["nome"].toString() + " está ligando (lume-recado atender)");
		out(QString("em chamada com %1  %2%3").arg(c["nome"].toString(), c["duracao"].toString(),
							   c["mudo"].toBool() ? "  (mudo)" : ""));
		out(QString("som: %1 -> %2").arg(c["entrada"].toString(), c["saida"].toString()));
		out(QString("pacotes: %1 enviados, %2 recebidos, %3 perdidos; atraso %4 ms")
			    .arg(qint64(c["enviados"].toDouble())).arg(qint64(c["recebidos"].toDouble()))
			    .arg(qint64(c["perdidos"].toDouble())).arg(c["atraso_ms"].toInt()));
	};
	if (cmd == "ligar" || cmd == "atender" || cmd == "chamada" || cmd == "mudo")
		mostrarChamada(r);
	else if (cmd == "lora") {
		if (r["dispositivo"].toString().isEmpty()) {
			out("sem rádio LoRa (lume-recado lora /dev/cuaU0)");
		} else {
			out(QString("rádio: %1 (%2)%3").arg(r["dispositivo"].toString(), r["aberto"].toBool() ? "aberto" : "fechado",
							    r["falha"].toString().isEmpty() ? QString() : ": " + r["falha"].toString()));
			out(QString("serial %1 bit/s, no ar %2 bit/s, até %3% do tempo no ar")
				    .arg(r["velocidade"].toInt()).arg(r["taxa"].toInt()).arg(r["uso"].toInt()));
			out(QString("nesta hora: %1 s no ar; quadros: %2 mandados, %3 recebidos (%4 estragados)")
				    .arg(r["no_ar_ms"].toDouble() / 1000, 0, 'f', 1).arg(r["quadros_mandados"].toInt())
				    .arg(r["quadros_recebidos"].toInt()).arg(r["quadros_ruins"].toInt()));
			out(QString("recados: %1 chegaram, %2 entregues, %3 esperando o recebi")
				    .arg(r["recebidos"].toInt()).arg(r["entregues"].toInt()).arg(r["esperando"].toInt()));
		}
	} else if (cmd == "pin")
		out(r["pin"].toString());
	else if (cmd == "qr") {
		// O cartão em QR: num PNG, ou no terminal.
		const qr::Codigo q = qr::Codigo::gerar(r["cartao"].toString().toLatin1());
		if (a.size() > 2) {
			if (!qrImagem(q, 8).save(a[2])) {
				fprintf(stderr, "lume-recado: não gravou %s\n", qPrintable(a[2]));
				return 1;
			}
		} else {
			out(qrTerminal(q));
		}
	} else if (cmd == "grupo-criar")
		out(r["pin"].toString());
	else if (cmd == "grupos") {
		for (const QJsonValue &v : r["grupos"].toArray()) {
			const QJsonObject o = v.toObject();
			out(QString("%1  %2  (%3 pessoas)%4%5").arg(o["pin"].toString(), o["nome"].toString())
				    .arg(o["membros"].toInt())
				    .arg(o["admin"].toBool() ? "  (você criou)" : "", o["fora"].toBool() ? "  (fora)" : ""));
		}
	}
	else if (cmd == "cartao")
		out(r["cartao"].toString());
	else if (cmd == "correio" && a.size() == 2)
		out(r["correio"].toString().isEmpty() ? "sem correio (só a rede local e os contatos)" : r["correio"].toString());
	else if (cmd == "estado") {
		out("PIN " + r["pin"].toString() + "  " + r["nome"].toString());
		out("rede local: porta " + QString::number(r["porta"].toInt()));
		out("correio: " + (r["correio"].toString().isEmpty() ? QString("nenhum") : r["correio"].toString()));
		if (r["ser_correio"].toInt())
			out("é correio, na porta " + QString::number(r["ser_correio"].toInt()) + ": " + r["cartao_correio"].toString());
		out(QString("esperando entrega: %1  levando de outros: %2").arg(r["esperando"].toInt()).arg(r["carregando"].toInt()));
		const QJsonObject lo = r["lora"].toObject();
		if (!lo["dispositivo"].toString().isEmpty())
			out("rádio LoRa: " + lo["dispositivo"].toString() + (lo["aberto"].toBool() ? "" : " (fechado)"));
		if (!r["chamada"].toObject()["estado"].toString().isEmpty())
			mostrarChamada(r["chamada"].toObject());
	} else if (cmd == "contatos") {
		for (const QJsonValue &v : r["contatos"].toArray()) {
			const QJsonObject o = v.toObject();
			QString extra = o["perto"].toBool() ? "  (perto)" : "";
			if (o["pendente"].toBool())
				extra += "  (pedido novo)";
			if (o["grupo"].toBool())
				extra += QString("  (grupo, %1 pessoas%2)").arg(o["membros"].toInt()).arg(o["fora"].toBool() ? ", fora" : "");
			out(QString("%1  %2%3").arg(o["pin"].toString(), o["nome"].toString(), extra));
		}
	} else if (cmd == "conversa") {
		if (r["grupo"].toBool()) {
			QStringList ms;
			for (const QJsonValue &v : r["membros"].toArray())
				ms.append(v.toObject()["nome"].toString() + (v.toObject()["admin"].toBool() ? "*" : ""));
			out("grupo " + r["nome"].toString() + ": " + ms.join(", "));
		}
		for (const QJsonValue &v : r["mensagens"].toArray()) {
			const QJsonObject o = v.toObject();
			const QString e = o["estado"].toString();
			if (e == "aviso") {
				out(QString("%1 -- %2").arg(hora(qint64(o["quando"].toDouble())), o["texto"].toString()));
				continue;
			}
			QString t = o["texto"].toString();
			if (o.contains("arquivo") || e == "recebendo" || e == "defeito") {
				t = "📎 " + t + QString(" (%1 KB)").arg((qint64(o["tamanho"].toDouble()) + 1023) / 1024);
				if (e == "recebendo")
					t += QString(" chegando: %1 de %2").arg(o["chegaram"].toInt()).arg(o["pedacos"].toInt());
				else if (e == "defeito")
					t += " (chegou com defeito)";
				else
					t += " " + o["arquivo"].toString();
			}
			if (!o["autor_nome"].toString().isEmpty())
				t = o["autor_nome"].toString() + ": " + t;
			QString marca;
			if (o["minha"].toBool()) {
				marca = e == "entregue" ? " ✓✓" : e == "enviada" ? " ✓" : " ◷";
				if (o["total"].toInt(1) > 1 && e != "entregue")
					marca += QString(" %1/%2").arg(o["entregues"].toInt()).arg(o["total"].toInt());
			}
			out(QString("%1 %2 %3%4").arg(hora(qint64(o["quando"].toDouble())), o["minha"].toBool() ? ">" : "<", t, marca));
		}
	} else if (cmd == "adicionar" || cmd == "adicionar-perto") {
		out(r["nome"].toString() + " (PIN " + r["pin"].toString() + ")");
		out("número de segurança: " + r["numero"].toString());
	} else if (cmd == "ser-correio") {
		if (!r["cartao_correio"].toString().isEmpty())
			out(r["cartao_correio"].toString());
	} else if (cmd == "perto") {
		// Visível e mostrando quem aparece, até o tempo acabar.
		const int s = a.size() > 2 ? a[2].toInt() : 120;
		QSet<QString> vistos;
		QElapsedTimer t;
		t.start();
		while (t.elapsed() < qint64(s) * 1000) {
			for (const QJsonValue &v : ctl.pedir({{"cmd", "estado"}})["perto"].toArray()) {
				const QJsonObject o = v.toObject();
				if (!vistos.contains(o["pin"].toString())) {
					vistos.insert(o["pin"].toString());
					out(QString("%1  %2  número de segurança: %3").arg(o["pin"].toString(), o["nome"].toString(), o["numero"].toString()));
					fflush(stdout);
				}
			}
			usleep(1000000);
		}
	}
	return 0;
}

int correioSozinho(const QStringList &a)
{
	Servico sv;
	sv.soCorreio = true;
	QString erro;
	if (!sv.eu.carregar(pastaBase(true), &erro)) {
		fprintf(stderr, "lume-recado: %s\n", qPrintable(erro));
		return 1;
	}
	sv.carregar();
	const quint16 p = a.size() > 2 ? quint16(a[2].toUInt()) : PORTA_CORREIO;
	if (!sv.iniciarCorreio(p, &erro)) {
		fprintf(stderr, "lume-recado: %s\n", qPrintable(erro));
		return 1;
	}
	QObject::connect(&sv.relogio, &QTimer::timeout, &sv.relogio, [&] { sv.limpar(); });
	sv.relogio.start(60000);
	printf("correio na porta %d\n%s\n", p, qPrintable(cartaoCorreio(sv.eu.ed.publica)));
	fflush(stdout);
	return QCoreApplication::exec();
}

} // namespace

int main(int argc, char **argv)
{
	const QByteArray a1 = argc > 1 ? QByteArray(argv[1]) : QByteArray();
	signal(SIGPIPE, SIG_IGN);
	umask(077);
	if (!a1.isEmpty() && a1 != "--foto") {
		QCoreApplication app(argc, argv);
		app.setApplicationName("lume-recado");
		const QStringList a = app.arguments();
		if (a1 == "--autoteste")
			return autoteste();
		if (a1 == "--correio")
			return correioSozinho(a);
		if (a1 == "--servir") {
			Servico sv;
			QString erro;
			if (!sv.eu.carregar(pastaBase(false), &erro) || !sv.iniciar(&erro)) {
				fprintf(stderr, "lume-recado: %s\n", qPrintable(erro));
				return 1;
			}
			signal(SIGTERM, [](int) { QCoreApplication::quit(); });
			signal(SIGINT, [](int) { QCoreApplication::quit(); });
			return app.exec();
		}
		if (a1 == "--help" || a1 == "-h") {
			fprintf(stderr, "uso: lume-recado [--servir | --correio [PORTA] | --autoteste | COMANDO ...]\n"
					"     (veja man lume-recado)\n");
			return 2;
		}
		return linhaDeComando(a);
	}
	if (a1 == "--foto" && qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
		qputenv("QT_QPA_PLATFORM", "offscreen");
	QApplication app(argc, argv);
	app.setApplicationName("lume-recado");
	app.setDesktopFileName("lume-recado");
	aparencia(app);
	Janela j;
	if (!j.comecar()) {
		QMessageBox::critical(nullptr, "Recado", "O serviço do Recado não subiu.");
		return 1;
	}
	if (a1 == "--foto") {
		// lume-recado --foto SAIDA.png [PIN]: a janela com a conversa aberta.
		const QStringList a = app.arguments();
		if (a.size() > 3) {
			j.atual = a[3];
			j.atualizar();
		}
		j.resize(900, 560);
		j.show();
		QTimer::singleShot(800, &app, [&] {
			j.grab().save(a.value(2));
			app.quit();
		});
		return app.exec();
	}
	j.show();
	return app.exec();
}
