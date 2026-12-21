// SPDX-License-Identifier: BSD-2-Clause
//
// O rádio LoRa do Recado (a fase 3): mandar longe, sem internet nem rede.
//
// Um rádio LoRa de 915 MHz (a faixa sem licença no Brasil e nas Américas)
// ligado pela USB como uma porta serial (/dev/cuaU0), no modo transparente:
// o que se escreve nele vai pelo ar, e o que outro rádio na mesma
// frequência manda sai nele. É o modo dos módulos Ebyte (E22-900T22U,
// E220, E32) e de outros com firmware de "serial transparente".
//
// Pelo ar vão os mesmos envelopes do Recado (já selados para o destino:
// quem ouve o rádio não lê nada), em pedaços, e o "recebi" do destino,
// assinado por ele (ninguém cala uma entrega fingindo ser o destino):
//
//   quadro  = SLIP("Lr" | versão (1) | tipo (1) | ... | CRC-16)
//   pedaço  = tipo 'P' | envelope (8, o começo do id) | índice (1) | total (1) | bytes
//   recebi  = tipo 'A' | envelope (16) | Ed25519("lume-recado lora recebi" | envelope)
//
// O rádio é lento (uns 2,4 kbit/s no ar, o padrão do E22) e o ar é de
// todos: só envelopes pequenos (textos, os ✓✓, os grupos; nada de
// arquivos), um quadro por vez, no ritmo do rádio, e no máximo uma fração
// do tempo no ar (10%, por padrão). Quem não recebeu o "recebi" manda de
// novo, mais tarde.

#pragma once

#include <QByteArray>
#include <QList>
#include <QMap>
#include <QSet>
#include <QString>

#include <cerrno>
#include <cstring>

#include <fcntl.h>
#include <termios.h>
#include <unistd.h>

