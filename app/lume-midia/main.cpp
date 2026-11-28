// SPDX-License-Identifier: BSD-2-Clause
//
// lume-midia: o servidor de mídia do LumeBSD (o MediaKit, como o do BeOS).
//
// Um por sessão, sobre o OSS do FreeBSD. Uma thread de tempo real processa,
// a cada período (128 quadros a 48 kHz: 2,7 ms), um grafo de nós: os apps
// que tocam (cada um pelo seu anel de memória compartilhada), geradores, a
// mesa que mistura, a saída (a placa) e gravadores. Os nós se ligam e
// desligam ao vivo. Os outros programas continuam tocando: o kernel mistura
// o lume-midia com eles no mesmo /dev/dsp (os vchans).
//
// O protocolo e o anel estão em ../comum/midia.h. A linha de comando
// (--nos, --tom, --tocar, --latencia...) é um app como os outros.

#include "../comum/midia.h"

#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

#include <csignal>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/stat.h>

#if __has_include(<sys/soundcard.h>)
#include <sys/soundcard.h>
#else
#include <linux/soundcard.h>
#endif

using namespace midia;

namespace {

constexpr int MAX_PERIODO = 2048;
constexpr int CANAIS = 2;

int periodoPadrao()
{
	if (const char *e = getenv("LUME_MIDIA_PERIODO")) {
		const int p = std::atoi(e);
		if (p >= 32 && p <= MAX_PERIODO && (p & (p - 1)) == 0)
			return p;
	}
	return 128;
}

// --- a saída ---------------------------------------------------------------

class Saida
{
public:
	virtual ~Saida() = default;
	virtual bool abrir(int periodo, std::string &erro) = 0;
	// Toca um período (espera a vez: é o relógio do servidor). Devolve o
	// instante (ns) em que o começo dele toca.
	virtual int64_t tocar(const float *x, int n) = 0;
	virtual std::string nome() const = 0;
	// O que a placa guarda depois de escrever (quadros): a latência dela.
	virtual int atraso() const = 0;
	// Quando o primeiro quadro tocou (ns; só a saída num arquivo sabe).
	virtual int64_t inicio() const { return 0; }
};

// O OSS: /dev/dsp (LUME_MIDIA_DSP troca), dois fragmentos de um período.
class SaidaOss : public Saida
{
public:
	~SaidaOss() override
	{
		if (fd_ >= 0)
			close(fd_);
	}

	bool abrir(int periodo, std::string &erro) override
	{
		const char *d = getenv("LUME_MIDIA_DSP");
		dispositivo_ = d && *d ? d : "/dev/dsp";
		fd_ = open(dispositivo_.c_str(), O_WRONLY);
		if (fd_ < 0) {
			erro = dispositivo_ + ": " + strerror(errno);
			return false;
		}
		int fmt = AFMT_S16_LE;
#ifdef AFMT_S32_LE
		fmt = AFMT_S32_LE;
#endif
		// O fragmento antes do formato (o OSS pede nessa ordem).
		int fragmentos = 2, tam = periodo * CANAIS * (fmt == AFMT_S16_LE ? 2 : 4);
		int log2 = 0;
		while ((1 << log2) < tam)
			log2++;
		int frag = (fragmentos << 16) | log2;
		ioctl(fd_, SNDCTL_DSP_SETFRAGMENT, &frag);
		if (ioctl(fd_, SNDCTL_DSP_SETFMT, &fmt) < 0) {
			erro = "o formato";
			return false;
		}
		bytes_ = fmt == AFMT_S16_LE ? 2 : 4;
		int canais = CANAIS;
		int taxa = TAXA;
		if (ioctl(fd_, SNDCTL_DSP_CHANNELS, &canais) < 0 || canais != CANAIS ||
		    ioctl(fd_, SNDCTL_DSP_SPEED, &taxa) < 0 || std::abs(taxa - TAXA) > TAXA / 100) {
			erro = "a placa não aceita 48 kHz em estéreo";
			return false;
		}
		buf_.resize(size_t(MAX_PERIODO) * CANAIS * 4);
		return true;
	}

	int64_t tocar(const float *x, int n) override
	{
		const int amostras = n * CANAIS;
		if (bytes_ == 4) {
			auto *o = reinterpret_cast<int32_t *>(buf_.data());
			for (int i = 0; i < amostras; i++)
				o[i] = int32_t(std::clamp(x[i], -1.0f, 1.0f) * 2147483520.0f);
		} else {
			auto *o = reinterpret_cast<int16_t *>(buf_.data());
			for (int i = 0; i < amostras; i++)
				o[i] = int16_t(std::lrint(std::clamp(x[i], -1.0f, 1.0f) * 32767.0f));
		}
		size_t falta = size_t(amostras) * bytes_;
		const char *p = buf_.data();
		while (falta) {
			const ssize_t k = write(fd_, p, falta);
			if (k < 0) {
				if (errno == EINTR)
					continue;
				usleep(n * 1000000 / TAXA);
				break;
			}
			p += k;
			falta -= size_t(k);
		}
		// O que a placa guarda agora inclui este período: o começo dele
		// toca quando o resto (o que veio antes) acabar.
		int guardado = 0;
		ioctl(fd_, SNDCTL_DSP_GETODELAY, &guardado);
		atraso_ = guardado / (CANAIS * bytes_);
		return agoraNs() + int64_t(std::max(0, atraso_ - n)) * 1000000000LL / TAXA;
	}

