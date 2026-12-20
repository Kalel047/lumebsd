// SPDX-License-Identifier: BSD-2-Clause
//
// lume-portal: o seletor de arquivos do sistema para os apps na caixa
// (lume-caixa). O app, na jail, só vê as pastas que o manifesto libera;
// quando ele pede "Arquivo > Abrir" (ou Salvar), quem mostra a janela é o
// lume-portal, de fora da caixa, com todas as pastas da pessoa, e só o
// arquivo escolhido entra na caixa.
//
// Fala o protocolo dos portais do freedesktop (org.freedesktop.portal.
// FileChooser), que o Qt (com o tema xdgdesktopportal, ou o do KDE) e o GTK
// (GTK_USE_PORTAL=1) já usam: num barramento D-Bus só daquela caixa, que o
// serviço da caixa sobe junto com o app. Cada arquivo escolhido é pedido ao
// serviço da caixa (root), que o monta dentro dela, num lugar só dele
// (/var/run/lume-docs/N/nome); o app recebe esse caminho.
//
//   lume-portal          (o serviço da caixa o sobe; não é para rodar à mão)
//
//   LUME_PORTAL_FD       o socket com o serviço da caixa (os pedidos)
//   LUME_PORTAL_APP      o nome do app (vai no título da janela)
//   LUME_PORTAL_ESCOLHA  nos testes: a escolha, sem janela
//
// Qt sem moc: a interface no D-Bus é um QDBusVirtualObject.

#include <QApplication>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusVirtualObject>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <QTimer>
#include <QUrl>

#include <cstdio>
#include <cstdlib>

#include <unistd.h>

namespace {

const char *CAMINHO = "/org/freedesktop/portal/desktop";
const char *FILECHOOSER = "org.freedesktop.portal.FileChooser";

void diz(const QString &s)
{
	if (qEnvironmentVariableIsSet("LUME_PORTAL_DEPURAR"))
		fprintf(stderr, "lume-portal[%d]: %s\n", int(getpid()), qPrintable(s));
}

// Pede ao serviço da caixa que ponha o arquivo (ou a pasta) lá dentro
// ("abrir"), ou o lugar onde o app vai salvar ("salvar": uma cópia que volta
// para o arquivo de verdade a cada mudança); devolve o caminho que o app vê. Sem o serviço (fora de uma caixa, nos
// testes), o próprio caminho.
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

class Portal : public QDBusVirtualObject
{
public:
	QDBusConnection bus;
	explicit Portal(const QDBusConnection &b) : bus(b) {}

	QString introspect(const QString &path) const override
	{
		if (path != CAMINHO)
			return {};
		return R"(<interface name="org.freedesktop.portal.FileChooser">
  <method name="OpenFile"><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="a{sv}" direction="in"/><arg type="o" direction="out"/></method>
  <method name="SaveFile"><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="a{sv}" direction="in"/><arg type="o" direction="out"/></method>
  <property name="version" type="u" access="read"/>
</interface>
<interface name="org.freedesktop.DBus.Properties">
  <method name="Get"><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="v" direction="out"/></method>
  <method name="GetAll"><arg type="s" direction="in"/><arg type="a{sv}" direction="out"/></method>
</interface>
)";
	}

	bool handleMessage(const QDBusMessage &m, const QDBusConnection &) override
	{
		const QString i = m.interface(), f = m.member();
		diz("pedido " + i + "." + f + " de " + m.service() + " " + QVariant(m.arguments().value(0)).toString() + " " + QVariant(m.arguments().value(1)).toString());
		if (i == "org.freedesktop.DBus.Properties") {
			const QString iface = m.arguments().value(0).toString();
			if (f == "Get" && iface == FILECHOOSER && m.arguments().value(1).toString() == "version") {
				bus.send(m.createReply(QVariant::fromValue(QDBusVariant(uint(3)))));
			} else if (f == "GetAll" && iface == FILECHOOSER) {
				bus.send(m.createReply(QVariantMap{{"version", uint(3)}}));
			} else if (f == "GetAll") {
				bus.send(m.createReply(QVariantMap{}));
			} else {
				bus.send(m.createErrorReply("org.freedesktop.DBus.Error.UnknownProperty", "não há"));
			}
			return true;
		}
		if (i == FILECHOOSER && (f == "OpenFile" || f == "SaveFile") && m.arguments().size() == 3) {
			const QString titulo = m.arguments()[1].toString();
			const QVariantMap op = mapa(m.arguments()[2]);
			// O caminho do pedido: /org/freedesktop/portal/desktop/request/
			// REMETENTE/TOKEN (o app já está ouvindo nele).
			QString remetente = m.service();
			remetente.remove(0, remetente.startsWith(':') ? 1 : 0);
			remetente.replace('.', '_');
			QString token = op.value("handle_token").toString();
			static const QRegularExpression ok("^[A-Za-z0-9_]+$");
			if (token.isEmpty() || !ok.match(token).hasMatch())
				token = "lume" + QString::number(qint64(rand()));
			const QString req = QString("%1/request/%2/%3").arg(CAMINHO, remetente, token);
			bus.send(m.createReply(QVariant::fromValue(QDBusObjectPath(req))));
			// A janela depois da resposta (o app só ouve o pedido depois dela).
			QTimer::singleShot(qEnvironmentVariableIsSet("LUME_PORTAL_ESCOLHA") ? 200 : 0, [this, f, titulo, op, req] {
				escolher(f == "SaveFile", titulo, op, req);
			});
			return true;
		}
		bus.send(m.createErrorReply("org.freedesktop.DBus.Error.UnknownMethod", "o LumeBSD só tem o FileChooser"));
		return true;
	}

	void escolher(bool salvar, const QString &titulo, const QVariantMap &op, const QString &req)
	{
		QStringList escolhidos;
		const bool varios = op.value("multiple").toBool(), pasta = op.value("directory").toBool();
		const QString teste = qEnvironmentVariable("LUME_PORTAL_ESCOLHA");
		if (!teste.isEmpty()) {
			escolhidos = teste == "-" ? QStringList{} : teste.split(':');
		} else {
			QFileDialog d;
			const QString app = qEnvironmentVariable("LUME_PORTAL_APP", "Um app");
			d.setWindowTitle((titulo.isEmpty() ? QString(salvar ? "Salvar" : "Abrir") : titulo) + " — " + app);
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
		QDBusMessage sinal = QDBusMessage::createSignal(req, "org.freedesktop.portal.Request", "Response");
		QVariantMap res;
		if (resposta == 0)
			res["uris"] = uris;
		sinal << resposta << res;
		bus.send(sinal);
	}
};

} // namespace

int main(int argc, char **argv)
{
	if (qEnvironmentVariableIsSet("LUME_PORTAL_ESCOLHA") && qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
		qputenv("QT_QPA_PLATFORM", "offscreen");
	QApplication app(argc, argv);
	app.setApplicationName("lume-portal");
	app.setQuitOnLastWindowClosed(false);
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
