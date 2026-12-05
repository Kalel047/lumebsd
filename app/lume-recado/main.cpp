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
//     (cifrados) e os entregam quando encontram o destino ou o correio.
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
//   lume-recado --autoteste         confere a criptografia

#include "../comum/recado.h"

#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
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
#include <QSaveFile>
#include <QScrollBar>
#include <QSet>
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
	QString endereco;      // onde foi visto na rede local (ip:porta)
	qint64 visto = 0;      // quando (s)
	qint64 sincronizado = 0;
	QString pin() const { return pinDe(id); }
	bool perto() const { return visto > 0 && agora() - visto < 90; }
};

struct Linha {
	QString id; // da mensagem (hex)
	bool minha = false;
	QString texto;
	qint64 quando = 0; // ms
	QString estado;    // as minhas: saiu, enviada, entregue; as dele: recebida
	QString envelope;  // as minhas: o id do envelope (hex)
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
		return i != contatos.end() && !i->second.pendente;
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

	void mandarTenho()
	{
		QByteArray b;
		if (papel == CORREIO_SERVIDOR) {
			for (auto &[id, dados] : sv->caixas[outroId].envelopes)
				b += id + outroId;
		} else {
			for (const Guardado *g : paraOferecer())
				b += g->id + g->destino;
		}
		mandar(Q_TENHO, b);
	}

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
			QByteArray pedido;
			for (int p = 0; p + 48 <= d.size(); p += 48)
				if (quero(d.mid(p, 16), d.mid(p + 16, 32)))
					pedido += d.mid(p, 16);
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
			// Saiu da máquina: o correio ou um contato tem (✓).
			for (auto &[cid, linhas] : sv->conversas)
				for (Linha &l : linhas)
					if (l.minha && l.envelope == hex(id) && l.estado == "saiu") {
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
				if (sock == s)
					fechar({});
			});
		}
	}
};

// --- o serviço -------------------------------------------------------------------

Servico::~Servico()
{
	fecharTudo();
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
		c.endereco = o["endereco"].toString();
		bool ok = false;
		c.entrega = Entrega::ler(deb64(o["entrega"]), 0, c.ed, &ok);
		if (!ok)
			continue;
		contatos[c.id] = c;
		QList<Linha> &ls = conversas[c.id];
		for (const QByteArray &l : ler(eu.pasta + "/conversas/" + hex(c.id) + ".jsonl").split('\n')) {
			const QJsonObject x = QJsonDocument::fromJson(l).object();
			if (x.isEmpty())
				continue;
			ls.append({x["id"].toString(), x["minha"].toBool(), x["texto"].toString(),
				   qint64(x["quando"].toDouble()), x["estado"].toString(), x["envelope"].toString()});
		}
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
				     {"correio_ed", b64(c.correioEd)}, {"pendente", c.pendente},
				     {"endereco", c.endereco}, {"entrega", b64(c.entrega.bytes())}});
	gravar(eu.pasta + "/contatos.json", QJsonDocument(a).toJson(), true);
	QJsonObject p{{"nome", nome}, {"correio", meuCorreio}, {"correio_ed", b64(meuCorreioEd)},
		      {"ser_correio", int(portaCorreioServida)}};
	gravar(eu.pasta + "/perfil.json", QJsonDocument(p).toJson(), true);
}

void Servico::salvarConversa(const QByteArray &id)
{
	QDir().mkpath(eu.pasta + "/conversas");
	QByteArray b;
	for (const Linha &l : conversas[id])
		b += QJsonDocument(QJsonObject{{"id", l.id}, {"minha", l.minha}, {"texto", l.texto},
					       {"quando", double(l.quando)}, {"estado", l.estado},
					       {"envelope", l.envelope}})
			     .toJson(QJsonDocument::Compact) + '\n';
	gravar(eu.pasta + "/conversas/" + hex(id) + ".jsonl", b, true);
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
		if (c.pin() == p || hex(c.id).toUpper() == p)
			return &c;
	return nullptr;
}

// Sela e guarda uma mensagem para um contato; tenta mandar já.
QString Servico::enviar(const QByteArray &destinoId, Tipo tipo, const QByteArray &dados, const QString &texto)
{
	auto it = contatos.find(destinoId);
	if (it == contatos.end())
		return "não é um contato";
	Contato &c = it->second;
	const QByteArray idMsg = aleatorio(ID_MSG);
	const QByteArray env = selarEnvelope(eu.ed.secreta, eu.ed.publica, eu.atual(), c.ed, c.entrega, tipo, idMsg,
					     dados, agoraMs());
	if (env.isEmpty() || env.size() > MAX_ENVELOPE)
		return "não selou a mensagem";
	Guardado g;
	g.dados = env;
	g.id = idEnvelope(env);
	g.destino = c.id;
	g.expira = expiraDe(env);
	g.meu = true;
	guardados[g.id] = g;
	salvarGuardados();
	if (tipo == TEXTO) {
		conversas[c.id].append({hex(idMsg), true, texto, agoraMs(), "saiu", hex(g.id)});
		salvarConversa(c.id);
		avisar({{"evento", "mudou"}});
	}
	QTimer::singleShot(0, [this] { sincronizarTudo(true); });
	return {};
}

