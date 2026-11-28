// SPDX-License-Identifier: BSD-2-Clause
//
// LumeBSD, o MediaKit: o que o servidor de mídia (lume-midia) e os apps
// dividem. Sem Qt: só C++17 e POSIX, porque a thread de tempo real do
// servidor usa o anel daqui.
//
// O app conversa com o servidor por um socket Unix
// ($XDG_RUNTIME_DIR/lume-midia), em linhas de texto; o som vai por memória
// compartilhada: um anel por nó (um produtor, um consumidor, sem trava),
// criado pelo app (memfd_create) e passado ao servidor junto do pedido
// (SCM_RIGHTS). A thread de tempo real só lê e escreve no anel: nunca
// espera pelo app.
//
//   NO tocar NOME CANAIS          (+ o anel)  um nó que produz som
//   NO gravar NOME CANAIS         (+ o anel)  um nó que recebe o som da mesa
//   GERADOR FREQ AMPLITUDE                    um tom
//   GRAVADOR ARQUIVO.wav                      grava num arquivo
//   LIGAR A B | DESLIGAR A B                  a saída de A na entrada de B
//   VOLUME ID V | MUDO ID 0/1 | REMOVER ID
//   LISTAR | ESTADO
//
// A resposta é "OK ..." ou "ERRO ...", numa linha (LISTAR: uma linha por nó
// e "FIM").

#pragma once

#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace midia {

constexpr int TAXA = 48000;
constexpr uint32_t MAGICO = 0x4c4d4b32; // "LMK2"
// Os marcos dos últimos períodos que o anel guarda (64 x 2,7 ms: 170 ms).
constexpr int HISTORICO = 64;

// --- o anel ----------------------------------------------------------------
//
// Amostras float, intercaladas. "escrito" e "lido" contam quadros desde o
// começo (nunca voltam): o que falta ler é escrito - lido. Quem escreve só
// mexe no seu contador, depois dos dados (release); quem lê, o contrário.

struct Anel {
	uint32_t magico;
	uint32_t canais;
	uint32_t capacidade; // quadros (potência de 2)
	uint32_t taxa;
	std::atomic<uint64_t> escrito;
	std::atomic<uint64_t> lido;
	// O relógio da saída, que o servidor publica a cada período: o quadro
	// do anel ("lido") que começou a tocar no instante "tempo" (ns,
	// CLOCK_MONOTONIC), já contado o que a placa ainda guarda. O último, e
	// os dos últimos períodos (num período, o servidor toca o que o anel tem
	// e completa com silêncio: o quadro q toca pelo marco do período que o
	// leu). marcoSeq é ímpar enquanto o servidor escreve.
	std::atomic<uint32_t> marcoSeq;
	std::atomic<uint64_t> marcoQuadro;
	std::atomic<int64_t> marcoTempo;
	std::atomic<uint32_t> marcos; // quantos já publicou
	std::atomic<uint64_t> historicoQuadro[HISTORICO];
	std::atomic<int64_t> historicoTempo[HISTORICO];
	std::atomic<uint32_t> nivel[2]; // o pico do último período (float em bits)
	std::atomic<uint32_t> faltas;   // períodos em que o anel estava vazio
	std::atomic<uint32_t> fechado;  // o servidor tirou o nó
	float dados[1];
};

static_assert(std::atomic<uint64_t>::is_always_lock_free, "o anel precisa de atômicos sem trava");

inline size_t tamanhoAnel(uint32_t canais, uint32_t capacidade)
{
	return sizeof(Anel) + sizeof(float) * (size_t(canais) * capacidade);
}

inline float bitsParaFloat(uint32_t b)
{
	float f;
	std::memcpy(&f, &b, 4);
	return f;
}

inline uint32_t floatParaBits(float f)
{
	uint32_t b;
	std::memcpy(&b, &f, 4);
	return b;
}

