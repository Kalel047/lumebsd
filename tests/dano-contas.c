/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * As contas do dano do lume-moldura (dano-contas.h), sem placa de vídeo:
 * a união e o corte dos retângulos, o limite de 16 virando a caixa, juntar
 * os contidos, a área, o lógico nos pixels com a escala fracionária
 * (arredondado para fora), o damage_buffer com as 8 transformações e as
 * escalas 1, 2 e 3, o anel da idade do buffer e a região da mistura da
 * viscosidade (o pingue-pongue: dois buffers simulados, comparados com o
 * redesenho de tudo). No CI, no passo do compositor (também com o ASan e o
 * UBSan):
 *
 *   cc -std=c11 -O2 -Wall -Wextra -Werror -Iapp/lume-moldura \
 *       -o dano-contas tests/dano-contas.c -lm && ./dano-contas
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dano-contas.h"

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

/* Um gerador próprio (o mesmo resultado em qualquer libc). */
static uint32_t semente = 12345;

static int
sorteio(int n)
{
	semente = semente * 1103515245u + 12345u;
	return (int)((semente >> 8) % (uint32_t)n);
}

static bool
tem(const struct dano *d, int x, int y)
{
	for (int i = 0; i < d->n; i++)
		if (x >= d->r[i].x && x < d->r[i].x + d->r[i].w && y >= d->r[i].y &&
		    y < d->r[i].y + d->r[i].h)
			return true;
	return false;
}

static void
retangulos(void)
{
	struct dano d;
	dano_limpar(&d);
	conferir(dano_vazio(&d) && dano_area(&d) == 0, "vazio: área 0");
	dano_somar(&d, 10, 10, 0, 5);
	dano_somar(&d, 10, 10, 5, -1);
	conferir(dano_vazio(&d), "largura ou altura 0 não entram");

	dano_somar(&d, 0, 0, 100, 100);
	dano_somar(&d, 10, 10, 20, 20);
	conferir(d.n == 1, "um contido no outro não entra");
	dano_limpar(&d);
	dano_somar(&d, 10, 10, 20, 20);
	dano_somar(&d, 50, 50, 5, 5);
	dano_somar(&d, 0, 0, 40, 40);
	conferir(d.n == 2 && d.r[1].w == 40, "o novo que contém tira os contidos");

	dano_limpar(&d);
	dano_somar(&d, 0, 0, 10, 10);
	dano_somar(&d, 5, 5, 10, 10);
	conferir(d.n == 2 && dano_area(&d) == 175, "a área da união conta a parte comum uma vez");

	/* 16 retângulos ficam; o 17º vira a caixa. */
	dano_limpar(&d);
	for (int i = 0; i < DANO_MAX; i++)
		dano_somar(&d, i * 20, i * 10, 5, 5);
	conferir(d.n == DANO_MAX && dano_area(&d) == 16 * 25, "16 retângulos separados ficam");
	dano_somar(&d, 400, 300, 2, 2);
	struct dano_ret c = dano_caixa(&d);
	conferir(d.n == 1 && c.x == 0 && c.y == 0 && c.w == 402 && c.h == 302,
	    "o 17º: a caixa que cobre todos");

	struct dano o;
	dano_limpar(&d);
	dano_limpar(&o);
	dano_somar(&d, 0, 0, 10, 10);
	dano_somar(&o, 100, 0, 10, 10);
	dano_somar(&o, 2, 2, 3, 3);
	dano_unir(&d, &o);
	conferir(d.n == 2 && tem(&d, 105, 5) && tem(&d, 3, 3), "a união de dois danos");

	dano_cortar(&d, 5, 0, 100, 8);
	conferir(d.n == 2 && d.r[0].x == 5 && d.r[0].w == 5 && d.r[0].h == 8 && d.r[1].x == 100 &&
	    d.r[1].w == 5, "o corte por um retângulo");
	dano_cortar(&d, 1000, 1000, 5, 5);
	conferir(dano_vazio(&d), "o corte fora de tudo: vazio");

	dano_tudo(&d, 640, 480);
	conferir(dano_e_tudo(&d, 640, 480) && !dano_e_tudo(&d, 641, 480) &&
	    dano_area(&d) == 640 * 480, "o inteiro");

	dano_limpar(&d);
	dano_somar(&d, 10, 10, 4, 4);
	dano_ampliar(&d, 1);
	conferir(d.r[0].x == 9 && d.r[0].w == 6 && d.r[0].h == 6, "ampliar um pixel para cada lado");

	/* A união de muitos aleatórios cobre cada um (passando do limite). */
	bool cobre = true;
	for (int k = 0; k < 200; k++) {
		dano_limpar(&d);
		struct dano_ret rs[40];
		int n = 1 + sorteio(40);
		for (int i = 0; i < n; i++) {
			rs[i] = (struct dano_ret){ sorteio(200), sorteio(200), 1 + sorteio(50), 1 + sorteio(50) };
			dano_somar(&d, rs[i].x, rs[i].y, rs[i].w, rs[i].h);
		}
		for (int i = 0; i < n; i++)
			for (int y = rs[i].y; y < rs[i].y + rs[i].h; y += 7)
				for (int x = rs[i].x; x < rs[i].x + rs[i].w; x += 7)
					cobre &= tem(&d, x, y);
		cobre &= d.n <= DANO_MAX;
	}
	conferir(cobre, "200 sorteios: o dano cobre cada retângulo somado, com no máximo 16");

	/* A área bate com a contagem pixel a pixel. */
	bool area = true;
	for (int k = 0; k < 100; k++) {
		dano_limpar(&d);
		int n = 1 + sorteio(12);
		for (int i = 0; i < n; i++)
			dano_somar(&d, sorteio(60), sorteio(60), 1 + sorteio(30), 1 + sorteio(30));
		long long conta = 0;
		for (int y = 0; y < 100; y++)
			for (int x = 0; x < 100; x++)
				conta += tem(&d, x, y);
		area &= conta == dano_area(&d);
	}
	conferir(area, "100 sorteios: a área bate com a contagem dos pixels");
}

