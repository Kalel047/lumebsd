/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * O leitor de XCursor do lume-moldura (app/lume-moldura/xcursor-contas.h)
 * sem a moldura, e o tema de mentira do teste do cursor.
 *
 *   tests/xcursor-contas              o teste de unidade do leitor
 *   tests/xcursor-contas --tema PASTA escreve o tema de mentira em PASTA
 *
 * O teste: um arquivo válido (dois tamanhos e um comentário: os pixels,
 * o ponto quente e o atraso), a escolha do tamanho mais perto (o empate
 * vai para o maior), uma animação de três quadros, o arquivo cortado em
 * cada tamanho possível, a tabela apontando para fora, uma tabela de
 * tamanho absurdo, imagens de lado zero e gigantes, o ponto quente fora,
 * o pedaço que não bate com a tabela, a cor maior que o alfa, e uns
 * milhares de arquivos estragados ao acaso (com uma semente fixa) que não
 * podem ler fora do buffer (rode com -fsanitize=address,undefined para
 * conferir) e, quando passam, dão imagens dentro dos limites.
 *
 * O tema (PASTA/lume-teste e PASTA/lume-teste-base, para o
 * tests/moldura.sh e o tests/cursor-cliente.c): o lume-teste herda o
 * lume-teste-base (e a si mesmo e um tema que não existe, para o laço e a
 * falta), e o base herda o lume-teste de volta (outro laço).
 *   lume-teste/cursors/pointer      24, azul (2060c0), ponta (3, 2)
 *   lume-teste/cursors/help         cortado no meio (estragado)
 *   lume-teste-base/cursors/default 24 tijolo (c03020) e 48 verde (30a040)
 *   lume-teste-base/cursors/text    24, roxo (8040a0), ponta no meio
 *   lume-teste-base/cursors/left_side  24, oliva (a0a020) (o nome antigo
 *                                   do w-resize)
 *   lume-teste-base/cursors/wait    3 quadros de 24, vermelho, verde e
 *                                   azul puros, 60 ms cada
 *
 * No CI, no passo do compositor:
 *   cc -std=c11 -O2 -Wall -Wextra -Werror -Iapp/lume-moldura \
 *       -o xcursor-contas tests/xcursor-contas.c && ./xcursor-contas
 */
#include <sys/stat.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "xcursor-contas.h"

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

/* --- escrever arquivos XCursor ------------------------------------------- */

/* Uma imagem para escrever: cor sólida (0xAARRGGBB) ou um pixel por vez. */
struct img_teste {
	uint32_t nominal, w, h, hx, hy, atraso;
	uint32_t cor;
};

struct arq {
	uint8_t *b;
	size_t n, cap;
};

static void
por32(struct arq *a, uint32_t v)
{
	if (a->n + 4 > a->cap) {
		a->cap = a->cap ? a->cap * 2 : 256;
		while (a->cap < a->n + 4)
			a->cap *= 2;
		a->b = realloc(a->b, a->cap);
		if (a->b == NULL)
			exit(2);
	}
	a->b[a->n++] = (uint8_t)v;
	a->b[a->n++] = (uint8_t)(v >> 8);
	a->b[a->n++] = (uint8_t)(v >> 16);
	a->b[a->n++] = (uint8_t)(v >> 24);
}

