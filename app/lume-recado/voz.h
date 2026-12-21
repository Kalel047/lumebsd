// SPDX-License-Identifier: BSD-2-Clause
//
// As chamadas de voz do Recado, na rede local (a fase 3).
//
// A conversa sobre a chamada (chamar, atender, recusar, desligar) vai pelo
// canal do Recado (autenticado e cifrado, o mesmo das mensagens); o som vai
// por UDP, direto entre as duas máquinas:
//
//   pacote = "LV1" | chamada (4) | sequência (4)
//            | ChaCha20-Poly1305(chave do sentido, nonce = 0000 | sequência,
//                                aad = os 11 primeiros bytes) do quadro
//   chaves = HKDF-SHA256(a do chamador (32) | a de quem atende (32),
//                        sal = a chamada (16), info = "lume-recado voz 1"):
//            chamador -> atende, atende -> chamador
//
// As duas chaves aleatórias vão pelo canal: só as duas pontas as conhecem.
//
// O som: 16 kHz, mono, em quadros de 20 ms (320 amostras), no IMA ADPCM
// (4 bits por amostra: 64 kbit/s), cada quadro com o próprio começo (o
// preditor e o passo): um pacote perdido não estraga os seguintes. Do
// outro lado, um colchão de 60 ms (a ordem e o atraso da rede), e um
// pacote que falta é coberto pelo anterior, mais baixo.
//
// A entrada: o microfone pelo OSS (/dev/dsp); a saída: o servidor de mídia
// (lume-midia, onde a mesa de som a vê), ou o OSS direto. Nos testes, a
// entrada e a saída são arquivos .wav, no ritmo do relógio.
//
// Sem Qt nem moc na thread do som: C++17, POSIX e a libcrypto (pelo
// ../comum/recado.h).

#pragma once

#include "../comum/midia.h"
#include "../comum/recado.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#if __has_include(<sys/soundcard.h>)
#include <sys/soundcard.h>
#else
#include <linux/soundcard.h>
#endif