namespace lora {

constexpr int CARGA = 160;          // bytes de envelope por pedaço
constexpr int MAX_ENVELOPE = 2560;  // o maior envelope que vai pelo rádio (16 pedaços)
constexpr char TIPO_PEDACO = 'P';
constexpr char TIPO_RECEBI = 'A';
constexpr uint8_t SLIP_FIM = 0xc0, SLIP_ESC = 0xdb, SLIP_ESC_FIM = 0xdc, SLIP_ESC_ESC = 0xdd;

inline uint16_t crc16(const QByteArray &d)
{
	// CRC-16/CCITT-FALSE.
	uint16_t c = 0xffff;
	for (char ch : d) {
		c ^= uint16_t(uint8_t(ch)) << 8;
		for (int i = 0; i < 8; i++)
			c = (c & 0x8000) ? uint16_t((c << 1) ^ 0x1021) : uint16_t(c << 1);
	}
	return c;
}

inline QByteArray slip(const QByteArray &d)
{
	QByteArray s;
	s.reserve(d.size() + 8);
	s += char(SLIP_FIM); // limpa o que sobrou de um quadro quebrado do outro lado
	for (char ch : d) {
		const uint8_t b = uint8_t(ch);
		if (b == SLIP_FIM)
			s += char(SLIP_ESC), s += char(SLIP_ESC_FIM);
		else if (b == SLIP_ESC)
			s += char(SLIP_ESC), s += char(SLIP_ESC_ESC);
		else
			s += ch;
	}
	s += char(SLIP_FIM);
	return s;
}

// Um quadro (antes do SLIP): o cabeçalho, os dados e o CRC.
inline QByteArray quadro(char tipo, const QByteArray &dados)
{
	QByteArray q = QByteArray("Lr") + char(1) + tipo + dados;
	const uint16_t c = crc16(q);
	q += char(c >> 8);
	q += char(c & 0xff);
	return q;
}

// Os pedaços de um envelope, já em quadros prontos para o rádio.
inline QList<QByteArray> pedacos(const QByteArray &env, const QByteArray &idEnvelope)
{
	QList<QByteArray> l;
	const int total = (int(env.size()) + CARGA - 1) / CARGA;
	if (total < 1 || total > 255 || env.size() > MAX_ENVELOPE)
		return l;
	for (int i = 0; i < total; i++)
		l.append(slip(quadro(TIPO_PEDACO, idEnvelope.left(8) + char(i) + char(total) + env.mid(i * CARGA, CARGA))));
	return l;
}

// O que chega do rádio: os bytes viram quadros (SLIP), conferidos pelo CRC.
class Leitor
{
public:
	// Devolve os quadros completos e bons (sem o CRC).
	QList<QByteArray> dar(const QByteArray &bytes)
	{
		QList<QByteArray> r;
		for (char ch : bytes) {
			const uint8_t b = uint8_t(ch);
			if (b == SLIP_FIM) {
				if (atual_.size() >= 6 && !estragou_) {
					const QByteArray corpo = atual_.left(atual_.size() - 2);
					const uint16_t c = uint16_t((uint8_t(atual_[atual_.size() - 2]) << 8) | uint8_t(atual_.back()));
					if (crc16(corpo) == c && corpo.startsWith("Lr") && corpo[2] == 1)
						r.append(corpo);
					else
						ruins++;
				}
				atual_.clear();
				esc_ = estragou_ = false;
				continue;
			}
			if (esc_) {
				esc_ = false;
				if (b == SLIP_ESC_FIM)
					atual_ += char(SLIP_FIM);
				else if (b == SLIP_ESC_ESC)
					atual_ += char(SLIP_ESC);
				else
					estragou_ = true;
				continue;
			}
			if (b == SLIP_ESC) {
				esc_ = true;
				continue;
			}
			atual_ += ch;
			if (atual_.size() > 1024)
				estragou_ = true, atual_.clear();
		}
		return r;
	}
	int ruins = 0;

private:
	QByteArray atual_;
	bool esc_ = false, estragou_ = false;
};

// Os envelopes chegando em pedaços (no máximo 32 de uma vez, cada um por
// até 10 minutos).
class Montador
{
public:
	// Um pedaço; se o envelope ficou completo, devolve-o.
	QByteArray dar(const QByteArray &q, qint64 agoraS)
	{
		// q = "Lr" 1 'P' | id (8) | índice | total | bytes
		if (q.size() < 4 + 8 + 2 + 1)
			return {};
		const QByteArray id = q.mid(4, 8);
		const int i = uint8_t(q[12]), total = uint8_t(q[13]);
		if (total < 1 || i >= total || total * CARGA > MAX_ENVELOPE + CARGA)
			return {};
		for (auto it = m_.begin(); it != m_.end();)
			it = agoraS - it->desde > 600 ? m_.erase(it) : std::next(it);
		if (!m_.contains(id) && m_.size() >= 32)
			m_.erase(m_.begin());
		Parcial &p = m_[id];
		if (p.total == 0) {
			p.total = total;
			p.desde = agoraS;
		}
		if (p.total != total)
			return {};
		p.partes[i] = q.mid(14);
		if (p.partes.size() < total)
			return {};
		QByteArray env;
		for (int k = 0; k < total; k++)
			env += p.partes.value(k);
		m_.remove(id);
		return env;
	}

private:
	struct Parcial {
		int total = 0;
		qint64 desde = 0;
		QMap<int, QByteArray> partes;
	};
	QMap<QByteArray, Parcial> m_;
};

// A porta serial do rádio: crua (sem eco, sem controle de fluxo), sem
// bloquear. -1 se não abriu (o erro em "erro").
inline int abrirSerial(const QString &dispositivo, int velocidade, QString *erro)
{
	const int fd = open(dispositivo.toLocal8Bit().constData(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) {
		const int e = errno;
		*erro = dispositivo + ": " + QString::fromLocal8Bit(strerror(e));
		if (e == EACCES)
			*erro += " (para usar o rádio, a pessoa precisa estar no grupo dialer: "
				 "doas pw groupmod dialer -m " + qEnvironmentVariable("USER") + ", e sair e entrar de novo)";
		return -1;
	}
	termios t;
	if (tcgetattr(fd, &t) == 0) {
		cfmakeraw(&t);
		t.c_cflag |= CLOCAL | CREAD;
		t.c_cflag &= ~tcflag_t(CRTSCTS);
		speed_t v = B9600;
		switch (velocidade) {
		case 1200: v = B1200; break;
		case 2400: v = B2400; break;
		case 4800: v = B4800; break;
		case 19200: v = B19200; break;
		case 38400: v = B38400; break;
		case 57600: v = B57600; break;
		case 115200: v = B115200; break;
		default: break;
		}
		cfsetispeed(&t, v);
		cfsetospeed(&t, v);
		t.c_cc[VMIN] = 1; // (sem dados: EAGAIN; 0 só quando o rádio sai)
		t.c_cc[VTIME] = 0;
		tcsetattr(fd, TCSANOW, &t); // (um pty dos testes aceita e ignora)
	}
	return fd;
}

// O tempo no ar de N bytes (ms), na taxa do rádio (bit/s), mais uns 60 ms
// do preâmbulo e da troca de rádio.
inline int tempoNoAr(int bytes, int taxa)
{
	return 60 + int(qint64(bytes) * 8 * 1000 / qMax(taxa, 100));
}

} // namespace lora
