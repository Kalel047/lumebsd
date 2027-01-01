/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * O leitor de arquivos XCursor do lume-moldura, só as contas: tudo sobre um
 * buffer já na memória, sem abrir arquivo, sem GL e sem Wayland, para o
 * teste de unidade (tests/xcursor-contas.c) e para o xcursor.c, que acha
 * e lê os arquivos dos temas.
 *
 * O formato, como a página de manual Xcursor(3) descreve (os números são
 * CARD32, de 4 bytes, em little-endian):
 *
 *   o cabeçalho   magic "Xcur", header (os bytes do cabeçalho; a tabela
 *                 começa ali), version, ntoc
 *   a tabela      ntoc entradas de type, subtype (o tamanho nominal, nas
 *                 imagens) e position (onde o pedaço começa no arquivo)
 *   um pedaço     header (os bytes do cabeçalho do pedaço), type, subtype e
 *                 version, iguais aos da tabela; nas imagens (type
 *                 0xfffd0002) ainda width, height, xhot, yhot e delay (o
 *                 atraso até a próxima imagem, em ms), e os pixels ARGB, um
 *                 CARD32 cada, depois do cabeçalho do pedaço
 *
 * Os comentários (type 0xfffe0001) e os tipos que não conhecemos são
 * pulados. Várias imagens do mesmo tamanho nominal são uma animação, na
 * ordem da tabela.
 *
 * O arquivo vem de fora (o tema de quem quer que seja): cada número é
 * conferido antes de ser usado, todas as contas de posição em 64 bits
 * contra o tamanho do buffer, e há limites para a tabela, o lado das
 * imagens e o número de quadros. Os pixels saem como o resto da moldura
 * usa: B, G, R, A na memória, com o alfa pré-multiplicado (o do XCursor já
 * é; uma cor maior que o alfa, que só um arquivo estragado teria, é
 * cortada no alfa).
 *
 *   xcursor_le32          um CARD32 em little-endian
 *   xcursor_nominal_perto o tamanho nominal mais perto do pedido
 *   xcursor_ler           as imagens do tamanho mais perto, conferidas
 *   xcursor_soltar        a memória delas
 *   xcursor_ciclo         a duração da animação inteira
 */
#ifndef LUME_XCURSOR_CONTAS_H
#define LUME_XCURSOR_CONTAS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define XCURSOR_MAGIC		0x72756358u	/* "Xcur" lido em little-endian */
#define XCURSOR_IMAGEM		0xfffd0002u
#define XCURSOR_COMENTARIO	0xfffe0001u
#define XCURSOR_CAB_ARQUIVO	16u		/* magic, header, version, ntoc */
#define XCURSOR_CAB_IMAGEM	36u		/* os nove números de uma imagem */

/* Os limites (o que passa disso é recusado, não cortado). O maior plano de
 * cursor das placas tem 512 ou 1024 de lado; os temas vão até uns 256. */
#define XCURSOR_MAX_TOC		4096u
#define XCURSOR_MAX_LADO	1024u
#define XCURSOR_MAX_QUADROS	256
#define XCURSOR_MAX_ARQUIVO	(32u * 1024u * 1024u)

/* Um quadro: w x h pixels (B, G, R, A, pré-multiplicado), o ponto quente
 * e o atraso até o próximo, em ms. */
struct xcursor_quadro {
	int w, h;
	int hx, hy;
	uint32_t atraso;
	uint8_t *px;
};

/* As imagens de um tamanho nominal: um quadro, ou vários (animado). */
struct xcursor_img {
	int nominal;
	int n;
	struct xcursor_quadro *q;
};

static inline uint32_t
xcursor_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Dos tamanhos nominais (n deles), o índice do mais perto de "pedido"; no
 * empate, o maior (reduzir fica mais bonito que aumentar). -1 se n = 0. */
static inline int
xcursor_nominal_perto(const uint32_t *nominais, int n, int pedido)
{
	int melhor = -1;
	int64_t dist = 0;
	for (int i = 0; i < n; i++) {
		int64_t d = (int64_t)nominais[i] - pedido;
		if (d < 0)
			d = -d;
		if (melhor < 0 || d < dist || (d == dist && nominais[i] > nominais[melhor])) {
			melhor = i;
			dist = d;
		}
	}
	return melhor;
}

static inline void
xcursor_soltar(struct xcursor_img *img)
{
	if (img->q != NULL)
		for (int i = 0; i < img->n; i++)
			free(img->q[i].px);
	free(img->q);
	img->q = NULL;
	img->n = 0;
	img->nominal = 0;
}

/* A duração da animação inteira, em ms (0: um quadro só, ou todos os
 * atrasos 0). */
static inline uint64_t
xcursor_ciclo(const struct xcursor_img *img)
{
	uint64_t t = 0;
	if (img->n < 2)
		return 0;
	for (int i = 0; i < img->n; i++)
		t += img->q[i].atraso;
	return t;
}

/* Um pedaço de imagem conferido: o cabeçalho cabe, bate com a tabela, o
 * lado e o ponto quente são possíveis e os pixels cabem no buffer. Devolve
 * NULL ou por que não serve. */
