/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * As contas da tela cheia direto na placa (direto-contas.h), sem placa de
 * vídeo: a decisão a partir das condições (cada uma falhando sozinha dá o
 * motivo dela, duas dão a primeira, sem tela dá sem-drm só com o resto
 * valendo), a escala fracionária com o viewporter, o plano com e sem a
 * IN_FORMATS e o modificador implícito, a lista de recusados, o blob da
 * IN_FORMATS (e os errados), a tabela do feedback (16 bytes por par, os
 * bytes certos), os índices da tranche de scanout e quando cada buffer sai
 * da tela (as referências de cada troca direta, uma vez cada, num sorteio
 * longo). No CI, no passo do compositor (também com o ASan e o UBSan):
 *
 *   cc -std=c11 -O2 -Wall -Wextra -Werror -Iapp/lume-moldura \
 *       -o direto-contas tests/direto-contas.c -lm && ./direto-contas
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "direto-contas.h"

static int falhas, casos;

static void
conferir(bool ok, const char *o_que)
{
	casos++;
	if (ok) {
		printf("ok: %s\n", o_que);
	} else {
		printf("FALHOU: %s\n", o_que);
		falhas++;
	}
}

static uint32_t semente = 4242;

static int
sorteio(int n)
{
	semente = semente * 1103515245u + 12345u;
	return (int)((semente >> 16) % (uint32_t)n);
}

#define X_TILED 0x0100000000000001ull	/* um modificador de mentira */

static const struct direto_par PLANO[] = {
	{ DIRETO_XRGB8888, DIRETO_MOD_LINEAR },
	{ DIRETO_XRGB8888, X_TILED },
	{ DIRETO_ARGB8888, DIRETO_MOD_LINEAR },
};
#define NPLANO 3

/* Uma tela de 1920x1080 na escala 1, com uma janela que vai direto. */
static struct direto_cond
boa(void)
{
	struct direto_cond c;
	memset(&c, 0, sizeof(c));
	c.drm = c.propria = c.modo_ligado = c.cheia = c.dmabuf = c.assentada = c.opaca = true;
	c.buf_w = c.modo_w = 1920;
	c.buf_h = c.modo_h = 1080;
	c.buf_escala = 1;
	c.tela_escala = 1;
	c.vsw = c.vsh = -1;
	c.vdw = c.vdh = -1;
	c.formato = DIRETO_XRGB8888;
	c.mod = DIRETO_MOD_LINEAR;
	c.plano = PLANO;
	c.nplano = NPLANO;
	return c;
}

static void
motivo(const struct direto_cond *c, enum direto_motivo quer, const char *o_que)
{
	char t[160];
	enum direto_motivo m = direto_decidir(c);
	snprintf(t, sizeof(t), "%s: %s (quer %s)", o_que, direto_motivo_nome(m),
	    direto_motivo_nome(quer));
	conferir(m == quer, t);
}

