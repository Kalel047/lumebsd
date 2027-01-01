// SPDX-License-Identifier: BSD-2-Clause
//
// lume-portal: os diálogos do sistema para os apps na caixa (lume-caixa). O
// app, na jail, só vê as pastas que o manifesto libera e não fala com nada
// fora dela; quando ele pede uma janela do sistema, quem a mostra é o
// lume-portal, de fora da caixa, como a pessoa:
//
//   Abrir e Salvar (FileChooser)  todas as pastas da pessoa; só o arquivo
//                                 escolhido entra na caixa
//   Imprimir (Print)              as impressoras do CUPS, ou salvar em PDF;
//                                 o app manda o documento por um fd
//   Escolher a cor (Screenshot.PickColor)
//   Abrir um link ou um arquivo com o programa padrão (OpenURI), depois de
//                                 a pessoa dizer que sim
//   O tema (Settings)             Papel ou Papel noite, e a cor de destaque
//
// Fala o protocolo dos portais do freedesktop (org.freedesktop.portal.*),
// que o Qt (com o tema xdgdesktopportal, ou o do KDE) e o GTK
// (GTK_USE_PORTAL=1) já usam: num barramento D-Bus só daquela caixa, que o
// serviço da caixa sobe junto com o app. Cada arquivo escolhido é pedido ao
// serviço da caixa (root), que o monta dentro dela, num lugar só dele
// (/var/run/lume-docs/N/nome); o app recebe esse caminho.
//
//   lume-portal                 (o serviço da caixa o sobe; não é para rodar à mão)
//   lume-portal --abrir ALVO    dentro da caixa: o xdg-open dos apps (um link,
//                               ou um arquivo, pelo portal)
//
//   LUME_PORTAL_FD         o socket com o serviço da caixa (os pedidos)
//   LUME_PORTAL_APP        o nome do app (vai no título das janelas)
//   nos testes, as respostas sem janela:
//   LUME_PORTAL_ESCOLHA    os arquivos (CAMINHO:CAMINHO, ou - para cancelar)
//   LUME_PORTAL_IMPRESSAO  destino=NOME;copias=N;paginas=1-3;duplex=longo;cor=nao
//                          (destino=pdf:CAMINHO salva; - cancela)
//   LUME_PORTAL_COR        #rrggbb (ou -)
//   LUME_PORTAL_LINK       sim | nao (a pergunta antes de abrir)
//
// Qt sem moc: a interface no D-Bus é um QDBusVirtualObject.

#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusUnixFileDescriptor>
#include <QDBusVirtualObject>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMimeDatabase>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __FreeBSD__
#include <sys/user.h>
#endif

typedef QMap<QString, QVariantMap> MapaDeMapas;
Q_DECLARE_METATYPE(MapaDeMapas)

namespace {

const char *CAMINHO = "/org/freedesktop/portal/desktop";
const char *FILECHOOSER = "org.freedesktop.portal.FileChooser";
const char *PRINT = "org.freedesktop.portal.Print";
const char *SCREENSHOT = "org.freedesktop.portal.Screenshot";
const char *OPENURI = "org.freedesktop.portal.OpenURI";
const char *SETTINGS = "org.freedesktop.portal.Settings";
const char *APARENCIA = "org.freedesktop.appearance";

// O maior documento que se imprime ou que se abre fora (o resto é recusado).
const qint64 MAX_DOC = 512LL * 1024 * 1024;

void diz(const QString &s)
{
	if (qEnvironmentVariableIsSet("LUME_PORTAL_DEPURAR"))
		fprintf(stderr, "lume-portal[%d]: %s\n", int(getpid()), qPrintable(s));
}

bool teste(const char *var)
{
	return qEnvironmentVariableIsSet(var);
}

QString nomeDoApp()
{
	return qEnvironmentVariable("LUME_PORTAL_APP", "Um app");
}

// Pede ao serviço da caixa que ponha o arquivo (ou a pasta) lá dentro
// ("abrir"), ou o lugar onde o app vai salvar ("salvar": uma cópia que volta
// para o arquivo de verdade a cada mudança); devolve o caminho que o app vê.
// Sem o serviço (fora de uma caixa, nos testes), o próprio caminho.
//
// O protocolo, uma linha de cada lado:
//   abrir CAMINHO | salvar CAMINHO   ->   ok CAMINHO_DENTRO | erro MOTIVO
QString conceder(const QString &caminho, bool salvar, QString *erro)
{
	const int fd = qEnvironmentVariableIntValue("LUME_PORTAL_FD");
	if (!qEnvironmentVariableIsSet("LUME_PORTAL_FD") || fd < 3)
		return caminho;
	const QByteArray pedido = QByteArray(salvar ? "salvar " : "abrir ") + caminho.toUtf8() + '\n';
	if (pedido.contains('\0') || pedido.count('\n') != 1 || write(fd, pedido.constData(), size_t(pedido.size())) != pedido.size()) {
		*erro = "o serviço da caixa não respondeu";
		return {};
	}
	QByteArray r;
	char c;
	while (read(fd, &c, 1) == 1 && c != '\n' && r.size() < 4096)
		r += c;
	if (r.startsWith("ok "))
		return QString::fromUtf8(r.mid(3));
	*erro = QString::fromUtf8(r.startsWith("erro ") ? r.mid(5) : r);
	return {};
}

// Os filtros do portal, a(sa(us)): (nome, [(0, "*.png") | (1, "image/png")]).
QStringList filtros(const QVariant &v, QString *atual, const QVariant &vAtual)
{
	QStringList r;
	if (!v.canConvert<QDBusArgument>())
		return r;
	QMimeDatabase mdb;
	auto ler = [&](const QDBusArgument &a, QString *saida) {
		QString nome;
		QStringList pad;
		a.beginStructure();
		a >> nome;
		a.beginArray();
		while (!a.atEnd()) {
			uint tipo = 0;
			QString p;
			a.beginStructure();
			a >> tipo >> p;
			a.endStructure();
			if (tipo == 0)
				pad << p;
			else
				pad << mdb.mimeTypeForName(p).globPatterns();
		}
		a.endArray();
		a.endStructure();
		*saida = nome + " (" + pad.join(' ') + ")";
	};
	const QDBusArgument a = v.value<QDBusArgument>();
	a.beginArray();
	while (!a.atEnd()) {
		QString f;
		ler(a, &f);
		r << f;
	}
	a.endArray();
	if (vAtual.canConvert<QDBusArgument>()) {
		const QDBusArgument b = vAtual.value<QDBusArgument>();
		ler(b, atual);
	}
	return r;
}

QVariantMap mapa(const QVariant &v)
{
	if (v.canConvert<QDBusArgument>())
		return qdbus_cast<QVariantMap>(v.value<QDBusArgument>());
	return v.toMap();
}

// Um "ay" do portal (um caminho com o \0 no fim).
QString caminhoAy(const QVariant &v)
{
	QByteArray b = v.toByteArray();
	if (v.canConvert<QDBusArgument>())
		b = qdbus_cast<QByteArray>(v.value<QDBusArgument>());
	if (b.endsWith('\0'))
		b.chop(1);
	return QString::fromUtf8(b);
}

// O fd que veio do app (um "h"); -1 se não veio. O QDBusUnixFileDescriptor
// fecha o dele: este é uma cópia.
int fdDoApp(const QVariant &v)
{
	QDBusUnixFileDescriptor u = v.value<QDBusUnixFileDescriptor>();
	if (!u.isValid() && v.canConvert<QDBusArgument>())
		u = qdbus_cast<QDBusUnixFileDescriptor>(v.value<QDBusArgument>());
	return u.isValid() ? fcntl(u.fileDescriptor(), F_DUPFD_CLOEXEC, 3) : -1;
}

// O nome do arquivo de um fd (para a cópia que abre fora ter o nome certo).
QString nomeDoFd(int fd)
{
	QString c;
#ifdef __FreeBSD__
	struct kinfo_file k;
	memset(&k, 0, sizeof(k));
	k.kf_structsize = sizeof(k);
	if (fcntl(fd, F_KINFO, &k) == 0)
		c = QString::fromUtf8(k.kf_path);
#else
	c = QFile::symLinkTarget(QString("/proc/self/fd/%1").arg(fd));
#endif
	QString n = QFileInfo(c).fileName();
	n.remove(QRegularExpression("[/\\x00-\\x1f]"));
	if (n.isEmpty() || n.startsWith('.'))
		n = "documento";
	return n;
}

// Copia o que vem de um fd para um arquivo (até MAX_DOC).
bool copiarFd(int fd, QFile *saida, QString *erro)
{
	char buf[65536];
	qint64 total = 0;
	for (;;) {
		ssize_t r = read(fd, buf, sizeof(buf));
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0) {
			*erro = QString("não li o documento: %1").arg(strerror(errno));
			return false;
		}
		if (r == 0)
			break;
		total += r;
		if (total > MAX_DOC) {
			*erro = "o documento passa de 512 MB";
			return false;
		}
		if (saida->write(buf, r) != r) {
			*erro = "não gravei a cópia: " + saida->errorString();
			return false;
		}
	}
	saida->flush();
	return true;
}