// Escreve até n quadros; devolve quantos couberam.
inline uint32_t escreverAnel(Anel *a, const float *x, uint32_t n)
{
	const uint64_t e = a->escrito.load(std::memory_order_relaxed);
	const uint64_t l = a->lido.load(std::memory_order_acquire);
	const uint32_t livre = a->capacidade - uint32_t(e - l);
	if (n > livre)
		n = livre;
	const uint32_t c = a->canais, mascara = a->capacidade - 1;
	for (uint32_t i = 0; i < n; i++)
		std::memcpy(&a->dados[size_t((e + i) & mascara) * c], x + size_t(i) * c, sizeof(float) * c);
	a->escrito.store(e + n, std::memory_order_release);
	return n;
}

// Lê até n quadros; devolve quantos havia.
inline uint32_t lerAnel(Anel *a, float *x, uint32_t n)
{
	const uint64_t l = a->lido.load(std::memory_order_relaxed);
	const uint64_t e = a->escrito.load(std::memory_order_acquire);
	const uint32_t tem = uint32_t(e - l);
	if (n > tem)
		n = tem;
	const uint32_t c = a->canais, mascara = a->capacidade - 1;
	for (uint32_t i = 0; i < n; i++)
		std::memcpy(x + size_t(i) * c, &a->dados[size_t((l + i) & mascara) * c], sizeof(float) * c);
	a->lido.store(l + n, std::memory_order_release);
	return n;
}

// O relógio da saída: o par (quadro, instante) de um mesmo período.
inline void publicarMarco(Anel *a, uint64_t quadro, int64_t tempo)
{
	const uint32_t s = a->marcoSeq.load(std::memory_order_relaxed);
	a->marcoSeq.store(s + 1, std::memory_order_relaxed);
	std::atomic_thread_fence(std::memory_order_release);
	a->marcoQuadro.store(quadro, std::memory_order_relaxed);
	a->marcoTempo.store(tempo, std::memory_order_relaxed);
	const uint32_t k = a->marcos.load(std::memory_order_relaxed);
	a->historicoQuadro[k % HISTORICO].store(quadro, std::memory_order_relaxed);
	a->historicoTempo[k % HISTORICO].store(tempo, std::memory_order_relaxed);
	a->marcos.store(k + 1, std::memory_order_relaxed);
	a->marcoSeq.store(s + 2, std::memory_order_release);
}

inline void lerMarco(const Anel *a, uint64_t &quadro, int64_t &tempo)
{
	for (;;) {
		const uint32_t s = a->marcoSeq.load(std::memory_order_acquire);
		quadro = a->marcoQuadro.load(std::memory_order_relaxed);
		tempo = a->marcoTempo.load(std::memory_order_relaxed);
		std::atomic_thread_fence(std::memory_order_acquire);
		if (!(s & 1) && a->marcoSeq.load(std::memory_order_relaxed) == s)
			return;
	}
}

// Quando o quadro q toca (ns): pelo marco do período que o leu (o de maior
// quadro <= q, entre os guardados). 0 se o servidor ainda não tocou nada.
inline int64_t quandoTocaNoAnel(const Anel *a, uint64_t q)
{
	uint64_t hq[HISTORICO];
	int64_t ht[HISTORICO];
	uint32_t n;
	for (;;) {
		const uint32_t s = a->marcoSeq.load(std::memory_order_acquire);
		n = std::min<uint32_t>(a->marcos.load(std::memory_order_relaxed), HISTORICO);
		for (uint32_t i = 0; i < HISTORICO; i++) {
			hq[i] = a->historicoQuadro[i].load(std::memory_order_relaxed);
			ht[i] = a->historicoTempo[i].load(std::memory_order_relaxed);
		}
		std::atomic_thread_fence(std::memory_order_acquire);
		if (!(s & 1) && a->marcoSeq.load(std::memory_order_relaxed) == s)
			break;
	}
	if (!n)
		return 0;
	int melhor = -1, ultimo = 0;
	for (uint32_t i = 0; i < n; i++) {
		if (ht[i] > ht[ultimo])
			ultimo = int(i);
		if (hq[i] <= q && (melhor < 0 || hq[i] > hq[melhor] || (hq[i] == hq[melhor] && ht[i] > ht[melhor])))
			melhor = int(i);
	}
	const int m = melhor >= 0 ? melhor : ultimo;
	return ht[m] + int64_t((int64_t(q) - int64_t(hq[m])) * 1000000000LL / int64_t(a->taxa));
}

