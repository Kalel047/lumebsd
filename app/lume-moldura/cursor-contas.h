/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * As contas do cursor por hardware (cursor.c), sem DRM, sem GL e sem
 * Wayland, para o teste de unidade (tests/cursor-contas.c) compilar sem
 * placa de vídeo.
 *
 * Os pixels vão como no plano do cursor do KMS (DRM_FORMAT_ARGB8888): 4
 * bytes por pixel, na ordem B, G, R, A na memória, com o alfa
 * pré-multiplicado. O wl_shm ARGB8888 é exatamente isso (o Wayland usa o
 * alfa pré-multiplicado); o XRGB8888 é o mesmo com o alfa sem valor.
 *
 *   cursor_formato_serve   o formato do wl_shm vai no plano?
 *   cursor_copiar          os pixels do cliente, linha a linha (XRGB: alfa 255)
 *   cursor_seta_tamanho    a seta da moldura numa escala: o tamanho e a ponta
 *   cursor_seta            a seta rasterizada, pré-multiplicada
 *   cursor_escalar         o tamanho e o ponto quente multiplicados por um fator
 *   cursor_redimensionar   a imagem em outro tamanho (bilinear)
 *   cursor_cabe            cabe no plano? (se não, o cursor volta a ser pintado)
 *   cursor_colocar         a imagem no canto do buffer cheio do plano
 *   cursor_na_tela         onde a imagem fica numa tela, e se aparece nela
 */
#ifndef LUME_CURSOR_CONTAS_H
#define LUME_CURSOR_CONTAS_H

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* Os códigos do wl_shm (wl_shm.format): os dois que o plano leva. */
#define CURSOR_SHM_ARGB8888	0u
#define CURSOR_SHM_XRGB8888	1u

/* O lado da seta da moldura em pixels lógicos (escala 1), e a ponta. */
#define CURSOR_SETA_W		20
#define CURSOR_SETA_H		28
#define CURSOR_SETA_PONTA	1

static inline bool
cursor_formato_serve(uint32_t formato)
{
	return formato == CURSOR_SHM_ARGB8888 || formato == CURSOR_SHM_XRGB8888;
}

/* Copia uma imagem w x h do cliente (as linhas a cada "passo" bytes) para
 * "dst", sem folga entre as linhas. No XRGB o quarto byte não vale nada:
 * vira 255 (opaco). */
static inline void
cursor_copiar(uint8_t *dst, const void *src, int w, int h, int passo, uint32_t formato)
{
	const uint8_t *s = src;
	for (int y = 0; y < h; y++) {
		uint8_t *d = dst + (size_t)y * (size_t)w * 4;
		memcpy(d, s + (size_t)y * (size_t)passo, (size_t)w * 4);
		if (formato == CURSOR_SHM_XRGB8888)
			for (int x = 0; x < w; x++)
				d[x * 4 + 3] = 255;
	}
}

/* --- a seta da moldura ----------------------------------------------------- */

/* A seta, em pixels lógicos: um polígono (a regra par-ímpar). */
static inline bool
cursor_na_seta(float x, float y)
{
	static const float pts[][2] = { { 1, 1 }, { 1, 21 }, { 6, 16.5f }, { 9.5f, 24 },
	    { 12.5f, 22.8f }, { 9.2f, 15.5f }, { 15.5f, 15.5f } };
	const int np = sizeof(pts) / sizeof(pts[0]);
	bool in = false;
	for (int i = 0, j = np - 1; i < np; j = i++) {
		float xi = pts[i][0], yi = pts[i][1], xj = pts[j][0], yj = pts[j][1];
		if (((yi > y) != (yj > y)) && x < (xj - xi) * (y - yi) / (yj - yi) + xi)
			in = !in;
	}
	return in;
}

/* O tamanho da seta em pixels numa escala (1, 1,25, 2...) e a ponta (o
 * ponto quente), que no desenho fica um pixel lógico para dentro. */
static inline void
cursor_seta_tamanho(float escala, int *w, int *h, int *hx, int *hy)
{
	*w = (int)ceilf(CURSOR_SETA_W * escala - 0.001f);
	*h = (int)ceilf(CURSOR_SETA_H * escala - 0.001f);
	*hx = *hy = (int)lroundf(CURSOR_SETA_PONTA * escala);
}

/* A seta de tinta com borda de papel, W x H pixels na escala "e", com o
 * alfa pré-multiplicado: em B, G, R, A ("bgra", para o plano) ou em R, G,
 * B, A (para a textura do GL). Cada pixel tem 4 x 4 amostras; a borda é a
 * seta engordada de 1,3 pixel de verdade. */
static inline void
cursor_seta(uint8_t *px, int W, int H, float e, const float papel[3], const float tinta[3],
    bool bgra)
{
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++) {
			int dentro = 0, perto = 0;
			for (int sy = 0; sy < 4; sy++)
				for (int sx = 0; sx < 4; sx++) {
					float X = (x + (sx + 0.5f) / 4) / e, Y = (y + (sy + 0.5f) / 4) / e;
					if (cursor_na_seta(X, Y))
						dentro++;
					bool b = false;
					for (int k = 0; k < 8 && !b; k++) {
						float ang = k * 0.785398f;
						b = cursor_na_seta(X + 1.3f / e * cosf(ang),
						    Y + 1.3f / e * sinf(ang));
					}
					if (b || cursor_na_seta(X, Y))
						perto++;
				}
			float a = dentro / 16.0f, b = perto / 16.0f;
			unsigned char c[3];
			/* tinta sobre o papel, com o alfa pré-multiplicado */
			for (int i = 0; i < 3; i++)
				c[i] = (unsigned char)((papel[i] * (b - a) + tinta[i] * a) * 255);
			uint8_t *p = &px[((size_t)y * (size_t)W + (size_t)x) * 4];
			p[0] = bgra ? c[2] : c[0];
			p[1] = c[1];
			p[2] = bgra ? c[0] : c[2];
			p[3] = (unsigned char)(b * 255);
		}
}