// Um programa de fora (lp, lpstat), com um prazo.
QString rodar(const QString &prog, const QStringList &args, int *codigo = nullptr, int ms = 5000)
{
	QProcess p;
	p.setProcessChannelMode(QProcess::MergedChannels);
	p.start(prog, args);
	if (!p.waitForStarted(ms)) {
		if (codigo)
			*codigo = 127;
		return {};
	}
	if (!p.waitForFinished(ms)) {
		p.kill();
		p.waitForFinished(1000);
		if (codigo)
			*codigo = 124;
		return {};
	}
	if (codigo)
		*codigo = p.exitStatus() == QProcess::NormalExit ? p.exitCode() : 128;
	return QString::fromUtf8(p.readAll());
}

// --- a impressão ------------------------------------------------------------

struct Impressao {
	QString destino;	// a impressora do CUPS, ou "pdf"
	QString pdf;		// onde salvar, se destino == "pdf"
	int copias = 1;
	QString paginas;	// "" = todas; "1-3,5"
	QString duplex;		// "", "longo", "curto"
	bool cor = true;
	bool paisagem = false;
};

// As impressoras do CUPS (lpstat -e) e a padrão (lpstat -d).
QStringList impressoras(QString *padrao)
{
	int c = 0;
	QStringList r;
	const QString e = rodar("lpstat", {"-e"}, &c);
	if (c == 0)
		for (const QString &l : e.split('\n', Qt::SkipEmptyParts))
			if (!l.trimmed().isEmpty() && !l.trimmed().contains(' '))
				r << l.trimmed();
	const QString d = rodar("lpstat", {"-d"}, &c);
	const int i = d.lastIndexOf(':');
	if (c == 0 && i > 0)
		*padrao = d.mid(i + 1).trimmed();
	return r;
}

bool paginasValidas(const QString &p)
{
	static const QRegularExpression ok("^\\s*\\d+(\\s*-\\s*\\d+)?(\\s*,\\s*\\d+(\\s*-\\s*\\d+)?)*\\s*$");
	return p.isEmpty() || ok.match(p).hasMatch();
}

// O que o GTK manda nas configurações (tudo em texto) para a nossa.
Impressao doGtk(const QVariantMap &s)
{
	Impressao i;
	i.destino = s.value("printer").toString();
	if (i.destino == "Salvar em PDF")
		i.destino = "pdf";
	i.copias = qBound(1, s.value("n-copies", "1").toString().toInt(), 999);
	if (s.value("print-pages").toString() == "ranges")
		i.paginas = s.value("page-ranges").toString().replace(':', '-');
	const QString d = s.value("duplex").toString();
	i.duplex = d == "horizontal" ? "curto" : d == "vertical" ? "longo" : "";
	i.cor = s.value("use-color", "yes").toString() != "no";
	i.paisagem = s.value("orientation").toString() == "landscape";
	return i;
}

