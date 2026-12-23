/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * As contas do cursor por hardware do lume-moldura (cursor-contas.h), sem
 * placa de vídeo: os formatos, a seta, a escala, o limite do plano e onde
 * o cursor fica em cada tela. No CI, no passo do compositor:
 *
 *   cc -std=c11 -O2 -Wall -Wextra -Werror -Iapp/lume-moldura \
 *       -o cursor-contas tests/cursor-contas.c -lm && ./cursor-contas
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cursor-contas.h"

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

/* Um pixel B, G, R, A. */
static void
pixel(uint8_t *p, int b, int g, int r, int a)
{
	p[0] = (uint8_t)b;
	p[1] = (uint8_t)g;
	p[2] = (uint8_t)r;
	p[3] = (uint8_t)a;
}

static bool
igual(const uint8_t *p, int b, int g, int r, int a)
{
	return p[0] == b && p[1] == g && p[2] == r && p[3] == a;
}

static void
formatos(void)
{
	/* 3 x 2, com folga no fim de cada linha (passo 16, não 12). */
	uint8_t src[16 * 2], dst[3 * 2 * 4];
	memset(src, 0xee, sizeof(src));
	for (int y = 0; y < 2; y++)
		for (int x = 0; x < 3; x++)
			pixel(&src[y * 16 + x * 4], 10 * x, 20 + y, 30 + x + y, 7 * (x + y));

	cursor_copiar(dst, src, 3, 2, 16, CURSOR_SHM_XRGB8888);
	bool ok = true;
	for (int y = 0; y < 2; y++)
		for (int x = 0; x < 3; x++)
			ok = ok && igual(&dst[(y * 3 + x) * 4], 10 * x, 20 + y, 30 + x + y, 255);
	conferir(ok, "XRGB8888: as cores iguais e o alfa vira 255");

	cursor_copiar(dst, src, 3, 2, 16, CURSOR_SHM_ARGB8888);
	ok = true;
	for (int y = 0; y < 2; y++)
		ok = ok && memcmp(&dst[y * 12], &src[y * 16], 12) == 0;
	conferir(ok, "ARGB8888: copia igual, byte a byte (sem a folga do passo)");

	conferir(cursor_formato_serve(CURSOR_SHM_ARGB8888) && cursor_formato_serve(CURSOR_SHM_XRGB8888),
	    "ARGB8888 e XRGB8888 vão no plano");
	/* WL_SHM_FORMAT_RGB565 (0x36314752) e ABGR8888 (0x34324241) não. */
	conferir(!cursor_formato_serve(0x36314752u) && !cursor_formato_serve(0x34324241u),
	    "RGB565 e ABGR8888 pedem o cursor pintado");
}