/* Onde o desenho põe um canto lógico (o shader: o pixel mais perto). */
static int
canto(double v, double t, double e)
{
	return (int)floor((v - t) * e + 0.5);
}

static void
logico(void)
{
	struct dano_ret p;
	conferir(dano_logico_px(10, 20, 30, 40, 0, 0, 1.0, 1.0, 1280, 800, &p) && p.x == 10 &&
	    p.y == 20 && p.w == 30 && p.h == 40, "escala 1: os mesmos números");
	conferir(dano_logico_px(1290, 20, 30, 40, 1280, 0, 2.0, 2.0, 2560, 1600, &p) && p.x == 20 &&
	    p.w == 60 && p.h == 80, "a segunda tela em escala 2: deslocada e dobrada");
	conferir(dano_logico_px(1, 1, 1, 1, 0, 0, 1.5, 1.5, 100, 100, &p) && p.x == 1 && p.y == 1 &&
	    p.w == 2 && p.h == 2, "escala 1,5: de 1,5 a 3 vira de 1 a 3 (para fora)");
	conferir(!dano_logico_px(2000, 0, 10, 10, 0, 0, 1.0, 1.0, 1280, 800, &p), "fora da tela: nada");
	conferir(dano_logico_px(-5, -5, 10, 10, 0, 0, 1.25, 1.25, 100, 100, &p) && p.x == 0 && p.y == 0 &&
	    p.w == 7 && p.h == 7, "preso à tela");

	/* Sorteios: o que o desenho cobre de um retângulo (os cantos no
	 * múltiplo de 1 / ex mais perto, levados aos pixels por ex e ey; um
	 * pixel é coberto se o centro dele fica dentro) fica dentro do dano,
	 * nas escalas fracionárias; com lw x lh que não dão a mesma escala
	 * nos dois eixos também (1366 x 768 em 1,25: 1093 x 614 lógicos). */
	const double escalas[] = { 1.0, 1.25, 1.5, 1.75, 2.0, 2.25, 3.0 };
	bool dentro = true, justo = true;
	for (size_t k = 0; k < sizeof(escalas) / sizeof(escalas[0]) + 1; k++) {
		double e = k < 7 ? escalas[k] : 1.25;
		int lw = k < 7 ? 1000 : 1093, lh = k < 7 ? 700 : 614;
		int pw = k < 7 ? (int)(lw * e + 0.5) : 1366, ph = k < 7 ? (int)(lh * e + 0.5) : 768;
		double ex = (double)pw / lw, ey = (double)ph / lh;
		for (int i = 0; i < 500; i++) {
			int x = sorteio(lw), y = sorteio(lh), w = 1 + sorteio(200), h = 1 + sorteio(200);
			if (!dano_logico_px(x + 1000, y, w, h, 1000, 0, ex, ey, pw, ph, &p))
				continue;
			/* os pixels de verdade do desenho (o shader e o rasterizador) */
			int a = canto(x + 1000, 1000, ex), b = canto(x + w + 1000, 1000, ex);
			double cy0 = canto(y, 0, ex) / ex * ey, cy1 = canto(y + h, 0, ex) / ex * ey;
			int c = (int)ceil(cy0 - 0.5), d = (int)ceil(cy1 - 0.5);
			if (b > pw)
				b = pw;
			if (d > ph)
				d = ph;
			if (a >= b || c >= d)
				continue;
			dentro &= a >= p.x && b <= p.x + p.w && c >= p.y && d <= p.y + p.h;
			/* e no máximo um pixel a mais de cada lado (dois na
			 * vertical: o canto é arredondado antes de ir por ey) */
			justo &= p.x >= a - 1 && p.x + p.w <= b + 1 && p.y >= c - 2 && p.y + p.h <= d + 2;
		}
	}
	conferir(dentro, "sorteios em 8 escalas: os pixels do desenho ficam dentro do dano");
	conferir(justo, "...e o dano passa no máximo um pixel de cada lado (dois na vertical)");

	struct dano_ret g = dano_px_gl((struct dano_ret){ 10, 20, 30, 40 }, 800);
	conferir(g.x == 10 && g.y == 740 && g.w == 30 && g.h == 40, "no GL: contado de baixo");
}

