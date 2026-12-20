// SPDX-License-Identifier: BSD-2-Clause
//
// Um app Qt qualquer para o tests/portal.py: abre o QFileDialog (depois de
// o tema xdgdesktopportal ter perguntado a versão do portal) e escreve o
// que recebeu.

#include <QApplication>
#include <QFileDialog>
#include <QTimer>

#include <cstdio>

int main(int argc, char **argv)
{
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
