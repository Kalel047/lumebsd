// SPDX-License-Identifier: BSD-2-Clause
//
// lume-som: a mesa de som do LumeBSD (o MediaKit). Mostra o que o servidor
// de mídia (lume-midia) está tocando: uma faixa por app, com o medidor, o
// volume e o mudo, e a mesa (o volume de tudo); e o grafo, como o Cortex do
// BeOS: os nós e as ligações, que se fazem arrastando da saída de um nó até
// outro, e se desfazem com o botão direito.
//
// Qt sem moc. Conversa com o servidor pelo socket (../comum/midia.h).
//
//   lume-som                         a janela
//   lume-som --resumo                os nós, como a janela os vê
//   lume-som --foto SAIDA.png [--grafo]

#include "../comum/midia.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QDateTime>
#include <QDir>
#include <QKeyEvent>
#include <QStandardPaths>
#include <QFontDatabase>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QStyleFactory>
#include <QTimer>
#include <QWidget>

#include <cmath>
#include <cstdio>
#include <map>

namespace {

struct Cores {
	bool noite = false;
	QColor papel, tinta, cartao, fio, apagado, acento;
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
	app.setStyle(QStyleFactory::create("Fusion"));
	QPalette pal;
	pal.setColor(QPalette::Window, c.papel);
	pal.setColor(QPalette::Base, c.cartao);
	pal.setColor(QPalette::Button, c.papel);
	for (auto r : {QPalette::WindowText, QPalette::ButtonText, QPalette::Text})
		pal.setColor(r, c.tinta);
	pal.setColor(QPalette::Highlight, c.tinta);
	pal.setColor(QPalette::HighlightedText, c.papel);
	app.setPalette(pal);
}

QFont fonte(const char *familia, int px, bool negrito = false)
{
	QFont f(familia);
	f.setPixelSize(px);
	f.setBold(negrito);
	return f;
}

// --- o que o servidor diz ----------------------------------------------------

struct NoSom {
	int id = 0;
	QString tipo, nome;
	double volume = 1;
	bool mudo = false;
	double nivel[2] = {0, 0};
	unsigned faltas = 0;
	QList<int> entradas;
	bool fonte() const { return tipo == "tocar" || tipo == "gerador"; }
	bool recebe() const { return tipo == "mesa" || tipo == "saida" || tipo == "gravar" || tipo == "gravador"; }
	bool sai() const { return fonte() || tipo == "mesa"; }
	QString titulo() const
	{
		if (tipo == "mesa")
			return "Mesa";
		if (tipo == "saida")
			return "Saída";
		if (tipo == "gerador")
			return "Tom " + nome.mid(4) + " Hz";
		if (tipo == "gravador")
			return "Gravando " + nome.section('/', -1);
		return nome;
	}
	QString subtitulo() const
	{
		if (tipo == "tocar")
			return "app";
		if (tipo == "gravar")
			return "app gravando";
		if (tipo == "saida")
			return "a placa";
		if (tipo == "mesa")
			return "tudo junto";
		return tipo;
	}
};

NoSom lerNo(const QString &linha)
{
	NoSom n;
	const QStringList p = linha.split(' ', Qt::SkipEmptyParts);
	if (p.size() < 3)
		return n;
	n.id = p[0].toInt();
	n.tipo = p[1];
	n.nome = p[2];
	for (const QString &x : p.mid(3)) {
		const QString k = x.section('=', 0, 0), v = x.section('=', 1);
		if (k == "volume")
			n.volume = v.toDouble();
		else if (k == "mudo")
			n.mudo = v == "1";
		else if (k == "nivel") {
			n.nivel[0] = v.section(',', 0, 0).toDouble();
			n.nivel[1] = v.section(',', 1, 1).toDouble();
		} else if (k == "faltas")
			n.faltas = v.toUInt();
		else if (k == "entradas" && v != "-")
			for (const QString &e : v.split(','))
				n.entradas << e.toInt();
	}
	return n;
}

class Servidor
{
public:
	bool vivo = false;
	QString estado; // "OK taxa=... saida=..."
	std::vector<NoSom> nos;

