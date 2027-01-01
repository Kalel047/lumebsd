/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * As contas do dano (o que mudou numa tela), sem GL e sem Wayland, para o
 * teste de unidade (tests/dano-contas.c) compilar sem placa de vídeo.
 *
 * Um dano é uma lista curta de retângulos (no máximo DANO_MAX); passou
 * disso, vira a caixa que cobre todos. Um retângulo contido noutro não
 * entra (e os que o novo contém saem). As coordenadas são inteiras: o
 * espaço lógico das janelas, os pixels de uma tela ou de uma superfície.
 *
 *   dano_somar           um retângulo a mais (juntando os contidos)
 *   dano_unir            todos os de outro dano
 *   dano_cortar          só a parte dentro de um retângulo
 *   dano_caixa           a caixa que cobre todos
 *   dano_area            a área da união (sem contar duas vezes)
 *   dano_tudo            o retângulo inteiro de w x h
 *   dano_logico_px       um retângulo lógico nos pixels de uma tela
 *                        (arredondado para fora, preso à tela)
 *   dano_px_gl           um retângulo de pixels (de cima para baixo) no
 *                        GL (de baixo para cima): o glScissor e o EGL
 *   dano_buffer_sup      o damage_buffer de um cliente no espaço da
 *                        superfície: a escala, a transformação (as 8 do
 *                        wl_output.transform) e o viewporter
 *   dano_anel_por        o dano de saída de um quadro no anel da tela
 *   dano_anel_idade      o que redesenhar num buffer de idade n
 *   dano_mistura_passo   a região da mistura da viscosidade (o histórico
 *                        em pingue-pongue)
 */
#ifndef LUME_DANO_CONTAS_H
#define LUME_DANO_CONTAS_H

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define DANO_MAX	16	/* retângulos num dano; passou: a caixa */
#define DANO_ANEL	4	/* os danos de saída guardados (a idade do buffer) */

struct dano_ret {
	int x, y, w, h;
};

struct dano {
	int n;
	struct dano_ret r[DANO_MAX];
};

static inline void
dano_limpar(struct dano *d)
{
	d->n = 0;
}

static inline bool
dano_vazio(const struct dano *d)
{
	return d->n == 0;
}

/* "a" contém "b" inteiro? */
static inline bool
dano_contem(const struct dano_ret *a, const struct dano_ret *b)
{
	return b->x >= a->x && b->y >= a->y && b->x + b->w <= a->x + a->w &&
	    b->y + b->h <= a->y + a->h;
}

/* A caixa que cobre os dois. */
static inline struct dano_ret
dano_ret_unir(struct dano_ret a, struct dano_ret b)
{
	if (a.w <= 0 || a.h <= 0)
		return b;
	if (b.w <= 0 || b.h <= 0)
		return a;
	int x0 = a.x < b.x ? a.x : b.x, y0 = a.y < b.y ? a.y : b.y;
	int x1 = a.x + a.w > b.x + b.w ? a.x + a.w : b.x + b.w;
	int y1 = a.y + a.h > b.y + b.h ? a.y + a.h : b.y + b.h;
	return (struct dano_ret){ x0, y0, x1 - x0, y1 - y0 };
}

/* A parte comum (w ou h 0: nenhuma). */
static inline struct dano_ret
dano_ret_cortar(struct dano_ret a, struct dano_ret b)
{
	int x0 = a.x > b.x ? a.x : b.x, y0 = a.y > b.y ? a.y : b.y;
	int x1 = a.x + a.w < b.x + b.w ? a.x + a.w : b.x + b.w;
	int y1 = a.y + a.h < b.y + b.h ? a.y + a.h : b.y + b.h;
	if (x1 <= x0 || y1 <= y0)
		return (struct dano_ret){ 0, 0, 0, 0 };
	return (struct dano_ret){ x0, y0, x1 - x0, y1 - y0 };
}

static inline struct dano_ret
dano_caixa(const struct dano *d)
{
	struct dano_ret c = { 0, 0, 0, 0 };
	for (int i = 0; i < d->n; i++)
		c = dano_ret_unir(c, d->r[i]);
	return c;
}