/* Um arquivo com as imagens (e um comentário no começo, se "comentario"). */
static struct arq
escrever(const struct img_teste *im, int n, bool comentario)
{
	struct arq a = { 0 };
	int ntoc = n + (comentario ? 1 : 0);
	por32(&a, XCURSOR_MAGIC);
	por32(&a, XCURSOR_CAB_ARQUIVO);
	por32(&a, 1);
	por32(&a, (uint32_t)ntoc);
	/* A tabela, com as posições já contadas. */
	uint32_t pos = XCURSOR_CAB_ARQUIVO + (uint32_t)ntoc * 12;
	static const char texto[] = "domínio público, para o teste";
	uint32_t ltexto = (uint32_t)strlen(texto), lcom = (20 + ltexto + 3) & ~3u;
	if (comentario) {
		por32(&a, XCURSOR_COMENTARIO);
		por32(&a, 3);
		por32(&a, pos);
		pos += lcom;
	}
	for (int i = 0; i < n; i++) {
		por32(&a, XCURSOR_IMAGEM);
		por32(&a, im[i].nominal);
		por32(&a, pos);
		pos += XCURSOR_CAB_IMAGEM + im[i].w * im[i].h * 4;
	}
	if (comentario) {
		por32(&a, 20);
		por32(&a, XCURSOR_COMENTARIO);
		por32(&a, 3);
		por32(&a, 1);
		por32(&a, ltexto);
		for (uint32_t k = 0; k < lcom - 20; k += 4) {
			uint32_t v = 0;
			for (uint32_t j = 0; j < 4 && k + j < ltexto; j++)
				v |= (uint32_t)(uint8_t)texto[k + j] << (8 * j);
			por32(&a, v);
		}
	}
	for (int i = 0; i < n; i++) {
		por32(&a, XCURSOR_CAB_IMAGEM);
		por32(&a, XCURSOR_IMAGEM);
		por32(&a, im[i].nominal);
		por32(&a, 1);
		por32(&a, im[i].w);
		por32(&a, im[i].h);
		por32(&a, im[i].hx);
		por32(&a, im[i].hy);
		por32(&a, im[i].atraso);
		for (uint32_t k = 0; k < im[i].w * im[i].h; k++)
			/* um pixel diferente no canto, para conferir a ordem */
			por32(&a, k == 0 ? 0x80402010u : im[i].cor);
	}
	return a;
}

static void
gravar(const char *caminho, const struct arq *a, size_t n)
{
	FILE *f = fopen(caminho, "wb");
	if (f == NULL || fwrite(a->b, 1, n, f) != n || fclose(f) != 0) {
		fprintf(stderr, "xcursor-contas: não gravou %s: %s\n", caminho, strerror(errno));
		exit(2);
	}
}

static void
pasta(const char *c)
{
	if (mkdir(c, 0755) != 0 && errno != EEXIST) {
		fprintf(stderr, "xcursor-contas: não criou %s: %s\n", c, strerror(errno));
		exit(2);
	}
}

static void
texto(const char *caminho, const char *t)
{
	struct arq a = { (uint8_t *)(uintptr_t)t, strlen(t), 0 };
	gravar(caminho, &a, a.n);
}

static int
fazer_tema(const char *dir)
{
	char c[4096];
	pasta(dir);
	snprintf(c, sizeof(c), "%s/lume-teste", dir);
	pasta(c);
	snprintf(c, sizeof(c), "%s/lume-teste/cursors", dir);
	pasta(c);
	snprintf(c, sizeof(c), "%s/lume-teste-base", dir);
	pasta(c);
	snprintf(c, sizeof(c), "%s/lume-teste-base/cursors", dir);
	pasta(c);
	snprintf(c, sizeof(c), "%s/lume-teste/index.theme", dir);
	texto(c, "[Icon Theme]\nName=Lume teste\n"
	    "Inherits = lume-teste, lume-teste-base;lume-teste-falta\n");
	snprintf(c, sizeof(c), "%s/lume-teste-base/index.theme", dir);
	texto(c, "[Outra Coisa]\nInherits=nada\n[Icon Theme]\nName=Base\nInherits=lume-teste\n");

	const struct img_teste ponteiro = { 24, 24, 24, 3, 2, 0, 0xff2060c0u };
	struct arq a = escrever(&ponteiro, 1, true);
	snprintf(c, sizeof(c), "%s/lume-teste/cursors/pointer", dir);
	gravar(c, &a, a.n);
	snprintf(c, sizeof(c), "%s/lume-teste/cursors/help", dir);
	gravar(c, &a, a.n / 2);
	free(a.b);

	const struct img_teste padrao[] = {
		{ 24, 24, 24, 1, 1, 0, 0xffc03020u },
		{ 48, 48, 48, 2, 2, 0, 0xff30a040u },
	};
	a = escrever(padrao, 2, false);
	snprintf(c, sizeof(c), "%s/lume-teste-base/cursors/default", dir);
	gravar(c, &a, a.n);
	free(a.b);

	const struct img_teste txt = { 24, 24, 24, 12, 12, 0, 0xff8040a0u };
	a = escrever(&txt, 1, false);
	snprintf(c, sizeof(c), "%s/lume-teste-base/cursors/text", dir);
	gravar(c, &a, a.n);
	free(a.b);

	const struct img_teste lado = { 24, 24, 24, 0, 12, 0, 0xffa0a020u };
	a = escrever(&lado, 1, false);
	snprintf(c, sizeof(c), "%s/lume-teste-base/cursors/left_side", dir);
	gravar(c, &a, a.n);
	free(a.b);

	const struct img_teste espera[] = {
		{ 24, 24, 24, 12, 12, 60, 0xffff0000u },
		{ 24, 24, 24, 12, 12, 60, 0xff00ff00u },
		{ 24, 24, 24, 12, 12, 60, 0xff0000ffu },
	};
	a = escrever(espera, 3, false);
	snprintf(c, sizeof(c), "%s/lume-teste-base/cursors/wait", dir);
	gravar(c, &a, a.n);
	free(a.b);
	printf("o tema de mentira em %s\n", dir);
	return 0;
}