QVariantMap paraGtk(const Impressao &i)
{
	QVariantMap s;
	s["printer"] = i.destino == "pdf" ? QString("Salvar em PDF") : i.destino;
	s["n-copies"] = QString::number(i.copias);
	s["print-pages"] = i.paginas.isEmpty() ? QString("all") : QString("ranges");
	if (!i.paginas.isEmpty())
		s["page-ranges"] = QString(i.paginas).remove(' ').replace('-', ':');
	s["duplex"] = i.duplex == "longo" ? QString("vertical") : i.duplex == "curto" ? QString("horizontal") : QString("simplex");
	s["use-color"] = i.cor ? QString("yes") : QString("no");
	s["orientation"] = i.paisagem ? QString("landscape") : QString("portrait");
	return s;
}

// A janela de imprimir (ou a resposta do teste). Falso: cancelou.
bool perguntarImpressao(const QString &titulo, Impressao *i)
{
	if (teste("LUME_PORTAL_IMPRESSAO")) {
		const QString t = qEnvironmentVariable("LUME_PORTAL_IMPRESSAO");
		if (t == "-")
			return false;
		for (const QString &par : t.split(';', Qt::SkipEmptyParts)) {
			const QString k = par.section('=', 0, 0), v = par.section('=', 1);
			if (k == "destino" && v.startsWith("pdf:")) {
				i->destino = "pdf";
				i->pdf = v.mid(4);
			} else if (k == "destino") {
				i->destino = v;
			} else if (k == "copias") {
				i->copias = qBound(1, v.toInt(), 999);
			} else if (k == "paginas") {
				i->paginas = v;
			} else if (k == "duplex") {
				i->duplex = v;
			} else if (k == "cor") {
				i->cor = v != "nao";
			} else if (k == "paisagem") {
				i->paisagem = v == "sim";
			}
		}
		return paginasValidas(i->paginas);
	}
	QString padrao;
	const QStringList lista = impressoras(&padrao);
	QDialog d;
	d.setWindowTitle((titulo.isEmpty() ? QString("Imprimir") : "Imprimir " + titulo) + " — " + nomeDoApp());
	d.setWindowFlag(Qt::WindowStaysOnTopHint);
	auto *f = new QFormLayout;
	auto *destino = new QComboBox;
	for (const QString &p : lista)
		destino->addItem(p, p);
	destino->addItem("Salvar em PDF", "pdf");
	const int ip = destino->findData(i->destino.isEmpty() ? padrao : i->destino);
	if (ip >= 0)
		destino->setCurrentIndex(ip);
	auto *copias = new QSpinBox;
	copias->setRange(1, 999);
	copias->setValue(i->copias);
	auto *paginas = new QLineEdit(i->paginas);
	paginas->setPlaceholderText("todas (ou, por exemplo, 1-3, 5)");
	auto *duplex = new QComboBox;
	duplex->addItem("Um lado só", "");
	duplex->addItem("Frente e verso (vira pela lateral)", "longo");
	duplex->addItem("Frente e verso (vira por cima)", "curto");
	duplex->setCurrentIndex(qMax(0, duplex->findData(i->duplex)));
	auto *orient = new QComboBox;
	orient->addItem("Retrato");
	orient->addItem("Paisagem");
	orient->setCurrentIndex(i->paisagem ? 1 : 0);
	auto *cor = new QCheckBox("Em cores");
	cor->setChecked(i->cor);
	f->addRow("Impressora", destino);
	f->addRow("Cópias", copias);
	f->addRow("Páginas", paginas);
	f->addRow("Lados", duplex);
	f->addRow("Orientação", orient);
	f->addRow("", cor);
	auto *aviso = new QLabel;
	if (lista.isEmpty())
		aviso->setText("Nenhuma impressora configurada. Dá para salvar em PDF; para pôr uma impressora, veja a Ajuda.");
	aviso->setWordWrap(true);
	auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
	bb->button(QDialogButtonBox::Ok)->setText("Imprimir");
	QObject::connect(bb, &QDialogButtonBox::accepted, &d, [&] {
		if (!paginasValidas(paginas->text())) {
			paginas->setFocus();
			paginas->selectAll();
			return;
		}
		d.accept();
	});
	QObject::connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
	auto trocou = [&] {
		const bool pdf = destino->currentData().toString() == "pdf";
		bb->button(QDialogButtonBox::Ok)->setText(pdf ? "Salvar" : "Imprimir");
		copias->setEnabled(!pdf);
		duplex->setEnabled(!pdf);
	};
	QObject::connect(destino, &QComboBox::currentIndexChanged, &d, trocou);
	trocou();
	auto *v = new QVBoxLayout(&d);
	v->addLayout(f);
	v->addWidget(aviso);
	v->addWidget(bb);
	if (d.exec() != QDialog::Accepted)
		return false;
	i->destino = destino->currentData().toString();
	i->copias = copias->value();
	i->paginas = paginas->text().trimmed();
	i->duplex = duplex->currentData().toString();
	i->paisagem = orient->currentIndex() == 1;
	i->cor = cor->isChecked();
	return true;
}

// Manda o documento (já copiado num arquivo) para o destino. Vazio: deu certo.
QString imprimir(const QString &arquivo, Impressao i, const QString &titulo)
{
	if (i.destino == "pdf") {
		QFile f(arquivo);
		bool pdf = false;
		if (f.open(QIODevice::ReadOnly))
			pdf = f.peek(5) == "%PDF-";
		f.close();
		if (i.pdf.isEmpty()) {
			QString nome = titulo.isEmpty() ? QString("documento") : titulo;
			nome.remove(QRegularExpression("[/\\\\:*?\"<>|\\x00-\\x1f]"));
			const QString docs = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
			i.pdf = QFileDialog::getSaveFileName(nullptr, "Salvar em PDF — " + nomeDoApp(),
			    docs + "/" + nome + (pdf ? ".pdf" : ".ps"),
			    pdf ? "PDF (*.pdf)" : "PostScript (*.ps)", nullptr, QFileDialog::DontUseNativeDialog);
			if (i.pdf.isEmpty())
				return "cancelado";
		}
		QFile::remove(i.pdf);
		if (!QFile::copy(arquivo, i.pdf))
			return "não salvei " + i.pdf;
		QFile::setPermissions(i.pdf, QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup | QFile::ReadOther);
		diz("salvou em " + i.pdf);
		return {};
	}
	if (i.destino.isEmpty())
		return "nenhuma impressora";
	QStringList a{"-d", i.destino, "-n", QString::number(i.copias)};
	if (!titulo.isEmpty())
		a << "-t" << titulo;
	if (!i.paginas.isEmpty())
		a << "-P" << QString(i.paginas).remove(' ');
	a << "-o" << (i.duplex == "longo" ? "sides=two-sided-long-edge" : i.duplex == "curto" ? "sides=two-sided-short-edge" : "sides=one-sided");
	if (!i.cor)
		a << "-o" << "print-color-mode=monochrome";
	if (i.paisagem)
		a << "-o" << "landscape";
	a << "--" << arquivo;
	int c = 0;
	const QString saida = rodar("lp", a, &c, 60000);
	diz("lp " + a.join(' ') + " -> " + QString::number(c) + " " + saida.trimmed());
	if (c != 0)
		return c == 127 ? QString("o CUPS não está instalado") : "lp: " + saida.trimmed();
	return {};
}