namespace voz {

constexpr int TAXA = 16000;
constexpr int QUADRO = 320;                       // 20 ms
constexpr int BYTES_ADPCM = 3 + QUADRO / 2;       // preditor (2), passo (1), as amostras
constexpr int CABECALHO = 11;                     // "LV1" | chamada | sequência
constexpr int PACOTE = CABECALHO + BYTES_ADPCM + recado::ETIQUETA;
constexpr int COLCHAO = 3;                        // quadros antes de começar a tocar (60 ms)
constexpr int MAX_COLCHAO = 12;                   // passou disto (240 ms): descarta os velhos

// --- o IMA ADPCM --------------------------------------------------------------

const int PASSOS[89] = {7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50,
			55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279,
			307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282,
			1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
			5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818,
			18500, 20350, 22385, 24623, 27086, 29794, 32767};
const int INDICES[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

struct Adpcm {
	int preditor = 0, indice = 0;

	int decodificarUm(int n)
	{
		const int passo = PASSOS[indice];
		int dif = passo >> 3;
		if (n & 4)
			dif += passo;
		if (n & 2)
			dif += passo >> 1;
		if (n & 1)
			dif += passo >> 2;
		preditor += (n & 8) ? -dif : dif;
		preditor = std::clamp(preditor, -32768, 32767);
		indice = std::clamp(indice + INDICES[n], 0, 88);
		return preditor;
	}

	int codificarUm(int amostra)
	{
		const int passo = PASSOS[indice];
		int dif = amostra - preditor, n = 0;
		if (dif < 0) {
			n = 8;
			dif = -dif;
		}
		int p = passo;
		if (dif >= p) {
			n |= 4;
			dif -= p;
		}
		p >>= 1;
		if (dif >= p) {
			n |= 2;
			dif -= p;
		}
		p >>= 1;
		if (dif >= p)
			n |= 1;
		decodificarUm(n); // o codificador acompanha o decodificador
		return n;
	}
};

// Um quadro (QUADRO amostras) em BYTES_ADPCM bytes; o estado vai no começo.
inline void codificar(Adpcm &e, const int16_t *x, uint8_t *saida)
{
	saida[0] = uint8_t(e.preditor & 0xff);
	saida[1] = uint8_t((e.preditor >> 8) & 0xff);
	saida[2] = uint8_t(e.indice);
	for (int i = 0; i < QUADRO; i += 2) {
		const int a = e.codificarUm(x[i]), b = e.codificarUm(x[i + 1]);
		saida[3 + i / 2] = uint8_t(a | (b << 4));
	}
}

inline bool decodificar(const uint8_t *q, int16_t *y)
{
	Adpcm d;
	d.preditor = int16_t(uint16_t(q[0] | (q[1] << 8)));
	d.indice = q[2];
	if (d.indice > 88)
		return false;
	for (int i = 0; i < QUADRO; i += 2) {
		y[i] = int16_t(d.decodificarUm(q[3 + i / 2] & 0x0f));
		y[i + 1] = int16_t(d.decodificarUm(q[3 + i / 2] >> 4));
	}
	return true;
}

// --- o relógio ---------------------------------------------------------------

inline int64_t agoraNs()
{
	timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return int64_t(t.tv_sec) * 1000000000 + t.tv_nsec;
}

// --- a entrada e a saída do som -------------------------------------------

class Entrada
{
public:
	virtual ~Entrada() = default;
	// Sem esperar: um quadro inteiro, se já houver.
	virtual bool quadro(int16_t *x) = 0;
};

class Saida
{
public:
	virtual ~Saida() = default;
	virtual void quadro(const int16_t *x) = 0;
};

// O microfone pelo OSS, a 16 kHz mono (o FreeBSD converte da placa).
class EntradaOss : public Entrada
{
public:
	explicit EntradaOss(const std::string &dev)
	{
		fd_ = open(dev.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd_ < 0)
			return;
		int f = AFMT_S16_LE, c = 1, t = TAXA;
		// Fragmentos de 2^9 = 512 bytes (16 ms): a leitura sai logo.
		int frag = (16 << 16) | 9;
		ioctl(fd_, SNDCTL_DSP_SETFRAGMENT, &frag);
		if (ioctl(fd_, SNDCTL_DSP_SETFMT, &f) < 0 || f != AFMT_S16_LE || ioctl(fd_, SNDCTL_DSP_CHANNELS, &c) < 0 ||
		    c != 1 || ioctl(fd_, SNDCTL_DSP_SPEED, &t) < 0) {
			close(fd_);
			fd_ = -1;
			return;
		}
		taxa_ = t;
		// O OSS só começa a gravar depois do primeiro read.
		int16_t lixo[64];
		(void)!read(fd_, lixo, sizeof lixo);
	}
	~EntradaOss() override
	{
		if (fd_ >= 0)
			close(fd_);
	}
	bool aberta() const { return fd_ >= 0; }

	bool quadro(int16_t *x) override
	{
		int16_t b[2048];
		for (;;) {
			const ssize_t n = read(fd_, b, sizeof b);
			if (n <= 0)
				break;
			// (Se a placa não deu 16 kHz, uma conversão simples.)
			const int m = int(n / 2);
			if (taxa_ == TAXA) {
				buf_.insert(buf_.end(), b, b + m);
			} else {
				for (int i = 0; i < m; i++) {
					pos_ += double(TAXA) / taxa_;
					while (pos_ >= 1) {
						buf_.push_back(b[i]);
						pos_ -= 1;
					}
				}
			}
		}
		if (int(buf_.size()) < QUADRO)
			return false;
		std::copy(buf_.begin(), buf_.begin() + QUADRO, x);
		buf_.erase(buf_.begin(), buf_.begin() + QUADRO);
		// Atrasou demais (a thread parou): fica com o mais novo.
		if (buf_.size() > size_t(QUADRO) * 10)
			buf_.erase(buf_.begin(), buf_.end() - QUADRO);
		return true;
	}

private:
	int fd_ = -1, taxa_ = TAXA;
	double pos_ = 0;
	std::vector<int16_t> buf_;
};

// Um .wav (16 bits, mono ou estéreo, qualquer taxa: vira 16 kHz mono), no
// ritmo do relógio; depois do fim, silêncio.
class EntradaArquivo : public Entrada
{
public:
	explicit EntradaArquivo(const std::string &arq)
	{
		FILE *f = fopen(arq.c_str(), "rb");
		if (!f)
			return;
		std::vector<uint8_t> d;
		uint8_t b[65536];
		size_t n;
		while ((n = fread(b, 1, sizeof b, f)) > 0)
			d.insert(d.end(), b, b + n);
		fclose(f);
		int canais = 1, taxa = TAXA;
		size_t p = 12;
		while (p + 8 <= d.size()) {
			const uint32_t t = d[p + 4] | (d[p + 5] << 8) | (d[p + 6] << 16) | (uint32_t(d[p + 7]) << 24);
			if (!memcmp(&d[p], "fmt ", 4) && p + 24 <= d.size()) {
				canais = d[p + 10] | (d[p + 11] << 8);
				taxa = int(d[p + 12] | (d[p + 13] << 8) | (d[p + 14] << 16) | (uint32_t(d[p + 15]) << 24));
			} else if (!memcmp(&d[p], "data", 4)) {
				const size_t fim = std::min(d.size(), p + 8 + t);
				std::vector<int16_t> s;
				for (size_t i = p + 8; i + 1 < fim; i += 2)
					s.push_back(int16_t(d[i] | (d[i + 1] << 8)));
				double pos = 0;
				for (size_t i = 0; i + size_t(canais) <= s.size(); i += size_t(canais)) {
					pos += double(TAXA) / taxa;
					while (pos >= 1) {
						amostras_.push_back(s[i]);
						pos -= 1;
					}
				}
				break;
			}
			p += 8 + t + (t & 1);
		}
		ok_ = true;
	}
	bool aberta() const { return ok_; }

	bool quadro(int16_t *x) override
	{
		const int64_t t = agoraNs();
		if (!inicio_)
			inicio_ = t;
		// Quantos quadros já deviam ter saído.
		if ((t - inicio_) / 20000000 < lidos_)
			return false;
		for (int i = 0; i < QUADRO; i++) {
			const size_t k = size_t(lidos_) * QUADRO + size_t(i);
			x[i] = k < amostras_.size() ? amostras_[k] : 0;
		}
		lidos_++;
		return true;
	}

private:
	bool ok_ = false;
	std::vector<int16_t> amostras_;
	int64_t inicio_ = 0, lidos_ = 0;
};

class EntradaSilencio : public Entrada
{
public:
	bool quadro(int16_t *x) override
	{
		const int64_t t = agoraNs();
		if (!inicio_)
			inicio_ = t;
		if ((t - inicio_) / 20000000 < lidos_)
			return false;
		std::fill(x, x + QUADRO, int16_t(0));
		lidos_++;
		return true;
	}

private:
	int64_t inicio_ = 0, lidos_ = 0;
};

// A saída pelo servidor de mídia: um nó "Recado (chamada)", a 48 kHz
// estéreo (cada amostra vira três, numa reta entre as duas vizinhas).
class SaidaMidia : public Saida
{
public:
	bool abrir() { return no_.abrir("tocar", "Recado (chamada)", 2, 8192); }
	void quadro(const int16_t *x) override
	{
		float y[QUADRO * 3 * 2];
		for (int i = 0; i < QUADRO; i++) {
			const float a = ultima_, b = x[i] / 32768.0f;
			for (int k = 0; k < 3; k++) {
				const float v = a + (b - a) * float(k + 1) / 3.0f;
				y[(i * 3 + k) * 2] = y[(i * 3 + k) * 2 + 1] = v;
			}
			ultima_ = b;
		}
		// (Sem esperar: se o anel encheu, o que sobra fica de fora.)
		no_.escrever(y, QUADRO * 3);
	}

private:
	midia::No no_;
	float ultima_ = 0;
};

class SaidaOss : public Saida
{
public:
	explicit SaidaOss(const std::string &dev)
	{
		fd_ = open(dev.c_str(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd_ < 0)
			return;
		int f = AFMT_S16_LE, c = 1, t = TAXA;
		if (ioctl(fd_, SNDCTL_DSP_SETFMT, &f) < 0 || ioctl(fd_, SNDCTL_DSP_CHANNELS, &c) < 0 ||
		    ioctl(fd_, SNDCTL_DSP_SPEED, &t) < 0 || f != AFMT_S16_LE || c != 1 || t != TAXA) {
			close(fd_);
			fd_ = -1;
		}
	}
	~SaidaOss() override
	{
		if (fd_ >= 0)
			close(fd_);
	}
	bool aberta() const { return fd_ >= 0; }
	void quadro(const int16_t *x) override { (void)!write(fd_, x, QUADRO * 2); }

private:
	int fd_ = -1;
};

// Um .wav de 16 kHz mono (o cabeçalho se acerta no fim).
class SaidaArquivo : public Saida
{
public:
	explicit SaidaArquivo(const std::string &arq)
	{
		f_ = fopen(arq.c_str(), "wb");
		if (f_)
			cabecalho(0);
	}
	~SaidaArquivo() override
	{
		if (!f_)
			return;
		fseek(f_, 0, SEEK_SET);
		cabecalho(n_);
		fclose(f_);
	}
	bool aberta() const { return f_ != nullptr; }
	void quadro(const int16_t *x) override
	{
		if (!f_)
			return;
		fwrite(x, 2, QUADRO, f_);
		fflush(f_);
		n_ += QUADRO;
	}

private:
	void cabecalho(uint32_t amostras)
	{
		auto u32 = [this](uint32_t v) { uint8_t b[4] = {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)}; fwrite(b, 1, 4, f_); };
		auto u16 = [this](uint16_t v) { uint8_t b[2] = {uint8_t(v), uint8_t(v >> 8)}; fwrite(b, 1, 2, f_); };
		fwrite("RIFF", 1, 4, f_);
		u32(36 + amostras * 2);
		fwrite("WAVEfmt ", 1, 8, f_);
		u32(16);
		u16(1);
		u16(1);
		u32(TAXA);
		u32(TAXA * 2);
		u16(2);
		u16(16);
		fwrite("data", 1, 4, f_);
		u32(amostras * 2);
	}
	FILE *f_ = nullptr;
	uint32_t n_ = 0;
};

// Abre a entrada e a saída do sistema (ou as dos testes: LUME_RECADO_VOZ_ENTRADA
// e LUME_RECADO_VOZ_SAIDA, arquivos .wav). Diz em "como" o que abriu.
inline std::unique_ptr<Entrada> abrirEntrada(std::string *como)
{
	if (const char *e = getenv("LUME_RECADO_VOZ_ENTRADA")) {
		auto a = std::make_unique<EntradaArquivo>(e);
		if (a->aberta()) {
			*como = std::string("arquivo ") + e;
			return a;
		}
	}
	const char *d = getenv("LUME_RECADO_MICROFONE");
	auto o = std::make_unique<EntradaOss>(d ? d : "/dev/dsp");
	if (o->aberta()) {
		*como = std::string("OSS ") + (d ? d : "/dev/dsp");
		return o;
	}
	*como = "sem microfone";
	return std::make_unique<EntradaSilencio>();
}

inline std::unique_ptr<Saida> abrirSaida(std::string *como)
{
	if (const char *e = getenv("LUME_RECADO_VOZ_SAIDA")) {
		auto a = std::make_unique<SaidaArquivo>(e);
		if (a->aberta()) {
			*como = std::string("arquivo ") + e;
			return a;
		}
	}
	auto m = std::make_unique<SaidaMidia>();
	if (m->abrir()) {
		*como = "lume-midia";
		return m;
	}
	auto o = std::make_unique<SaidaOss>("/dev/dsp");
	if (o->aberta()) {
		*como = "OSS /dev/dsp";
		return o;
	}
	*como = "sem saída";
	return nullptr;
}

// --- a mídia da chamada (uma thread) --------------------------------------------

inline QByteArray nonce(uint32_t seq)
{
	return QByteArray(8, '\0') + recado::u32(seq);
}

class Midia
{
public:
	// O socket UDP (já ligado a uma porta), para onde mandar e as chaves.
	Midia(int sock, const sockaddr_storage &outro, socklen_t tamOutro, const QByteArray &chamada,
	      const QByteArray &chaveManda, const QByteArray &chaveRecebe, std::unique_ptr<Entrada> entrada,
	      std::unique_ptr<Saida> saida)
		: sock_(sock), outro_(outro), tamOutro_(tamOutro), curta_(chamada.left(4)), chaveManda_(chaveManda),
		  chaveRecebe_(chaveRecebe), entrada_(std::move(entrada)), saida_(std::move(saida))
	{
		rodando_ = true;
		t_ = std::thread([this] { laco(); });
	}
	~Midia()
	{
		rodando_ = false;
		if (t_.joinable())
			t_.join();
		close(sock_);
	}

	std::atomic<bool> mudo{false};
	std::atomic<uint32_t> enviados{0}, recebidos{0}, perdidos{0}, recusados{0}, tocados{0};
	std::atomic<int64_t> ultimoPacoteNs{0};
	std::atomic<float> nivelEntrada{0}, nivelSaida{0};
	int atrasoMs() const { return colchaoAtual_.load() * 20; }

private:
	void laco()
	{
		int64_t proximo = agoraNs();
		int16_t x[QUADRO];
		Adpcm cod;
		for (;;) {
			if (!rodando_)
				return;
			// O que chegou da rede.
			receber();
			// O microfone: todos os quadros prontos vão.
			while (entrada_ && entrada_->quadro(x)) {
				if (mudo)
					std::fill(x, x + QUADRO, int16_t(0));
				nivelEntrada = pico(x);
				mandar(cod, x);
			}
			// A saída: um quadro a cada 20 ms.
			const int64_t t = agoraNs();
			if (t >= proximo) {
				tocar();
				proximo += 20000000;
				if (t - proximo > 200000000) // a thread ficou parada: não corre atrás
					proximo = t + 20000000;
			}
			pollfd p{sock_, POLLIN, 0};
			int ms = int((proximo - agoraNs()) / 1000000);
			poll(&p, 1, std::clamp(ms, 0, 5));
		}
	}

	static float pico(const int16_t *x)
	{
		int m = 0;
		for (int i = 0; i < QUADRO; i++)
			m = std::max(m, std::abs(int(x[i])));
		return m / 32768.0f;
	}

	void mandar(Adpcm &cod, const int16_t *x)
	{
		uint8_t q[BYTES_ADPCM];
		codificar(cod, x, q);
		const uint32_t seq = seqManda_++;
		QByteArray cab = QByteArray("LV1") + curta_ + recado::u32(seq);
		const QByteArray sel = recado::selar(chaveManda_, nonce(seq), cab,
						     QByteArray(reinterpret_cast<const char *>(q), BYTES_ADPCM));
		const QByteArray pacote = cab + sel;
		if (sendto(sock_, pacote.constData(), size_t(pacote.size()), 0,
			   reinterpret_cast<const sockaddr *>(&outro_), tamOutro_) == pacote.size())
			enviados++;
	}

	void receber()
	{
		char b[2048];
		for (;;) {
			sockaddr_storage de;
			socklen_t tde = sizeof de;
			const ssize_t n = recvfrom(sock_, b, sizeof b, MSG_DONTWAIT, reinterpret_cast<sockaddr *>(&de), &tde);
			if (n < 0)
				return;
			if (n != PACOTE || memcmp(b, "LV1", 3) != 0 || memcmp(b + 3, curta_.constData(), 4) != 0) {
				recusados++;
				continue;
			}
			const QByteArray cab(b, CABECALHO);
			const uint32_t seq = recado::le32(cab, 7);
			bool ok = false;
			const QByteArray q = recado::abrir(chaveRecebe_, nonce(seq), cab, QByteArray(b + CABECALHO, int(n) - CABECALHO), &ok);
			if (!ok || q.size() != BYTES_ADPCM) {
				recusados++;
				continue;
			}
			// O outro lado trocou de endereço (o Wi-Fi mudou de rede): segue
			// para onde o pacote autenticado veio.
			if (tde > 0 && (tde != tamOutro_ || memcmp(&de, &outro_, tde) != 0)) {
				outro_ = de;
				tamOutro_ = tde;
			}
			recebidos++;
			ultimoPacoteNs = agoraNs();
			if (comecou_ && int64_t(seq) < int64_t(seqToca_))
				continue; // chegou tarde demais (ou repetido)
			if (colchao_.size() < 64)
				colchao_[seq] = q;
		}
	}

	void tocar()
	{
		int16_t y[QUADRO];
		if (!comecou_) {
			if (int(colchao_.size()) < COLCHAO) {
				colchaoAtual_ = int(colchao_.size());
				return;
			}
			comecou_ = true;
			seqToca_ = colchao_.begin()->first;
		}
		// Atraso demais (a rede engasgou e depois mandou tudo): pula para
		// perto do mais novo.
		if (!colchao_.empty() && int64_t(colchao_.rbegin()->first) - int64_t(seqToca_) > MAX_COLCHAO) {
			const uint32_t alvo = colchao_.rbegin()->first - COLCHAO;
			while (!colchao_.empty() && colchao_.begin()->first < alvo)
				colchao_.erase(colchao_.begin());
			seqToca_ = alvo;
		}
		auto i = colchao_.find(seqToca_);
		if (i != colchao_.end() && decodificar(reinterpret_cast<const uint8_t *>(i->second.constData()), y)) {
			colchao_.erase(i);
			std::copy(y, y + QUADRO, ultimo_);
			faltas_ = 0;
			tocados++;
		} else {
			if (i != colchao_.end())
				colchao_.erase(i);
			// Faltou: o anterior, cada vez mais baixo; depois de 3, silêncio.
			if (recebidos > 0)
				perdidos++;
			faltas_++;
			const float g = faltas_ <= 3 ? std::pow(0.5f, float(faltas_)) : 0.0f;
			for (int k = 0; k < QUADRO; k++)
				y[k] = int16_t(ultimo_[k] * g);
		}
		seqToca_++;
		colchaoAtual_ = int(colchao_.size());
		nivelSaida = pico(y);
		if (saida_)
			saida_->quadro(y);
	}

	int sock_;
	sockaddr_storage outro_;
	socklen_t tamOutro_;
	QByteArray curta_, chaveManda_, chaveRecebe_;
	std::unique_ptr<Entrada> entrada_;
	std::unique_ptr<Saida> saida_;
	std::atomic<bool> rodando_{false};
	std::thread t_;
	uint32_t seqManda_ = 0, seqToca_ = 0;
	bool comecou_ = false;
	std::map<uint32_t, QByteArray> colchao_;
	std::atomic<int> colchaoAtual_{0};
	int16_t ultimo_[QUADRO] = {};
	int faltas_ = 0;
};

// As duas chaves da chamada: [chamador -> atende, atende -> chamador].
inline std::pair<QByteArray, QByteArray> chaves(const QByteArray &chamada, const QByteArray &doChamador,
						 const QByteArray &deQuemAtende)
{
	const QByteArray k = recado::hkdf(doChamador + deQuemAtende, chamada, "lume-recado voz 1", 64);
	return {k.left(32), k.mid(32, 32)};
}

// Um socket UDP numa porta livre (a de LUME_RECADO_VOZ_PORTA, nos testes).
inline int abrirUdp(bool ipv6, uint16_t *porta)
{
	const int s = socket(ipv6 ? AF_INET6 : AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (s < 0)
		return -1;
	sockaddr_storage a{};
	socklen_t t;
	if (ipv6) {
		auto *e = reinterpret_cast<sockaddr_in6 *>(&a);
		e->sin6_family = AF_INET6;
		e->sin6_addr = in6addr_any;
		int nao = 0;
		setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, &nao, sizeof nao);
		t = sizeof(sockaddr_in6);
	} else {
		auto *e = reinterpret_cast<sockaddr_in *>(&a);
		e->sin_family = AF_INET;
		e->sin_addr.s_addr = htonl(INADDR_ANY);
		t = sizeof(sockaddr_in);
	}
	if (bind(s, reinterpret_cast<sockaddr *>(&a), t) != 0) {
		close(s);
		return -1;
	}
	if (getsockname(s, reinterpret_cast<sockaddr *>(&a), &t) != 0) {
		close(s);
		return -1;
	}
	*porta = ntohs(ipv6 ? reinterpret_cast<sockaddr_in6 *>(&a)->sin6_port : reinterpret_cast<sockaddr_in *>(&a)->sin_port);
	// Um colchão grande no kernel: a thread pode atrasar um pouco.
	int tam = 256 * 1024;
	setsockopt(s, SOL_SOCKET, SO_RCVBUF, &tam, sizeof tam);
	return s;
}

} // namespace voz