inline int64_t agoraNs()
{
	timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return int64_t(t.tv_sec) * 1000000000 + t.tv_nsec;
}

// --- o socket ----------------------------------------------------------------

// (LUME_MIDIA troca o lugar: os testes rodam um servidor só deles.)
inline std::string caminhoSocket()
{
	if (const char *e = getenv("LUME_MIDIA"); e && *e)
		return e;
	const char *r = getenv("XDG_RUNTIME_DIR");
	std::string d = r && *r ? r : "/tmp";
	if (!r || !*r)
		d += "/lume-midia-" + std::to_string(getuid());
	return d + "/lume-midia";
}

// Manda uma linha (e um descritor junto, se fd >= 0).
inline bool mandarLinha(int s, const std::string &linha, int fd = -1)
{
	std::string l = linha + "\n";
	iovec io{const_cast<char *>(l.data()), l.size()};
	msghdr m{};
	m.msg_iov = &io;
	m.msg_iovlen = 1;
	alignas(cmsghdr) char ctl[CMSG_SPACE(sizeof(int))];
	if (fd >= 0) {
		std::memset(ctl, 0, sizeof ctl);
		m.msg_control = ctl;
		m.msg_controllen = sizeof ctl;
		cmsghdr *c = CMSG_FIRSTHDR(&m);
		c->cmsg_level = SOL_SOCKET;
		c->cmsg_type = SCM_RIGHTS;
		c->cmsg_len = CMSG_LEN(sizeof(int));
		std::memcpy(CMSG_DATA(c), &fd, sizeof(int));
	}
	return sendmsg(s, &m, 0) == ssize_t(l.size());
}

// Lê do socket até uma linha inteira (o resto fica em "resto"); um
// descritor que venha junto vai para *fd.
inline bool lerLinha(int s, std::string &resto, std::string &linha, int *fd = nullptr)
{
	for (;;) {
		const size_t k = resto.find('\n');
		if (k != std::string::npos) {
			linha = resto.substr(0, k);
			resto.erase(0, k + 1);
			return true;
		}
		char buf[4096];
		iovec io{buf, sizeof buf};
		msghdr m{};
		m.msg_iov = &io;
		m.msg_iovlen = 1;
		alignas(cmsghdr) char ctl[CMSG_SPACE(sizeof(int) * 4)];
		m.msg_control = ctl;
		m.msg_controllen = sizeof ctl;
		const ssize_t n = recvmsg(s, &m, 0);
		if (n <= 0)
			return false;
		for (cmsghdr *c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c))
			if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
				int recebido;
				std::memcpy(&recebido, CMSG_DATA(c), sizeof(int));
				if (fd && *fd < 0)
					*fd = recebido;
				else
					close(recebido);
			}
		resto.append(buf, size_t(n));
	}
}

// --- para os apps --------------------------------------------------------------

class Conexao
{
public:
	~Conexao() { fechar(); }

	bool conectar()
	{
		fechar();
		s_ = socket(AF_UNIX, SOCK_STREAM, 0);
		if (s_ < 0)
			return false;
		sockaddr_un e{};
		e.sun_family = AF_UNIX;
		const std::string c = caminhoSocket();
		if (c.size() >= sizeof e.sun_path)
			return false;
		std::strcpy(e.sun_path, c.c_str());
		if (connect(s_, reinterpret_cast<sockaddr *>(&e), sizeof e) < 0) {
			fechar();
			return false;
		}
		return true;
	}

	void fechar()
	{
		if (s_ >= 0)
			close(s_);
		s_ = -1;
		resto_.clear();
	}

	bool aberta() const { return s_ >= 0; }

	// Um pedido e a resposta (a linha "OK ..." ou "ERRO ...").
	std::string pedir(const std::string &linha, int fd = -1)
	{
		if (s_ < 0 || !mandarLinha(s_, linha, fd))
			return "ERRO sem o servidor";
		std::string r;
		if (!lerLinha(s_, resto_, r))
			return "ERRO sem o servidor";
		return r;
	}