static void
decisao(void)
{
	struct direto_cond c = boa();
	motivo(&c, DIR_SIM, "tudo valendo");

	/* Cada condição falhando sozinha. */
#define SO(campo, valor, quer) do { c = boa(); c.campo = valor; motivo(&c, quer, #campo); } while (0)
	SO(propria, false, DIR_OUTRA_PLACA);
	SO(cheia, false, DIR_SEM_CHEIA);
	SO(janela_por_cima, true, DIR_JANELA);
	SO(dmabuf, false, DIR_SEM_DMABUF);
	SO(sub, true, DIR_SUBSUPERFICIE);
	SO(popup, true, DIR_POPUP);
	SO(x11, true, DIR_X11);
	SO(camada, true, DIR_CAMADA);
	SO(menu, true, DIR_MENU);
	SO(arrasto, true, DIR_ARRASTO);
	SO(intensidade, 0.4f, DIR_TINTA);
	SO(assentada, false, DIR_ASSENTANDO);
	SO(buf_w, 1280, DIR_TAMANHO);
	SO(buf_h, 720, DIR_TAMANHO);
	SO(buf_escala, 2, DIR_ESCALA);
	SO(tela_escala, 1.25f, DIR_ESCALA);
	SO(transformacao, 1, DIR_TRANSFORMACAO);
	SO(invertida, true, DIR_TRANSFORMACAO);
	SO(dx, 3, DIR_POSICAO);
	SO(dy, -1, DIR_POSICAO);
	SO(opaca, false, DIR_ALFA);
	SO(cursor_pintado, true, DIR_CURSOR);
	SO(bloqueada, true, DIR_BLOQUEADA);
	SO(animando, true, DIR_ANIMANDO);
	SO(foto, true, DIR_FOTO);
	SO(captura, true, DIR_CAPTURA);
	SO(formato, DIRETO_XBGR8888, DIR_FORMATO);
	SO(mod, 0x0200000000000005ull, DIR_FORMATO);
	SO(desligado, true, DIR_DESLIGADO);
	SO(modo_ligado, false, DIR_MODESET);
#undef SO

	/* Duas falhando: a primeira na ordem. */
	c = boa();
	c.intensidade = 1;
	c.cursor_pintado = true;
	motivo(&c, DIR_TINTA, "a tinta e o cursor: a tinta");
	c = boa();
	c.dmabuf = false;
	c.opaca = false;
	motivo(&c, DIR_SEM_DMABUF, "wl_shm com alfa: sem-dmabuf");
	c = boa();
	c.desligado = true;
	c.formato = DIRETO_XBGR8888;
	motivo(&c, DIR_FORMATO, "o formato antes de desligado");
	c = boa();
	c.propria = false;
	c.cheia = false;
	motivo(&c, DIR_OUTRA_PLACA, "outra placa primeiro");

	/* Sem tela: sem-drm só com o resto valendo; o plano não conta. */
	c = boa();
	c.drm = false;
	c.propria = false;
	c.modo_ligado = false;
	c.nplano = 0;
	motivo(&c, DIR_SEM_DRM, "sem tela, tudo valendo: sem-drm");
	c.intensidade = 1;
	motivo(&c, DIR_TINTA, "sem tela com a tinta: tinta");
	c.intensidade = 0;
	c.desligado = true;
	motivo(&c, DIR_DESLIGADO, "sem tela e desligado: desligado");
	c.desligado = false;
	c.dmabuf = false;
	motivo(&c, DIR_SEM_DMABUF, "sem tela com wl_shm: sem-dmabuf");

	/* O implícito, os recusados e o feedback (ignorar o formato). */
	c = boa();
	c.mod = DIRETO_MOD_INVALIDO;
	motivo(&c, DIR_SIM, "o implícito com o formato no plano");
	c.formato = DIRETO_ABGR8888;
	motivo(&c, DIR_FORMATO, "o implícito sem o formato no plano");
	c.ignorar_formato = true;
	motivo(&c, DIR_SIM, "ignorando o formato (o feedback)");
	struct direto_par rec[DIRETO_MAX_RECUSADOS];
	int nr = 0;
	conferir(direto_pares_por(rec, &nr, DIRETO_MAX_RECUSADOS, DIRETO_XRGB8888, X_TILED) && nr == 1,
	    "um recusado");
	conferir(direto_pares_por(rec, &nr, DIRETO_MAX_RECUSADOS, DIRETO_XRGB8888, X_TILED) && nr == 1,
	    "o mesmo recusado não repete");
	c = boa();
	c.mod = X_TILED;
	motivo(&c, DIR_SIM, "o X_TILED no plano");
	c.recusados = rec;
	c.nrecusados = nr;
	motivo(&c, DIR_RECUSADO, "o X_TILED recusado na tela");
	c.mod = DIRETO_MOD_LINEAR;
	motivo(&c, DIR_SIM, "o linear não foi recusado");
	conferir(direto_so_formato(DIR_FORMATO) && direto_so_formato(DIR_RECUSADO) &&
	    !direto_so_formato(DIR_TINTA) && !direto_so_formato(DIR_SIM), "direto_so_formato");
	for (int i = 0; i < DIRETO_MAX_RECUSADOS - 1; i++)
		direto_pares_por(rec, &nr, DIRETO_MAX_RECUSADOS, DIRETO_ARGB8888, (uint64_t)i + 100);
	conferir(nr == DIRETO_MAX_RECUSADOS &&
	    !direto_pares_por(rec, &nr, DIRETO_MAX_RECUSADOS, DIRETO_ABGR8888, 7) &&
	    nr == DIRETO_MAX_RECUSADOS, "a lista cheia não passa do limite");

	/* Sem a IN_FORMATS: cada formato do plano com o linear e o implícito. */
	struct direto_par sem[] = {
		{ DIRETO_XRGB8888, DIRETO_MOD_LINEAR }, { DIRETO_XRGB8888, DIRETO_MOD_INVALIDO },
	};
	conferir(direto_aceito(sem, 2, DIRETO_XRGB8888, DIRETO_MOD_LINEAR) &&
	    direto_aceito(sem, 2, DIRETO_XRGB8888, DIRETO_MOD_INVALIDO) &&
	    !direto_aceito(sem, 2, DIRETO_XRGB8888, X_TILED) &&
	    !direto_aceito(sem, 2, DIRETO_ARGB8888, DIRETO_MOD_LINEAR),
	    "sem a IN_FORMATS: o linear e o implícito dos formatos do plano");
}