/* --- os testes ------------------------------------------------------------ */

static bool
pixel_bgra(const uint8_t *p, int b, int g, int r, int a)
{
	return p[0] == b && p[1] == g && p[2] == r && p[3] == a;
}

static void
valido(void)
{
	const struct img_teste im[] = {
		{ 24, 24, 24, 3, 4, 0, 0xff102030u },
		{ 48, 48, 48, 6, 8, 0, 0xffa0b0c0u },
	};
	struct arq a = escrever(im, 2, true);
	struct xcursor_img img;
	char m[128];

	const char *e = xcursor_ler(a.b, a.n, 24, &img);
	conferir(e == NULL && img.n == 1 && img.nominal == 24, "válido: o tamanho 24, um quadro");
	if (e == NULL) {
		const struct xcursor_quadro *q = &img.q[0];
		conferir(q->w == 24 && q->h == 24 && q->hx == 3 && q->hy == 4,
		    "válido: o lado e o ponto quente");
		/* 0xff102030: B 30, G 20, R 10, A ff */
		conferir(pixel_bgra(&q->px[4 * 5], 0x30, 0x20, 0x10, 0xff),
		    "válido: os pixels ARGB viram B, G, R, A");
		/* o canto 0x80402010: A 80, R 40, G 20, B 10 */
		conferir(pixel_bgra(q->px, 0x10, 0x20, 0x40, 0x80),
		    "válido: o primeiro pixel é o do canto de cima à esquerda");
		conferir(xcursor_ciclo(&img) == 0, "válido: um quadro não anima");
	}
	xcursor_soltar(&img);

	static const struct { int pedido, nominal; } casos_tam[] = {
		{ 48, 48 }, { 40, 48 }, { 36, 48 }, { 30, 24 }, { 10, 24 }, { 100, 48 }, { 0, 24 },
	};
	for (size_t i = 0; i < sizeof(casos_tam) / sizeof(casos_tam[0]); i++) {
		e = xcursor_ler(a.b, a.n, casos_tam[i].pedido, &img);
		snprintf(m, sizeof(m), "o pedido %d fica com o %d (no empate, o maior)",
		    casos_tam[i].pedido, casos_tam[i].nominal);
		conferir(e == NULL && img.nominal == casos_tam[i].nominal &&
		    img.q[0].w == casos_tam[i].nominal, m);
		xcursor_soltar(&img);
	}
	free(a.b);

	uint32_t noms[] = { 32, 16, 64 };
	conferir(xcursor_nominal_perto(noms, 3, 24) == 0, "nominal_perto: 24 entre 16 e 32 vai a 32");
	conferir(xcursor_nominal_perto(noms, 3, 47) == 0, "nominal_perto: 47 vai a 32");
	conferir(xcursor_nominal_perto(noms, 3, 49) == 2, "nominal_perto: 49 vai a 64");
	conferir(xcursor_nominal_perto(noms, 0, 24) == -1, "nominal_perto: sem nada, -1");
}

