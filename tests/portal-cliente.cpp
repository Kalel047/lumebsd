// SPDX-License-Identifier: BSD-2-Clause
//
// Um app qualquer para o tests/portal.py.
//
//   portal-cliente                  um app Qt: abre o QFileDialog (depois de o
//                                   tema xdgdesktopportal ter perguntado a versão
//                                   do portal) e escreve o que recebeu
//   portal-cliente imprimir ARQ [TOKEN]
//                                   manda ARQ pelo Print do portal (num fd), como o
//                                   GTK faz depois do PreparePrint

#include <QApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusUnixFileDescriptor>
#include <QFileDialog>
#include <QTimer>

#include <cstdio>
#include <cstring>

#include <fcntl.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	if (argc >= 3 && strcmp(argv[1], "imprimir") == 0) {
		QCoreApplication app(argc, argv);
		const int fd = open(argv[2], O_RDONLY | O_CLOEXEC);
		if (fd < 0)
			return 2;
		QVariantMap op{{"handle_token", QString("imprimir")}};
		if (argc > 3)
			op["token"] = uint(atoi(argv[3]));
		QDBusMessage m = QDBusMessage::createMethodCall("org.freedesktop.portal.Desktop",
		    "/org/freedesktop/portal/desktop", "org.freedesktop.portal.Print", "Print");
		m << QString() << QString("relatório") << QVariant::fromValue(QDBusUnixFileDescriptor(fd)) << op;
		close(fd);
		const QDBusMessage r = QDBusConnection::sessionBus().call(m, QDBus::Block, 10000);
		printf("%s\n", r.type() == QDBusMessage::ReplyMessage ? "enviado" : qPrintable(r.errorMessage()));
		return r.type() == QDBusMessage::ReplyMessage ? 0 : 1;
	}
	QApplication app(argc, argv);
	QTimer::singleShot(700, &app, [&app] {
		const QStringList r = QFileDialog::getOpenFileNames(nullptr, "Abrir", QString(),
		    "Texto (*.txt)");
		for (const QString &s : r)
			printf("%s\n", qPrintable(s));
		fflush(stdout);
		app.quit();
	});
	return app.exec();
}