static void
escalas(void)
{
	/* 2x: o buffer na escala 2 cobre a tela de 1920x1080 (960x540 lógicos). */
	struct direto_cond c = boa();
	c.buf_escala = 2;
	c.tela_escala = 2;
	motivo(&c, DIR_SIM, "escala 2 com buffer na escala 2");
	/* 1,25: o buffer do tamanho do modo, escala 1, e o destino do
	 * viewporter no tamanho lógico (1536x864). */
	c = boa();
	c.tela_escala = 1.25f;
	motivo(&c, DIR_ESCALA, "1,25 sem o viewporter");
	c.vdw = 1536;
	c.vdh = 864;
	motivo(&c, DIR_SIM, "1,25 com o destino 1536x864");
	c.vdw = 1535;
	motivo(&c, DIR_VIEWPORT, "1,25 com o destino 1535x864: estica");
	/* A fonte do viewporter: o buffer inteiro passa; um pedaço corta. */
	c = boa();
	c.vsx = 0;
	c.vsy = 0;
	c.vsw = 1920;
	c.vsh = 1080;
	motivo(&c, DIR_SIM, "a fonte do viewporter no buffer inteiro");
	c.vsx = 10;
	motivo(&c, DIR_VIEWPORT, "a fonte cortando 10 pixels");
	c = boa();
	c.buf_escala = 2;
	c.tela_escala = 2;
	c.vsw = 960;
	c.vsh = 540;
	c.vsx = c.vsy = 0;
	motivo(&c, DIR_SIM, "escala 2: a fonte 960x540 é o buffer inteiro");
	c.vsw = 959.5;
	motivo(&c, DIR_VIEWPORT, "escala 2: a fonte 959,5 corta");
	/* Um destino no tamanho de outra tela (estica). */
	c = boa();
	c.vdw = 1280;
	c.vdh = 720;
	motivo(&c, DIR_VIEWPORT, "o destino 1280x720 numa tela 1920x1080");
}

static void
nomes(void)
{
	bool todos = true;
	for (int a = DIR_SIM; a <= DIR_MODESET; a++) {
		const char *n = direto_motivo_nome((enum direto_motivo)a);
		if (strcmp(n, "?") == 0 || strchr(n, ' ') != NULL || strchr(n, ')') != NULL)
			todos = false;
		for (int b = DIR_SIM; b < a; b++)
			if (strcmp(n, direto_motivo_nome((enum direto_motivo)b)) == 0)
				todos = false;
	}
	conferir(todos, "um nome curto, sem espaço e diferente para cada motivo");
	conferir(strcmp(direto_motivo_nome(DIR_TINTA), "tinta") == 0 &&
	    strcmp(direto_motivo_nome(DIR_FORMATO), "formato") == 0 &&
	    strcmp(direto_motivo_nome(DIR_CURSOR), "cursor") == 0 &&
	    strcmp(direto_motivo_nome(DIR_SEM_DMABUF), "sem-dmabuf") == 0 &&
	    strcmp(direto_motivo_nome(DIR_SEM_DRM), "sem-drm") == 0, "os nomes da especificação");
	conferir(strcmp(direto_motivo_nome((enum direto_motivo)99), "?") == 0, "um motivo que não existe");
}

/* Um blob da IN_FORMATS: o cabeçalho, os formatos e os modificadores. */
static size_t
blob(uint8_t *b, size_t cap, const uint32_t *f, int nf, const uint64_t *bits,
    const uint32_t *desde, const uint64_t *mods, int nm)
{
	uint32_t cab[6] = { 1, 0, (uint32_t)nf, 24, (uint32_t)nm, 0 };
	size_t of = 24, om = of + (size_t)nf * 4;
	om = (om + 7) & ~(size_t)7;
	cab[5] = (uint32_t)om;
	size_t n = om + (size_t)nm * 24;
	if (n > cap)
		return 0;
	memset(b, 0, n);
	memcpy(b, cab, sizeof(cab));
	memcpy(b + of, f, (size_t)nf * 4);
	for (int i = 0; i < nm; i++) {
		memcpy(b + om + (size_t)i * 24, &bits[i], 8);
		memcpy(b + om + (size_t)i * 24 + 8, &desde[i], 4);
		memcpy(b + om + (size_t)i * 24 + 16, &mods[i], 8);
	}
	return n;
}