static void
animado(void)
{
	const struct img_teste im[] = {
		{ 32, 32, 32, 1, 1, 40, 0xffff0000u },
		{ 16, 16, 16, 1, 1, 0, 0xff000000u },	/* outro tamanho no meio */
		{ 32, 32, 32, 1, 1, 50, 0xff00ff00u },
		{ 32, 32, 32, 1, 1, 60, 0xff0000ffu },
	};
	struct arq a = escrever(im, 4, false);
	struct xcursor_img img;
	const char *e = xcursor_ler(a.b, a.n, 32, &img);
	conferir(e == NULL && img.n == 3, "animado: três quadros do 32 (o 16 fica de fora)");
	if (e == NULL) {
		conferir(img.q[0].atraso == 40 && img.q[1].atraso == 50 && img.q[2].atraso == 60,
		    "animado: os atrasos, na ordem da tabela");
		conferir(pixel_bgra(&img.q[1].px[8], 0, 0xff, 0, 0xff), "animado: o segundo quadro é o verde");
		conferir(xcursor_ciclo(&img) == 150, "animado: o ciclo de 150 ms");
	}
	xcursor_soltar(&img);
	free(a.b);
}

static void
cortado(void)
{
	const struct img_teste im[] = {
		{ 24, 8, 8, 1, 1, 0, 0xff102030u },
		{ 24, 8, 8, 1, 1, 10, 0xff102030u },
	};
	struct arq a = escrever(im, 2, true);
	int recusados = 0;
	for (size_t n = 0; n < a.n; n++) {
		/* Uma cópia do tamanho exato: o ASan pega uma leitura além. */
		uint8_t *b = malloc(n ? n : 1);
		memcpy(b, a.b, n);
		struct xcursor_img img;
		if (xcursor_ler(n ? b : NULL, n, 24, &img) != NULL)
			recusados++;
		xcursor_soltar(&img);
		free(b);
	}
	char m[128];
	snprintf(m, sizeof(m), "cortado: os %zu tamanhos menores que o arquivo são recusados", a.n);
	conferir(recusados == (int)a.n, m);
	free(a.b);
}

/* Um arquivo de um quadro com um número trocado no lugar "pos". */
static const char *
trocado(size_t pos, uint32_t v, struct xcursor_img *img)
{
	const struct img_teste im = { 24, 8, 8, 2, 3, 0, 0xff102030u };
	struct arq a = escrever(&im, 1, false);
	a.b[pos] = (uint8_t)v;
	a.b[pos + 1] = (uint8_t)(v >> 8);
	a.b[pos + 2] = (uint8_t)(v >> 16);
	a.b[pos + 3] = (uint8_t)(v >> 24);
	const char *e = xcursor_ler(a.b, a.n, 24, img);
	free(a.b);
	return e;
}