	void atualizar()
	{
		if (!c_.aberta() && !c_.conectar()) {
			vivo = false;
			nos.clear();
			return;
		}
		std::vector<std::string> l = c_.pedirLista("LISTAR");
		if (l.empty()) {
			c_.fechar();
			vivo = false;
			nos.clear();
			return;
		}
		vivo = true;
		nos.clear();
		for (const std::string &x : l)
			nos.push_back(lerNo(QString::fromStdString(x)));
		if (estado.isEmpty() || ++volta_ % 20 == 0)
			estado = QString::fromStdString(c_.pedir("ESTADO"));
	}

	bool pedir(const QString &p)
	{
		return c_.pedir(p.toStdString()).rfind("OK", 0) == 0;
	}

	// O id que o servidor deu (GERADOR, GRAVADOR), ou -1.
	int criar(const QString &p)
	{
		const std::string r = c_.pedir(p.toStdString());
		return r.rfind("OK ", 0) == 0 ? std::atoi(r.c_str() + 3) : -1;
	}

	QString campo(const QString &k) const
	{
		for (const QString &x : estado.split(' '))
			if (x.startsWith(k + "="))
				return x.mid(k.size() + 1);
		return {};
	}

	// A saída (o resto da linha: o nome tem espaço).
	QString saida() const
	{
		const int k = estado.indexOf("saida=");
		return k < 0 ? QString() : estado.mid(k + 6);
	}

private:
	midia::Conexao c_;
	int volta_ = 0;
};

// O pico em dB (de -60 a 0) numa fração da altura.
double fracao(double pico)
{
	if (pico <= 0.001)
		return 0;
	return std::clamp((20 * std::log10(pico) + 60) / 60, 0.0, 1.0);
}

// --- a janela ------------------------------------------------------------------

class Janela : public QWidget
{
public:
	bool grafo = false;

	Janela()
	{
		setWindowTitle("Som");
		setMinimumSize(640, 420);
		resize(920, 540);
		setMouseTracking(true);
		connect(&relogio_, &QTimer::timeout, this, [this] { atualizar(); });
		relogio_.start(60);
		atualizar();
	}

	Servidor &servidor() { return s_; }

