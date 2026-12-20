// SPDX-License-Identifier: BSD-2-Clause
//
// lume-eventos: os eventos do sistema numa sessão do LumeBSD (o que o
// sistema do 3DS faz com o aviso de bateria e a tampa, aqui sobre o devd).
//
// Um por sessão (entra pela partida automática). Ouve o devd (a tampa, o
// carregador, a bateria, os pendrives e cartões) e olha, de tempos em
// tempos, a bateria, a temperatura e o espaço nos discos. Cada evento:
//
//   - vira um aviso na tela (pelo servidor de notificações da sessão, o do
//     Plasma; sem ele, uma janelinha própria no canto). No Plasma, o que ele
//     já avisa sozinho (a bateria, os pendrives, o disco) fica com ele;
//   - vai para quem estiver ouvindo o barramento (lume-eventos ouvir, ou um
//     app pelo socket ~/.cache/lume/eventos/barramento, uma linha JSON por
//     evento);
//   - roda o gancho da pessoa, se houver: ~/.config/lume/eventos/EVENTO
//     (um executável dela), com LUME_EVENTO e os dados no ambiente.
//
//   lume-eventos --servir        o serviço
//   lume-eventos ouvir           os eventos, um por linha, até Ctrl+C
//   lume-eventos estado          a bateria, o carregador, a temperatura, os discos
//   lume-eventos emitir EVENTO   um evento de teste (o aviso e os ganchos)
//
// Os eventos: bateria-fraca, bateria-critica, bateria-carregada,
// carregador-ligado, carregador-desligado, tampa-fechada, tampa-aberta,
// pendrive-ligado, pendrive-removido, disco-cheio, quente.
//
// Qt sem moc.

#include <QApplication>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLocalServer>
#include <QLocalSocket>
#include <QProcess>
#include <QRegularExpression>
#include <QScreen>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QTimer>
#include <QVBoxLayout>

#include <csignal>
#include <functional>
#include <cstdio>

#include <sys/stat.h>
#include <unistd.h>
#ifdef __FreeBSD__
#include <sys/sysctl.h>
#endif