/* --- a escala --------------------------------------------------------------- */

/* Uma imagem de w x h pixels, com o ponto quente (hx, hy) nos mesmos
 * pixels, multiplicada por "fator" (a escala da tela / a do buffer): o
 * tamanho arredonda para cima, o ponto quente para o mais perto. Devolve
 * true se o tamanho muda (precisa redimensionar). */
static inline bool
cursor_escalar(int w, int h, int hx, int hy, float fator, int *dw, int *dh, int *dhx, int *dhy)
{
	if (fabsf(fator - 1.0f) < 1e-4f) {
		*dw = w;
		*dh = h;
		*dhx = hx;
		*dhy = hy;
		return false;
	}
	/* -0,001: 24 x 1,333... dá 32, e não 33 por um erro de arredondamento */
	*dw = (int)ceilf((float)w * fator - 0.001f);
	*dh = (int)ceilf((float)h * fator - 0.001f);
	*dhx = (int)lroundf((float)hx * fator);
	*dhy = (int)lroundf((float)hy * fator);
	if (*dw < 1)
		*dw = 1;
	if (*dh < 1)
		*dh = 1;
	return *dw != w || *dh != h;
}

/* A imagem "src" (sw x sh) em "dst" (dw x dh), bilinear, com os centros
 * dos pixels alinhados. Com o alfa pré-multiplicado, misturar os quatro
 * canais do mesmo jeito mantém a cor dentro do alfa. */
static inline void
cursor_redimensionar(const uint8_t *src, int sw, int sh, uint8_t *dst, int dw, int dh)
{
	for (int y = 0; y < dh; y++) {
		float fy = ((float)y + 0.5f) * (float)sh / (float)dh - 0.5f;
		if (fy < 0)
			fy = 0;
		if (fy > (float)(sh - 1))
			fy = (float)(sh - 1);
		int y0 = (int)fy, y1 = y0 + 1 < sh ? y0 + 1 : y0;
		float ty = fy - (float)y0;
		for (int x = 0; x < dw; x++) {
			float fx = ((float)x + 0.5f) * (float)sw / (float)dw - 0.5f;
			if (fx < 0)
				fx = 0;
			if (fx > (float)(sw - 1))
				fx = (float)(sw - 1);
			int x0 = (int)fx, x1 = x0 + 1 < sw ? x0 + 1 : x0;
			float tx = fx - (float)x0;
			const uint8_t *a = &src[((size_t)y0 * (size_t)sw + (size_t)x0) * 4];
			const uint8_t *b = &src[((size_t)y0 * (size_t)sw + (size_t)x1) * 4];
			const uint8_t *c = &src[((size_t)y1 * (size_t)sw + (size_t)x0) * 4];
			const uint8_t *d = &src[((size_t)y1 * (size_t)sw + (size_t)x1) * 4];
			uint8_t *p = &dst[((size_t)y * (size_t)dw + (size_t)x) * 4];
			for (int k = 0; k < 4; k++) {
				float cima = a[k] + (b[k] - a[k]) * tx;
				float baixo = c[k] + (d[k] - c[k]) * tx;
				float v = cima + (baixo - cima) * ty;
				p[k] = (uint8_t)(v + 0.5f);
			}
		}
	}
}

/* Cabe no plano do cursor (o tamanho que a placa aceita)? */
static inline bool
cursor_cabe(int w, int h, int lim_w, int lim_h)
{
	return w > 0 && h > 0 && w <= lim_w && h <= lim_h;
}

/* A imagem (w x h) no canto de cima à esquerda do buffer cheio do plano
 * (lim_w x lim_h); o resto transparente (zero). */
static inline void
cursor_colocar(uint8_t *plano, int lim_w, int lim_h, const uint8_t *img, int w, int h)
{
	memset(plano, 0, (size_t)lim_w * (size_t)lim_h * 4);
	if (w > lim_w)
		w = lim_w;
	if (h > lim_h)
		h = lim_h;
	for (int y = 0; y < h; y++)
		memcpy(plano + (size_t)y * (size_t)lim_w * 4, img + (size_t)y * (size_t)w * 4,
		    (size_t)w * 4);
}

/* --- as telas --------------------------------------------------------------- */

/* Onde o cursor fica numa tela, em pixels dela: (x, y) é o canto de cima à
 * esquerda da imagem (w x h, o ponto quente em hx, hy, já na escala da
 * tela). A tela começa em (lx, ly) no espaço lógico, tem pw x ph pixels e
 * a escala "escala". O ponteiro (px, py) é lógico; vai para o pixel mais
 * perto, como os cantos do desenho. Devolve false se a imagem não cruza a
 * tela (o cursor some dela); perto da divisa, aparece nas duas. */
static inline bool
cursor_na_tela(double px, double py, int lx, int ly, int pw, int ph, float escala,
    int w, int h, int hx, int hy, int *x, int *y)
{
	*x = (int)floor((px - lx) * escala + 0.5) - hx;
	*y = (int)floor((py - ly) * escala + 0.5) - hy;
	return *x < pw && *x + w > 0 && *y < ph && *y + h > 0;
}

#endif