	std::string nome() const override { return "oss " + dispositivo_; }
	int atraso() const override { return atraso_; }

private:
	std::string dispositivo_;
	int fd_ = -1;
	int bytes_ = 4;
	int atraso_ = 0;
	std::vector<char> buf_;
};

// Um arquivo .wav (LUME_MIDIA_SAIDA), no ritmo do relógio: os testes, e
// as máquinas sem placa. Sem arquivo, só o relógio.
class SaidaArquivo : public Saida
{
public:
	explicit SaidaArquivo(std::string arq) : arq_(std::move(arq)) {}

	~SaidaArquivo() override
	{
		if (f_) {
			fecharWav();
			fclose(f_);
		}
	}

	bool abrir(int periodo, std::string &erro) override
	{
		periodo_ = periodo;
		if (!arq_.empty()) {
			f_ = fopen(arq_.c_str(), "wb");
			if (!f_) {
				erro = arq_ + ": " + strerror(errno);
				return false;
			}
			fecharWav();
		}
		inicio_ = agoraNs();
		return true;
	}

	int64_t tocar(const float *x, int n) override
	{
		// Espera a vez do período k: inicio + k * n / taxa.
		const int64_t vez = inicio_ + int64_t(quadros_) * 1000000000LL / TAXA;
		timespec t{time_t(vez / 1000000000), long(vez % 1000000000)};
		while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, nullptr) == EINTR) {
		}
		if (f_) {
			int16_t o[MAX_PERIODO * CANAIS];
			for (int i = 0; i < n * CANAIS; i++)
				o[i] = int16_t(std::lrint(std::clamp(x[i], -1.0f, 1.0f) * 32767.0f));
			fwrite(o, 2, size_t(n) * CANAIS, f_);
			if (++escritas_ % 64 == 0)
				fecharWav();
		}
		quadros_ += uint64_t(n);
		return vez;
	}

	std::string nome() const override { return arq_.empty() ? "relógio" : "arquivo " + arq_; }
	int atraso() const override { return 0; }
	int64_t inicio() const override { return inicio_; }

private:
	// O cabeçalho com o tamanho de agora (um .wav que se lê a qualquer hora).
	void fecharWav()
	{
		const uint32_t dados = uint32_t(quadros_ * CANAIS * 2);
		const long fim = ftell(f_);
		fseek(f_, 0, SEEK_SET);
		auto u32 = [&](uint32_t v) { fwrite(&v, 4, 1, f_); };
		auto u16 = [&](uint16_t v) { fwrite(&v, 2, 1, f_); };
		fwrite("RIFF", 1, 4, f_);
		u32(36 + dados);
		fwrite("WAVEfmt ", 1, 8, f_);
		u32(16);
		u16(1);
		u16(CANAIS);
		u32(TAXA);
		u32(TAXA * CANAIS * 2);
		u16(CANAIS * 2);
		u16(16);
		fwrite("data", 1, 4, f_);
		u32(dados);
		fseek(f_, fim > 44 ? fim : 44, SEEK_SET);
		fflush(f_);
	}

	std::string arq_;
	FILE *f_ = nullptr;
	int periodo_ = 128;
	int64_t inicio_ = 0;
	uint64_t quadros_ = 0;
	uint64_t escritas_ = 0;
};

// --- o grafo -----------------------------------------------------------------

enum class Tipo { Tocar, Gravar, Gerador, Mesa, Saida, Gravador };

const char *nomeTipo(Tipo t)
{
	switch (t) {
	case Tipo::Tocar: return "tocar";
	case Tipo::Gravar: return "gravar";
	case Tipo::Gerador: return "gerador";
	case Tipo::Mesa: return "mesa";
	case Tipo::Saida: return "saida";
	case Tipo::Gravador: return "gravador";
	}
	return "?";
}

bool temSaida(Tipo t) { return t == Tipo::Tocar || t == Tipo::Gerador || t == Tipo::Mesa; }
bool temEntrada(Tipo t) { return t == Tipo::Mesa || t == Tipo::Saida || t == Tipo::Gravar || t == Tipo::Gravador; }

struct NoGrafo {
	int id = 0;
	Tipo tipo = Tipo::Mesa;
	std::string nome;
	int dono = -1; // o socket do app (o nó sai com ele)
	float volume = 1;
	bool mudo = false;
	std::vector<int> entradas;
	// tocar / gravar
	Anel *anel = nullptr;
	size_t tam = 0;
	bool tocou = false; // o app já escreveu alguma vez (antes disso, falta não conta)
	// gerador
	double freq = 440, amp = 0.2, fase = 0;
	// gravador
	FILE *wav = nullptr;
	uint64_t wavQuadros = 0;
	// o período
	uint64_t feito = 0;
	bool ocupado = false; // (um ciclo no grafo não trava)
	float buf[MAX_PERIODO * CANAIS];
	float pico[2] = {0, 0};
	uint32_t faltas = 0;
	uint64_t l0 = 0; // "lido" no começo do período (o relógio da saída)

	~NoGrafo()
	{
		if (anel) {
			anel->fechado.store(1);
			munmap(anel, tam);
		}
		if (wav) {
			fecharWav();
			fclose(wav);
		}
	}

	void fecharWav()
	{
		const uint32_t dados = uint32_t(wavQuadros * CANAIS * 2);
		const long fim = ftell(wav);
		fseek(wav, 0, SEEK_SET);
		auto u32 = [&](uint32_t v) { fwrite(&v, 4, 1, wav); };
		auto u16 = [&](uint16_t v) { fwrite(&v, 2, 1, wav); };
		fwrite("RIFF", 1, 4, wav);
		u32(36 + dados);
		fwrite("WAVEfmt ", 1, 8, wav);
		u32(16);
		u16(1);
		u16(CANAIS);
		u32(TAXA);
		u32(TAXA * CANAIS * 2);
		u16(CANAIS * 2);
		u16(16);
		fwrite("data", 1, 4, wav);
		u32(dados);
		fseek(wav, fim > 44 ? fim : 44, SEEK_SET);
		fflush(wav);
	}
};