	// LISTAR (e o que mais responde em várias linhas, até "FIM").
	std::vector<std::string> pedirLista(const std::string &linha)
	{
		std::vector<std::string> v;
		if (s_ < 0 || !mandarLinha(s_, linha))
			return v;
		std::string r;
		while (lerLinha(s_, resto_, r) && r != "FIM")
			v.push_back(r);
		return v;
	}

private:
	int s_ = -1;
	std::string resto_;
};

// Um nó de um app: toca (ou grava) pelo anel. A conexão fica aberta enquanto
// o nó existe: fechou (o app saiu), o servidor tira o nó.
class No
{
public:
	~No() { fechar(); }

	// tipo: "tocar" ou "gravar". capacidade: quadros do anel (potência de 2).
	bool abrir(const std::string &tipo, const std::string &nome, uint32_t canais = 2, uint32_t capacidade = 8192)
	{
		fechar();
		if (!con_.conectar())
			return false;
		tam_ = tamanhoAnel(canais, capacidade);
		const int fd = memfd_create("lume-midia", 0);
		if (fd < 0 || ftruncate(fd, off_t(tam_)) < 0) {
			if (fd >= 0)
				close(fd);
			return false;
		}
		void *p = mmap(nullptr, tam_, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		if (p == MAP_FAILED) {
			close(fd);
			return false;
		}
		a_ = static_cast<Anel *>(p);
		std::memset(static_cast<void *>(a_), 0, sizeof(Anel));
		a_->canais = canais;
		a_->capacidade = capacidade;
		a_->taxa = TAXA;
		a_->magico = MAGICO;
		std::string nomeLimpo = nome;
		for (char &c : nomeLimpo)
			if (c == ' ' || c == '\n')
				c = '_';
		const std::string r = con_.pedir("NO " + tipo + " " + nomeLimpo + " " + std::to_string(canais), fd);
		close(fd);
		if (r.rfind("OK ", 0) != 0) {
			erro_ = r;
			fechar();
			return false;
		}
		id_ = std::atoi(r.c_str() + 3);
		return true;
	}

	void fechar()
	{
		con_.fechar();
		if (a_)
			munmap(a_, tam_);
		a_ = nullptr;
		id_ = -1;
	}

	bool aberto() const { return a_ && !a_->fechado.load(); }
	int id() const { return id_; }
	Anel *anel() { return a_; }
	Conexao &conexao() { return con_; }
	const std::string &erro() const { return erro_; }

	// Sem esperar: quantos couberam (tocar) ou quantos havia (gravar).
	uint32_t escrever(const float *x, uint32_t n) { return a_ ? escreverAnel(a_, x, n) : 0; }
	uint32_t ler(float *x, uint32_t n) { return a_ ? lerAnel(a_, x, n) : 0; }

	// Esperando (aos pedacinhos de 1 ms) até tudo caber.
	bool escreverTudo(const float *x, uint32_t n)
	{
		while (n && aberto()) {
			const uint32_t k = escrever(x, n);
			x += size_t(k) * a_->canais;
			n -= k;
			if (n)
				usleep(1000);
		}
		return n == 0;
	}

	// Quanto do que já foi escrito ainda não tocou (em quadros).
	uint32_t naFila() const { return a_ ? uint32_t(a_->escrito.load() - a_->lido.load()) : 0; }

	// Quando o quadro q (contado desde o começo do anel) toca: ns no
	// CLOCK_MONOTONIC (vale para os quadros dos últimos 170 ms).
	int64_t quandoToca(uint64_t q) const { return a_ ? quandoTocaNoAnel(a_, q) : 0; }

	float nivel(int canal) const { return a_ ? bitsParaFloat(a_->nivel[canal & 1].load()) : 0; }

private:
	Conexao con_;
	Anel *a_ = nullptr;
	size_t tam_ = 0;
	int id_ = -1;
	std::string erro_;
};

} // namespace midia