static inline void
dano_somar(struct dano *d, int x, int y, int w, int h)
{
	if (w <= 0 || h <= 0)
		return;
	struct dano_ret novo = { x, y, w, h };
	for (int i = 0; i < d->n; i++)
		if (dano_contem(&d->r[i], &novo))
			return;
	/* Os que o novo contém saem. */
	int k = 0;
	for (int i = 0; i < d->n; i++)
		if (!dano_contem(&novo, &d->r[i]))
			d->r[k++] = d->r[i];
	d->n = k;
	if (d->n < DANO_MAX) {
		d->r[d->n++] = novo;
		return;
	}
	/* Passou do limite: a caixa de todos. */
	struct dano_ret c = dano_ret_unir(dano_caixa(d), novo);
	d->r[0] = c;
	d->n = 1;
}

static inline void
dano_unir(struct dano *d, const struct dano *o)
{
	for (int i = 0; i < o->n; i++)
		dano_somar(d, o->r[i].x, o->r[i].y, o->r[i].w, o->r[i].h);
}

/* Só a parte de dentro de (x, y, w, h). */
static inline void
dano_cortar(struct dano *d, int x, int y, int w, int h)
{
	struct dano_ret lim = { x, y, w, h };
	struct dano o = *d;
	dano_limpar(d);
	for (int i = 0; i < o.n; i++) {
		struct dano_ret r = dano_ret_cortar(o.r[i], lim);
		dano_somar(d, r.x, r.y, r.w, r.h);
	}
}

static inline void
dano_deslocar(struct dano *d, int dx, int dy)
{
	for (int i = 0; i < d->n; i++) {
		d->r[i].x += dx;
		d->r[i].y += dy;
	}
}

/* Cada retângulo "k" maior para cada lado. */
static inline void
dano_ampliar(struct dano *d, int k)
{
	struct dano o = *d;
	dano_limpar(d);
	for (int i = 0; i < o.n; i++)
		dano_somar(d, o.r[i].x - k, o.r[i].y - k, o.r[i].w + 2 * k, o.r[i].h + 2 * k);
}

static inline void
dano_tudo(struct dano *d, int w, int h)
{
	dano_limpar(d);
	dano_somar(d, 0, 0, w, h);
}

/* Cobre o retângulo inteiro de w x h? */
static inline bool
dano_e_tudo(const struct dano *d, int w, int h)
{
	struct dano_ret t = { 0, 0, w, h };
	for (int i = 0; i < d->n; i++)
		if (dano_contem(&d->r[i], &t))
			return true;
	return false;
}

/* A área da união dos retângulos: as bordas de todos dividem o plano em
 * células, e cada célula coberta conta uma vez. */
static inline long long
dano_area(const struct dano *d)
{
	int xs[2 * DANO_MAX], ys[2 * DANO_MAX], nx = 0, ny = 0;
	for (int i = 0; i < d->n; i++) {
		xs[nx++] = d->r[i].x;
		xs[nx++] = d->r[i].x + d->r[i].w;
		ys[ny++] = d->r[i].y;
		ys[ny++] = d->r[i].y + d->r[i].h;
	}
	/* em ordem (são poucos) */
	for (int i = 1; i < nx; i++)
		for (int j = i; j > 0 && xs[j - 1] > xs[j]; j--) {
			int t = xs[j]; xs[j] = xs[j - 1]; xs[j - 1] = t;
		}
	for (int i = 1; i < ny; i++)
		for (int j = i; j > 0 && ys[j - 1] > ys[j]; j--) {
			int t = ys[j]; ys[j] = ys[j - 1]; ys[j - 1] = t;
		}
	long long area = 0;
	for (int a = 0; a + 1 < nx; a++) {
		if (xs[a] == xs[a + 1])
			continue;
		for (int b = 0; b + 1 < ny; b++) {
			if (ys[b] == ys[b + 1])
				continue;
			for (int i = 0; i < d->n; i++) {
				const struct dano_ret *r = &d->r[i];
				if (xs[a] >= r->x && xs[a + 1] <= r->x + r->w && ys[b] >= r->y &&
				    ys[b + 1] <= r->y + r->h) {
					area += (long long)(xs[a + 1] - xs[a]) * (ys[b + 1] - ys[b]);
					break;
				}
			}
		}
	}
	return area;
}