static void
in_formats(void)
{
	uint8_t b[512];
	const uint32_t f[] = { DIRETO_XRGB8888, DIRETO_ARGB8888, 0x3231564e /* NV12 */ };
	/* O linear com os três; o X_TILED com o XRGB e o NV12 (bits 0 e 2);
	 * um terceiro desde o formato 1 (só o ARGB, bit 0). */
	const uint64_t bits[] = { 0x7, 0x5, 0x1 };
	const uint32_t desde[] = { 0, 0, 1 };
	const uint64_t mods[] = { DIRETO_MOD_LINEAR, X_TILED, 0x0300000000000002ull };
	size_t n = blob(b, sizeof(b), f, 3, bits, desde, mods, 3);
	struct direto_par p[16];
	int k = direto_in_formats(b, n, NULL, 0, p, 16);
	conferir(k == 6, "IN_FORMATS: 6 pares (todos os formatos)");
	conferir(direto_pares_tem(p, k, DIRETO_XRGB8888, DIRETO_MOD_LINEAR) &&
	    direto_pares_tem(p, k, DIRETO_XRGB8888, X_TILED) &&
	    !direto_pares_tem(p, k, DIRETO_ARGB8888, X_TILED) &&
	    direto_pares_tem(p, k, DIRETO_ARGB8888, 0x0300000000000002ull) &&
	    direto_pares_tem(p, k, 0x3231564e, X_TILED), "IN_FORMATS: os bits e o deslocamento");
	const uint32_t quero[] = { DIRETO_XRGB8888, DIRETO_ARGB8888 };
	k = direto_in_formats(b, n, quero, 2, p, 16);
	conferir(k == 4 && !direto_pares_tem(p, k, 0x3231564e, X_TILED),
	    "IN_FORMATS: só os formatos que a moldura usa");
	k = direto_in_formats(b, n, quero, 2, p, 2);
	conferir(k == 2, "IN_FORMATS: não passa do limite da lista");
	conferir(direto_in_formats(b, 20, NULL, 0, p, 16) < 0, "IN_FORMATS curto demais: errado");
	conferir(direto_in_formats(b, n - 1, NULL, 0, p, 16) < 0,
	    "IN_FORMATS com os modificadores além do fim: errado");
	conferir(direto_in_formats(NULL, 0, NULL, 0, p, 16) < 0, "IN_FORMATS sem blob: errado");
	uint32_t v = 2;
	memcpy(b, &v, 4);
	conferir(direto_in_formats(b, n, NULL, 0, p, 16) < 0, "IN_FORMATS de outra versão: errado");
	v = 1;
	memcpy(b, &v, 4);
	/* Um bit além dos formatos (desde 2, bit 5): não entra. */
	const uint64_t bits2[] = { 0x21 };
	const uint32_t desde2[] = { 2 };
	const uint64_t mods2[] = { X_TILED };
	n = blob(b, sizeof(b), f, 3, bits2, desde2, mods2, 1);
	k = direto_in_formats(b, n, NULL, 0, p, 16);
	conferir(k == 1 && direto_pares_tem(p, k, 0x3231564e, X_TILED),
	    "IN_FORMATS: um bit além dos formatos não entra");
}

static void
tabela(void)
{
	const struct direto_par t[] = {
		{ DIRETO_ARGB8888, DIRETO_MOD_INVALIDO },
		{ DIRETO_XRGB8888, DIRETO_MOD_LINEAR },
		{ DIRETO_XRGB8888, X_TILED },
		{ DIRETO_XRGB8888, DIRETO_MOD_INVALIDO },
		{ DIRETO_ABGR8888, DIRETO_MOD_LINEAR },
	};
	uint8_t b[5 * 16 + 8];
	memset(b, 0xee, sizeof(b));
	size_t n = direto_tabela(t, 5, b, sizeof(b));
	conferir(n == 80, "a tabela: 16 bytes por par");
	bool certos = true;
	for (int i = 0; i < 5; i++) {
		uint32_t f, pad;
		uint64_t mod;
		memcpy(&f, b + i * 16, 4);
		memcpy(&pad, b + i * 16 + 4, 4);
		memcpy(&mod, b + i * 16 + 8, 8);
		if (f != t[i].formato || pad != 0 || mod != t[i].mod)
			certos = false;
	}
	conferir(certos, "a tabela: o formato, 4 bytes zerados e o modificador");
	conferir(b[80] == 0xee, "a tabela não escreve além dos pares");
	conferir(direto_tabela(t, 5, b, 40) == 32, "a tabela num espaço curto: só os pares inteiros");

	uint16_t idx[8];
	struct direto_par rec[] = { { DIRETO_XRGB8888, X_TILED } };
	int k = direto_tranche_scanout(t, 5, PLANO, NPLANO, NULL, 0, idx, 8);
	conferir(k == 2 && idx[0] == 1 && idx[1] == 2,
	    "a tranche de scanout: os explícitos do plano (sem o implícito, sem o ABGR)");
	k = direto_tranche_scanout(t, 5, PLANO, NPLANO, rec, 1, idx, 8);
	conferir(k == 1 && idx[0] == 1, "a tranche de scanout sem os recusados");
	k = direto_tranche_scanout(t, 5, PLANO, 0, NULL, 0, idx, 8);
	conferir(k == 0, "sem o plano, a tranche vazia");
}