// --- abrir links e arquivos -------------------------------------------------

bool esquemaPermitido(const QString &e)
{
	return e == "http" || e == "https" || e == "mailto";
}

// Os tipos que o xdg-open de fora rodaria como programa: nunca.
bool tipoPerigoso(const QMimeType &t)
{
	static const QStringList nao{"application/x-desktop", "application/x-executable",
	    "application/x-sharedlib", "application/x-pie-executable", "application/x-shellscript",
	    "text/x-shellscript", "application/x-msdownload", "application/x-ms-dos-executable",
	    "application/vnd.appimage", "application/x-iso9660-appimage", "application/x-deb",
	    "application/x-rpm", "application/x-freebsd-pkg", "application/vnd.debian.binary-package",
	    "application/x-java-archive", "application/x-java-jnlp-file", "application/x-perl",
	    "text/x-python", "text/x-python3", "application/x-ruby", "text/x-perl",
	    "application/x-csh", "application/x-trash", "application/x-ms-shortcut"};
	for (const QString &n : nao)
		if (t.name() == n || t.inherits(n))
			return true;
	return t.name().contains("script") || t.name().contains("executable");
}

// Pergunta antes de abrir. A pessoa pode dizer "sempre" para os links do app.
bool perguntarAbrir(const QString &oque, bool link)
{
	const QString arq = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/lume/portal.conf";
	QSettings conf(arq, QSettings::IniFormat);
	const QString chave = "links-sem-perguntar/" + QString(nomeDoApp()).replace('/', '_');
	if (link && conf.value(chave).toBool())
		return true;
	if (teste("LUME_PORTAL_LINK"))
		return qEnvironmentVariable("LUME_PORTAL_LINK") == "sim";
	QMessageBox m;
	m.setWindowTitle((link ? QString("Abrir o link") : QString("Abrir o arquivo")) + " — " + nomeDoApp());
	m.setText(link ? nomeDoApp() + " quer abrir este link fora da caixa:"
		       : nomeDoApp() + " quer abrir este arquivo com o programa padrão, fora da caixa:");
	m.setInformativeText(oque.size() > 300 ? oque.left(300) + "…" : oque);
	m.setStandardButtons(QMessageBox::Open | QMessageBox::Cancel);
	m.setDefaultButton(QMessageBox::Cancel);
	QCheckBox sempre("Abrir os links deste programa sem perguntar");
	if (link)
		m.setCheckBox(&sempre);
	m.setWindowFlag(Qt::WindowStaysOnTopHint);
	if (m.exec() != QMessageBox::Open)
		return false;
	if (link && sempre.isChecked()) {
		QDir().mkpath(QFileInfo(arq).path());
		conf.setValue(chave, true);
	}
	return true;
}

// --- o tema (Settings) ------------------------------------------------------

QString kdeglobals()
{
	return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/kdeglobals";
}

// Uma chave do kdeglobals (o QSettings trata o [General] como a raiz e
// estranha as chaves do KDE com [$e]: lido à mão).
QString lerKde(const QString &grupo, const QString &chave)
{
	QFile f(kdeglobals());
	if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
		return {};
	QString g;
	while (!f.atEnd()) {
		const QString l = QString::fromUtf8(f.readLine()).trimmed();
		if (l.startsWith('[') && l.endsWith(']')) {
			g = l.mid(1, l.size() - 2);
			continue;
		}
		const int i = l.indexOf('=');
		if (g == grupo && i > 0 && l.left(i).section('[', 0, 0).trimmed() == chave)
			return l.mid(i + 1).trimmed();
	}
	return {};
}

// color-scheme: 0 sem preferência, 1 escuro, 2 claro.
uint esquemaDeCor()
{
	const QString cs = lerKde("General", "ColorScheme");
	const QString lnf = lerKde("KDE", "LookAndFeelPackage");
	if (cs.contains("Noite", Qt::CaseInsensitive) || lnf.endsWith("papel-noite") || cs.contains("Dark"))
		return 1;
	if (cs.isEmpty() && lnf.isEmpty())
		return 0;
	return 2;
}

QDBusArgument corDBus(double r, double g, double b)
{
	QDBusArgument a;
	a.beginStructure();
	a << r << g << b;
	a.endStructure();
	return a;
}

// A cor de destaque: a tinta do Papel (ou o que a pessoa pôs no KDE).
QDBusArgument destaque()
{
	const QStringList p = lerKde("General", "AccentColor").split(',');
	if (p.size() >= 3)
		return corDBus(p[0].toInt() / 255.0, p[1].toInt() / 255.0, p[2].toInt() / 255.0);
	return esquemaDeCor() == 1 ? corDBus(120 / 255.0, 116 / 255.0, 108 / 255.0)
				   : corDBus(26 / 255.0, 26 / 255.0, 26 / 255.0);
}

QVariantMap aparencia()
{
	return QVariantMap{
		{"color-scheme", esquemaDeCor()},
		{"accent-color", QVariant::fromValue(destaque())},
		// O Papel já é de alto contraste (tinta no papel).
		{"contrast", uint(0)},
	};
}