/*
 * Um retângulo lógico (global) nos pixels de uma tela: a tela começa em
 * (tx, ty) no espaço lógico e tem pw x ph pixels; "ex" pixels por lógico na
 * horizontal e "ey" na vertical (pw / lw e ph / lh: numa escala
 * fracionária os dois podem diferir um pouco). O desenho põe cada canto no
 * múltiplo de 1 / ex mais perto (nos dois eixos), que vai aos pixels por
 * ex e ey: arredondado para fora, o dano cobre sempre esse pixel. Preso à
 * tela. Devolve falso se não sobra nada.
 */
static inline bool
dano_logico_px(double x, double y, double w, double h, double tx, double ty, double ex,
    double ey, int pw, int ph, struct dano_ret *px)
{
	if (w <= 0 || h <= 0)
		return false;
	double x0 = floor((x - tx) * ex), x1 = ceil((x + w - tx) * ex);
	double y0 = floor(floor((y - ty) * ex) / ex * ey);
	double y1 = ceil(ceil((y + h - ty) * ex) / ex * ey);
	if (x0 < 0)
		x0 = 0;
	if (y0 < 0)
		y0 = 0;
	if (x1 > pw)
		x1 = pw;
	if (y1 > ph)
		y1 = ph;
	if (x1 <= x0 || y1 <= y0)
		return false;
	*px = (struct dano_ret){ (int)x0, (int)y0, (int)(x1 - x0), (int)(y1 - y0) };
	return true;
}

/* Pixels contados de cima (as telas, os danos) para o GL e o EGL, que
 * contam de baixo, num buffer de "ph" linhas. */
static inline struct dano_ret
dano_px_gl(struct dano_ret r, int ph)
{
	return (struct dano_ret){ r.x, ph - r.y - r.h, r.w, r.h };
}

/* As transformações do wl_output.transform (o que o cliente já fez no
 * buffer). */
enum dano_transformacao {
	DANO_T_NORMAL,
	DANO_T_90,		/* girado 90 graus no sentido anti-horário */
	DANO_T_180,
	DANO_T_270,
	DANO_T_INVERTIDO,	/* espelhado na horizontal */
	DANO_T_INVERTIDO_90,	/* espelhado e girado 90 */
	DANO_T_INVERTIDO_180,
	DANO_T_INVERTIDO_270,
};

/* Um ponto do buffer (bw x bh pixels) no espaço da superfície antes da
 * escala (em pixels do buffer, já sem a transformação): o inverso do que o
 * cliente fez. A superfície gira de volta: nas de 90 e 270 graus, a
 * largura dela é a altura do buffer. */
static inline void
dano_ponto_buffer(int t, double bx, double by, double bw, double bh, double *x, double *y)
{
	switch (t) {
	default:
	case DANO_T_NORMAL:		*x = bx;	*y = by;	break;
	case DANO_T_90:			*x = bh - by;	*y = bx;	break;
	case DANO_T_180:		*x = bw - bx;	*y = bh - by;	break;
	case DANO_T_270:		*x = by;	*y = bw - bx;	break;
	case DANO_T_INVERTIDO:		*x = bw - bx;	*y = by;	break;
	case DANO_T_INVERTIDO_90:	*x = by;	*y = bx;	break;
	case DANO_T_INVERTIDO_180:	*x = bx;	*y = bh - by;	break;
	case DANO_T_INVERTIDO_270:	*x = bh - by;	*y = bw - bx;	break;
	}
}

/* O caminho inverso (para os testes): um ponto da superfície (antes da
 * escala, w x h em pixels do buffer) no buffer. */