/* As referências de cada troca direta: soltas uma vez cada, e só quando o
 * buffer já não está na tela nem no ar. */
static int refs[6];

static void
largar(const void *solta[2], int n, bool *ok)
{
	for (int i = 0; i < n; i++) {
		int k = (int)((const int *)solta[i] - refs);
		if (k < 0 || k >= 6 || refs[k] <= 0)
			*ok = false;
		else
			refs[k]--;
	}
}

static void
bufs(void)
{
	struct direto_bufs e;
	const void *s[2];
	const void *a = &refs[0], *b = &refs[1];
	memset(&e, 0, sizeof(e));
	direto_bufs_direta(&e, a);
	conferir(direto_bufs_virou(&e, s) == 0 && e.tela == a, "A direto: na tela, nada solto");
	direto_bufs_direta(&e, b);
	conferir(e.tela == a, "B no ar: A ainda na tela (o release espera)");
	int n = direto_bufs_virou(&e, s);
	conferir(n == 1 && s[0] == a && e.tela == b, "a troca de B terminou: A solto");
	conferir(direto_bufs_composta(&e, false, s) == 0 && e.tela == b,
	    "um composto no ar: B ainda na tela");
	n = direto_bufs_virou(&e, s);
	conferir(n == 1 && s[0] == b && e.tela == NULL, "o composto terminou: B solto");
	conferir(direto_bufs_virou(&e, s) == 0, "um evento sem troca no ar: nada");
	direto_bufs_direta(&e, a);
	direto_bufs_virou(&e, s);
	direto_bufs_direta(&e, a);
	n = direto_bufs_virou(&e, s);
	conferir(n == 1 && s[0] == a && e.tela == a, "A duas vezes: uma referência sai, A fica");
	direto_bufs_direta(&e, b);
	n = direto_bufs_composta(&e, true, s);
	conferir(n == 2 && e.tela == NULL && e.voo == NULL, "o modeset: o da tela e o do ar saem");
	direto_bufs_direta(&e, a);
	direto_bufs_virou(&e, s);
	n = direto_bufs_tudo(&e, s);
	conferir(n == 1 && s[0] == a, "a tela sai: o da tela solto");

	/* Um sorteio longo: trocas diretas de 6 buffers, compostas, modesets
	 * e os eventos; cada referência solta uma vez, e nunca a de um buffer
	 * na tela ou no ar. */
	bool ok = true;
	memset(&e, 0, sizeof(e));
	memset(refs, 0, sizeof(refs));
	bool no_ar = false;
	for (int passo = 0; passo < 20000 && ok; passo++) {
		int o = sorteio(10);
		if (no_ar && o < 6) {
			largar(s, direto_bufs_virou(&e, s), &ok);
			no_ar = false;
		} else if (!no_ar && o < 6) {
			int k = sorteio(6);
			refs[k]++;
			direto_bufs_direta(&e, &refs[k]);
			no_ar = true;
		} else if (!no_ar && o < 9) {
			largar(s, direto_bufs_composta(&e, false, s), &ok);
			no_ar = true;
		} else {
			/* (O modeset: a troca no ar, se havia, foi esquecida.) */
			largar(s, direto_bufs_composta(&e, true, s), &ok);
			no_ar = false;
		}
		if (e.tela != NULL && *(const int *)e.tela <= 0)
			ok = false;
		if (e.voo != NULL && *(const int *)e.voo <= 0)
			ok = false;
	}
	largar(s, direto_bufs_tudo(&e, s), &ok);
	for (int k = 0; k < 6; k++)
		if (refs[k] != 0)
			ok = false;
	conferir(ok, "20000 passos sorteados: cada referência solta uma vez, nenhuma na tela");
}

int
main(void)
{
	decisao();
	escalas();
	nomes();
	in_formats();
	tabela();
	bufs();
	printf("%d casos, %d falhas\n", casos, falhas);
	return falhas ? 1 : 0;
}