	void atualizar()
	{
		s_.atualizar();
		// O medidor cai devagar (20 dB por segundo), como um de verdade.
		std::map<int, std::array<double, 2>> novo;
		for (const NoSom &n : s_.nos)
			for (int ch = 0; ch < 2; ch++) {
				const double f = fracao(n.nivel[ch]);
				const double antes = medidor_.count(n.id) ? medidor_[n.id][size_t(ch)] - 0.02 : 0;
				novo[n.id][size_t(ch)] = std::max(f, antes);
			}
		medidor_ = novo;
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		const Cores &c = cores_;
		p.fillRect(rect(), c.papel);
		// O alto: o nome, o que o servidor diz, e as duas vistas.
		p.setPen(c.tinta);
		p.setFont(fonte("IBM Plex Serif", 24));
		p.drawText(QRect(24, 14, 300, 36), Qt::AlignLeft | Qt::AlignVCenter, "Som");
		abas_.clear();
		int x = width() - 24;
		for (int k = 1; k >= 0; k--) {
			const QString t = k ? "Grafo" : "Mesa";
			p.setFont(fonte("IBM Plex Sans", 13));
			const int w = p.fontMetrics().horizontalAdvance(t) + 28;
			const QRect r(x - w, 18, w, 28);
			x -= w + 6;
			abas_[k] = r;
			const bool sel = grafo == bool(k);
			p.setPen(QPen(c.tinta, 1));
			p.setBrush(sel ? c.tinta : Qt::transparent);
			p.drawRect(QRectF(r).adjusted(0.5, 0.5, -0.5, -0.5));
			p.setPen(sel ? c.papel : c.tinta);
			p.drawText(r, Qt::AlignCenter, t);
		}
		// Gravar o que está tocando (um gravador do servidor, que é desta
		// janela: fechou, para).
		gravar_ = QRect();
		if (s_.vivo) {
			p.setFont(fonte("IBM Plex Sans", 13));
			const QString t = gravando_ >= 0 ? "Parar  " + tempoGravando() : "Gravar";
			const int w = p.fontMetrics().horizontalAdvance(t) + 40;
			gravar_ = QRect(x - w - 18, 18, w, 28);
			p.setPen(QPen(c.tinta, 1));
			p.setBrush(gravando_ >= 0 ? c.tinta : Qt::transparent);
			p.drawRect(QRectF(gravar_).adjusted(0.5, 0.5, -0.5, -0.5));
			p.setPen(Qt::NoPen);
			p.setBrush(gravando_ >= 0 ? c.papel : QColor(0x8a, 0x3b, 0x3b));
			p.drawEllipse(QPointF(gravar_.left() + 16, gravar_.center().y() + 0.5), 4.5, 4.5);
			p.setPen(gravando_ >= 0 ? c.papel : c.tinta);
			p.drawText(gravar_.adjusted(24, 0, 0, 0), Qt::AlignCenter, t);
		}
		p.setFont(fonte("IBM Plex Mono", 11));
		p.setPen(c.apagado);
		p.drawText(QRect(24, 50, width() - 48, 18), Qt::AlignLeft | Qt::AlignVCenter,
		           gravando_ >= 0 ? "gravando em " + arquivoGravando_ : linhaDeEstado());
		p.setPen(QPen(c.tinta, 1));
		p.drawLine(QPointF(24, 76.5), QPointF(width() - 24, 76.5));
		const QRect area(24, 92, width() - 48, height() - 116);
		if (!s_.vivo) {
			desenharSemServidor(p, area);
			return;
		}
		if (grafo)
			desenharGrafo(p, area);
		else
			desenharMesa(p, area);
	}

	// Ctrl+1: a mesa; Ctrl+2: o grafo; Ctrl+R: gravar (ou parar).
	void keyPressEvent(QKeyEvent *e) override
	{
		if (e->modifiers() & Qt::ControlModifier) {
			if (e->key() == Qt::Key_1 || e->key() == Qt::Key_2) {
				grafo = e->key() == Qt::Key_2;
				update();
				return;
			}
			if (e->key() == Qt::Key_R && s_.vivo) {
				alternarGravacao();
				return;
			}
		}
		QWidget::keyPressEvent(e);
	}