static void
escala(void)
{
	int w, h, hx, hy;

	bool muda = cursor_escalar(24, 24, 3, 5, 2.0f, &w, &h, &hx, &hy);
	conferir(muda && w == 48 && h == 48 && hx == 6 && hy == 10,
	    "2x: 24x24 (ponta 3,5) vira 48x48 (ponta 6,10)");

	muda = cursor_escalar(24, 24, 3, 5, 1.5f, &w, &h, &hx, &hy);
	conferir(muda && w == 36 && h == 36 && hx == 5 && hy == 8,
	    "1,5x: 24x24 (ponta 3,5) vira 36x36 (ponta 4,5 -> 5, 7,5 -> 8)");

	muda = cursor_escalar(25, 17, 0, 0, 1.5f, &w, &h, &hx, &hy);
	conferir(muda && w == 38 && h == 26, "1,5x arredonda para cima: 25x17 vira 38x26");

	muda = cursor_escalar(24, 24, 0, 0, 4.0f / 3.0f, &w, &h, &hx, &hy);
	conferir(w == 32 && h == 32, "4/3: 24x24 vira 32x32 (e não 33)");

	/* Tela 2, buffer 2: o fator é 1, copia sem redimensionar. */
	muda = cursor_escalar(48, 48, 8, 8, 2.0f / 2.0f, &w, &h, &hx, &hy);
	conferir(!muda && w == 48 && h == 48 && hx == 8 && hy == 8,
	    "tela 2 com buffer 2: o mesmo tamanho, sem redimensionar");

	/* Uma imagem lisa continua lisa; um xadrez 2x2 ampliado 2x guarda os
	 * cantos. */
	uint8_t src[2 * 2 * 4], dst[4 * 4 * 4];
	for (int i = 0; i < 4; i++)
		pixel(&src[i * 4], 40, 80, 120, 200);
	cursor_redimensionar(src, 2, 2, dst, 4, 4);
	bool ok = true;
	for (int i = 0; i < 16; i++)
		ok = ok && igual(&dst[i * 4], 40, 80, 120, 200);
	conferir(ok, "redimensionar 2x: uma imagem lisa continua igual");

	pixel(&src[0], 0, 0, 0, 0);
	pixel(&src[4], 255, 255, 255, 255);
	pixel(&src[8], 255, 255, 255, 255);
	pixel(&src[12], 0, 0, 0, 0);
	cursor_redimensionar(src, 2, 2, dst, 4, 4);
	ok = igual(&dst[0], 0, 0, 0, 0) && igual(&dst[(0 * 4 + 3) * 4], 255, 255, 255, 255) &&
	    igual(&dst[(3 * 4 + 0) * 4], 255, 255, 255, 255) && igual(&dst[(3 * 4 + 3) * 4], 0, 0, 0, 0);
	for (int i = 0; i < 16; i++)
		ok = ok && dst[i * 4] <= dst[i * 4 + 3] && dst[i * 4 + 2] <= dst[i * 4 + 3];
	conferir(ok, "redimensionar 2x: os cantos ficam, a cor nunca passa do alfa");

	/* 1,5x de verdade: 4x4 para 6x6. */
	uint8_t s4[4 * 4 * 4], d6[6 * 6 * 4];
	for (int i = 0; i < 16; i++)
		pixel(&s4[i * 4], 0, 0, 0, i % 2 ? 255 : 0);
	cursor_redimensionar(s4, 4, 4, d6, 6, 6);
	ok = true;
	bool meio = false;
	for (int i = 0; i < 36; i++) {
		ok = ok && d6[i * 4] == 0 && d6[i * 4 + 1] == 0 && d6[i * 4 + 2] == 0;
		meio = meio || (d6[i * 4 + 3] > 0 && d6[i * 4 + 3] < 255);
	}
	conferir(ok && meio, "redimensionar 1,5x: 4x4 vira 6x6, misturando só o alfa");
}

static void
limite(void)
{
	int w, h, hx, hy;
	cursor_escalar(48, 48, 0, 0, 2.0f, &w, &h, &hx, &hy);
	conferir(!cursor_cabe(w, h, 64, 64), "48x48 numa tela 2x (96x96) não cabe em 64x64: queda");
	conferir(cursor_cabe(w, h, 256, 256), "...e cabe numa placa de 256x256");
	cursor_escalar(32, 32, 0, 0, 2.0f, &w, &h, &hx, &hy);
	conferir(cursor_cabe(w, h, 64, 64), "32x32 numa tela 2x (64x64) cabe justo");
	cursor_seta_tamanho(3.0f, &w, &h, &hx, &hy);
	conferir(w == 60 && h == 84 && !cursor_cabe(w, h, 64, 64),
	    "a seta na escala 3 (60x84) não cabe em 64x64: queda");

	/* O buffer cheio: a imagem no canto, o resto zero. */
	uint8_t img[2 * 2 * 4], plano[4 * 4 * 4];
	memset(img, 0x80, sizeof(img));
	memset(plano, 0x55, sizeof(plano));
	cursor_colocar(plano, 4, 4, img, 2, 2);
	bool ok = true;
	for (int y = 0; y < 4; y++)
		for (int x = 0; x < 4; x++) {
			uint8_t v = x < 2 && y < 2 ? 0x80 : 0;
			for (int k = 0; k < 4; k++)
				ok = ok && plano[(y * 4 + x) * 4 + k] == v;
		}
	conferir(ok, "a imagem vai no canto de cima à esquerda; o resto é transparente");
}