/* A cor do pixel (x, y) de uma superfície w x h, numa transformação: o
 * pixel do buffer que o mostra (o centro dele, pelo caminho inverso). */
static void
transformacoes(void)
{
	static const char *nomes[] = { "normal", "90", "180", "270", "invertido",
		"invertido 90", "invertido 180", "invertido 270" };
	/* O pixel (0, 0) do buffer: em que canto da superfície ele aparece. */
	static const int canto_x[] = { 0, 1, 1, 0, 1, 0, 0, 1 };
	static const int canto_y[] = { 0, 0, 1, 1, 0, 0, 1, 1 };
	char t[160];
	for (int tr = 0; tr < 8; tr++) {
		/* A ida e a volta dos pontos. */
		bool volta = true;
		for (int i = 0; i < 50; i++) {
			double x = sorteio(300), y = sorteio(200), bx, by, x2, y2;
			double w = 300, h = 200;
			dano_ponto_sup(tr, x, y, w, h, &bx, &by);
			double bw = dano_transformacao_gira(tr) ? h : w, bh = dano_transformacao_gira(tr) ? w : h;
			dano_ponto_buffer(tr, bx, by, bw, bh, &x2, &y2);
			volta &= x2 == x && y2 == y;
		}
		snprintf(t, sizeof(t), "transformação %s: o ponto vai ao buffer e volta", nomes[tr]);
		conferir(volta, t);

		for (int e = 1; e <= 3; e++) {
			/* Uma superfície de 40 x 30 lógicos: o buffer em pixels. */
			int sw = 40, sh = 30;
			int bw = (dano_transformacao_gira(tr) ? sh : sw) * e;
			int bh = (dano_transformacao_gira(tr) ? sw : sh) * e;
			struct dano_ret s;
			bool ok = dano_buffer_sup(0, 0, 1, 1, bw, bh, e, tr, -1, -1, -1, -1, -1, -1, &s);
			ok &= s.w == 1 && s.h == 1 && s.x == canto_x[tr] * (sw - 1) &&
			    s.y == canto_y[tr] * (sh - 1);
			snprintf(t, sizeof(t), "transformação %s, escala %d: o pixel (0,0) do buffer no canto certo",
			    nomes[tr], e);
			conferir(ok, t);

			/* Sorteios: a superfície coberta é exatamente a dos pixels
			 * do buffer danificados (pelo caminho inverso, pixel a
			 * pixel). */
			bool exato = true;
			for (int i = 0; i < 40; i++) {
				int x = sorteio(bw), y = sorteio(bh), w = 1 + sorteio(bw - x), h = 1 + sorteio(bh - y);
				if (!dano_buffer_sup(x, y, w, h, bw, bh, e, tr, -1, -1, -1, -1, -1, -1, &s)) {
					exato = false;
					break;
				}
				for (int py = 0; py < sh; py++)
					for (int px = 0; px < sw; px++) {
						/* algum pixel do buffer deste lógico está no dano? */
						bool algum = false;
						for (int k = 0; k < e * e && !algum; k++) {
							double cx = px * e + k % e + 0.5, cy = py * e + k / e + 0.5, bx, by;
							dano_ponto_sup(tr, cx, cy, sw * e, sh * e, &bx, &by);
							algum = bx >= x && bx < x + w && by >= y && by < y + h;
						}
						bool no = px >= s.x && px < s.x + s.w && py >= s.y && py < s.y + s.h;
						exato &= algum == no;
					}
			}
			snprintf(t, sizeof(t), "transformação %s, escala %d: o damage_buffer sorteado bate pixel a pixel",
			    nomes[tr], e);
			conferir(exato, t);
		}
	}

	/* Arredondar para fora: um pixel do buffer na escala 2 cobre meio
	 * lógico, que vira um inteiro. */
	struct dano_ret s;
	conferir(dano_buffer_sup(3, 3, 1, 1, 200, 200, 2, DANO_T_NORMAL, -1, -1, -1, -1, -1, -1, &s) &&
	    s.x == 1 && s.y == 1 && s.w == 1 && s.h == 1, "escala 2: o pixel 3 do buffer no lógico 1");
	conferir(dano_buffer_sup(3, 3, 2, 2, 300, 300, 3, DANO_T_NORMAL, -1, -1, -1, -1, -1, -1, &s) &&
	    s.x == 1 && s.w == 1, "escala 3: os pixels 3 e 4 no lógico 1");
	conferir(dano_buffer_sup(2, 2, 2, 2, 300, 300, 3, DANO_T_NORMAL, -1, -1, -1, -1, -1, -1, &s) &&
	    s.x == 0 && s.w == 2, "escala 3: os pixels 2 e 3 nos lógicos 0 e 1 (para fora)");
	conferir(!dano_buffer_sup(500, 500, 5, 5, 100, 100, 1, DANO_T_NORMAL, -1, -1, -1, -1, -1, -1, &s),
	    "fora do buffer: nada");

	/* O viewporter: a fonte (10, 10, 50, 50) esticada para 100 x 100. */
	conferir(dano_buffer_sup(10, 10, 1, 1, 200, 200, 1, DANO_T_NORMAL, 10, 10, 50, 50, 100, 100, &s) &&
	    s.x == 0 && s.y == 0 && s.w == 2 && s.h == 2, "viewporter: a fonte esticada 2x");
	conferir(dano_buffer_sup(0, 0, 300, 300, 300, 300, 2, DANO_T_NORMAL, -1, -1, -1, -1, 75, 50, &s) &&
	    s.w == 75 && s.h == 50, "viewporter: só o destino, preso a ele");
	conferir(dano_folga_texel(300, 300, 1, DANO_T_NORMAL, 10, 10, 100, 100) == 10 &&
	    dano_folga_texel(300, 300, 2, DANO_T_NORMAL, -1, -1, -1, -1) == 1 &&
	    dano_folga_texel(300, 300, 1, DANO_T_NORMAL, -1, -1, 600, 600) == 2,
	    "a folga do filtro linear: um pixel do buffer em lógicos (ao menos 1)");
}