class Portal : public QDBusVirtualObject
{
public:
	QDBusConnection bus;
	QMap<uint, Impressao> preparadas;	// PreparePrint -> Print (o token)
	uint proximoToken = 1;
	QFileSystemWatcher vigiaTema;
	QTimer esperaTema;	// junta as mudanças de uma gravação só
	uint esquema = 0;

	explicit Portal(const QDBusConnection &b) : bus(b)
	{
		esquema = esquemaDeCor();
		const QString k = kdeglobals();
		QDir().mkpath(QFileInfo(k).path());
		vigiaTema.addPath(QFileInfo(k).path());
		if (QFile::exists(k))
			vigiaTema.addPath(k);
		auto mudou = [this] {
			const QString k = kdeglobals();
			if (QFile::exists(k) && !vigiaTema.files().contains(k))
				vigiaTema.addPath(k);
			const uint e = esquemaDeCor();
			if (e == esquema)
				return;
			esquema = e;
			diz("o tema mudou: color-scheme " + QString::number(e));
			QDBusMessage s = QDBusMessage::createSignal(CAMINHO, SETTINGS, "SettingChanged");
			s << QString(APARENCIA) << QString("color-scheme") << QVariant::fromValue(QDBusVariant(e));
			bus.send(s);
		};
		// Quem grava o kdeglobals sem trocar o arquivo inteiro (truncar e
		// escrever) faz o vigia ver o arquivo vazio por um instante, que lido
		// na hora daria o esquema padrão e um aviso a mais: lê depois de a
		// gravação assentar.
		esperaTema.setSingleShot(true);
		esperaTema.setInterval(200);
		QObject::connect(&esperaTema, &QTimer::timeout, mudou);
		auto adiar = [this] { esperaTema.start(); };
		QObject::connect(&vigiaTema, &QFileSystemWatcher::fileChanged, adiar);
		QObject::connect(&vigiaTema, &QFileSystemWatcher::directoryChanged, adiar);
	}