class Servidor
{
public:
	int periodo = 128;
	std::unique_ptr<Saida> saida;
	bool rt = false;
	std::atomic<bool> fim{false};
	std::atomic<uint64_t> periodos{0};
	std::atomic<uint32_t> atrasos{0}; // períodos que passaram da hora

	Servidor()
	{
		auto mesa = std::make_unique<NoGrafo>();
		mesa->id = MESA;
		mesa->tipo = Tipo::Mesa;
		mesa->nome = "mesa";
		auto s = std::make_unique<NoGrafo>();
		s->id = SAIDA;
		s->tipo = Tipo::Saida;
		s->nome = "saida";
		s->entradas.push_back(MESA);
		nos_[MESA] = std::move(mesa);
		nos_[SAIDA] = std::move(s);
	}

	static constexpr int MESA = 1, SAIDA = 2;

	// --- a thread de tempo real ---

	void tempoReal()
	{
		sched_param sp{};
		sp.sched_priority = std::min(sched_get_priority_max(SCHED_FIFO), sched_get_priority_min(SCHED_FIFO) + 20);
		rt = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) == 0;
		float mix[MAX_PERIODO * CANAIS];
		std::vector<std::pair<Anel *, uint64_t>> marcos;
		marcos.reserve(64);
		int64_t esperado = 0;
		while (!fim.load()) {
			marcos.clear();
			{
				std::lock_guard<std::mutex> g(m_);
				lixo_.clear(); // (os tirados no período anterior: já ninguém os usa)
				const uint64_t k = ++geracao_;
				for (auto &[id, n] : nos_)
					if (n->tipo == Tipo::Tocar && n->anel)
						n->l0 = n->anel->lido.load(std::memory_order_relaxed);
				for (auto &[id, n] : nos_)
					if (temEntrada(n->tipo) && n->tipo != Tipo::Mesa)
						consumir(*n, k);
				std::memcpy(mix, nos_[SAIDA]->buf, sizeof(float) * size_t(periodo) * CANAIS);
				for (auto &[id, n] : nos_)
					if (n->tipo == Tipo::Tocar && n->anel)
						marcos.push_back({n->anel, n->l0});
			}
			const int64_t quando = saida->tocar(mix, periodo);
			for (auto &[a, l0] : marcos)
				publicarMarco(a, l0, quando);
			// Passou da hora? (o período anterior começou a tocar depois do
			// que devia: a placa ficou sem som)
			const int64_t dur = int64_t(periodo) * 1000000000LL / TAXA;
			if (esperado && quando > esperado + dur / 2)
				atrasos.fetch_add(1);
			esperado = quando + dur;
			periodos.fetch_add(1);
		}
	}

	// --- os pedidos (a outra thread) ---

	std::string pedido(int dono, const std::string &linha, int &fd, std::vector<std::string> *lista)
	{
		std::vector<std::string> p;
		{
			size_t i = 0;
			while (i < linha.size()) {
				while (i < linha.size() && linha[i] == ' ')
					i++;
				size_t j = i;
				while (j < linha.size() && linha[j] != ' ')
					j++;
				if (j > i)
					p.push_back(linha.substr(i, j - i));
				i = j;
			}
		}
		if (p.empty())
			return "ERRO vazio";
		const std::string &c = p[0];
		std::lock_guard<std::mutex> g(m_);
		if (c == "NO" && p.size() == 4 && (p[1] == "tocar" || p[1] == "gravar")) {
			const int canais = std::atoi(p[3].c_str());
			if (fd < 0 || canais < 1 || canais > 2)
				return "ERRO NO tocar|gravar NOME CANAIS, com o anel";
			struct stat st;
			if (fstat(fd, &st) < 0 || st.st_size < off_t(sizeof(Anel)))
				return "ERRO anel";
			void *a = mmap(nullptr, size_t(st.st_size), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
			close(fd);
			fd = -1;
			if (a == MAP_FAILED)
				return "ERRO anel";
			auto *an = static_cast<Anel *>(a);
			const uint32_t cap = an->capacidade;
			if (an->magico != MAGICO || an->canais != uint32_t(canais) || cap < 64 || (cap & (cap - 1)) ||
			    tamanhoAnel(an->canais, cap) > size_t(st.st_size)) {
				munmap(a, size_t(st.st_size));
				return "ERRO anel";
			}
			auto n = std::make_unique<NoGrafo>();
			n->id = proximo_++;
			n->tipo = p[1] == "tocar" ? Tipo::Tocar : Tipo::Gravar;
			n->nome = p[2];
			n->dono = dono;
			n->anel = an;
			n->tam = size_t(st.st_size);
			const int id = n->id;
			if (n->tipo == Tipo::Tocar)
				nos_[MESA]->entradas.push_back(id);
			else
				n->entradas.push_back(MESA);
			nos_[id] = std::move(n);
			return "OK " + std::to_string(id);
		}
		if (c == "GERADOR" && p.size() >= 2) {
			auto n = std::make_unique<NoGrafo>();
			n->id = proximo_++;
			n->tipo = Tipo::Gerador;
			n->freq = std::clamp(std::atof(p[1].c_str()), 1.0, 20000.0);
			n->amp = p.size() >= 3 ? std::clamp(std::atof(p[2].c_str()), 0.0, 1.0) : 0.2;
			n->nome = "tom-" + std::to_string(int(n->freq));
			n->dono = dono;
			const int id = n->id;
			nos_[MESA]->entradas.push_back(id);
			nos_[id] = std::move(n);
			return "OK " + std::to_string(id);
		}
		if (c == "GRAVADOR" && p.size() == 2) {
			FILE *f = fopen(p[1].c_str(), "wb");
			if (!f)
				return "ERRO " + p[1] + ": " + strerror(errno);
			auto n = std::make_unique<NoGrafo>();
			n->id = proximo_++;
			n->tipo = Tipo::Gravador;
			n->nome = p[1];
			n->dono = dono;
			n->wav = f;
			n->fecharWav();
			n->entradas.push_back(MESA);
			const int id = n->id;
			nos_[id] = std::move(n);
			return "OK " + std::to_string(id);
		}
		auto no = [&](const std::string &s) -> NoGrafo * {
			auto it = nos_.find(std::atoi(s.c_str()));
			return it == nos_.end() ? nullptr : it->second.get();
		};
		if ((c == "LIGAR" || c == "DESLIGAR") && p.size() == 3) {
			NoGrafo *a = no(p[1]), *b = no(p[2]);
			if (!a || !b)
				return "ERRO não há esse nó";
			auto &e = b->entradas;
			if (c == "DESLIGAR") {
				e.erase(std::remove(e.begin(), e.end(), a->id), e.end());
				return "OK";
			}
			if (!temSaida(a->tipo) || !temEntrada(b->tipo) || a == b)
				return std::string("ERRO ") + nomeTipo(a->tipo) + " não liga em " + nomeTipo(b->tipo);
			if (std::find(e.begin(), e.end(), a->id) == e.end())
				e.push_back(a->id);
			return "OK";
		}
		if (c == "VOLUME" && p.size() == 3) {
			NoGrafo *a = no(p[1]);
			if (!a)
				return "ERRO não há esse nó";
			a->volume = float(std::clamp(std::atof(p[2].c_str()), 0.0, 4.0));
			return "OK";
		}
		if (c == "MUDO" && p.size() == 3) {
			NoGrafo *a = no(p[1]);
			if (!a)
				return "ERRO não há esse nó";
			a->mudo = p[2] != "0";
			return "OK";
		}
		if (c == "REMOVER" && p.size() == 2) {
			NoGrafo *a = no(p[1]);
			if (!a || a->id == MESA || a->id == SAIDA)
				return "ERRO esse não sai";
			remover(a->id);
			return "OK";
		}
		if (c == "LISTAR" && lista) {
			for (auto &[id, n] : nos_) {
				std::string ent;
				for (int e : n->entradas)
					ent += (ent.empty() ? "" : ",") + std::to_string(e);
				char l[512];
				snprintf(l, sizeof l, "%d %s %s volume=%.2f mudo=%d nivel=%.3f,%.3f faltas=%u entradas=%s", id,
				         nomeTipo(n->tipo), n->nome.c_str(), double(n->volume), n->mudo ? 1 : 0,
				         double(n->pico[0]), double(n->pico[1]), n->faltas, ent.empty() ? "-" : ent.c_str());
				lista->push_back(l);
			}
			return "FIM";
		}
		if (c == "ESTADO") {
			char l[512];
			snprintf(l, sizeof l, "OK taxa=%d periodo=%d periodo_ms=%.2f atraso_ms=%.2f rt=%s periodos=%llu atrasos=%u inicio=%lld saida=%s",
			         TAXA, periodo, periodo * 1000.0 / TAXA, saida->atraso() * 1000.0 / TAXA, rt ? "sim" : "nao",
			         (unsigned long long)periodos.load(), atrasos.load(), (long long)saida->inicio(), saida->nome().c_str());
			return l;
		}
		return "ERRO não entendi: " + c;
	}

	// O app saiu: os nós dele saem junto.
	void saiu(int dono)
	{
		std::lock_guard<std::mutex> g(m_);
		std::vector<int> ids;
		for (auto &[id, n] : nos_)
			if (n->dono == dono)
				ids.push_back(id);
		for (int id : ids)
			remover(id);
	}

private:
	// (com m_)
	void remover(int id)
	{
		for (auto &[i, n] : nos_) {
			auto &e = n->entradas;
			e.erase(std::remove(e.begin(), e.end(), id), e.end());
		}
		auto it = nos_.find(id);
		if (it == nos_.end())
			return;
		lixo_.push_back(std::move(it->second));
		nos_.erase(it);
	}

	// A saída de um nó neste período (k), calculada uma vez.
	const float *saidaDe(NoGrafo &n, uint64_t k)
	{
		if (n.feito == k || n.ocupado)
			return n.buf;
		n.ocupado = true;
		const size_t amostras = size_t(periodo) * CANAIS;
		std::fill(n.buf, n.buf + amostras, 0.0f);
		switch (n.tipo) {
		case Tipo::Tocar: {
			Anel *a = n.anel;
			const uint32_t c = a->canais;
			float tmp[MAX_PERIODO * CANAIS];
			const uint32_t lidos = lerAnel(a, tmp, uint32_t(periodo));
			if (lidos)
				n.tocou = true;
			if (lidos < uint32_t(periodo) && n.tocou) {
				n.faltas++;
				a->faltas.fetch_add(1, std::memory_order_relaxed);
			}
			for (uint32_t i = 0; i < lidos; i++)
				for (int ch = 0; ch < CANAIS; ch++)
					n.buf[i * CANAIS + ch] = tmp[i * c + (c == 1 ? 0 : ch)];
			break;
		}
		case Tipo::Gerador: {
			const double passo = 2 * M_PI * n.freq / TAXA;
			for (int i = 0; i < periodo; i++) {
				const float v = float(n.amp * std::sin(n.fase));
				n.fase += passo;
				n.buf[i * CANAIS] = n.buf[i * CANAIS + 1] = v;
			}
			n.fase = std::fmod(n.fase, 2 * M_PI);
			break;
		}
		default:
			somarEntradas(n, k);
			break;
		}
		// O volume e o mudo, na saída do nó; e o pico (o medidor).
		const float v = n.mudo ? 0.0f : n.volume;
		float p0 = 0, p1 = 0;
		for (int i = 0; i < periodo; i++) {
			n.buf[i * CANAIS] *= v;
			n.buf[i * CANAIS + 1] *= v;
			p0 = std::max(p0, std::fabs(n.buf[i * CANAIS]));
			p1 = std::max(p1, std::fabs(n.buf[i * CANAIS + 1]));
		}
		n.pico[0] = p0;
		n.pico[1] = p1;
		if (n.anel) {
			n.anel->nivel[0].store(floatParaBits(p0), std::memory_order_relaxed);
			n.anel->nivel[1].store(floatParaBits(p1), std::memory_order_relaxed);
		}
		n.feito = k;
		n.ocupado = false;
		return n.buf;
	}

	void somarEntradas(NoGrafo &n, uint64_t k)
	{
		const size_t amostras = size_t(periodo) * CANAIS;
		for (int e : n.entradas) {
			auto it = nos_.find(e);
			if (it == nos_.end())
				continue;
			const float *x = saidaDe(*it->second, k);
			for (size_t i = 0; i < amostras; i++)
				n.buf[i] += x[i];
		}
	}

	// Os nós que só recebem: a saída, os gravadores, o "gravar" dos apps.
	void consumir(NoGrafo &n, uint64_t k)
	{
		if (n.feito == k)
			return;
		std::fill(n.buf, n.buf + size_t(periodo) * CANAIS, 0.0f);
		somarEntradas(n, k);
		const float v = n.mudo ? 0.0f : n.volume;
		for (int i = 0; i < periodo * CANAIS; i++)
			n.buf[i] *= v;
		if (n.tipo == Tipo::Gravar && n.anel) {
			const uint32_t c = n.anel->canais;
			float tmp[MAX_PERIODO * CANAIS];
			for (int i = 0; i < periodo; i++)
				for (uint32_t ch = 0; ch < c; ch++)
					tmp[size_t(i) * c + ch] = c == 1 ? 0.5f * (n.buf[i * CANAIS] + n.buf[i * CANAIS + 1]) : n.buf[i * CANAIS + ch];
			// (O app não leu a tempo: perde o que não coube.)
			escreverAnel(n.anel, tmp, uint32_t(periodo));
		}
		if (n.tipo == Tipo::Gravador && n.wav) {
			int16_t o[MAX_PERIODO * CANAIS];
			for (int i = 0; i < periodo * CANAIS; i++)
				o[i] = int16_t(std::lrint(std::clamp(n.buf[i], -1.0f, 1.0f) * 32767.0f));
			fwrite(o, 2, size_t(periodo) * CANAIS, n.wav);
			n.wavQuadros += uint64_t(periodo);
			if (n.wavQuadros % (uint64_t(periodo) * 64) == 0)
				n.fecharWav();
		}
		n.feito = k;
	}

	std::mutex m_;
	std::map<int, std::unique_ptr<NoGrafo>> nos_;
	std::vector<std::unique_ptr<NoGrafo>> lixo_;
	int proximo_ = 3;
	uint64_t geracao_ = 0;
};