namespace {

qint64 agoraMs() { return QDateTime::currentMSecsSinceEpoch(); }

void diz(const QString &s)
{
	if (qEnvironmentVariableIsSet("LUME_EVENTOS_DEPURAR"))
		fprintf(stderr, "lume-eventos[%d]: %s\n", int(getpid()), qPrintable(s));
}

QString pasta()
{
	const QString e = qEnvironmentVariable("LUME_EVENTOS_DIR");
	const QString p = e.isEmpty() ? QDir::homePath() + "/.cache/lume/eventos" : QDir(e).absolutePath();
	QDir().mkpath(p);
	::chmod(QFile::encodeName(p).constData(), 0700);
	return p;
}

// --- o sysctl (ou, nos testes, um arquivo "nome=valor") ---------------------

QHash<QString, QString> sysctlFalso()
{
	QHash<QString, QString> h;
	QFile f(qEnvironmentVariable("LUME_EVENTOS_SYSCTL"));
	if (f.open(QIODevice::ReadOnly))
		for (const QByteArray &l : f.readAll().split('\n')) {
			const int i = l.indexOf('=');
			if (i > 0)
				h[QString::fromUtf8(l.left(i)).trimmed()] = QString::fromUtf8(l.mid(i + 1)).trimmed();
		}
	return h;
}

// Um inteiro; a temperatura em décimos de kelvin (o tipo IK do FreeBSD)
// sai em graus Celsius. -1 se não há.
int sysctlInt(const char *nome)
{
	if (qEnvironmentVariableIsSet("LUME_EVENTOS_SYSCTL")) {
		const QString v = sysctlFalso().value(QString::fromLatin1(nome));
		if (v.isEmpty())
			return -1;
		return int(v.section('C', 0, 0).toDouble());
	}
#ifdef __FreeBSD__
	int v = 0;
	size_t l = sizeof(v);
	char fmt[64] = "";
	if (sysctlbyname(nome, &v, &l, nullptr, 0) != 0)
		return -1;
	// O formato diz se é temperatura (IK): oid "0.4" + o nome.
	int mib[CTL_MAXNAME + 2] = {0, 3};
	size_t n = CTL_MAXNAME;
	if (sysctlnametomib(nome, mib + 2, &n) == 0) {
		int q[CTL_MAXNAME + 2] = {0, 4};
		memcpy(q + 2, mib + 2, n * sizeof(int));
		char buf[128];
		size_t bl = sizeof(buf);
		if (sysctl(q, u_int(n + 2), buf, &bl, nullptr, 0) == 0 && bl > sizeof(u_int))
			strlcpy(fmt, buf + sizeof(u_int), sizeof(fmt));
	}
	if (strncmp(fmt, "IK", 2) == 0)
		return (v - 2731) / 10;
	return v;
#else
	(void)nome;
	return -1;
#endif
}

// --- o estado olhado de tempos em tempos -----------------------------------

struct Estado {
	int bateria = -1;     // %
	int carregando = -1;  // 1 carregando, 0 descarregando
	int tomada = -1;      // 1 no carregador
	int minutos = -1;     // o que falta (descarregando)
	int temperatura = -1; // °C (a mais alta)
};

Estado olhar()
{
	Estado e;
	e.bateria = sysctlInt("hw.acpi.battery.life");
	const int st = sysctlInt("hw.acpi.battery.state"); // 1 descarregando, 2 carregando
	if (st >= 0)
		e.carregando = (st & 2) ? 1 : 0;
	e.tomada = sysctlInt("hw.acpi.acline");
	e.minutos = sysctlInt("hw.acpi.battery.time");
	for (const char *t : {"hw.acpi.thermal.tz0.temperature", "hw.acpi.thermal.tz1.temperature",
			      "dev.cpu.0.temperature"})
		e.temperatura = qMax(e.temperatura, sysctlInt(t));
	return e;
}

// --- a configuração ---------------------------------------------------------

struct Config {
	int fraca = 20, critica = 7, disco = 90, quente = 90;
	QString avisos = "auto"; // auto, sempre, nunca
	void ler()
	{
		QFile f(QDir::homePath() + "/.config/lume/eventos.conf");
		if (!f.open(QIODevice::ReadOnly))
			return;
		for (QByteArray l : f.readAll().split('\n')) {
			l = l.split('#').value(0).trimmed();
			const int i = l.indexOf('=');
			if (i < 1)
				continue;
			const QString k = QString::fromUtf8(l.left(i)).trimmed(), v = QString::fromUtf8(l.mid(i + 1)).trimmed();
			bool ok = false;
			const int n = v.toInt(&ok);
			if (k == "bateria_fraca" && ok)
				fraca = n;
			else if (k == "bateria_critica" && ok)
				critica = n;
			else if (k == "disco" && ok)
				disco = n;
			else if (k == "quente" && ok)
				quente = n;
			else if (k == "avisos")
				avisos = v;
		}
	}
};

// --- o aviso na tela ----------------------------------------------------------

// Uma janelinha no canto (quando a sessão não tem servidor de notificações:
// a sessão do lume-moldura).
class Janelinha : public QWidget
{
public:
	Janelinha(const QString &titulo, const QString &texto, bool urgente, const QString &acao,
		  std::function<void()> fazer)
		: QWidget(nullptr, Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint)
	{
		setAttribute(Qt::WA_DeleteOnClose);
		setAttribute(Qt::WA_ShowWithoutActivating);
		auto *l = new QVBoxLayout(this);
		auto *t = new QLabel("<b>" + titulo.toHtmlEscaped() + "</b>");
		auto *x = new QLabel(texto.toHtmlEscaped() + (acao.isEmpty() ? QString() : "<br><u>" + acao.toHtmlEscaped() + "</u>"));
		x->setWordWrap(true);
		l->addWidget(t);
		l->addWidget(x);
		setStyleSheet(QString("QWidget { background: %1; color: #1a1a1a; border: 2px solid %2; } QLabel { border: 0; }")
				      .arg("#f4f2ec", urgente ? "#8b1a1a" : "#1a1a1a"));
		setFixedWidth(340);
		fazer_ = std::move(fazer);
		adjustSize();
		if (QScreen *s = QGuiApplication::primaryScreen()) {
			const QRect g = s->availableGeometry();
			move(g.right() - width() - 16, g.top() + 16);
		}
		QTimer::singleShot(urgente ? 15000 : 7000, this, &QWidget::close);
	}

protected:
	void mousePressEvent(QMouseEvent *) override
	{
		if (fazer_)
			fazer_();
		close();
	}

private:
	std::function<void()> fazer_;
};

// --- o serviço -----------------------------------------------------------------

class Servico
{
public:
	Config cfg;
	Estado antes;
	bool primeiro = true;
	bool avisouFraca = false, avisouCritica = false, avisouCarregada = false, avisouQuente = false;
	QSet<QString> discosCheios;
	QLocalSocket devd;
	QByteArray buf;
	QLocalServer barramento;
	QList<QLocalSocket *> ouvintes;
	QTimer relogio, religar;
	bool plasma = false;