	QString introspect(const QString &path) const override
	{
		if (path != CAMINHO)
			return {};
		return R"(<interface name="org.freedesktop.portal.FileChooser">
  <method name="OpenFile"><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="a{sv}" direction="in"/><arg type="o" direction="out"/></method>
  <method name="SaveFile"><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="a{sv}" direction="in"/><arg type="o" direction="out"/></method>
  <property name="version" type="u" access="read"/>
</interface>
<interface name="org.freedesktop.portal.Print">
  <method name="PreparePrint"><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="a{sv}" direction="in"/><arg type="a{sv}" direction="in"/><arg type="a{sv}" direction="in"/><arg type="o" direction="out"/></method>
  <method name="Print"><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="h" direction="in"/><arg type="a{sv}" direction="in"/><arg type="o" direction="out"/></method>
  <property name="version" type="u" access="read"/>
</interface>
<interface name="org.freedesktop.portal.Screenshot">
  <method name="Screenshot"><arg type="s" direction="in"/><arg type="a{sv}" direction="in"/><arg type="o" direction="out"/></method>
  <method name="PickColor"><arg type="s" direction="in"/><arg type="a{sv}" direction="in"/><arg type="o" direction="out"/></method>
  <property name="version" type="u" access="read"/>
</interface>
<interface name="org.freedesktop.portal.OpenURI">
  <method name="OpenURI"><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="a{sv}" direction="in"/><arg type="o" direction="out"/></method>
  <method name="OpenFile"><arg type="s" direction="in"/><arg type="h" direction="in"/><arg type="a{sv}" direction="in"/><arg type="o" direction="out"/></method>
  <method name="OpenDirectory"><arg type="s" direction="in"/><arg type="h" direction="in"/><arg type="a{sv}" direction="in"/><arg type="o" direction="out"/></method>
  <method name="SchemeSupported"><arg type="s" direction="in"/><arg type="a{sv}" direction="in"/><arg type="b" direction="out"/></method>
  <property name="version" type="u" access="read"/>
</interface>
<interface name="org.freedesktop.portal.Settings">
  <method name="ReadAll"><arg type="as" direction="in"/><arg type="a{sa{sv}}" direction="out"/></method>
  <method name="Read"><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="v" direction="out"/></method>
  <method name="ReadOne"><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="v" direction="out"/></method>
  <signal name="SettingChanged"><arg type="s"/><arg type="s"/><arg type="v"/></signal>
  <property name="version" type="u" access="read"/>
</interface>
<interface name="org.freedesktop.DBus.Properties">
  <method name="Get"><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="v" direction="out"/></method>
  <method name="GetAll"><arg type="s" direction="in"/><arg type="a{sv}" direction="out"/></method>
</interface>
)";
	}

	static uint versao(const QString &iface)
	{
		if (iface == FILECHOOSER)
			return 3;
		if (iface == PRINT || iface == SCREENSHOT || iface == SETTINGS)
			return 2;
		if (iface == OPENURI)
			return 3;
		return 0;
	}

	// O caminho do pedido: /org/freedesktop/portal/desktop/request/
	// REMETENTE/TOKEN (o app já está ouvindo nele); responde com ele.
	QString pedido(const QDBusMessage &m, const QVariantMap &op)
	{
		QString remetente = m.service();
		remetente.remove(0, remetente.startsWith(':') ? 1 : 0);
		remetente.replace('.', '_');
		QString token = op.value("handle_token").toString();
		static const QRegularExpression ok("^[A-Za-z0-9_]+$");
		if (token.isEmpty() || !ok.match(token).hasMatch())
			token = "lume" + QString::number(qint64(rand()));
		const QString req = QString("%1/request/%2/%3").arg(CAMINHO, remetente, token);
		bus.send(m.createReply(QVariant::fromValue(QDBusObjectPath(req))));
		return req;
	}

	void responder(const QString &req, uint resposta, const QVariantMap &res = {})
	{
		QDBusMessage sinal = QDBusMessage::createSignal(req, "org.freedesktop.portal.Request", "Response");
		sinal << resposta << (resposta == 0 ? res : QVariantMap{});
		bus.send(sinal);
	}

	// A janela depois da resposta (o app só ouve o pedido depois dela).
	static void depois(std::function<void()> f)
	{
		const bool t = teste("LUME_PORTAL_ESCOLHA") || teste("LUME_PORTAL_IMPRESSAO") ||
		    teste("LUME_PORTAL_COR") || teste("LUME_PORTAL_LINK");
		QTimer::singleShot(t ? 200 : 0, f);
	}

	bool handleMessage(const QDBusMessage &m, const QDBusConnection &) override
	{
		const QString i = m.interface(), f = m.member();
		const QVariantList a = m.arguments();
		diz("pedido " + i + "." + f + " de " + m.service() + " " + QVariant(a.value(0)).toString() + " " + QVariant(a.value(1)).toString());
		if (i == "org.freedesktop.DBus.Properties") {
			const QString iface = a.value(0).toString();
			const uint v = versao(iface);
			if (f == "Get" && v && a.value(1).toString() == "version") {
				bus.send(m.createReply(QVariant::fromValue(QDBusVariant(v))));
			} else if (f == "GetAll" && v) {
				bus.send(m.createReply(QVariantMap{{"version", v}}));
			} else if (f == "GetAll") {
				bus.send(m.createReply(QVariantMap{}));
			} else {
				bus.send(m.createErrorReply("org.freedesktop.DBus.Error.UnknownProperty", "não há"));
			}
			return true;
		}
		if (i == FILECHOOSER && (f == "OpenFile" || f == "SaveFile") && a.size() == 3) {
			const QString titulo = a[1].toString();
			const QVariantMap op = mapa(a[2]);
			const QString req = pedido(m, op);
			depois([this, f, titulo, op, req] { escolher(f == "SaveFile", titulo, op, req); });
			return true;
		}
		if (i == PRINT && f == "PreparePrint" && a.size() == 5) {
			const QString titulo = a[1].toString();
			const QVariantMap conf = mapa(a[2]), op = mapa(a[4]);
			const QString req = pedido(m, op);
			depois([this, titulo, conf, req] { prepararImpressao(titulo, conf, req); });
			return true;
		}
		if (i == PRINT && f == "Print" && a.size() == 4) {
			const QString titulo = a[1].toString();
			const int fd = fdDoApp(a[2]);
			const QVariantMap op = mapa(a[3]);
			const QString req = pedido(m, op);
			depois([this, titulo, fd, op, req] { imprimirPedido(titulo, fd, op, req); });
			return true;
		}
		if (i == SCREENSHOT && f == "PickColor" && a.size() == 2) {
			const QString req = pedido(m, mapa(a[1]));
			depois([this, req] { escolherCor(req); });
			return true;
		}
		if (i == SCREENSHOT && f == "Screenshot" && a.size() == 2) {
			// A tela inteira não entra na caixa.
			const QString req = pedido(m, mapa(a[1]));
			depois([this, req] { responder(req, 2); });
			return true;
		}
		if (i == OPENURI && f == "SchemeSupported") {
			bus.send(m.createReply(esquemaPermitido(a.value(0).toString().toLower())));
			return true;
		}
		if (i == OPENURI && f == "OpenURI" && a.size() == 3) {
			const QString uri = a[1].toString();
			const QString req = pedido(m, mapa(a[2]));
			depois([this, uri, req] { abrirLink(uri, req); });
			return true;
		}
		if (i == OPENURI && (f == "OpenFile" || f == "OpenDirectory") && a.size() == 3) {
			const int fd = fdDoApp(a[1]);
			const QString req = pedido(m, mapa(a[2]));
			if (f == "OpenDirectory") {
				// Uma pasta de dentro da caixa no gerenciador de fora: não.
				if (fd >= 0)
					close(fd);
				depois([this, req] { responder(req, 2); });
			} else {
				depois([this, fd, req] { abrirArquivo(fd, req); });
			}
			return true;
		}
		if (i == SETTINGS) {
			configuracoes(m, f, a);
			return true;
		}
		bus.send(m.createErrorReply("org.freedesktop.DBus.Error.UnknownMethod",
		    "o LumeBSD tem o FileChooser, o Print, o PickColor, o OpenURI e o Settings"));
		return true;
	}

	void escolher(bool salvar, const QString &titulo, const QVariantMap &op, const QString &req)
	{
		QStringList escolhidos;
		const bool varios = op.value("multiple").toBool(), pasta = op.value("directory").toBool();
		const QString t = qEnvironmentVariable("LUME_PORTAL_ESCOLHA");
		if (!t.isEmpty()) {
			escolhidos = t == "-" ? QStringList{} : t.split(':');
		} else {
			QFileDialog d;
			d.setWindowTitle((titulo.isEmpty() ? QString(salvar ? "Salvar" : "Abrir") : titulo) + " — " + nomeDoApp());
			d.setOption(QFileDialog::DontUseNativeDialog, true);
			d.setAcceptMode(salvar ? QFileDialog::AcceptSave : QFileDialog::AcceptOpen);
			d.setFileMode(salvar ? QFileDialog::AnyFile
					     : pasta ? QFileDialog::Directory
						     : varios ? QFileDialog::ExistingFiles : QFileDialog::ExistingFile);
			QString atual;
			const QStringList fl = filtros(op.value("filters"), &atual, op.value("current_filter"));
			if (!fl.isEmpty()) {
				d.setNameFilters(fl);
				if (!atual.isEmpty())
					d.selectNameFilter(atual);
			}
			QString dir = caminhoAy(op.value("current_folder"));
			if (dir.isEmpty() || dir.startsWith("/var/run/lume-docs"))
				dir = QDir::homePath();
			d.setDirectory(dir);
			if (salvar && op.contains("current_name"))
				d.selectFile(op.value("current_name").toString());
			if (op.contains("accept_label"))
				d.setLabelText(QFileDialog::Accept, op.value("accept_label").toString().remove('_'));
			d.setWindowFlag(Qt::WindowStaysOnTopHint);
			if (d.exec() == QDialog::Accepted)
				escolhidos = d.selectedFiles();
		}
		uint resposta = escolhidos.isEmpty() ? 1 : 0;
		QStringList uris;
		for (const QString &e : escolhidos) {
			const QString c = QFileInfo(e).absoluteFilePath();
			QString erro;
			const QString dentro = conceder(c, salvar, &erro);
			if (dentro.isEmpty()) {
				diz("não concedeu " + c + ": " + erro);
				resposta = 2;
				break;
			}
			diz("concedido " + c + " -> " + dentro);
			uris << QString::fromUtf8(QUrl::fromLocalFile(dentro).toEncoded());
		}
		QVariantMap res;
		if (resposta == 0)
			res["uris"] = uris;
		responder(req, resposta, res);
	}

	// PreparePrint: a janela antes de o app gerar o documento. A resposta
	// leva as escolhas (no formato do GTK) e um token para o Print.
	void prepararImpressao(const QString &titulo, const QVariantMap &conf, const QString &req)
	{
		Impressao i = doGtk(conf);
		if (!perguntarImpressao(titulo, &i)) {
			responder(req, 1);
			return;
		}
		const uint token = proximoToken++;
		preparadas[token] = i;
		diz(QString("preparou %1: %2, %3 cópias").arg(token).arg(i.destino).arg(i.copias));
		responder(req, 0, QVariantMap{{"settings", paraGtk(i)}, {"page-setup", QVariantMap{
			{"Orientation", i.paisagem ? QString("landscape") : QString("portrait")}}}, {"token", token}});
	}

	// Print: o documento (PDF ou PostScript) pelo fd; com o token do
	// PreparePrint, vai direto; sem ele, a janela agora.
	void imprimirPedido(const QString &titulo, int fd, const QVariantMap &op, const QString &req)
	{
		if (fd < 0) {
			responder(req, 2);
			return;
		}
		const uint token = op.value("token").toUInt();
		Impressao i;
		if (token && preparadas.contains(token)) {
			i = preparadas.take(token);
		} else if (!perguntarImpressao(titulo, &i)) {
			close(fd);
			responder(req, 1);
			return;
		}
		QTemporaryFile copia(QDir::tempPath() + "/lume-portal-impressao-XXXXXX");
		QString erro;
		if (!copia.open() || !copiarFd(fd, &copia, &erro)) {
			close(fd);
			diz("impressão: " + erro);
			responder(req, 2);
			return;
		}
		close(fd);
		erro = imprimir(copia.fileName(), i, titulo);
		if (!erro.isEmpty()) {
			diz("impressão: " + erro);
			if (erro != "cancelado" && !teste("LUME_PORTAL_IMPRESSAO"))
				QMessageBox::warning(nullptr, "Imprimir — " + nomeDoApp(), "Não deu para imprimir: " + erro);
			responder(req, erro == "cancelado" ? 1 : 2);
			return;
		}
		responder(req, 0);
	}

	void escolherCor(const QString &req)
	{
		QColor c;
		if (teste("LUME_PORTAL_COR")) {
			const QString t = qEnvironmentVariable("LUME_PORTAL_COR");
			if (t != "-")
				c = QColor(t);
		} else {
			QColorDialog d;
			d.setWindowTitle("Escolher a cor — " + nomeDoApp());
			d.setOption(QColorDialog::DontUseNativeDialog, true);
			// As cores do Papel à mão: o papel, a tinta e os cinzas.
			const char *papel[] = {"#efeadf", "#1c1b19", "#5a5852", "#8a877f", "#c9c4b8", "#1e1d1b", "#dedad0", "#787468"};
			for (int k = 0; k < 8; k++)
				QColorDialog::setCustomColor(k, QColor(papel[k]));
			d.setWindowFlag(Qt::WindowStaysOnTopHint);
			if (d.exec() == QDialog::Accepted)
				c = d.selectedColor();
		}
		if (!c.isValid()) {
			responder(req, 1);
			return;
		}
		diz("cor " + c.name());
		responder(req, 0, QVariantMap{{"color", QVariant::fromValue(corDBus(c.red() / 255.0, c.green() / 255.0, c.blue() / 255.0))}});
	}

	void abrirLink(const QString &uri, const QString &req)
	{
		const QUrl u(uri, QUrl::StrictMode);
		const QString e = u.scheme().toLower();
		if (!u.isValid() || !esquemaPermitido(e) || (e != "mailto" && u.host().isEmpty())) {
			// file://, um esquema de outro programa, smb://...: não saem
			// da caixa por aqui (um arquivo vai pelo OpenFile).
			diz("recusou o link " + uri);
			responder(req, 2);
			return;
		}
		if (!perguntarAbrir(u.toDisplayString(), true)) {
			responder(req, 1);
			return;
		}
		const QString url = QString::fromUtf8(u.toEncoded());
		const bool ok = QProcess::startDetached("xdg-open", {url});
		diz(QString("xdg-open %1: %2").arg(url, ok ? "ok" : "falhou"));
		responder(req, ok ? 0 : 2);
	}

	// Um arquivo de dentro, com o programa padrão de fora: uma cópia só para
	// ler (o programa de fora não escreve dentro da caixa, nem o contrário).
	void abrirArquivo(int fd, const QString &req)
	{
		if (fd < 0) {
			responder(req, 2);
			return;
		}
		struct stat st;
		if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
			close(fd);
			responder(req, 2);
			return;
		}
		const QString nome = nomeDoFd(fd);
		QString pasta = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) +
		    "/lume/portal/" + QString(nomeDoApp()).replace('/', '_');
		QDir().mkpath(pasta);
		QFile::setPermissions(pasta, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
		// Uma pasta por arquivo, para dois de mesmo nome não se pisarem.
		pasta += "/" + QString::number(QDateTime::currentMSecsSinceEpoch());
		QDir().mkpath(pasta);
		QFile copia(pasta + "/" + nome);
		QString erro;
		if (!copia.open(QIODevice::WriteOnly | QIODevice::NewOnly) || !copiarFd(fd, &copia, &erro)) {
			close(fd);
			diz("abrir arquivo: " + erro);
			responder(req, 2);
			return;
		}
		close(fd);
		copia.close();
		QFile::setPermissions(copia.fileName(), QFile::ReadOwner | QFile::ReadGroup);
		const QMimeType t = QMimeDatabase().mimeTypeForFile(copia.fileName());
		if (tipoPerigoso(t)) {
			diz("recusou " + nome + " (" + t.name() + ")");
			QFile::remove(copia.fileName());
			responder(req, 2);
			return;
		}
		if (!perguntarAbrir(nome, false)) {
			QFile::remove(copia.fileName());
			responder(req, 1);
			return;
		}
		const bool ok = QProcess::startDetached("xdg-open", {copia.fileName()});
		diz(QString("xdg-open %1 (%2): %3").arg(copia.fileName(), t.name(), ok ? "ok" : "falhou"));
		responder(req, ok ? 0 : 2);
	}

	void configuracoes(const QDBusMessage &m, const QString &f, const QVariantList &a)
	{
		if (f == "ReadAll") {
			const QStringList ns = a.value(0).toStringList();
			bool quer = ns.isEmpty();
			for (const QString &n : ns)
				quer |= n.isEmpty() || n == APARENCIA ||
				    (n.endsWith('*') && QString(APARENCIA).startsWith(n.chopped(1)));
			MapaDeMapas r;
			if (quer)
				r[APARENCIA] = aparencia();
			bus.send(m.createReply(QVariant::fromValue(r)));
			return;
		}
		if ((f == "Read" || f == "ReadOne") && a.size() == 2) {
			const QVariantMap ap = aparencia();
			const QString chave = a[1].toString();
			if (a[0].toString() != APARENCIA || !ap.contains(chave)) {
				bus.send(m.createErrorReply("org.freedesktop.portal.Error.NotFound", "não há"));
				return;
			}
			// O Read antigo embrulha duas vezes (v dentro de v).
			const QDBusVariant dentro(ap.value(chave));
			bus.send(m.createReply(f == "Read" ? QVariant::fromValue(QDBusVariant(QVariant::fromValue(dentro)))
							   : QVariant::fromValue(dentro)));
			return;
		}
		bus.send(m.createErrorReply("org.freedesktop.DBus.Error.UnknownMethod", "não há"));
	}
};