	void mousePressEvent(QMouseEvent *e) override
	{
		const QPoint pt = e->position().toPoint();
		for (auto &[k, r] : abas_)
			if (r.contains(pt)) {
				grafo = k;
				update();
				return;
			}
		if (gravar_.contains(pt)) {
			alternarGravacao();
			return;
		}
		if (!s_.vivo) {
			if (iniciar_.contains(pt))
				QProcess::startDetached("lume-midia", {});
			return;
		}
		if (e->button() != Qt::LeftButton)
			return;
		if (!grafo) {
			for (auto &[id, r] : mudos_)
				if (r.contains(pt)) {
					for (const NoSom &n : s_.nos)
						if (n.id == id)
							s_.pedir(QString("MUDO %1 %2").arg(id).arg(n.mudo ? 0 : 1));
					atualizar();
					return;
				}
			for (auto &[id, r] : trilhos_)
				if (r.adjusted(-10, -8, 10, 8).contains(pt)) {
					arrastando_ = id;
					mudarVolume(pt);
					return;
				}
		} else {
			for (auto &[id, pr] : portasSaida_)
				if (QLineF(pr, pt).length() < 10) {
					ligando_ = id;
					ponteiro_ = pt;
					return;
				}
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override
	{
		const QPoint pt = e->position().toPoint();
		if (arrastando_ >= 0)
			mudarVolume(pt);
		if (ligando_ >= 0) {
			ponteiro_ = pt;
			update();
		}
	}

	void mouseReleaseEvent(QMouseEvent *e) override
	{
		if (ligando_ >= 0) {
			const QPoint pt = e->position().toPoint();
			for (auto &[id, r] : caixas_)
				if (r.contains(pt) && id != ligando_) {
					s_.pedir(QString("LIGAR %1 %2").arg(ligando_).arg(id));
					break;
				}
			ligando_ = -1;
			atualizar();
		}
		arrastando_ = -1;
	}

	void mouseDoubleClickEvent(QMouseEvent *e) override
	{
		// Dois cliques no fader: volta a 100%.
		const QPoint pt = e->position().toPoint();
		if (!grafo)
			for (auto &[id, r] : trilhos_)
				if (r.adjusted(-10, -8, 10, 8).contains(pt)) {
					s_.pedir(QString("VOLUME %1 1").arg(id));
					atualizar();
				}
	}

	void contextMenuEvent(QContextMenuEvent *e) override
	{
		if (!s_.vivo || !grafo)
			return;
		const QPointF pt = e->pos();
		QMenu m(this);
		// Uma ligação perto do ponteiro: desligar.
		for (const auto &l : ligacoes_)
			if (perto(l.caminho, pt)) {
				m.addAction(QString("Desligar %1 de %2").arg(l.de, l.para), this, [this, l] {
					s_.pedir(QString("DESLIGAR %1 %2").arg(l.a).arg(l.b));
					atualizar();
				});
				m.exec(e->globalPos());
				return;
			}
		for (auto &[id, r] : caixas_)
			if (r.contains(pt.toPoint())) {
				const NoSom *n = nullptr;
				for (const NoSom &x : s_.nos)
					if (x.id == id)
						n = &x;
				if (!n)
					return;
				const int idn = n->id;
				const bool mudo = n->mudo;
				m.addAction(mudo ? "Com som" : "Mudo", this, [this, idn, mudo] {
					s_.pedir(QString("MUDO %1 %2").arg(idn).arg(mudo ? 0 : 1));
					atualizar();
				});
				m.addAction("Volume 100%", this, [this, idn] {
					s_.pedir(QString("VOLUME %1 1").arg(idn));
					atualizar();
				});
				if (n->tipo == "gerador" || n->tipo == "gravador") {
					m.addSeparator();
					m.addAction("Tirar", this, [this, idn] {
						s_.pedir(QString("REMOVER %1").arg(idn));
						atualizar();
					});
				}
				m.addSeparator();
				m.addAction("Um tom de 440 Hz", this, [this] {
					s_.pedir("GERADOR 440 0.2");
					atualizar();
				});
				m.exec(e->globalPos());
				return;
			}
		m.addAction("Um tom de 440 Hz", this, [this] {
			s_.pedir("GERADOR 440 0.2");
			atualizar();
		});
		m.exec(e->globalPos());
	}

public:
	// Começa (num .wav novo na pasta Música) ou para de gravar a mesa.
	void alternarGravacao()
	{
		if (gravando_ >= 0) {
			s_.pedir(QString("REMOVER %1").arg(gravando_));
			gravando_ = -1;
			atualizar();
			return;
		}
		QString pasta = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
		if (pasta.isEmpty())
			pasta = QDir::homePath();
		QDir().mkpath(pasta);
		arquivoGravando_ = pasta + "/Gravação " + QDateTime::currentDateTime().toString("yyyy-MM-dd HH.mm.ss") + ".wav";
		// (O protocolo separa por espaço: o servidor recebe o caminho sem eles.)
		arquivoGravando_.replace(' ', "_");
		gravando_ = s_.criar("GRAVADOR " + arquivoGravando_);
		inicioGravando_ = QDateTime::currentMSecsSinceEpoch();
		atualizar();
	}

	QString arquivoGravando() const { return gravando_ >= 0 ? arquivoGravando_ : QString(); }

private:
	QString tempoGravando() const
	{
		const qint64 s = (QDateTime::currentMSecsSinceEpoch() - inicioGravando_) / 1000;
		return QString("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QChar('0'));
	}

	struct Ligacao {
		int a, b;
		QString de, para;
		QPainterPath caminho;
	};

	static bool perto(const QPainterPath &c, const QPointF &p)
	{
		for (double t = 0; t <= 1.0; t += 0.02)
			if (QLineF(c.pointAtPercent(t), p).length() < 7)
				return true;
		return false;
	}

	QString linhaDeEstado() const
	{
		if (!s_.vivo)
			return "o servidor de mídia não está rodando";
		const double per = s_.campo("periodo_ms").toDouble(), atraso = s_.campo("atraso_ms").toDouble();
		QString saida = s_.saida();
		if (saida.startsWith("oss "))
			saida = "a placa (" + saida.mid(4) + ")";
		return QString("%1  ·  período %2 ms  ·  a placa guarda %3 ms  ·  %4")
		    .arg(saida, QLocale(QLocale::Portuguese, QLocale::Brazil).toString(per, 'f', 2),
		         QLocale(QLocale::Portuguese, QLocale::Brazil).toString(atraso, 'f', 2),
		         s_.campo("rt") == "sim" ? "tempo real" : "sem tempo real");
	}

	void desenharSemServidor(QPainter &p, const QRect &a)
	{
		const Cores &c = cores_;
		p.setPen(c.apagado);
		p.setFont(fonte("IBM Plex Sans", 14));
		p.drawText(QRect(a.left(), a.center().y() - 50, a.width(), 30), Qt::AlignCenter,
		           "O servidor de mídia (lume-midia) não está rodando.");
		p.setFont(fonte("IBM Plex Sans", 13));
		const QString t = "Iniciar";
		const int w = p.fontMetrics().horizontalAdvance(t) + 40;
		iniciar_ = QRect(a.center().x() - w / 2, a.center().y(), w, 32);
		p.setPen(QPen(c.tinta, 1));
		p.setBrush(Qt::NoBrush);
		p.drawRect(QRectF(iniciar_).adjusted(0.5, 0.5, -0.5, -0.5));
		p.setPen(c.tinta);
		p.drawText(iniciar_, Qt::AlignCenter, t);
	}

	// --- a mesa: uma faixa por fonte, e a mesa à direita ---

	void desenharMesa(QPainter &p, const QRect &a)
	{
		const Cores &c = cores_;
		trilhos_.clear();
		mudos_.clear();
		std::vector<const NoSom *> faixas;
		const NoSom *mesa = nullptr;
		for (const NoSom &n : s_.nos) {
			if (n.fonte())
				faixas.push_back(&n);
			if (n.tipo == "mesa")
				mesa = &n;
		}
		const int w = 104;
		int x = a.left();
		if (faixas.empty()) {
			p.setPen(c.apagado);
			p.setFont(fonte("IBM Plex Sans", 13));
			p.drawText(QRect(a.left(), a.top(), a.width() - w - 40, a.height()), Qt::AlignCenter | Qt::TextWordWrap,
			           "Nenhum app tocando agora.\nO que tocar pelo servidor de mídia aparece aqui, com o seu volume.");
		}
		for (const NoSom *n : faixas) {
			if (x + w > a.right() - w - 24)
				break;
			faixa(p, *n, QRect(x, a.top(), w - 8, a.height()));
			x += w;
		}
		if (mesa) {
			const QRect r(a.right() - w + 8, a.top(), w - 8, a.height());
			p.setPen(QPen(c.tinta, 1));
			p.drawLine(QPointF(r.left() - 12.5, a.top()), QPointF(r.left() - 12.5, a.bottom()));
			faixa(p, *mesa, r);
		}
	}

	void faixa(QPainter &p, const NoSom &n, const QRect &r)
	{
		const Cores &c = cores_;
		p.setPen(Qt::NoPen);
		p.setBrush(c.cartao);
		p.drawRect(r);
		p.setPen(c.tinta);
		p.setFont(fonte("IBM Plex Sans", 12, n.tipo == "mesa"));
		p.drawText(QRect(r.left() + 8, r.top() + 8, r.width() - 16, 18), Qt::AlignLeft | Qt::AlignVCenter,
		           p.fontMetrics().elidedText(n.titulo(), Qt::ElideRight, r.width() - 16));
		p.setFont(fonte("IBM Plex Mono", 10));
		p.setPen(c.apagado);
		p.drawText(QRect(r.left() + 8, r.top() + 26, r.width() - 16, 14), Qt::AlignLeft | Qt::AlignVCenter,
		           n.subtitulo() + (n.faltas ? QString(" · %1 faltas").arg(n.faltas) : QString()));
		// O medidor (dois canais) e o fader.
		const int topo = r.top() + 52, base = r.bottom() - 74;
		const auto m = medidor_.count(n.id) ? medidor_.at(n.id) : std::array<double, 2>{0, 0};
		for (int ch = 0; ch < 2; ch++) {
			const QRectF b(r.left() + 14 + ch * 9, topo, 6, base - topo);
			p.setPen(Qt::NoPen);
			p.setBrush(c.fio);
			p.drawRect(b);
			const double h = b.height() * m[size_t(ch)];
			p.setBrush(n.mudo ? c.apagado : c.tinta);
			p.drawRect(QRectF(b.left(), b.bottom() - h, b.width(), h));
		}
		// As marcas: 0, -12, -24, -48 dB.
		p.setFont(fonte("IBM Plex Mono", 9));
		p.setPen(c.apagado);
		for (int db : {0, -12, -24, -48}) {
			const double y = base - (base - topo) * (db + 60) / 60.0;
			p.drawText(QRectF(r.left() + 32, y - 6, 24, 12), Qt::AlignLeft | Qt::AlignVCenter, QString::number(db));
		}
		const QRect trilho(r.right() - 30, topo, 4, base - topo);
		trilhos_[n.id] = trilho;
		p.setPen(Qt::NoPen);
		p.setBrush(c.fio);
		p.drawRect(trilho);
		// 0 a 200% (100% no meio).
		const double y = trilho.bottom() - trilho.height() * std::clamp(n.volume / 2.0, 0.0, 1.0);
		p.setBrush(c.tinta);
		p.drawRect(QRectF(trilho.center().x() - 12, y - 5, 24, 10));
		p.setPen(QPen(c.papel, 1));
		p.drawLine(QPointF(trilho.center().x() - 8, y), QPointF(trilho.center().x() + 8, y));
		p.setFont(fonte("IBM Plex Mono", 11));
		p.setPen(c.tinta);
		p.drawText(QRect(r.left(), base + 10, r.width(), 18), Qt::AlignCenter, QString("%1%").arg(qRound(n.volume * 100)));
		const QRect mu(r.left() + 12, r.bottom() - 40, r.width() - 24, 28);
		mudos_[n.id] = mu;
		p.setPen(QPen(c.tinta, 1));
		p.setBrush(n.mudo ? c.tinta : Qt::transparent);
		p.drawRect(QRectF(mu).adjusted(0.5, 0.5, -0.5, -0.5));
		p.setPen(n.mudo ? c.papel : c.tinta);
		p.setFont(fonte("IBM Plex Sans", 12));
		p.drawText(mu, Qt::AlignCenter, "Mudo");
	}

	void mudarVolume(const QPoint &pt)
	{
		if (!trilhos_.count(arrastando_))
			return;
		const QRect t = trilhos_[arrastando_];
		double v = 2.0 * (t.bottom() - pt.y()) / double(t.height());
		v = std::clamp(v, 0.0, 2.0);
		if (std::fabs(v - 1.0) < 0.04)
			v = 1.0; // (o 100% "pega")
		s_.pedir(QString("VOLUME %1 %2").arg(arrastando_).arg(v, 0, 'f', 3));
		atualizar();
	}

	// --- o grafo: fontes à esquerda, a mesa no meio, quem recebe à direita ---

	void desenharGrafo(QPainter &p, const QRect &a)
	{
		const Cores &c = cores_;
		caixas_.clear();
		portasSaida_.clear();
		std::map<int, QPointF> entrada;
		ligacoes_.clear();
		std::vector<const NoSom *> col[3];
		for (const NoSom &n : s_.nos)
			col[n.fonte() ? 0 : n.tipo == "mesa" ? 1 : 2].push_back(&n);
		const int cw = 190, ch = 58;
		for (int k = 0; k < 3; k++) {
			const int x = a.left() + int((a.width() - cw) * (k / 2.0));
			const int total = int(col[k].size()) * (ch + 18) - 18;
			int y = a.top() + std::max(0, (a.height() - total) / 2);
			for (const NoSom *n : col[k]) {
				const QRect r(x, y, cw, ch);
				caixas_[n->id] = r;
				if (n->sai())
					portasSaida_[n->id] = QPointF(r.right() + 1, r.center().y() + 0.5);
				if (n->recebe())
					entrada[n->id] = QPointF(r.left(), r.center().y() + 0.5);
				y += ch + 18;
			}
		}
		// As ligações, antes das caixas.
		std::map<int, QString> titulo;
		for (const NoSom &n : s_.nos)
			titulo[n.id] = n.titulo();
		for (const NoSom &n : s_.nos)
			for (int e : n.entradas) {
				if (!portasSaida_.count(e) || !entrada.count(n.id))
					continue;
				const QPointF a0 = portasSaida_[e], b0 = entrada[n.id];
				QPainterPath cam(a0);
				const double dx = std::max(40.0, (b0.x() - a0.x()) / 2);
				cam.cubicTo(a0 + QPointF(dx, 0), b0 - QPointF(dx, 0), b0);
				ligacoes_.push_back({e, n.id, titulo[e], titulo[n.id], cam});
				p.setPen(QPen(c.tinta, 1.4));
				p.setBrush(Qt::NoBrush);
				p.drawPath(cam);
			}
		if (ligando_ >= 0 && portasSaida_.count(ligando_)) {
			p.setPen(QPen(c.acento, 1.4, Qt::DashLine));
			p.drawLine(portasSaida_[ligando_], ponteiro_);
		}
		for (const NoSom &n : s_.nos) {
			if (!caixas_.count(n.id))
				continue;
			const QRect r = caixas_[n.id];
			p.setPen(QPen(c.tinta, 1));
			p.setBrush(n.tipo == "mesa" ? c.tinta : c.cartao);
			p.drawRect(QRectF(r).adjusted(0.5, 0.5, -0.5, -0.5));
			const QColor t = n.tipo == "mesa" ? c.papel : c.tinta;
			p.setPen(t);
			p.setFont(fonte("IBM Plex Sans", 12, true));
			p.drawText(QRect(r.left() + 12, r.top() + 8, r.width() - 40, 18), Qt::AlignLeft | Qt::AlignVCenter,
			           p.fontMetrics().elidedText(n.titulo(), Qt::ElideRight, r.width() - 40));
			p.setFont(fonte("IBM Plex Mono", 10));
			p.setPen(n.tipo == "mesa" ? c.fio : c.apagado);
			p.drawText(QRect(r.left() + 12, r.top() + 28, r.width() - 24, 14), Qt::AlignLeft | Qt::AlignVCenter,
			           QString("#%1 · %2%3%4").arg(n.id).arg(n.subtitulo()).arg(n.mudo ? " · mudo" : "")
			               .arg(n.volume != 1 ? QString(" · %1%").arg(qRound(n.volume * 100)) : QString()));
			// O nível, num risco embaixo.
			const double f = std::max(medidor_.count(n.id) ? medidor_[n.id][0] : 0.0, medidor_.count(n.id) ? medidor_[n.id][1] : 0.0);
			p.setPen(Qt::NoPen);
			p.setBrush(n.tipo == "mesa" ? c.papel : c.tinta);
			p.drawRect(QRectF(r.left() + 12, r.bottom() - 9, (r.width() - 24) * f, 3));
			p.setPen(QPen(c.tinta, 1.2));
			p.setBrush(c.papel);
			if (portasSaida_.count(n.id))
				p.drawEllipse(portasSaida_[n.id], 5, 5);
			if (entrada.count(n.id))
				p.drawEllipse(entrada[n.id], 5, 5);
		}
		p.setFont(fonte("IBM Plex Sans", 11));
		p.setPen(c.apagado);
		p.drawText(QRect(a.left(), a.bottom() - 16, a.width(), 16), Qt::AlignLeft | Qt::AlignVCenter,
		           "Arraste da saída de um nó (o círculo à direita) até outro para ligar; botão direito numa ligação para desligar.");
	}

	Servidor s_;
	QTimer relogio_;
	std::map<int, std::array<double, 2>> medidor_;
	std::map<int, QRect> abas_, trilhos_, mudos_, caixas_;
	std::map<int, QPointF> portasSaida_;
	std::vector<Ligacao> ligacoes_;
	QRect iniciar_, gravar_;
	int gravando_ = -1;
	QString arquivoGravando_;
	qint64 inicioGravando_ = 0;
	int arrastando_ = -1, ligando_ = -1;
	QPoint ponteiro_;
};

int uso()
{
	fputs("uso: lume-som\n"
	      "     lume-som --resumo\n"
	      "     lume-som --foto SAIDA.png [--grafo]\n"
	      "     lume-som --gravar SEGUNDOS   (o botão Gravar: um .wav na pasta Música)\n",
	      stderr);
	return 2;
}

} // namespace

int main(int argc, char **argv)
{
	const QByteArray a1 = argc > 1 ? QByteArray(argv[1]) : QByteArray();
	if ((a1 == "--resumo" || a1 == "--foto") && qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
		qputenv("QT_QPA_PLATFORM", "offscreen");
	QApplication app(argc, argv);
	app.setApplicationName("lume-som");
	app.setDesktopFileName("lume-som");
	aparencia(app);
	const QStringList a = app.arguments();
	if (a.size() == 2 && a[1] == "--resumo") {
		Servidor s;
		s.atualizar();
		if (!s.vivo) {
			printf("sem o servidor\n");
			return 1;
		}
		for (const NoSom &n : s.nos)
			printf("%d %s \"%s\" %d%%%s%s\n", n.id, qPrintable(n.tipo), qPrintable(n.titulo()), qRound(n.volume * 100),
			       n.mudo ? " mudo" : "", n.nivel[0] > 0.001 || n.nivel[1] > 0.001 ? " tocando" : "");
		return 0;
	}
	// Grava S segundos pelo botão da janela (os testes) e diz o arquivo.
	if (a.size() == 3 && a[1] == "--gravar") {
		Janela j;
		j.alternarGravacao();
		const QString arq = j.arquivoGravando();
		if (arq.isEmpty()) {
			printf("sem o servidor\n");
			return 1;
		}
		QTimer::singleShot(int(a[2].toDouble() * 1000), &app, [&] {
			j.alternarGravacao();
			app.quit();
		});
		app.exec();
		printf("%s\n", qPrintable(arq));
		return 0;
	}
	if (a.size() >= 3 && a[1] == "--foto") {
		Janela j;
		j.grafo = a.size() >= 4 && a[3] == "--grafo";
		j.resize(920, 540);
		j.atualizar();
		j.atualizar();
		return j.grab().save(a[2]) ? 0 : 1;
	}
	if (a.size() > 1)
		return uso();
	Janela j;
	j.show();
	return app.exec();
}