static inline void
dano_ponto_sup(int t, double x, double y, double w, double h, double *bx, double *by)
{
	switch (t) {
	default:
	case DANO_T_NORMAL:		*bx = x;	*by = y;	break;
	case DANO_T_90:			*bx = y;	*by = w - x;	break;
	case DANO_T_180:		*bx = w - x;	*by = h - y;	break;
	case DANO_T_270:		*bx = h - y;	*by = x;	break;
	case DANO_T_INVERTIDO:		*bx = w - x;	*by = y;	break;
	case DANO_T_INVERTIDO_90:	*bx = y;	*by = x;	break;
	case DANO_T_INVERTIDO_180:	*bx = x;	*by = h - y;	break;
	case DANO_T_INVERTIDO_270:	*bx = h - y;	*by = w - x;	break;
	}
}

/* As de 90 e 270 graus trocam a largura e a altura. */
static inline bool
dano_transformacao_gira(int t)
{
	return t == DANO_T_90 || t == DANO_T_270 || t == DANO_T_INVERTIDO_90 ||
	    t == DANO_T_INVERTIDO_270;
}

/*
 * O damage_buffer (x, y, w, h em pixels de um buffer bw x bh) no espaço da
 * superfície: desfaz a transformação, divide pela escala do buffer e, com o
 * viewporter, leva a parte da fonte (vx, vy, vw, vh, no espaço da
 * superfície antes do viewporter; vw <= 0: o buffer inteiro) ao destino
 * (dw x dh; dw <= 0: o tamanho da fonte). Arredondado para fora e preso à
 * superfície. Devolve falso se não sobra nada.
 */
static inline bool
dano_buffer_sup(int x, int y, int w, int h, int bw, int bh, int escala, int t,
    double vx, double vy, double vw, double vh, int dw, int dh, struct dano_ret *s)
{
	if (w <= 0 || h <= 0 || bw <= 0 || bh <= 0)
		return false;
	if (escala < 1)
		escala = 1;
	double ax, ay, bx, by;
	dano_ponto_buffer(t, x, y, bw, bh, &ax, &ay);
	dano_ponto_buffer(t, (double)x + w, (double)y + h, bw, bh, &bx, &by);
	double x0 = fmin(ax, bx) / escala, y0 = fmin(ay, by) / escala;
	double x1 = fmax(ax, bx) / escala, y1 = fmax(ay, by) / escala;
	/* O tamanho da superfície antes do viewporter. */
	double sw = (dano_transformacao_gira(t) ? bh : bw) / (double)escala;
	double sh = (dano_transformacao_gira(t) ? bw : bh) / (double)escala;
	double fx = 0, fy = 0, fw = sw, fh = sh;
	if (vw > 0 && vh > 0) {
		fx = vx;
		fy = vy;
		fw = vw;
		fh = vh;
	}
	double ow = dw > 0 ? dw : fw, oh = dh > 0 ? dh : fh;
	if (vw > 0 && dw <= 0) {
		/* Só a fonte: o destino é o tamanho dela (inteiro). */
		ow = (int)fw;
		oh = (int)fh;
	}
	double kx = ow / fw, ky = oh / fh;
	x0 = (x0 - fx) * kx;
	x1 = (x1 - fx) * kx;
	y0 = (y0 - fy) * ky;
	y1 = (y1 - fy) * ky;
	x0 = floor(x0);
	y0 = floor(y0);
	x1 = ceil(x1);
	y1 = ceil(y1);
	if (x0 < 0)
		x0 = 0;
	if (y0 < 0)
		y0 = 0;
	if (x1 > ceil(ow))
		x1 = ceil(ow);
	if (y1 > ceil(oh))
		y1 = ceil(oh);
	if (x1 <= x0 || y1 <= y0)
		return false;
	*s = (struct dano_ret){ (int)x0, (int)y0, (int)(x1 - x0), (int)(y1 - y0) };
	return true;
}