// --- dentro da caixa: o xdg-open dos apps ------------------------------------

int abrirPeloPortal(const QString &alvo)
{
	QDBusConnection bus = QDBusConnection::sessionBus();
	if (!bus.isConnected()) {
		fprintf(stderr, "xdg-open: sem o barramento da caixa\n");
		return 3;
	}
	QString local;
	const QUrl u(alvo);
	if (u.isLocalFile())
		local = u.toLocalFile();
	else if (u.scheme().isEmpty() || QFileInfo::exists(alvo))
		local = QFileInfo(alvo).absoluteFilePath();
	QDBusMessage m;
	const QVariantMap op{{"handle_token", QString("abrir%1").arg(getpid())}};
	if (!local.isEmpty()) {
		const int fd = open(QFile::encodeName(local).constData(), O_RDONLY | O_CLOEXEC);
		if (fd < 0) {
			fprintf(stderr, "xdg-open: %s: %s\n", qPrintable(local), strerror(errno));
			return 2;
		}
		m = QDBusMessage::createMethodCall("org.freedesktop.portal.Desktop", CAMINHO, OPENURI, "OpenFile");
		m << QString() << QVariant::fromValue(QDBusUnixFileDescriptor(fd)) << op;
		close(fd);
	} else {
		m = QDBusMessage::createMethodCall("org.freedesktop.portal.Desktop", CAMINHO, OPENURI, "OpenURI");
		m << QString() << alvo << op;
	}
	const QDBusMessage r = bus.call(m, QDBus::Block, 10000);
	if (r.type() != QDBusMessage::ReplyMessage) {
		fprintf(stderr, "xdg-open: o portal não respondeu: %s\n", qPrintable(r.errorMessage()));
		return 4;
	}
	return 0;
}

} // namespace