static void
anel(void)
{
	struct dano_anel a;
	struct dano d, out;
	dano_anel_limpar(&a);
	for (int q = 0; q < 6; q++) {
		dano_limpar(&d);
		dano_somar(&d, q * 100, 0, 10, 10);
		dano_anel_por(&a, &d);
	}
	/* O anel guarda os quadros 2, 3, 4 e 5 (o 5 é o de agora). */
	conferir(!dano_anel_idade(&a, 0, &out), "idade 0 (conteúdo indefinido): a saída inteira");
	conferir(dano_anel_idade(&a, 1, &out) && out.n == 1 && out.r[0].x == 500,
	    "idade 1: só o dano deste quadro");
	conferir(dano_anel_idade(&a, 2, &out) && out.n == 2 && tem(&out, 405, 5) && tem(&out, 505, 5),
	    "idade 2: este e o anterior");
	conferir(dano_anel_idade(&a, 3, &out) && out.n == 3 && tem(&out, 305, 5),
	    "idade 3: este e os dois anteriores");
	conferir(dano_anel_idade(&a, 4, &out) && out.n == 4 && tem(&out, 205, 5) && !tem(&out, 105, 5),
	    "idade 4: os quatro do anel");
	conferir(!dano_anel_idade(&a, 5, &out), "idade 5 (mais velho que o anel): a saída inteira");
	dano_anel_limpar(&a);
	dano_anel_por(&a, &d);
	conferir(dano_anel_idade(&a, 1, &out) && !dano_anel_idade(&a, 2, &out),
	    "o anel com um quadro só: idade 2 é a saída inteira");

	/* Sorteio: uma cadeia de 2 a 4 buffers de saída, cada um com o
	 * conteúdo de quando foi mostrado; a cada quadro, o buffer da vez só
	 * recebe o dano da idade dele. O que vai à tela é sempre o quadro
	 * inteiro de agora. */
	enum { W = 24, H = 16 };
	bool igual = true;
	for (int nb = 2; nb <= 4; nb++) {
		uint8_t verdade[H][W] = { { 0 } }, buf[4][H][W];
		int quando[4];
		memset(buf, 0, sizeof(buf));
		for (int b = 0; b < 4; b++)
			quando[b] = -1;	/* nunca mostrado: idade 0 */
		dano_anel_limpar(&a);
		for (int q = 0; q < 300; q++) {
			/* O que muda neste quadro. */
			dano_limpar(&d);
			int n = sorteio(3);
			for (int i = 0; i < n; i++) {
				int x = sorteio(W), y = sorteio(H), w = 1 + sorteio(8), h = 1 + sorteio(6);
				dano_somar(&d, x, y, w, h);
				uint8_t v = (uint8_t)sorteio(256);
				for (int yy = y; yy < y + h && yy < H; yy++)
					for (int xx = x; xx < x + w && xx < W; xx++)
						verdade[yy][xx] = v;
			}
			dano_cortar(&d, 0, 0, W, H);
			dano_anel_por(&a, &d);
			/* A cadeia não é sempre em roda: às vezes o mesmo volta. */
			int b = sorteio(4) == 0 ? (q + nb - 1) % nb : q % nb;
			int idade = quando[b] < 0 ? 0 : q - quando[b];
			struct dano r;
			if (!dano_anel_idade(&a, idade, &r))
				dano_tudo(&r, W, H);
			for (int y = 0; y < H; y++)
				for (int x = 0; x < W; x++)
					if (tem(&r, x, y))
						buf[b][y][x] = verdade[y][x];
			quando[b] = q;
			igual &= memcmp(buf[b], verdade, sizeof(verdade)) == 0;
		}
	}
	conferir(igual, "sorteio com 2, 3 e 4 buffers: o buffer mostrado é sempre o quadro inteiro");
}