// --- o servidor: o socket ------------------------------------------------------

int servir()
{
	const std::string caminho = caminhoSocket();
	{
		const std::string pasta = caminho.substr(0, caminho.rfind('/'));
		mkdir(pasta.c_str(), 0700);
	}
	// Um por sessão: se outro responde, este sai.
	{
		Conexao c;
		if (c.conectar()) {
			fprintf(stderr, "lume-midia: já está rodando (%s)\n", caminho.c_str());
			return 0;
		}
	}
	unlink(caminho.c_str());
	const int l = socket(AF_UNIX, SOCK_STREAM, 0);
	sockaddr_un e{};
	e.sun_family = AF_UNIX;
	if (caminho.size() >= sizeof e.sun_path) {
		fprintf(stderr, "lume-midia: caminho longo demais: %s\n", caminho.c_str());
		return 1;
	}
	std::strcpy(e.sun_path, caminho.c_str());
	if (bind(l, reinterpret_cast<sockaddr *>(&e), sizeof e) < 0 || listen(l, 16) < 0) {
		fprintf(stderr, "lume-midia: %s: %s\n", caminho.c_str(), strerror(errno));
		return 1;
	}
	chmod(caminho.c_str(), 0600);

	Servidor s;
	s.periodo = periodoPadrao();
	std::string erro;
	if (const char *arq = getenv("LUME_MIDIA_SAIDA")) {
		s.saida = std::make_unique<SaidaArquivo>(arq);
		if (!s.saida->abrir(s.periodo, erro)) {
			fprintf(stderr, "lume-midia: %s\n", erro.c_str());
			return 1;
		}
	} else {
		s.saida = std::make_unique<SaidaOss>();
		if (!s.saida->abrir(s.periodo, erro)) {
			fprintf(stderr, "lume-midia: sem a placa (%s): segue só com o relógio\n", erro.c_str());
			s.saida = std::make_unique<SaidaArquivo>("");
			s.saida->abrir(s.periodo, erro);
		}
	}
	// Sem ir para o swap; só onde o limite deixa (o root, ou um limite
	// infinito): com o MCL_FUTURE e um limite pequeno, toda alocação depois
	// passa a falhar (até a pilha da thread de tempo real).
	{
		rlimit r;
		if (getrlimit(RLIMIT_MEMLOCK, &r) == 0 && r.rlim_cur == RLIM_INFINITY)
			mlockall(MCL_CURRENT | MCL_FUTURE);
	}
	signal(SIGPIPE, SIG_IGN);

	// O SIGTERM acorda o poll por um par de sockets.
	static int sinais[2] = {-1, -1};
	socketpair(AF_UNIX, SOCK_STREAM, 0, sinais);
	auto aoSinal = [](int) {
		const char c = 1;
		if (write(sinais[1], &c, 1) < 0) {
		}
	};
	signal(SIGTERM, aoSinal);
	signal(SIGINT, aoSinal);
	signal(SIGHUP, aoSinal);

	std::thread rt([&s] { s.tempoReal(); });
	fprintf(stderr, "lume-midia: %s, %d quadros (%.2f ms)\n", s.saida->nome().c_str(), s.periodo, s.periodo * 1000.0 / TAXA);

	struct App {
		int fd;
		std::string resto;
	};
	std::vector<App> apps;
	for (;;) {
		std::vector<pollfd> pf{{l, POLLIN, 0}, {sinais[0], POLLIN, 0}};
		for (auto &a : apps)
			pf.push_back({a.fd, POLLIN, 0});
		if (poll(pf.data(), nfds_t(pf.size()), -1) < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (pf[1].revents)
			break;
		if (pf[0].revents & POLLIN) {
			const int c = accept(l, nullptr, nullptr);
			if (c >= 0)
				apps.push_back({c, {}});
		}
		for (size_t i = 2; i < pf.size(); i++) {
			if (!pf[i].revents)
				continue;
			App &a = apps[i - 2];
			bool vivo = true;
			// Uma linha (e o anel, se vier); o resto fica para a próxima volta.
			std::string linha;
			int fd = -1;
			if (!lerLinha(a.fd, a.resto, linha, &fd)) {
				vivo = false;
			} else {
				do {
					std::vector<std::string> lista;
					const std::string r = s.pedido(a.fd, linha, fd, &lista);
					for (auto &x : lista)
						mandarLinha(a.fd, x);
					mandarLinha(a.fd, r);
					if (fd >= 0) {
						close(fd);
						fd = -1;
					}
				} while (a.resto.find('\n') != std::string::npos && lerLinha(a.fd, a.resto, linha, &fd));
			}
			if (!vivo) {
				s.saiu(a.fd);
				close(a.fd);
				a.fd = -1;
			}
		}
		apps.erase(std::remove_if(apps.begin(), apps.end(), [](const App &a) { return a.fd < 0; }), apps.end());
	}
	s.fim = true;
	rt.join();
	for (auto &a : apps)
		close(a.fd);
	close(l);
	unlink(caminho.c_str());
	return 0;
}

// --- a linha de comando (um app como os outros) ----------------------------------

int semServidor()
{
	fprintf(stderr, "lume-midia: o servidor não está rodando (%s)\n", caminhoSocket().c_str());
	return 1;
}

int simples(const std::string &pedido)
{
	Conexao c;
	if (!c.conectar())
		return semServidor();
	const std::string r = c.pedir(pedido);
	printf("%s\n", r.c_str());
	return r.rfind("OK", 0) == 0 ? 0 : 1;
}

int listar()
{
	Conexao c;
	if (!c.conectar())
		return semServidor();
	for (const std::string &l : c.pedirLista("LISTAR"))
		printf("%s\n", l.c_str());
	return 0;
}

// Um tom, pelo caminho de um app (o anel), por S segundos.
int tom(double freq, double seg)
{
	midia::No n;
	if (!n.abrir("tocar", "tom-" + std::to_string(int(freq)), 2))
		return semServidor();
	const uint32_t total = uint32_t(seg * TAXA);
	float bloco[2 * 512];
	double fase = 0;
	for (uint32_t feito = 0; feito < total;) {
		const uint32_t k = std::min<uint32_t>(512, total - feito);
		for (uint32_t i = 0; i < k; i++) {
			const float v = float(0.2 * std::sin(fase));
			fase += 2 * M_PI * freq / TAXA;
			bloco[2 * i] = bloco[2 * i + 1] = v;
		}
		if (!n.escreverTudo(bloco, k))
			return 1;
		feito += k;
	}
	while (n.naFila() && n.aberto())
		usleep(2000);
	return 0;
}

// Lê um .wav (PCM de 16 ou 24 bits, ou float de 32), para float estéreo a
// 48 kHz (outra taxa: interpolação linear).
bool lerWav(const std::string &arq, std::vector<float> &x, std::string &erro)
{
	FILE *f = fopen(arq.c_str(), "rb");
	if (!f) {
		erro = strerror(errno);
		return false;
	}
	std::vector<unsigned char> d;
	unsigned char b[65536];
	size_t k;
	while ((k = fread(b, 1, sizeof b, f)) > 0)
		d.insert(d.end(), b, b + k);
	fclose(f);
	auto u16 = [&](size_t i) { return uint32_t(d[i] | d[i + 1] << 8); };
	auto u32 = [&](size_t i) { return uint32_t(d[i] | d[i + 1] << 8 | d[i + 2] << 16 | uint32_t(d[i + 3]) << 24); };
	if (d.size() < 12 || std::memcmp(d.data(), "RIFF", 4) || std::memcmp(d.data() + 8, "WAVE", 4)) {
		erro = "não é um .wav";
		return false;
	}
	uint32_t formato = 0, canais = 0, taxa = 0, bits = 0;
	size_t ini = 0, tam = 0;
	for (size_t i = 12; i + 8 <= d.size();) {
		const uint32_t t = u32(i + 4);
		if (!std::memcmp(&d[i], "fmt ", 4) && i + 24 <= d.size()) {
			formato = u16(i + 8);
			canais = u16(i + 10);
			taxa = u32(i + 12);
			bits = u16(i + 22);
		} else if (!std::memcmp(&d[i], "data", 4)) {
			ini = i + 8;
			tam = std::min<size_t>(t, d.size() - ini);
			break;
		}
		i += 8 + t + (t & 1);
	}
	if (!ini || !canais || !taxa || (formato == 65534 ? false : formato != 1 && formato != 3)) {
		erro = "formato de .wav que não sei ler";
		return false;
	}
	if (formato == 65534)
		formato = bits == 32 ? 3 : 1;
	const uint32_t bytes = bits / 8;
	if (!bytes || (formato == 1 && bytes != 2 && bytes != 3) || (formato == 3 && bytes != 4)) {
		erro = "formato de .wav que não sei ler";
		return false;
	}
	const size_t quadros = tam / (bytes * canais);
	std::vector<float> orig(quadros * 2);
	for (size_t q = 0; q < quadros; q++)
		for (uint32_t ch = 0; ch < 2; ch++) {
			const size_t p = ini + (q * canais + std::min(ch, canais - 1)) * bytes;
			float v;
			if (formato == 3) {
				std::memcpy(&v, &d[p], 4);
			} else if (bytes == 2) {
				v = float(int16_t(u16(p))) / 32768.0f;
			} else {
				int32_t s = int32_t(uint32_t(d[p]) << 8 | uint32_t(d[p + 1]) << 16 | uint32_t(d[p + 2]) << 24);
				v = float(s) / 2147483648.0f;
			}
			orig[q * 2 + ch] = v;
		}
	if (taxa == uint32_t(TAXA)) {
		x = std::move(orig);
		return true;
	}
	const size_t n = size_t(double(quadros) * TAXA / taxa);
	x.resize(n * 2);
	for (size_t q = 0; q < n; q++) {
		const double t = double(q) * taxa / TAXA;
		const size_t a = std::min(size_t(t), quadros ? quadros - 1 : 0), b2 = std::min(a + 1, quadros ? quadros - 1 : 0);
		const float fr = float(t - double(a));
		for (int ch = 0; ch < 2; ch++)
			x[q * 2 + ch] = orig[a * 2 + ch] * (1 - fr) + orig[b2 * 2 + ch] * fr;
	}
	return true;
}

int tocarArquivo(const std::string &arq)
{
	std::vector<float> x;
	std::string erro;
	if (!lerWav(arq, x, erro)) {
		fprintf(stderr, "lume-midia: %s: %s\n", arq.c_str(), erro.c_str());
		return 1;
	}
	midia::No n;
	std::string nome = arq.substr(arq.rfind('/') + 1);
	if (!n.abrir("tocar", nome, 2))
		return semServidor();
	if (!n.escreverTudo(x.data(), uint32_t(x.size() / 2)))
		return 1;
	while (n.naFila() && n.aberto())
		usleep(2000);
	return 0;
}

// Grava o que a mesa toca, por S segundos, num .wav (pelo caminho de um app).
int gravar(const std::string &arq, double seg)
{
	midia::No n;
	if (!n.abrir("gravar", "gravar", 2))
		return semServidor();
	FILE *f = fopen(arq.c_str(), "wb");
	if (!f) {
		fprintf(stderr, "lume-midia: %s: %s\n", arq.c_str(), strerror(errno));
		return 1;
	}
	std::vector<int16_t> o;
	const uint32_t total = uint32_t(seg * TAXA);
	float bloco[2 * 1024];
	while (o.size() / 2 < total && n.aberto()) {
		const uint32_t k = n.ler(bloco, std::min<uint32_t>(1024, total - uint32_t(o.size() / 2)));
		for (uint32_t i = 0; i < 2 * k; i++)
			o.push_back(int16_t(std::lrint(std::clamp(bloco[i], -1.0f, 1.0f) * 32767.0f)));
		if (!k)
			usleep(2000);
	}
	const uint32_t dados = uint32_t(o.size() * 2);
	auto u32 = [&](uint32_t v) { fwrite(&v, 4, 1, f); };
	auto u16 = [&](uint16_t v) { fwrite(&v, 2, 1, f); };
	fwrite("RIFF", 1, 4, f);
	u32(36 + dados);
	fwrite("WAVEfmt ", 1, 8, f);
	u32(16);
	u16(1);
	u16(2);
	u32(TAXA);
	u32(TAXA * 4);
	u16(4);
	u16(16);
	fwrite("data", 1, 4, f);
	u32(dados);
	fwrite(o.data(), 2, o.size(), f);
	fclose(f);
	return 0;
}

// A latência de um app: do instante em que ele escreve um quadro (com o
// anel na medida de um app de música: um período e pouco na fila) até ele
// tocar na placa, pelo relógio que o servidor publica. N medidas.
int latencia(int vezes)
{
	midia::No n;
	if (!n.abrir("tocar", "latencia", 2, 1024))
		return semServidor();
	Conexao c;
	c.conectar();
	const std::string est = c.pedir("ESTADO");
	int periodo = 128;
	if (const size_t k = est.find("periodo="); k != std::string::npos)
		periodo = std::atoi(est.c_str() + k + 8);
	std::vector<double> ms;
	std::vector<float> silencio(size_t(periodo) * 2, 0.0f);
	// Mantém a fila em um período: escreve um período sempre que ela cai
	// abaixo disso (como um app de música, no ritmo do servidor).
	uint64_t escrito = 0;
	const int64_t fim = agoraNs() + 20000000000LL;
	int medidas = 0;
	int64_t proxima = agoraNs() + 200000000;
	struct Medida {
		uint64_t quadro;
		int64_t quando;
	};
	std::vector<Medida> pendentes;
	while (medidas < vezes && agoraNs() < fim && n.aberto()) {
		if (n.naFila() < uint32_t(periodo)) {
			const int64_t agora = agoraNs();
			if (agora >= proxima) {
				pendentes.push_back({escrito, agora});
				proxima = agora + 50000000;
			}
			escrito += n.escrever(silencio.data(), uint32_t(periodo));
		}
		// Mede as que já tocaram (o marco passou do quadro).
		for (auto it = pendentes.begin(); it != pendentes.end();) {
			if (n.anel()->lido.load() > it->quadro + uint64_t(periodo) && n.anel()->marcoQuadro.load() > it->quadro) {
				ms.push_back(double(n.quandoToca(it->quadro) - it->quando) / 1e6);
				medidas++;
				it = pendentes.erase(it);
			} else {
				++it;
			}
		}
		usleep(250);
	}
	if (ms.empty()) {
		fprintf(stderr, "lume-midia: não deu para medir\n");
		return 1;
	}
	std::sort(ms.begin(), ms.end());
	printf("latência: mínima %.2f ms, mediana %.2f ms, máxima %.2f ms (%zu medidas; %s)\n", ms.front(), ms[ms.size() / 2],
	       ms.back(), ms.size(), est.c_str() + 3);
	return 0;
}

// Um impulso, no meio de silêncio, como um app de música (a fila em um
// período): diz quando o escreveu e quando o servidor diz que ele toca
// (ns, CLOCK_MONOTONIC). Os testes acham o impulso no .wav da saída e
// conferem.
int impulso()
{
	midia::No n;
	if (!n.abrir("tocar", "impulso", 2, 1024))
		return semServidor();
	const int periodo = 128;
	std::vector<float> bloco(size_t(periodo) * 2, 0.0f);
	uint64_t escrito = 0, quadro = 0;
	int64_t quando = 0;
	const int64_t comeco = agoraNs();
	bool foi = false;
	while (n.aberto()) {
		const int64_t agora = agoraNs();
		// (Pergunta logo depois de tocar: o anel guarda os marcos de 170 ms.)
		if (foi && agora - quando > 50000000LL && n.anel()->marcoQuadro.load() > quadro + periodo)
			break;
		if (n.naFila() < uint32_t(periodo)) {
			std::fill(bloco.begin(), bloco.end(), 0.0f);
			if (!foi && agora - comeco > 400000000LL) {
				bloco[0] = bloco[1] = 0.9f;
				quadro = escrito;
				quando = agora;
				foi = true;
			}
			escrito += n.escrever(bloco.data(), uint32_t(periodo));
		}
		usleep(250);
	}
	printf("impulso escrito=%lld toca=%lld\n", (long long)quando, (long long)n.quandoToca(quadro));
	return foi ? 0 : 1;
}

int uso()
{
	fputs("uso: lume-midia                      roda o servidor (um por sessão)\n"
	      "     lume-midia --nos                 os nós e as ligações\n"
	      "     lume-midia --estado              a saída, o período, a latência, o tempo real\n"
	      "     lume-midia --tom FREQ [SEG]      um tom, pelo caminho de um app\n"
	      "     lume-midia --tocar ARQ.wav       toca um .wav\n"
	      "     lume-midia --gravar ARQ.wav SEG  grava o que a mesa toca\n"
	      "     lume-midia --latencia [N]        mede a latência de um app\n"
	      "     lume-midia --gerador FREQ [AMP]  um gerador no servidor (o id)\n"
	      "     lume-midia --gravador ARQ.wav    um gravador no servidor (o id)\n"
	      "     lume-midia --ligar A B | --desligar A B\n"
	      "     lume-midia --volume ID V | --mudo ID 0|1 | --remover ID\n",
	      stderr);
	return 2;
}

} // namespace