static void
estragados(void)
{
	struct xcursor_img img;
	/* Os lugares, num arquivo de um quadro sem comentário: o cabeçalho
	 * (0), a tabela (16: type, subtype, position) e a imagem (28: header,
	 * type, subtype, version, width, height, xhot, yhot, delay). */
	const size_t MAGIC = 0, CAB = 4, NTOC = 12, POS = 24, IMG = 28;
	conferir(trocado(MAGIC, 0x12345678u, &img) != NULL, "o magic errado");
	conferir(trocado(CAB, 8, &img) != NULL, "o cabeçalho menor que 16");
	conferir(trocado(CAB, 0xfffffff0u, &img) != NULL, "o cabeçalho maior que o arquivo");
	conferir(trocado(NTOC, 0, &img) != NULL, "a tabela vazia");
	conferir(trocado(NTOC, 0xffffffffu, &img) != NULL, "a tabela de tamanho absurdo");
	conferir(trocado(NTOC, 30, &img) != NULL, "a tabela maior que o arquivo");
	conferir(trocado(POS, 100000, &img) != NULL, "a tabela apontando para fora");
	conferir(trocado(POS, 0xfffffffcu, &img) != NULL, "a posição perto de 4 GiB (sem estouro)");
	conferir(trocado(POS, 0, &img) != NULL, "a posição no cabeçalho do arquivo");
	conferir(trocado(IMG, 8, &img) != NULL, "o cabeçalho da imagem menor que 36");
	conferir(trocado(IMG, 0x7fffffffu, &img) != NULL, "o cabeçalho da imagem enorme");
	conferir(trocado(IMG + 4, XCURSOR_COMENTARIO, &img) != NULL, "o pedaço com outro tipo");
	conferir(trocado(IMG + 8, 32, &img) != NULL, "o pedaço com outro tamanho nominal");
	conferir(trocado(IMG + 16, 0, &img) != NULL, "a largura zero");
	conferir(trocado(IMG + 16, 0x7fff, &img) != NULL, "a largura de 32767 (além do limite)");
	conferir(trocado(IMG + 20, 0xffffffffu, &img) != NULL, "a altura absurda (sem estouro)");
	conferir(trocado(IMG + 16, 9, &img) != NULL, "a largura maior que os pixels do arquivo");
	conferir(trocado(IMG + 24, 9, &img) != NULL, "o ponto quente fora da imagem");
	const char *e = trocado(IMG + 24, 8, &img);
	conferir(e == NULL && img.q[0].hx == 7, "o ponto quente igual ao lado fica no último pixel");
	xcursor_soltar(&img);
	e = trocado(IMG + 32, 0xffffffffu, &img);
	conferir(e == NULL && img.q[0].atraso == 0xffffffffu, "o atraso enorme é lido (a moldura limita)");
	xcursor_soltar(&img);

	/* A cor maior que o alfa (pré-multiplicado impossível): cortada. */
	const struct img_teste im = { 24, 2, 2, 0, 0, 0, 0x40ff8010u };
	struct arq a = escrever(&im, 1, false);
	e = xcursor_ler(a.b, a.n, 24, &img);
	conferir(e == NULL && pixel_bgra(&img.q[0].px[4], 0x10, 0x40, 0x40, 0x40),
	    "a cor maior que o alfa fica no alfa");
	xcursor_soltar(&img);
	free(a.b);

	/* Ao acaso: bytes trocados num arquivo com comentário e animação. */
	const struct img_teste ims[] = {
		{ 24, 6, 6, 1, 1, 30, 0xff102030u },
		{ 32, 8, 8, 1, 1, 30, 0xff102030u },
		{ 24, 6, 6, 5, 5, 30, 0xffa0a0a0u },
	};
	a = escrever(ims, 3, true);
	unsigned semente = 12345;
	int passaram = 0, ruins = 0;
	for (int i = 0; i < 20000; i++) {
		uint8_t *b = malloc(a.n);
		memcpy(b, a.b, a.n);
		int ntrocas = 1 + i % 4;
		for (int k = 0; k < ntrocas; k++) {
			semente = semente * 1103515245u + 12345u;
			size_t pos = (semente >> 8) % a.n;
			semente = semente * 1103515245u + 12345u;
			b[pos] = (uint8_t)(semente >> 16);
		}
		size_t n = a.n;
		if (i % 7 == 0) {
			semente = semente * 1103515245u + 12345u;
			n = (semente >> 8) % a.n;
		}
		if (xcursor_ler(b, n, 24, &img) == NULL) {
			passaram++;
			for (int q = 0; q < img.n; q++)
				if (img.q[q].w < 1 || img.q[q].h < 1 || img.q[q].w > (int)XCURSOR_MAX_LADO ||
				    img.q[q].h > (int)XCURSOR_MAX_LADO || img.q[q].hx >= img.q[q].w ||
				    img.q[q].hy >= img.q[q].h || img.q[q].px == NULL)
					ruins++;
		}
		xcursor_soltar(&img);
		free(b);
	}
	char m[160];
	snprintf(m, sizeof(m), "20000 arquivos estragados ao acaso: nenhum lê fora, os %d que passam "
	    "ficam nos limites", passaram);
	conferir(ruins == 0, m);
	free(a.b);
}

int
main(int argc, char **argv)
{
	if (argc == 3 && strcmp(argv[1], "--tema") == 0)
		return fazer_tema(argv[2]);
	if (argc != 1) {
		fprintf(stderr, "uso: xcursor-contas [--tema PASTA]\n");
		return 2;
	}
	valido();
	animado();
	cortado();
	estragados();
	printf("%d casos, %d falhas\n", casos, falhas);
	return falhas ? 1 : 0;
}