/* Quantos lógicos da superfície um pixel do buffer cobre (no máximo dos
 * dois eixos, ao menos 1): o filtro linear de um buffer esticado mistura
 * os vizinhos, então o dano de uma superfície cresce isso para cada lado. */
static inline int
dano_folga_texel(int bw, int bh, int escala, int t, double vw, double vh, int dw, int dh)
{
	if (bw <= 0 || bh <= 0)
		return 1;
	if (escala < 1)
		escala = 1;
	double sw = (dano_transformacao_gira(t) ? bh : bw) / (double)escala;
	double sh = (dano_transformacao_gira(t) ? bw : bh) / (double)escala;
	double fw = vw > 0 ? vw : sw, fh = vh > 0 ? vh : sh;
	double ow = dw > 0 ? dw : fw, oh = dh > 0 ? dh : fh;
	double kx = ow / fw / escala, ky = oh / fh / escala;
	double k = kx > ky ? kx : ky;
	int f = (int)ceil(k - 1e-6);
	return f < 1 ? 1 : f;
}

/* --- o anel dos danos de saída (a idade do buffer) -------------------- */

struct dano_anel {
	struct dano d[DANO_ANEL];
	int n;		/* quantos valem */
	int pos;	/* o do quadro de agora */
};

static inline void
dano_anel_limpar(struct dano_anel *a)
{
	a->n = 0;
	a->pos = 0;
}

/* O dano de saída deste quadro entra no anel (o mais velho sai). */
static inline void
dano_anel_por(struct dano_anel *a, const struct dano *d)
{
	a->pos = (a->pos + 1) % DANO_ANEL;
	a->d[a->pos] = *d;
	if (a->n < DANO_ANEL)
		a->n++;
}

/* O que redesenhar num buffer de idade "idade" (o conteúdo dele é de
 * "idade" quadros atrás): o dano deste quadro unido ao dos idade - 1
 * anteriores. Falso: a saída inteira (idade 0, conteúdo indefinido; ou
 * mais velho que o anel). */
static inline bool
dano_anel_idade(const struct dano_anel *a, int idade, struct dano *out)
{
	dano_limpar(out);
	if (idade <= 0 || idade > a->n)
		return false;
	for (int k = 0; k < idade; k++)
		dano_unir(out, &a->d[(a->pos - k + DANO_ANEL) % DANO_ANEL]);
	return true;
}

/* --- a viscosidade: a região que assenta ------------------------------ */

/*
 * O histórico da viscosidade é pingue-pongue: o buffer escrito num quadro
 * guarda, fora da região da mistura, o que tinha dois quadros atrás. A
 * mistura precisa rodar onde o quadro novo e o histórico podem diferir (a
 * região "assentando": o dano da cena desde que a tela assentou) e onde os
 * dois buffers do histórico podem diferir entre si (a região "diferente":
 * a assentando do quadro anterior, ou tudo depois de uma mistura inteira).
 * Fora da diferente, os dois buffers são iguais, sempre.
 */
struct dano_mistura {
	struct dano assentando;
	struct dano diferente;
};

static inline void
dano_mistura_limpar(struct dano_mistura *s)
{
	dano_limpar(&s->assentando);
	dano_limpar(&s->diferente);
}

/*
 * Um quadro de uma tela de w x h: "cena" é o dano da cena dele; "tudo", a
 * mistura na tela inteira (o histórico sem conteúdo, um dano_tudo);
 * "assentou", a mistura deste quadro é a última (f = 1: o histórico fica
 * igual à cena). Devolve em "mistura" onde a mistura roda.
 */
static inline void
dano_mistura_passo(struct dano_mistura *s, const struct dano *cena, bool tudo, bool assentou,
    int w, int h, struct dano *mistura)
{
	dano_unir(&s->assentando, cena);
	if (tudo) {
		dano_tudo(mistura, w, h);
		dano_tudo(&s->diferente, w, h);
	} else {
		*mistura = s->assentando;
		dano_unir(mistura, &s->diferente);
		s->diferente = s->assentando;
	}
	if (assentou)
		dano_limpar(&s->assentando);
}

#endif