int main(int argc, char **argv)
{
	std::vector<std::string> a(argv + 1, argv + argc);
	if (a.empty())
		return servir();
	const std::string &c = a[0];
	if (c == "--nos" && a.size() == 1)
		return listar();
	if (c == "--estado" && a.size() == 1)
		return simples("ESTADO");
	if (c == "--tom" && a.size() >= 2)
		return tom(std::atof(a[1].c_str()), a.size() >= 3 ? std::atof(a[2].c_str()) : 1.0);
	if (c == "--tocar" && a.size() == 2)
		return tocarArquivo(a[1]);
	if (c == "--gravar" && a.size() == 3)
		return gravar(a[1], std::atof(a[2].c_str()));
	if (c == "--impulso" && a.size() == 1)
		return impulso();
	if (c == "--latencia")
		return latencia(a.size() >= 2 ? std::max(1, std::atoi(a[1].c_str())) : 20);
	// Os que ficam no servidor (o gerador, o gravador) saem com quem pediu:
	// pela linha de comando, ficam até --remover (o dono é a conexão; aqui
	// ela fica aberta até o processo sair, então espera o SIGTERM).
	if ((c == "--gerador" && a.size() >= 2) || (c == "--gravador" && a.size() == 2)) {
		Conexao k;
		if (!k.conectar())
			return semServidor();
		const std::string r = k.pedir(c == "--gerador" ? "GERADOR " + a[1] + (a.size() >= 3 ? " " + a[2] : "")
		                                               : "GRAVADOR " + a[1]);
		printf("%s\n", r.c_str());
		fflush(stdout);
		if (r.rfind("OK", 0) != 0)
			return 1;
		pause();
		return 0;
	}
	if ((c == "--ligar" || c == "--desligar") && a.size() == 3)
		return simples((c == "--ligar" ? "LIGAR " : "DESLIGAR ") + a[1] + " " + a[2]);
	if (c == "--volume" && a.size() == 3)
		return simples("VOLUME " + a[1] + " " + a[2]);
	if (c == "--mudo" && a.size() == 3)
		return simples("MUDO " + a[1] + " " + a[2]);
	if (c == "--remover" && a.size() == 2)
		return simples("REMOVER " + a[1]);
	return uso();
}