int main(int argc, char **argv)
{
	if (argc == 3 && strcmp(argv[1], "--abrir") == 0) {
		QCoreApplication app(argc, argv);
		return abrirPeloPortal(QString::fromLocal8Bit(argv[2]));
	}
	if (argc > 1) {
		fprintf(stderr, "uso: lume-portal              (o serviço da caixa o sobe)\n"
				"     lume-portal --abrir LINK|ARQUIVO\n");
		return 2;
	}
	if ((teste("LUME_PORTAL_ESCOLHA") || teste("LUME_PORTAL_IMPRESSAO") || teste("LUME_PORTAL_COR") ||
		teste("LUME_PORTAL_LINK")) && qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
		qputenv("QT_QPA_PLATFORM", "offscreen");
	QApplication app(argc, argv);
	app.setApplicationName("lume-portal");
	app.setQuitOnLastWindowClosed(false);
	qDBusRegisterMetaType<MapaDeMapas>();
	// O barramento da caixa (o serviço da caixa diz qual).
	const QString end = qEnvironmentVariable("LUME_PORTAL_BARRAMENTO");
	QDBusConnection bus = end.isEmpty() ? QDBusConnection::sessionBus()
					    : QDBusConnection::connectToBus(end, "lume-portal");
	if (!bus.isConnected()) {
		fprintf(stderr, "lume-portal: sem o barramento %s\n", qPrintable(end));
		return 1;
	}
	Portal portal(bus);
	if (!bus.registerVirtualObject(CAMINHO, &portal, QDBusConnection::SingleNode) ||
	    !bus.registerService("org.freedesktop.portal.Desktop")) {
		fprintf(stderr, "lume-portal: não registrou o portal (outro já está?)\n");
		return 1;
	}
	diz("pronto em " + bus.baseService());
	// O serviço da caixa espera este aviso para abrir o app.
	if (qEnvironmentVariableIsSet("LUME_PORTAL_FD")) {
		const int fd = qEnvironmentVariableIntValue("LUME_PORTAL_FD");
		if (fd >= 3 && write(fd, "pronto\n", 7) != 7)
			return 1;
	}
	// Quando o barramento some (a caixa fechou), sai.
	QTimer vigia;
	QObject::connect(&vigia, &QTimer::timeout, &app, [&] {
		if (!bus.isConnected())
			app.quit();
	});
	vigia.start(2000);
	return app.exec();
}