/* --- a viscosidade ------------------------------------------------------ */

enum { MW = 32, MH = 20 };

/* A mistura do shader (mix) e o byte do framebuffer RGBA8. */
static uint8_t
misturar(uint8_t antes, uint8_t novo, float f)
{
	float a = antes / 255.0f, n = novo / 255.0f;
	float v = a * (1.0f - f) + n * f;
	return (uint8_t)floorf(v * 255.0f + 0.5f);
}

static void
mistura(void)
{
	/* Sorteios: a cena muda em retângulos (o dano da cena), e cada quadro
	 * tem o seu f (às vezes 1: assentou). O caminho de tudo mistura a tela
	 * inteira; o do dano, só a região da mistura, nos dois buffers em
	 * pingue-pongue. O que aparece (o histórico lido) é o mesmo, e os dois
	 * buffers do dano ficam iguais fora da região "diferente". */
	bool mesma = true, iguais_fora = true, economiza = false;
	for (int rodada = 0; rodada < 60; rodada++) {
		uint8_t cena[MH][MW], tudo[2][MH][MW], parte[2][MH][MW];
		int lido_t = 0, lido_p = 0;
		struct dano_mistura st;
		dano_mistura_limpar(&st);
		memset(cena, 200, sizeof(cena));
		/* O histórico começa sem conteúdo (lixo): a primeira mistura é
		 * inteira com f = 1. */
		for (int y = 0; y < MH; y++)
			for (int x = 0; x < MW; x++) {
				tudo[0][y][x] = tudo[1][y][x] = (uint8_t)sorteio(256);
				parte[0][y][x] = parte[1][y][x] = (uint8_t)sorteio(256);
			}
		bool limpo = true;
		int desde = 0;
		for (int q = 0; q < 80; q++) {
			struct dano d, m;
			dano_limpar(&d);
			bool forcar = sorteio(25) == 0;	/* um dano_tudo */
			int n = sorteio(4) == 0 ? 0 : 1 + sorteio(3);
			for (int i = 0; i < n; i++) {
				int x = sorteio(MW), y = sorteio(MH), w = 1 + sorteio(10), h = 1 + sorteio(6);
				dano_somar(&d, x, y, w, h);
				uint8_t v = (uint8_t)sorteio(256);
				for (int yy = y; yy < y + h && yy < MH; yy++)
					for (int xx = x; xx < x + w && xx < MW; xx++)
						cena[yy][xx] = v;
			}
			dano_cortar(&d, 0, 0, MW, MH);
			if (forcar)
				dano_tudo(&d, MW, MH);
			/* O f deste quadro: a tela assenta uns quadros depois da
			 * última mudança (às vezes viscosidade 0: sempre 1). */
			desde = n > 0 || forcar ? 0 : desde + 1;
			float f = rodada % 5 == 0 ? 1.0f : (desde >= 4 ? 1.0f : 0.15f + 0.1f * (float)sorteio(6));
			if (limpo)
				f = 1.0f;
			/* Tudo: a tela inteira. */
			int e = 1 - lido_t;
			for (int y = 0; y < MH; y++)
				for (int x = 0; x < MW; x++)
					tudo[e][y][x] = misturar(tudo[lido_t][y][x], cena[y][x], f);
			lido_t = e;
			/* O dano: só a região. */
			dano_mistura_passo(&st, &d, limpo || forcar, f >= 1.0f, MW, MH, &m);
			if (!dano_vazio(&m)) {
				e = 1 - lido_p;
				for (int y = 0; y < MH; y++)
					for (int x = 0; x < MW; x++)
						if (tem(&m, x, y))
							parte[e][y][x] = misturar(parte[lido_p][y][x], cena[y][x], f);
				lido_p = e;
				if (dano_area(&m) < MW * MH)
					economiza = true;
			}
			limpo = false;
			mesma &= memcmp(tudo[lido_t], parte[lido_p], sizeof(cena)) == 0;
			for (int y = 0; y < MH; y++)
				for (int x = 0; x < MW; x++)
					if (!tem(&st.diferente, x, y))
						iguais_fora &= parte[0][y][x] == parte[1][y][x];
		}
	}
	conferir(mesma, "60 sorteios de 80 quadros: a mistura só na região dá o mesmo que a tela inteira");
	conferir(iguais_fora, "...e os dois buffers do histórico ficam iguais fora da região");
	conferir(economiza, "...com quadros que misturam menos que a tela inteira");

	/* A regra, devagar: viscosidade 0 (f = 1 sempre). */
	struct dano_mistura st;
	struct dano d, m;
	dano_mistura_limpar(&st);
	dano_limpar(&d);
	dano_mistura_passo(&st, &d, true, true, 100, 100, &m);
	conferir(dano_e_tudo(&m, 100, 100), "o primeiro quadro (o histórico limpo): a mistura inteira");
	dano_somar(&d, 10, 10, 5, 5);
	dano_mistura_passo(&st, &d, false, true, 100, 100, &m);
	conferir(dano_e_tudo(&m, 100, 100), "o seguinte: inteira de novo (o outro buffer ainda é lixo)");
	dano_limpar(&d);
	dano_somar(&d, 50, 50, 5, 5);
	dano_mistura_passo(&st, &d, false, true, 100, 100, &m);
	conferir(m.n == 2 && dano_area(&m) == 50, "depois: o dano deste quadro e o do anterior");
	dano_limpar(&d);
	dano_mistura_passo(&st, &d, false, true, 100, 100, &m);
	conferir(m.n == 1 && m.r[0].x == 50, "sem dano: só o do anterior (o outro buffer acompanha)");
	dano_mistura_passo(&st, &d, false, true, 100, 100, &m);
	conferir(dano_vazio(&m), "e depois nada");

	/* Com viscosidade: a região assentando cresce até assentar. */
	dano_mistura_limpar(&st);
	dano_limpar(&d);
	dano_somar(&d, 0, 0, 10, 10);
	dano_mistura_passo(&st, &d, false, false, 100, 100, &m);
	dano_limpar(&d);
	dano_somar(&d, 20, 0, 10, 10);
	dano_mistura_passo(&st, &d, false, false, 100, 100, &m);
	conferir(dano_area(&m) == 200, "assentando: os danos desde a última vez que assentou");
	dano_limpar(&d);
	dano_mistura_passo(&st, &d, false, true, 100, 100, &m);
	conferir(dano_area(&m) == 200 && dano_vazio(&st.assentando), "assentou: o último quadro e a região esvazia");
	dano_mistura_passo(&st, &d, false, true, 100, 100, &m);
	conferir(dano_area(&m) == 200, "o seguinte ainda passa na região (o outro buffer)");
	dano_mistura_passo(&st, &d, false, true, 100, 100, &m);
	conferir(dano_vazio(&m), "e depois nada");
}

int
main(void)
{
	retangulos();
	logico();
	transformacoes();
	anel();
	mistura();
	printf("%d casos, %d falhas\n", casos, falhas);
	return falhas ? 1 : 0;
}