void Servico::tratarMensagem(const Mensagem &m)
{
	const QByteArray rid = idDe(m.remetente);
	if (vistosMsg.contains(m.id))
		return;
	vistosMsg[m.id] = agora() + VALIDADE + 86400;
	auto it = contatos.find(rid);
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
	Contato &c = it->second;
	if (m.entregaRemetente.desde > c.entrega.desde)
		c.entrega = m.entregaRemetente;
	if (m.tipo == TEXTO) {
		const QString t = QString::fromUtf8(m.dados.left(MAX_TEXTO));
		conversas[rid].append({hex(m.id), false, t, m.quando, "recebida", {}});
		salvarConversa(rid);
		// Diz que chegou (✓✓ do outro lado).
		enviar(rid, ENTREGUE, m.id, {});
		avisar({{"evento", "mensagem"}, {"pin", c.pin()}, {"nome", c.nome}, {"texto", t}});
		if (!qEnvironmentVariableIsSet("LUME_RECADO_SEM_AVISO") && !QStandardPaths::findExecutable("notify-send").isEmpty())
			QProcess::startDetached("notify-send", {"-a", "Recado", "-i", "lume-recado", c.nome, t.left(200)});
	} else if (m.tipo == ENTREGUE) {
		bool mudou = false;
		for (int p = 0; p + 16 <= m.dados.size(); p += 16) {
			const QString id = hex(m.dados.mid(p, 16));
			for (Linha &l : conversas[rid])
				if (l.minha && l.id == id && l.estado != "entregue") {
					l.estado = "entregue";
					mudou = true;
					// Chegou: o envelope não precisa mais andar.
					const QByteArray env = dehex(l.envelope);
					auto g = guardados.find(env);
					if (g != guardados.end()) {
						vistosEnv[env] = g->second.expira;
						guardados.erase(g);
						salvarGuardados();
					}
				}
		}
		if (mudou) {
			salvarConversa(rid);
			avisar({{"evento", "mudou"}});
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
			QTimer::singleShot(0, y->sock, [y] { y->mandarTenho(); });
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
			if (x->pronta)
				x->mandarTenho(); // o que houver de novo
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
		if (!c.perto() || c.pendente)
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
			if (c.pendente || (marca != marcaDoDia(id, dia) && marca != marcaDoDia(id, dia - 1)))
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
	});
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
			{"carregando", carregando}, {"esperando", esperando}};
	}
	if (cmd == "contatos") {
		QJsonArray a;
		for (auto &[id, k] : contatos) {
			const QList<Linha> &ls = conversas[id];
			a.append(QJsonObject{{"pin", k.pin()}, {"nome", k.nome}, {"pendente", k.pendente}, {"perto", k.perto()},
					     {"correio", k.correio}, {"numero", numeroSeguranca(eu.id, id)},
					     {"ultima", ls.isEmpty() ? QString() : ls.last().texto},
					     {"quando", ls.isEmpty() ? 0.0 : double(ls.last().quando)}});
		}
		return {{"ok", true}, {"contatos", a}};
	}
	if (cmd == "conversa") {
		Contato *k = contatoPorPin(c["pin"].toString());
		if (!k)
			return erro("PIN desconhecido");
		QJsonArray a;
		for (const Linha &l : conversas[k->id])
			a.append(QJsonObject{{"minha", l.minha}, {"texto", l.texto}, {"quando", double(l.quando)},
					     {"estado", l.estado}});
		return {{"ok", true}, {"nome", k->nome}, {"pin", k->pin()}, {"pendente", k->pendente},
			{"numero", numeroSeguranca(eu.id, k->id)}, {"mensagens", a}};
	}
	if (cmd == "enviar") {
		Contato *k = contatoPorPin(c["pin"].toString());
		const QString t = c["texto"].toString();
		if (!k)
			return erro("PIN desconhecido");
		if (t.trimmed().isEmpty() || t.toUtf8().size() > MAX_TEXTO)
			return erro("mensagem vazia ou grande demais");
		if (k->pendente) {
			k->pendente = false; // responder é aceitar
			salvarContatos();
		}
		const QString e = enviar(k->id, TEXTO, t.toUtf8(), t);
		return e.isEmpty() ? QJsonObject{{"ok", true}} : erro(e);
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
		const bool novo = n.ed.isEmpty();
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
		return {{"ok", true}};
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
	QPushButton enviar{"Enviar"}, adicionar{"Adicionar"}, meu{"Meu PIN"};
	QWidget pedido; // antes dos filhos dele (que morrem primeiro)
	QLabel titulo, rodape, pedidoTexto;
	QPushButton aceitar{"Aceitar"}, recusar{"Recusar"};
	QString atual; // PIN da conversa aberta
	QJsonObject estado;

	Janela()
	{
		setWindowTitle("Recado");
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
		le->addLayout(topo);
		le->addWidget(&lista);
		rodape.setWordWrap(true);
		rodape.setStyleSheet(QString("color:%1").arg(cores_.apagado.name()));
		le->addWidget(&rodape);
		auto *dir = new QWidget;
		auto *ld = new QVBoxLayout(dir);
		titulo.setTextFormat(Qt::RichText);
		ld->addWidget(&titulo);
		// Um pedido: alguém que não está nos contatos mandou um recado.
		auto *lp = new QHBoxLayout(&pedido);
		lp->setContentsMargins(0, 0, 0, 0);
		pedidoTexto.setWordWrap(true);
		lp->addWidget(&pedidoTexto, 1);
		lp->addWidget(&aceitar);
		lp->addWidget(&recusar);
		pedido.hide();
		ld->addWidget(&pedido);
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
		ctl.aoEvento = [this](const QJsonObject &) { QTimer::singleShot(0, this, [this] { atualizar(); }); };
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
			it->setToolTip("PIN " + o["pin"].toString() + "\nNúmero de segurança: " + o["numero"].toString());
			QPixmap px(12, 12);
			px.fill(Qt::transparent);
			QPainter p(&px);
			p.setRenderHint(QPainter::Antialiasing);
			p.setPen(Qt::NoPen);
			p.setBrush(o["perto"].toBool() ? QColor(0x3d, 0x8b, 0x4f) : cores_.fio);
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
	}

	void mostrarConversa()
	{
		if (atual.isEmpty()) {
			titulo.setText("<h3>Recado</h3>");
			conversa.setHtml(QString("<p style='color:%1'>Escolha uma conversa, ou <b>Adicionar</b> para "
						 "trocar cartões com alguém.</p>").arg(cores_.apagado.name()));
			campo.setEnabled(false);
			pedido.hide();
			return;
		}
		const QJsonObject c = ctl.pedir({{"cmd", "conversa"}, {"pin", atual}});
		pedido.setVisible(c["pendente"].toBool());
		pedidoTexto.setText("Esta pessoa ainda não está nos seus contatos. Se a conhece, aceite (e confiram o "
				    "número de segurança: " + c["numero"].toString() + ").");
		titulo.setText("<h3>" + c["nome"].toString().toHtmlEscaped() + "</h3><span style='color:" +
			       cores_.apagado.name() + "'>PIN " + c["pin"].toString() + "</span>");
		QString h = "<table width='100%' cellspacing='6'>";
		for (const QJsonValue &v : c["mensagens"].toArray()) {
			const QJsonObject m = v.toObject();
			const bool minha = m["minha"].toBool();
			QString marca;
			const QString e = m["estado"].toString();
			if (minha)
				marca = e == "entregue" ? " ✓✓" : e == "enviada" ? " ✓" : " ◷";
			h += QString("<tr><td align='%1'><table cellpadding='8' style='background:%2'><tr><td>%3"
				     "<br><span style='color:%4; font-size:small'>%5%6</span></td></tr></table></td></tr>")
				     .arg(minha ? "right" : "left", minha ? cores_.minha.name() : cores_.cartao.name(),
					  escapar(m["texto"].toString()), cores_.apagado.name(), hora(qint64(m["quando"].toDouble())), marca);
		}
		h += "</table>";
		conversa.setHtml(h);
		conversa.verticalScrollBar()->setValue(conversa.verticalScrollBar()->maximum());
		campo.setEnabled(true);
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
		l->addWidget(cart);
		auto *bts = new QHBoxLayout;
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
		l->addWidget(addCart);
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
	if (cmd == "pin" || cmd == "cartao" || cmd == "estado")
		pedido["cmd"] = "estado";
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
	const QJsonObject r = ctl.pedir(pedido);
	if (r.contains("erro")) {
		fprintf(stderr, "lume-recado: %s\n", qPrintable(r["erro"].toString()));
		return 1;
	}
	auto out = [](const QString &s) { printf("%s\n", qPrintable(s)); };
	if (cmd == "pin")
		out(r["pin"].toString());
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
	} else if (cmd == "contatos") {
		for (const QJsonValue &v : r["contatos"].toArray()) {
			const QJsonObject o = v.toObject();
			out(QString("%1  %2%3%4").arg(o["pin"].toString(), o["nome"].toString(),
						      o["perto"].toBool() ? "  (perto)" : "", o["pendente"].toBool() ? "  (pedido novo)" : ""));
		}
	} else if (cmd == "conversa") {
		for (const QJsonValue &v : r["mensagens"].toArray()) {
			const QJsonObject o = v.toObject();
			const QString e = o["estado"].toString();
			out(QString("%1 %2 %3%4").arg(hora(qint64(o["quando"].toDouble())), o["minha"].toBool() ? ">" : "<",
						       o["texto"].toString(),
						       o["minha"].toBool() ? (e == "entregue" ? " ✓✓" : e == "enviada" ? " ✓" : " ◷") : QString()));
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
		QTimer::singleShot(500, &app, [&] {
			j.grab().save(a.value(2));
			app.quit();
		});
		return app.exec();
	}
	j.show();
	return app.exec();
}