	bool iniciar(QString *erro)
	{
		cfg.ler();
		plasma = qEnvironmentVariable("XDG_CURRENT_DESKTOP").contains("KDE");
		const QString b = pasta() + "/barramento";
		QLocalServer::removeServer(b);
		barramento.setSocketOptions(QLocalServer::UserAccessOption);
		if (!barramento.listen(b)) {
			*erro = b + ": " + barramento.errorString();
			return false;
		}
		QObject::connect(&barramento, &QLocalServer::newConnection, &barramento, [this] {
			while (QLocalSocket *s = barramento.nextPendingConnection()) {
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
		// O devd (o socket de fluxo, que qualquer um lê).
		QObject::connect(&devd, &QLocalSocket::readyRead, &devd, [this] { lerDevd(); });
		QObject::connect(&devd, &QLocalSocket::disconnected, &devd, [this] { religar.start(5000); });
		QObject::connect(&devd, &QLocalSocket::errorOccurred, &devd, [this] {
			if (devd.state() == QLocalSocket::UnconnectedState)
				religar.start(5000);
		});
		religar.setSingleShot(true);
		QObject::connect(&religar, &QTimer::timeout, &religar, [this] { conectarDevd(); });
		conectarDevd();
		const int ms = qEnvironmentVariableIntValue("LUME_EVENTOS_INTERVALO");
		relogio.start(ms > 0 ? ms : 30000);
		QObject::connect(&relogio, &QTimer::timeout, &relogio, [this] { verificar(); });
		QTimer::singleShot(100, [this] { verificar(); });
		diz("pronto");
		return true;
	}

	void conectarDevd()
	{
		const QString p = qEnvironmentVariable("LUME_EVENTOS_DEVD", "/var/run/devd.pipe");
		devd.abort();
		devd.connectToServer(p);
	}

	// As linhas do devd: "!system=ACPI subsystem=Lid type=... notify=0x00".
	void lerDevd()
	{
		buf += devd.readAll();
		int nl;
		while ((nl = buf.indexOf('\n')) >= 0) {
			const QString l = QString::fromUtf8(buf.left(nl));
			buf.remove(0, nl + 1);
			if (!l.startsWith('!'))
				continue;
			QHash<QString, QString> c;
			for (const QString &par : l.mid(1).split(' ', Qt::SkipEmptyParts)) {
				const int i = par.indexOf('=');
				if (i > 0)
					c[par.left(i)] = par.mid(i + 1);
			}
			tratarDevd(c);
		}
	}

	void tratarDevd(const QHash<QString, QString> &c)
	{
		const QString sys = c["system"], sub = c["subsystem"];
		const bool notify1 = c["notify"].toUInt(nullptr, 0) != 0;
		if (sys == "ACPI" && sub == "Lid") {
			emitir(notify1 ? "tampa-aberta" : "tampa-fechada", {});
		} else if (sys == "ACPI" && (sub == "ACAD" || sub == "CMBAT")) {
			verificar(); // o carregador ou a bateria mudou: olha já
		} else if (sys == "DEVFS" && sub == "CDEV") {
			const QString d = c["cdev"];
			// Só o disco inteiro (da0, mmcsd0), não as partições.
			static const QRegularExpression disco("^(da|mmcsd|sdda|nda)[0-9]+$");
			if (!disco.match(d).hasMatch() || d.startsWith("nda"))
				return; // (nda: o NVMe interno)
			const bool cartao = d.startsWith("mmcsd") || d.startsWith("sdda");
			if (c["type"] == "CREATE")
				emitir("pendrive-ligado", {{"dispositivo", d}, {"cartao", cartao}});
			else if (c["type"] == "DESTROY")
				emitir("pendrive-removido", {{"dispositivo", d}, {"cartao", cartao}});
		}
	}

	// A bateria, o carregador, a temperatura e os discos.
	void verificar()
	{
		const Estado e = olhar();
		if (!primeiro && e.tomada >= 0 && antes.tomada >= 0 && e.tomada != antes.tomada)
			emitir(e.tomada ? "carregador-ligado" : "carregador-desligado", {{"bateria", e.bateria}});
		if (e.bateria >= 0) {
			const bool descarregando = e.carregando == 0 && e.tomada != 1;
			if (descarregando && e.bateria <= cfg.critica && !avisouCritica) {
				avisouCritica = avisouFraca = true;
				emitir("bateria-critica", {{"bateria", e.bateria}, {"minutos", e.minutos}});
			} else if (descarregando && e.bateria <= cfg.fraca && !avisouFraca) {
				avisouFraca = true;
				emitir("bateria-fraca", {{"bateria", e.bateria}, {"minutos", e.minutos}});
			}
			if (!descarregando) {
				avisouFraca = avisouCritica = false;
				if (e.bateria >= 100 && e.tomada == 1 && !avisouCarregada && !primeiro) {
					avisouCarregada = true;
					emitir("bateria-carregada", {{"bateria", e.bateria}});
				}
			} else {
				avisouCarregada = false;
			}
		}
		if (e.temperatura >= cfg.quente && !avisouQuente) {
			avisouQuente = true;
			emitir("quente", {{"temperatura", e.temperatura}});
		} else if (e.temperatura >= 0 && e.temperatura < cfg.quente - 10) {
			avisouQuente = false;
		}
		// Os discos: a raiz e a casa (e o que o teste disser).
		QStringList pontos = {"/", QDir::homePath()};
		if (qEnvironmentVariableIsSet("LUME_EVENTOS_DISCOS"))
			pontos = qEnvironmentVariable("LUME_EVENTOS_DISCOS").split(':', Qt::SkipEmptyParts);
		QSet<QString> vistos;
		for (const QString &p : pontos) {
			const QStorageInfo s(p);
			if (!s.isValid() || s.bytesTotal() <= 0 || vistos.contains(s.rootPath()))
				continue;
			vistos.insert(s.rootPath());
			int uso = int(100 - 100 * s.bytesAvailable() / s.bytesTotal());
			if (qEnvironmentVariableIsSet("LUME_EVENTOS_USO"))
				uso = qEnvironmentVariableIntValue("LUME_EVENTOS_USO");
			if (uso >= cfg.disco && !discosCheios.contains(s.rootPath())) {
				discosCheios.insert(s.rootPath());
				emitir("disco-cheio", {{"ponto", s.rootPath()}, {"uso", uso},
						       {"livre_mb", double(s.bytesAvailable() / (1024 * 1024))}});
			} else if (uso < cfg.disco - 5) {
				discosCheios.remove(s.rootPath());
			}
		}
		antes = e;
		primeiro = false;
	}

	// Um evento: o barramento, o gancho e o aviso.
	void emitir(const QString &evento, QJsonObject dados)
	{
		dados["evento"] = evento;
		dados["quando"] = double(agoraMs());
		const QByteArray linha = QJsonDocument(dados).toJson(QJsonDocument::Compact);
		diz("evento " + QString::fromUtf8(linha));
		for (QLocalSocket *s : ouvintes)
			s->write(linha + '\n');
		gancho(evento, dados, linha);
		aviso(evento, dados);
	}

	// O gancho da pessoa: ~/.config/lume/eventos/EVENTO, se for dela e só
	// ela escrever nele.
	void gancho(const QString &evento, const QJsonObject &dados, const QByteArray &linha)
	{
		const QString arq = QDir::homePath() + "/.config/lume/eventos/" + evento;
		struct stat st;
		if (::stat(QFile::encodeName(arq).constData(), &st) != 0 || !S_ISREG(st.st_mode) ||
		    st.st_uid != getuid() || (st.st_mode & 022) || !(st.st_mode & 0100))
			return;
		QProcess p;
		QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
		env.insert("LUME_EVENTO", evento);
		env.insert("LUME_EVENTO_JSON", QString::fromUtf8(linha));
		for (auto it = dados.begin(); it != dados.end(); ++it)
			env.insert("LUME_" + it.key().toUpper(), it.value().isString() ? it.value().toString()
										 : it.value().toVariant().toString());
		QProcess *proc = new QProcess;
		proc->setProcessEnvironment(env);
		QObject::connect(proc, &QProcess::finished, proc, &QObject::deleteLater);
		proc->start(arq, {});
		diz("gancho " + arq);
	}

	// O texto do aviso de cada evento (vazio: sem aviso).
	static void textos(const QString &ev, const QJsonObject &d, QString *titulo, QString *texto, bool *urgente,
			   QString *acao)
	{
		*urgente = false;
		const int b = d["bateria"].toInt(), min = d["minutos"].toInt(-1);
		const QString resta = min > 0 ? QString(" (uns %1 minutos)").arg(min) : QString();
		if (ev == "bateria-fraca") {
			*titulo = QString("Bateria em %1%").arg(b);
			*texto = "Ligue o carregador quando puder" + resta + ".";
		} else if (ev == "bateria-critica") {
			*titulo = QString("Bateria acabando: %1%").arg(b);
			*texto = "Salve o que está fazendo e ligue o carregador" + resta + ".";
			*urgente = true;
		} else if (ev == "bateria-carregada") {
			*titulo = "Bateria carregada";
			*texto = "Pode tirar o carregador.";
		} else if (ev == "carregador-ligado") {
			*titulo = "Carregador ligado";
			*texto = b >= 0 ? QString("Bateria em %1%.").arg(b) : QString();
		} else if (ev == "carregador-desligado") {
			*titulo = "Na bateria";
			*texto = b >= 0 ? QString("Bateria em %1%.").arg(b) : QString();
		} else if (ev == "pendrive-ligado") {
			*titulo = d["cartao"].toBool() ? "Cartão de memória ligado" : "Pendrive ligado";
			*texto = "Os arquivos aparecem no gerenciador de arquivos.";
			*acao = "Abrir";
		} else if (ev == "pendrive-removido") {
			*titulo = d["cartao"].toBool() ? "Cartão de memória removido" : "Pendrive removido";
		} else if (ev == "disco-cheio") {
			*titulo = QString("Disco quase cheio (%1%)").arg(d["uso"].toInt());
			*texto = QString("Sobram %1 MB em %2. Apague o que não usa, ou esvazie a lixeira.")
					 .arg(qint64(d["livre_mb"].toDouble()))
					 .arg(d["ponto"].toString());
			*urgente = d["uso"].toInt() >= 97;
		} else if (ev == "quente") {
			*titulo = QString("O computador está quente (%1 °C)").arg(d["temperatura"].toInt());
			*texto = "Veja se a saída de ar não está tampada (um travesseiro, a cama).";
			*urgente = true;
		}
	}

	void aviso(const QString &ev, const QJsonObject &d)
	{
		if (cfg.avisos == "nunca")
			return;
		// No Plasma, o que ele já avisa fica com ele.
		static const QStringList doPlasma = {"bateria-fraca", "bateria-critica", "bateria-carregada",
						     "carregador-ligado", "carregador-desligado", "pendrive-ligado",
						     "pendrive-removido", "disco-cheio"};
		if (cfg.avisos == "auto" && plasma && doPlasma.contains(ev))
			return;
		QString titulo, texto, acao;
		bool urgente = false;
		textos(ev, d, &titulo, &texto, &urgente, &acao);
		if (titulo.isEmpty())
			return;
		std::function<void()> fazer;
		if (ev == "pendrive-ligado")
			fazer = [] {
				if (!QStandardPaths::findExecutable("dolphin").isEmpty())
					QProcess::startDetached("dolphin", {"--new-window"});
				else
					QProcess::startDetached("xdg-open", {QDir::homePath()});
			};
		// Nos testes: uma linha num arquivo, no lugar da tela.
		const QString log = qEnvironmentVariable("LUME_EVENTOS_AVISOS");
		if (!log.isEmpty()) {
			QFile f(log);
			if (f.open(QIODevice::Append))
				f.write(QJsonDocument(QJsonObject{{"evento", ev}, {"titulo", titulo}, {"texto", texto},
								  {"urgente", urgente}}).toJson(QJsonDocument::Compact) + '\n');
			return;
		}
		// O servidor de notificações da sessão (org.freedesktop.Notifications).
		QDBusConnection bus = QDBusConnection::sessionBus();
		if (bus.isConnected() && bus.interface() &&
		    bus.interface()->isServiceRegistered("org.freedesktop.Notifications")) {
			QDBusMessage m = QDBusMessage::createMethodCall("org.freedesktop.Notifications",
									"/org/freedesktop/Notifications",
									"org.freedesktop.Notifications", "Notify");
			QVariantMap dicas{{"urgency", QVariant::fromValue(uchar(urgente ? 2 : 1))},
					  {"desktop-entry", "lume-eventos"}};
			m << QString("LumeBSD") << uint(0) << QString(urgente ? "dialog-warning" : "dialog-information")
			  << titulo << texto << QStringList{} << dicas << int(urgente ? 0 : 7000);
			const QDBusMessage r = bus.call(m, QDBus::Block, 2000);
			if (r.type() == QDBusMessage::ReplyMessage)
				return;
		}
		if (QGuiApplication::platformName() == "offscreen" || QGuiApplication::platformName() == "minimal")
			return;
		auto *j = new Janelinha(titulo, texto, urgente, acao, fazer);
		j->show();
	}

	QJsonObject comando(const QJsonObject &c)
	{
		const QString cmd = c["cmd"].toString();
		if (cmd == "estado") {
			const Estado e = olhar();
			QJsonObject r{{"ok", true}, {"bateria", e.bateria}, {"carregando", e.carregando}, {"tomada", e.tomada},
				      {"minutos", e.minutos}, {"temperatura", e.temperatura}, {"devd", devd.state() == QLocalSocket::ConnectedState}};
			return r;
		}
		if (cmd == "emitir") {
			QJsonObject d = c["dados"].toObject();
			emitir(c["evento"].toString(), d);
			return {{"ok", true}};
		}
		if (cmd == "ouvir")
			return {{"ok", true}};
		return {{"erro", "comando desconhecido: " + cmd}};
	}
};

int cliente(const QStringList &a)
{
	QLocalSocket s;
	s.connectToServer(pasta() + "/barramento");
	if (!s.waitForConnected(1000)) {
		fprintf(stderr, "lume-eventos: o serviço não está rodando (lume-eventos --servir)\n");
		return 1;
	}
	const QString cmd = a[1];
	QJsonObject c{{"cmd", cmd}};
	if (cmd == "emitir") {
		if (a.size() < 3) {
			fprintf(stderr, "uso: lume-eventos emitir EVENTO [CHAVE=VALOR...]\n");
			return 2;
		}
		c["evento"] = a[2];
		QJsonObject d;
		for (const QString &x : a.mid(3)) {
			const int i = x.indexOf('=');
			if (i > 0) {
				bool ok = false;
				const int n = x.mid(i + 1).toInt(&ok);
				d[x.left(i)] = ok ? QJsonValue(n) : QJsonValue(x.mid(i + 1));
			}
		}
		c["dados"] = d;
	}
	s.write(QJsonDocument(c).toJson(QJsonDocument::Compact) + '\n');
	s.flush();
	auto linha = [&]() -> QJsonObject {
		while (!s.canReadLine())
			if (!s.waitForReadyRead(-1))
				return {};
		return QJsonDocument::fromJson(s.readLine()).object();
	};
	if (cmd == "ouvir") {
		linha(); // a resposta
		setvbuf(stdout, nullptr, _IOLBF, 0);
		for (;;) {
			while (!s.canReadLine())
				if (!s.waitForReadyRead(-1))
					return 0;
			printf("%s", s.readLine().constData());
		}
	}
	const QJsonObject r = linha();
	if (r.contains("erro")) {
		fprintf(stderr, "lume-eventos: %s\n", qPrintable(r["erro"].toString()));
		return 1;
	}
	if (cmd == "estado") {
		auto v = [&](const char *k, const char *u) {
			const int n = r[k].toInt(-1);
			return n < 0 ? QString("—") : QString::number(n) + u;
		};
		printf("bateria: %s%s\n", qPrintable(v("bateria", "%")),
		       r["tomada"].toInt() == 1 ? " (no carregador)" : r["carregando"].toInt() == 0 ? " (descarregando)" : "");
		if (r["minutos"].toInt(-1) > 0 && r["tomada"].toInt() != 1)
			printf("resta: %s\n", qPrintable(v("minutos", " min")));
		printf("temperatura: %s\n", qPrintable(v("temperatura", " °C")));
		printf("devd: %s\n", r["devd"].toBool() ? "ouvindo" : "sem conexão");
		for (const QStorageInfo &st : QStorageInfo::mountedVolumes())
			if (st.isValid() && st.isReady() && st.bytesTotal() > 0 &&
			    (st.rootPath() == "/" || QDir::homePath().startsWith(st.rootPath())))
				printf("disco %s: %d%% usado, %lld MB livres\n", qPrintable(st.rootPath()),
				       int(100 - 100 * st.bytesAvailable() / st.bytesTotal()),
				       (long long)(st.bytesAvailable() / (1024 * 1024)));
	}
	return 0;
}

} // namespace

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	const QByteArray a1 = argc > 1 ? QByteArray(argv[1]) : QByteArray();
	if (a1 != "--servir") {
		QCoreApplication app(argc, argv);
		if (a1.isEmpty() || a1.startsWith("-")) {
			fprintf(stderr, "uso: lume-eventos --servir | ouvir | estado | emitir EVENTO\n"
					"     (veja man lume-eventos)\n");
			return 2;
		}
		return cliente(app.arguments());
	}
	// O serviço precisa de uma tela só para a janelinha (sem servidor de
	// notificações); sem tela nenhuma, segue sem ela.
	if (qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY") && qEnvironmentVariableIsEmpty("DISPLAY") &&
	    qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
		qputenv("QT_QPA_PLATFORM", "offscreen");
	QApplication app(argc, argv);
	app.setQuitOnLastWindowClosed(false);
	app.setApplicationName("lume-eventos");
	Servico sv;
	QString erro;
	if (!sv.iniciar(&erro)) {
		fprintf(stderr, "lume-eventos: %s\n", qPrintable(erro));
		return 1;
	}
	signal(SIGTERM, [](int) { QCoreApplication::quit(); });
	signal(SIGINT, [](int) { QCoreApplication::quit(); });
	return app.exec();
}