static void
seta(void)
{
	const float papel[3] = { 0.96f, 0.95f, 0.92f }, tinta[3] = { 0.10f, 0.10f, 0.12f };
	int w, h, hx, hy;
	cursor_seta_tamanho(1.0f, &w, &h, &hx, &hy);
	conferir(w == 20 && h == 28 && hx == 1 && hy == 1, "a seta na escala 1: 20x28, ponta 1,1");
	cursor_seta_tamanho(2.0f, &w, &h, &hx, &hy);
	conferir(w == 40 && h == 56 && hx == 2 && hy == 2, "a seta na escala 2: 40x56, ponta 2,2");
	cursor_seta_tamanho(1.25f, &w, &h, &hx, &hy);
	conferir(w == 25 && h == 35 && hx == 1 && hy == 1, "a seta na escala 1,25: 25x35, ponta 1,1");

	cursor_seta_tamanho(1.5f, &w, &h, &hx, &hy);
	uint8_t *bgra = malloc((size_t)w * h * 4), *rgba = malloc((size_t)w * h * 4);
	cursor_seta(bgra, w, h, 1.5f, papel, tinta, true);
	cursor_seta(rgba, w, h, 1.5f, papel, tinta, false);
	bool pre = true, troca = true, opaco = false, vazio = false;
	for (int i = 0; i < w * h; i++) {
		uint8_t *p = &bgra[i * 4], *q = &rgba[i * 4];
		pre = pre && p[0] <= p[3] && p[1] <= p[3] && p[2] <= p[3];
		troca = troca && p[0] == q[2] && p[2] == q[0] && p[1] == q[1] && p[3] == q[3];
		opaco = opaco || p[3] == 255;
		vazio = vazio || p[3] == 0;
	}
	conferir(pre, "a seta tem o alfa pré-multiplicado (nenhuma cor passa do alfa)");
	conferir(troca, "a seta em B, G, R, A é a mesma da textura, com o vermelho e o azul trocados");
	conferir(opaco && vazio, "a seta tem partes opacas e o fundo transparente");
	/* A ponta (1,5, 1,5 em pixels) está dentro da seta; o canto de baixo à
	 * direita, fora. */
	conferir(bgra[(2 * w + 2) * 4 + 3] > 0 && bgra[((h - 1) * w + (w - 1)) * 4 + 3] == 0,
	    "a ponta da seta fica no canto de cima à esquerda");
	free(bgra);
	free(rgba);
}

static void
telas(void)
{
	/* Duas telas lado a lado: 1280x800 na escala 1 e 2880x1800 na 1,5
	 * (1920x1200 lógicos, a partir de x = 1280). Um cursor de 24x24 com a
	 * ponta em 4,4 (buffer na escala 1): 36x36 com a ponta em 6,6 na
	 * segunda. */
	int x, y;
	bool na1 = cursor_na_tela(1275, 100, 0, 0, 1280, 800, 1.0f, 24, 24, 4, 4, &x, &y);
	conferir(na1 && x == 1271 && y == 96, "na divisa: aparece na primeira em 1271,96");
	int x2, y2;
	bool na2 = cursor_na_tela(1275, 100, 1280, 0, 2880, 1800, 1.5f, 36, 36, 6, 6, &x2, &y2);
	/* (1275 - 1280) x 1,5 = -7,5, que vai para -7; menos a ponta: -13. */
	conferir(na2 && x2 == -13 && y2 == 144, "na divisa: aparece também na segunda em -13,144");

	bool fora = cursor_na_tela(600, 400, 1280, 0, 2880, 1800, 1.5f, 36, 36, 6, 6, &x, &y);
	conferir(!fora, "longe da divisa: some da segunda tela");
	na1 = cursor_na_tela(600, 400, 0, 0, 1280, 800, 1.0f, 24, 24, 4, 4, &x, &y);
	conferir(na1 && x == 596 && y == 396, "...e fica na primeira em 596,396");

	/* Já passou da divisa: some da primeira quando a imagem inteira saiu. */
	na1 = cursor_na_tela(1285, 100, 0, 0, 1280, 800, 1.0f, 24, 24, 4, 4, &x, &y);
	conferir(!na1, "com a ponta a 5 pixels da divisa (e a imagem toda depois): some da primeira");
	na1 = cursor_na_tela(1283, 100, 0, 0, 1280, 800, 1.0f, 24, 24, 4, 4, &x, &y);
	conferir(na1 && x == 1279, "com a ponta a 3 pixels: um pixel da imagem ainda na primeira");

	/* Abaixo de uma tela mais baixa (o cursor numa tela mais alta ao lado
	 * não aparece nela). */
	conferir(!cursor_na_tela(1270, 900, 0, 0, 1280, 800, 1.0f, 24, 24, 4, 4, &x, &y),
	    "abaixo da tela mais baixa: some dela");
}

int
main(void)
{
	formatos();
	escala();
	limite();
	seta();
	telas();
	printf("%d casos, %d falhas\n", casos, falhas);
	return falhas ? 1 : 0;
}