static inline const char *
xcursor_conferir_imagem(const uint8_t *b, size_t tam, uint32_t pos, uint32_t subtipo,
    uint32_t *w, uint32_t *h, uint64_t *inicio)
{
	if ((uint64_t)pos + XCURSOR_CAB_IMAGEM > tam)
		return "imagem fora do arquivo";
	const uint8_t *p = b + pos;
	uint32_t cab = xcursor_le32(p), tipo = xcursor_le32(p + 4), sub = xcursor_le32(p + 8);
	if (cab < XCURSOR_CAB_IMAGEM || (uint64_t)pos + cab > tam)
		return "cabeçalho da imagem";
	if (tipo != XCURSOR_IMAGEM || sub != subtipo)
		return "a imagem não bate com a tabela";
	*w = xcursor_le32(p + 16);
	*h = xcursor_le32(p + 20);
	uint32_t hx = xcursor_le32(p + 24), hy = xcursor_le32(p + 28);
	if (*w == 0 || *h == 0 || *w > XCURSOR_MAX_LADO || *h > XCURSOR_MAX_LADO)
		return "tamanho da imagem";
	if (hx > *w || hy > *h)
		return "ponto quente fora da imagem";
	*inicio = (uint64_t)pos + cab;
	if (*inicio + (uint64_t)*w * *h * 4 > tam)
		return "pixels fora do arquivo";
	return NULL;
}

/* Lê, do arquivo inteiro em "b" (tam bytes), as imagens do tamanho nominal
 * mais perto de "pedido". Devolve NULL (img preenchida; soltar com
 * xcursor_soltar) ou por que o arquivo não serve (img vazia). */
static inline const char *
xcursor_ler(const uint8_t *b, size_t tam, int pedido, struct xcursor_img *img)
{
	memset(img, 0, sizeof(*img));
	if (b == NULL || tam < XCURSOR_CAB_ARQUIVO || tam > XCURSOR_MAX_ARQUIVO)
		return "tamanho do arquivo";
	if (xcursor_le32(b) != XCURSOR_MAGIC)
		return "não é XCursor";
	uint32_t cab = xcursor_le32(b + 4), ntoc = xcursor_le32(b + 12);
	if (cab < XCURSOR_CAB_ARQUIVO || ntoc == 0 || ntoc > XCURSOR_MAX_TOC ||
	    (uint64_t)cab + (uint64_t)ntoc * 12 > tam)
		return "tabela de conteúdo";

	/* Os tamanhos nominais que existem (das entradas de imagem). */
	uint32_t nominais[XCURSOR_MAX_TOC];
	int nn = 0;
	for (uint32_t i = 0; i < ntoc; i++) {
		const uint8_t *e = b + cab + (size_t)i * 12;
		if (xcursor_le32(e) != XCURSOR_IMAGEM)
			continue;
		uint32_t sub = xcursor_le32(e + 4);
		bool tem = false;
		for (int k = 0; k < nn && !tem; k++)
			tem = nominais[k] == sub;
		if (!tem)
			nominais[nn++] = sub;
	}
	int esc = xcursor_nominal_perto(nominais, nn, pedido);
	if (esc < 0)
		return "sem imagens";
	uint32_t nominal = nominais[esc];

	/* As imagens desse tamanho, na ordem da tabela: todas conferidas
	 * antes de alocar (um arquivo ruim não aloca nada). */
	int n = 0;
	for (uint32_t i = 0; i < ntoc; i++) {
		const uint8_t *e = b + cab + (size_t)i * 12;
		if (xcursor_le32(e) != XCURSOR_IMAGEM || xcursor_le32(e + 4) != nominal)
			continue;
		uint32_t w = 0, h = 0;
		uint64_t ini = 0;
		const char *erro = xcursor_conferir_imagem(b, tam, xcursor_le32(e + 8), nominal,
		    &w, &h, &ini);
		if (erro != NULL)
			return erro;
		if (++n > XCURSOR_MAX_QUADROS)
			return "quadros demais";
	}
	img->q = calloc((size_t)n, sizeof(*img->q));
	if (img->q == NULL)
		return "sem memória";
	img->nominal = (int)nominal;
	for (uint32_t i = 0; i < ntoc; i++) {
		const uint8_t *e = b + cab + (size_t)i * 12;
		if (xcursor_le32(e) != XCURSOR_IMAGEM || xcursor_le32(e + 4) != nominal)
			continue;
		uint32_t pos = xcursor_le32(e + 8), w = 0, h = 0;
		uint64_t ini = 0;
		(void)xcursor_conferir_imagem(b, tam, pos, nominal, &w, &h, &ini);
		struct xcursor_quadro *q = &img->q[img->n];
		q->px = malloc((size_t)w * h * 4);
		if (q->px == NULL) {
			xcursor_soltar(img);
			return "sem memória";
		}
		img->n++;
		q->w = (int)w;
		q->h = (int)h;
		/* O ponto quente pode ser igual ao lado (o manual deixa): fica
		 * no último pixel. */
		uint32_t hx = xcursor_le32(b + pos + 24), hy = xcursor_le32(b + pos + 28);
		q->hx = (int)(hx < w ? hx : w - 1);
		q->hy = (int)(hy < h ? hy : h - 1);
		q->atraso = xcursor_le32(b + pos + 32);
		const uint8_t *o = b + ini;
		for (size_t k = 0; k < (size_t)w * h; k++, o += 4) {
			uint32_t v = xcursor_le32(o);
			uint8_t a = (uint8_t)(v >> 24), r = (uint8_t)(v >> 16), g = (uint8_t)(v >> 8),
			    bl = (uint8_t)v;
			uint8_t *d = &q->px[k * 4];
			d[0] = bl < a ? bl : a;
			d[1] = g < a ? g : a;
			d[2] = r < a ? r : a;
			d[3] = a;
		}
	}
	return NULL;
}

#endif
