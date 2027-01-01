/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * O gerente de janelas do lume-moldura: onde cada janela aparece, o foco,
 * mover, redimensionar, maximizar e minimizar pela moldura, as pilhas de
 * abas (como no BeOS: várias janelas num lugar só, uma aba para cada na
 * barra), os atalhos do teclado, o painel e o menu de programas.
 *
 * Atalhos:
 *   Super+Espaço, Alt+F1   o menu de programas
 *   Super+Enter            o terminal
 *   Alt+Tab                a próxima janela
 *   Alt+F4                 fecha a janela
 *   Super+Cima / Baixo     maximiza (ou volta) / minimiza
 *   Super+Shift+Esq / Dir  leva a janela para o monitor ao lado
 *   Super+T                liga e desliga a tinta do e-ink
 *   Ctrl+Super+E           empilha a janela ativa sobre a anterior
 *   Ctrl+Super+Shift+E     tira a janela ativa da pilha
 *   Ctrl+Super+PgDown/PgUp a próxima aba / a anterior
 *   Super+arrastar         move a janela por qualquer ponto
 *   Ctrl+arrastar a barra  solta sobre a barra de outra janela: empilha
 *   Print                  uma foto da tela em Imagens
 *   Ctrl+Alt+F1..F12       troca de terminal
 *   Ctrl+Alt+Backspace     sai da sessão
 */
#include <sys/stat.h>

#include <ctype.h>
#include <dirent.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include "moldura.h"
#include "cursor-shape-v1-protocol.h"

/* --- medidas -------------------------------------------------------------- */

/* A superfície do conteúdo e a origem da geometria dentro dela (a
 * sombra que o cliente desenha fica fora). */
struct sup *
janela_sup(const struct janela *j)
{
	if (j->xs != NULL)
		return j->xs->s;
	if (j->xw != NULL)
		return j->xw->s;
	return NULL;
}

int
janela_gx(const struct janela *j)
{
	return j->xs != NULL ? j->xs->gx : 0;
}

int
janela_gy(const struct janela *j)
{
	return j->xs != NULL ? j->xs->gy : 0;
}

int
janelas_largura(const struct janela *j)
{
	if (j->xw != NULL)
		return j->xw->s ? j->xw->s->w : j->xw->w;
	if (j->xs == NULL)
		return 0;
	return j->xs->gw > 0 ? j->xs->gw : (j->xs->s ? j->xs->s->w : 0);
}

int
janelas_altura(const struct janela *j)
{
	if (j->xw != NULL)
		return j->xw->s ? j->xw->s->h : j->xw->h;
	if (j->xs == NULL)
		return 0;
	return j->xs->gh > 0 ? j->xs->gh : (j->xs->s ? j->xs->s->h : 0);
}

static bool
tem_barra(const struct janela *j)
{
	return j->ssd && !j->cheia;
}

bool
janelas_visivel(const struct janela *j)
{
	if (!j->mapeada || j->minimizada || janela_sup(j) == NULL)
		return false;
	return j->pilha == NULL || j->pilha->j[j->pilha->atual] == j;
}

/* As abas da barra: quantas e a largura de cada. */
int
janelas_abas(const struct janela *j, int *largura_aba)
{
	int n = j->pilha ? j->pilha->n : 1;
	int x0 = ruptura_abas_x0(j->m);
	int util = x0 > 0 ? janelas_largura(j) - 2 * x0 : janelas_largura(j) - 3 * BARRA;
	if (util < 40)
		util = 40;
	int w = util / n;
	if (w > 260)
		w = 260;
	*largura_aba = w;
	return n;
}

struct janela *
janelas_de_id(struct moldura *m, int id)
{
	struct janela *j;
	wl_list_for_each(j, &m->janelas, link)
		if (j->id == id)
			return j;
	return NULL;
}

/* O painel: o botão de programas, uma tarefa por janela (pela ordem em que
 * abriram) e o relógio. */
int
janelas_painel(struct moldura *m, struct item_painel *itens, int max)
{
	struct janela *j, *lista[128];
	int n = 0;

	wl_list_for_each(j, &m->janelas, link)
		if (j->mapeada && n < 128)
			lista[n++] = j;
	for (int a = 1; a < n; a++)	/* pelo id: a ordem de abertura */
		for (int b = a; b > 0 && lista[b - 1]->id > lista[b]->id; b--) {
			struct janela *t = lista[b];
			lista[b] = lista[b - 1];
			lista[b - 1] = t;
		}
	if (n > max)
		n = max;
	int x0 = 150, util = telas_painel_w(m) - x0 - 190;
	int w = n > 0 ? util / n : 0;
	if (w > 220)
		w = 220;
	for (int i = 0; i < n; i++) {
		itens[i].j = lista[i];
		itens[i].x = x0 + i * w;
		itens[i].w = w - 6;
	}
	return n;
}

/* --- foco ----------------------------------------------------------------- */

static void
subir(struct moldura *m, struct janela *j)
{
	wl_list_remove(&j->link);
	wl_list_insert(m->janelas.prev, &j->link);
}

static void
barras_sujas(struct janela *j)
{
	if (j == NULL)
		return;
	j->barra_suja = true;
	if (j->pilha != NULL)
		for (int i = 0; i < j->pilha->n; i++)
			j->pilha->j[i]->barra_suja = true;
}

void
janelas_ativar(struct moldura *m, struct janela *j)
{
	struct janela *antes = m->ativa;

	if (j != NULL) {
		j->minimizada = false;
		if (j->pilha != NULL)
			for (int i = 0; i < j->pilha->n; i++)
				if (j->pilha->j[i] == j)
					j->pilha->atual = i;
		subir(m, j);
	}
	/* Uma janela ativada tira o teclado da camada on_demand. */
	if (j != NULL)
		m->camada_foco = NULL;
	if (j != antes) {
		if (antes != NULL)
			m->anterior = antes;
		m->ativa = j;
		if (antes != NULL) {
			janela_configurar(antes);
			barras_sujas(antes);
		}
		if (j != NULL) {
			janela_configurar(j);
			barras_sujas(j);
		}
	}
	m->painel_sujo = true;
	xwm_foco(m, m->ativa);
	assento_teclado_foco(m, NULL);
	desenho_mudou(m);
}

/* A janela de cima que aparece, menos "fora". */
static struct janela *
de_cima(struct moldura *m, struct janela *fora)
{
	struct janela *j;
	wl_list_for_each_reverse(j, &m->janelas, link)
		if (j != fora && janelas_visivel(j))
			return j;
	return NULL;
}

/* --- abrir e fechar ------------------------------------------------------- */

void
janelas_tinta_de(struct moldura *m, struct janela *j)
{
	j->tinta = 1.0f;
	for (int i = 0; i < m->nexcecoes; i++) {
		size_t n = strlen(m->excecoes[i]);
		for (const char *p = j->app; n > 0 && *p; p++)
			if (strncasecmp(p, m->excecoes[i], n) == 0) {
				j->tinta = 0.0f;
				break;
			}
	}
	desenho_mudou(m);
}

void
janelas_mapeou(struct moldura *m, struct janela *j)
{
	if (!j->colocada) {
		int w = janelas_largura(j), h = janelas_altura(j);
		/* Na tela do pai, ou na do ponteiro. */
		int t = j->pai != NULL && j->pai->mapeada ? telas_da_janela(m, j->pai) :
		    telas_em(m, m->px, m->py);
		int ax, ay, aw, ah;
		telas_area(m, t, true, &ax, &ay, &aw, &ah);
		int topo = ay + (tem_barra(j) ? BARRA : 0);
		if (j->pai != NULL && j->pai->mapeada) {
			j->x = j->pai->x + (janelas_largura(j->pai) - w) / 2;
			j->y = j->pai->y + (janelas_altura(j->pai) - h) / 2;
		} else {
			/* No meio, em cascata. */
			static int cascata;
			j->x = ax + (aw - w) / 2 + (cascata % 6) * 28 - 70;
			j->y = topo + (ay + ah - topo - h) / 2 + (cascata % 6) * 28 - 70;
			cascata++;
		}
		if (j->x + w > ax + aw)
			j->x = ax + aw - w;
		if (j->x < ax)
			j->x = ax;
		if (j->y + h > ay + ah)
			j->y = ay + ah - h;
		if (j->y < topo)
			j->y = topo;
		j->colocada = true;
		/* Maximizada ou em tela cheia desde antes de aparecer (o app
		 * pediu): de novo, agora na tela certa. */
		if (j->max || j->cheia) {
			int bx = j->antes_x, by = j->antes_y, bw = j->antes_w, bh = j->antes_h;
			bool cheia = j->cheia, max = j->max;
			j->max = j->cheia = false;
			if (max)
				janelas_maximizar(m, j, true);
			if (cheia)
				janelas_tela_cheia(m, j, true);
			j->antes_x = bx;
			j->antes_y = by;
			j->antes_w = bw;
			j->antes_h = bh;
		}
	}
	janelas_tinta_de(m, j);
	if (j->xw != NULL)
		xwm_configurar(j);
	/* A lista das janelas (ext_foreign_toplevel_list_v1). */
	captura_janela_mapeou(m, j);
	janelas_ativar(m, j);
}

static void
tirar_da_pilha(struct janela *j)
{
	struct pilha *p = j->pilha;
	int i;

	if (p == NULL)
		return;
	for (i = 0; i < p->n && p->j[i] != j; i++)
		;
	if (i < p->n) {
		memmove(&p->j[i], &p->j[i + 1], sizeof(p->j[0]) * (size_t)(p->n - i - 1));
		p->n--;
		if (p->atual >= p->n)
			p->atual = p->n - 1;
		else if (p->atual > i)
			p->atual--;
	}
	j->pilha = NULL;
	if (p->n == 1) {
		p->j[0]->pilha = NULL;
		barras_sujas(p->j[0]);
		free(p);
	} else if (p->n == 0) {
		free(p);
	} else {
		for (int k = 0; k < p->n; k++)
			p->j[k]->barra_suja = true;
	}
}

void
janelas_saiu(struct moldura *m, struct janela *j)
{
	struct janela *outra = NULL;

	/* A lista das janelas (closed) e as capturas dela (stopped). */
	captura_janela_saiu(m, j);

	/* Saindo de uma pilha, a aba vizinha aparece no lugar. */
	if (j->pilha != NULL) {
		struct pilha *p = j->pilha;
		if (p->j[p->atual] == j)
			for (int i = 0; i < p->n; i++)
				if (p->j[i] != j) {
					outra = p->j[i];
					break;
				}
		tirar_da_pilha(j);
	}
	if (m->alvo == j) {
		m->alvo = NULL;
		m->inter = I_NADA;
	}
	if (m->anterior == j)
		m->anterior = NULL;
	if (m->ativa == j) {
		m->ativa = NULL;
		janelas_ativar(m, outra ? outra : de_cima(m, j));
	} else if (outra != NULL) {
		janelas_ativar(m, outra);
	}
	m->painel_sujo = true;
	desenho_mudou(m);
}

/* --- a geometria ---------------------------------------------------------- */

static void
mesma_geometria(struct janela *j)
{
	/* As do X11 precisam saber onde estão (os menus delas abrem pela
	 * posição na tela). As outras da pilha acompanham a que aparece. */
	if (j->xw != NULL)
		xwm_mover(j);
	if (j->pilha == NULL)
		return;
	for (int i = 0; i < j->pilha->n; i++) {
		struct janela *o = j->pilha->j[i];
		if (o == j)
			continue;
		o->x = j->x;
		o->y = j->y;
		if (o->xw != NULL)
			xwm_mover(o);
	}
}

static void
pedir_tamanho(struct janela *j, int w, int h)
{
	if (j->min_w > 0 && w < j->min_w) w = j->min_w;
	if (j->min_h > 0 && h < j->min_h) h = j->min_h;
	if (j->max_w > 0 && w > j->max_w) w = j->max_w;
	if (j->max_h > 0 && h > j->max_h) h = j->max_h;
	if (w < 1) w = 1;
	if (h < 1) h = 1;
	j->w = w;
	j->h = h;
	janela_configurar(j);
	j->barra_suja = true;
}

static void
pilha_tamanho(struct janela *j, int w, int h)
{
	pedir_tamanho(j, w, h);
	if (j->pilha != NULL)
		for (int i = 0; i < j->pilha->n; i++)
			if (j->pilha->j[i] != j) {
				j->pilha->j[i]->max = j->max;
				pedir_tamanho(j->pilha->j[i], w, h);
			}
}

void
janelas_maximizar(struct moldura *m, struct janela *j, bool sim)
{
	if (sim == j->max || j->cheia)
		return;
	if (sim) {
		j->antes_x = j->x;
		j->antes_y = j->y;
		j->antes_w = janelas_largura(j);
		j->antes_h = janelas_altura(j);
		int ax, ay, aw, ah;
		telas_area(m, telas_da_janela(m, j), true, &ax, &ay, &aw, &ah);
		j->max = true;
		j->x = ax;
		j->y = ay + (tem_barra(j) ? BARRA : 0);
		mesma_geometria(j);
		pilha_tamanho(j, aw, ay + ah - j->y);
	} else {
		j->max = false;
		/* Maximizada desde que abriu (o app pediu), o "antes" não vale:
		 * dois terços da tela, no meio. */
		if (j->antes_w < 200 || j->antes_h < 120) {
			int ax, ay, aw, ah;
			telas_area(m, telas_da_janela(m, j), true, &ax, &ay, &aw, &ah);
			j->antes_w = aw * 2 / 3;
			j->antes_h = (ah - BARRA) * 2 / 3;
			j->antes_x = ax + (aw - j->antes_w) / 2;
			j->antes_y = ay + BARRA + (ah - BARRA - j->antes_h) / 2;
		}
		j->x = j->antes_x;
		j->y = j->antes_y;
		mesma_geometria(j);
		pilha_tamanho(j, j->antes_w, j->antes_h);
	}
	desenho_mudou(m);
}

void
janelas_tela_cheia(struct moldura *m, struct janela *j, bool sim)
{
	if (sim == j->cheia)
		return;
	if (sim) {
		if (!j->max) {
			j->antes_x = j->x;
			j->antes_y = j->y;
			j->antes_w = janelas_largura(j);
			j->antes_h = janelas_altura(j);
		}
		int ax, ay, aw, ah;
		telas_area(m, telas_da_janela(m, j), false, &ax, &ay, &aw, &ah);
		j->cheia = true;
		j->x = ax;
		j->y = ay;
		pedir_tamanho(j, aw, ah);
		janelas_ativar(m, j);
	} else {
		j->cheia = false;
		if (j->max) {
			j->max = false;
			janelas_maximizar(m, j, true);
		} else {
			j->x = j->antes_x;
			j->y = j->antes_y;
			pedir_tamanho(j, j->antes_w, j->antes_h);
		}
	}
	m->painel_sujo = true;
	desenho_mudou(m);
}

void
janelas_minimizar(struct moldura *m, struct janela *j)
{
	j->minimizada = true;
	if (m->ativa == j) {
		m->ativa = NULL;
		janelas_ativar(m, de_cima(m, j));
	}
	m->painel_sujo = true;
	desenho_mudou(m);
}

/* --- as pilhas de abas ---------------------------------------------------- */

void
janelas_empilhar(struct moldura *m, struct janela *j, struct janela *sobre)
{
	if (j == NULL || sobre == NULL || j == sobre || j->cheia || sobre->cheia)
		return;
	if (sobre->pilha != NULL && sobre->pilha == j->pilha)
		return;
	if (sobre->pilha != NULL && sobre->pilha->n >= MAX_PILHA)
		return;
	tirar_da_pilha(j);
	if (sobre->pilha == NULL) {
		struct pilha *p = calloc(1, sizeof(*p));
		if (p == NULL)
			return;
		p->j[p->n++] = sobre;
		sobre->pilha = p;
	}
	struct pilha *p = sobre->pilha;
	p->j[p->n++] = j;
	j->pilha = p;
	if (!j->max) {
		j->antes_x = j->x;
		j->antes_y = j->y;
		j->antes_w = janelas_largura(j);
		j->antes_h = janelas_altura(j);
	}
	j->x = sobre->x;
	j->y = sobre->y;
	j->max = sobre->max;
	j->minimizada = false;
	pedir_tamanho(j, janelas_largura(sobre), janelas_altura(sobre));
	for (int i = 0; i < p->n; i++)
		p->j[i]->barra_suja = true;
	janelas_ativar(m, j);
}

void
janelas_desempilhar(struct moldura *m, struct janela *j)
{
	if (j == NULL || j->pilha == NULL)
		return;
	struct pilha *p = j->pilha;
	struct janela *fica = NULL;
	for (int i = 0; i < p->n; i++)
		if (p->j[i] != j)
			fica = p->j[i];
	tirar_da_pilha(j);
	/* Volta ao tamanho de antes de entrar na pilha (ou dois terços da
	 * tela), um pouco ao lado. */
	int w = j->antes_w, h = j->antes_h;
	int ax, ay, aw, ah;
	telas_area(m, telas_da_janela(m, j), true, &ax, &ay, &aw, &ah);
	if (w <= 0 || h <= 0 || w >= aw || h >= ah - BARRA) {
		w = aw * 2 / 3;
		h = (ah - BARRA) * 2 / 3;
	}
	j->max = false;
	j->x += 40;
	j->y += 40;
	if (j->x + w > ax + aw)
		j->x = ax + aw - w;
	if (j->y + h > ay + ah)
		j->y = ay + ah - h;
	pedir_tamanho(j, w, h);
	if (fica != NULL)
		fica->barra_suja = true;
	j->barra_suja = true;
	janelas_ativar(m, j);
}

void
janelas_aba(struct moldura *m, struct janela *j, int passo)
{
	if (j == NULL || j->pilha == NULL)
		return;
	struct pilha *p = j->pilha;
	int i = ((p->atual + passo) % p->n + p->n) % p->n;
	janelas_ativar(m, p->j[i]);
}

/* --- o que está debaixo do ponteiro --------------------------------------- */

/* A árvore de uma superfície (ela e as subsuperfícies, de cima para
 * baixo). */
static struct sup *
arvore_em(struct sup *s, double sx, double sy, double x, double y, double *ox, double *oy)
{
	struct sub *f;
	wl_list_for_each_reverse(f, &s->subs, link) {
		if (f->s == NULL)
			continue;
		struct sup *r = arvore_em(f->s, sx + f->x, sy + f->y, x, y, ox, oy);
		if (r != NULL)
			return r;
	}
	if (s->tem_buffer && x >= sx && y >= sy && x < sx + s->w && y < sy + s->h) {
		*ox = sx;
		*oy = sy;
		return s;
	}
	return NULL;
}

/* O retângulo da moldura (a barra e as bordas) de uma janela. */
static bool
na_moldura(const struct janela *j, double x, double y)
{
	int w = janelas_largura(j), h = janelas_altura(j);
	int b = j->cheia || j->max ? 0 : BORDA;
	int topo = tem_barra(j) ? BARRA : 0;
	if (!j->ssd && b == 0)
		return false;
	return x >= j->x - b && x < j->x + w + b && y >= j->y - topo - b &&
	    y < j->y + h + b &&
	    !(x >= j->x && x < j->x + w && y >= j->y && y < j->y + h);
}

bool
janelas_cheia_na_tela(struct moldura *m, int t)
{
	struct janela *j;
	wl_list_for_each_reverse(j, &m->janelas, link)
		if (janelas_visivel(j) && telas_da_janela(m, j) == t)
			return j->cheia;
	return false;
}

/* A área útil mudou (uma zona exclusiva apareceu ou sumiu): as janelas
 * maximizadas daquela tela voltam a preenchê-la. */
void
janelas_area_mudou(struct moldura *m, int t)
{
	struct janela *j;
	wl_list_for_each(j, &m->janelas, link) {
		if (!j->mapeada || !j->max || j->cheia || telas_da_janela(m, j) != t)
			continue;
		if (j->pilha != NULL && j->pilha->j[j->pilha->atual] != j)
			continue;	/* a da pilha que aparece leva as outras */
		int bx = j->antes_x, by = j->antes_y, bw = j->antes_w, bh = j->antes_h;
		j->max = false;
		janelas_maximizar(m, j, true);
		j->antes_x = bx;
		j->antes_y = by;
		j->antes_w = bw;
		j->antes_h = bh;
	}
}

static bool
painel_visivel(struct moldura *m)
{
	return !janelas_cheia_na_tela(m, 0);
}

/* O painel: no alto da tela principal. */
static bool
no_painel(struct moldura *m, double x, double y)
{
	if (m->r != NULL)
		return ruptura_em(m, x, y);
	return y < PAINEL && x < telas_painel_w(m) && painel_visivel(m);
}

/* As superfícies de uma camada na tela do ponto, de cima para baixo. */
static struct sup *
camadas_em(struct moldura *m, enum nivel n, double x, double y, double *ox, double *oy)
{
	struct camada *c;
	int t = telas_em(m, x, y);
	wl_list_for_each_reverse(c, &m->camadas, link) {
		if (c->e.nivel != n || c->tela != t || !camada_visivel(c))
			continue;
		struct sup *s = arvore_em(c->s, c->x, c->y, x, y, ox, oy);
		if (s != NULL)
			return s;
	}
	return NULL;
}

/* Os menus (de janelas e de camadas; "cima": só os das overlays), de cima
 * para baixo. */
static struct sup *
menus_em(struct moldura *m, bool cima, double x, double y, double *ox, double *oy)
{
	struct popup *p;
	wl_list_for_each_reverse(p, &m->popups, link) {
		if (!p->mapeado || p->xs == NULL || p->xs->s == NULL)
			continue;
		int qual = camadas_popup(p);
		if (qual < 0 || (qual == 1) != cima)
			continue;
		int gx, gy;
		xsup_origem(p->xs, &gx, &gy);
		struct sup *s = arvore_em(p->xs->s, gx - p->xs->gx, gy - p->xs->gy, x, y, ox, oy);
		if (s != NULL)
			return s;
	}
	return NULL;
}

/* De cima para baixo: os menus das overlays e as overlays, o menu de
 * programas, as janelas soltas do X11, os menus, as camadas top, o
 * painel, as janelas (e a moldura delas), bottom e background. */
struct sup *
janelas_sup_em(struct moldura *m, double x, double y, double *ox, double *oy)
{
	struct janela *j;
	struct sup *s;

	/* Com a tela bloqueada, só a superfície de bloqueio da tela. */
	if (m->bloqueada) {
		int t = telas_em(m, x, y);
		struct sup *b = bloqueio_sup_da_tela(m, t);
		if (b == NULL)
			return NULL;
		return arvore_em(b, m->telas[t].lx, m->telas[t].ly, x, y, ox, oy);
	}
	if ((s = menus_em(m, true, x, y, ox, oy)) != NULL ||
	    (s = camadas_em(m, C_CIMA, x, y, ox, oy)) != NULL)
		return s;
	if (m->r != NULL ? ruptura_paineis_em(m, x, y) : (m->menu_aberto && x >= MENU_X &&
	    x < MENU_X + MENU_W && y >= PAINEL && y < PAINEL + janelas_menu_altura(m)))
		return NULL;
	struct xjan *xj;
	wl_list_for_each_reverse(xj, &m->xjans, link) {
		if (!xj->solta || !xj->mapeada_x || xj->s == NULL)
			continue;
		s = arvore_em(xj->s, xj->x, xj->y, x, y, ox, oy);
		if (s != NULL)
			return s;
	}
	if ((s = menus_em(m, false, x, y, ox, oy)) != NULL ||
	    (s = camadas_em(m, C_TOPO, x, y, ox, oy)) != NULL)
		return s;
	if (no_painel(m, x, y))
		return NULL;
	wl_list_for_each_reverse(j, &m->janelas, link) {
		if (!janelas_visivel(j))
			continue;
		if (na_moldura(j, x, y))
			return NULL;
		s = arvore_em(janela_sup(j), j->x - janela_gx(j), j->y - janela_gy(j), x, y, ox, oy);
		if (s != NULL)
			return s;
	}
	if ((s = camadas_em(m, C_BAIXO, x, y, ox, oy)) != NULL)
		return s;
	return camadas_em(m, C_FUNDO, x, y, ox, oy);
}

static struct janela *
janela_em(struct moldura *m, double x, double y, bool *moldura)
{
	struct janela *j;
	wl_list_for_each_reverse(j, &m->janelas, link) {
		if (!janelas_visivel(j))
			continue;
		int w = janelas_largura(j), h = janelas_altura(j);
		if (na_moldura(j, x, y)) {
			*moldura = true;
			return j;
		}
		if (x >= j->x && x < j->x + w && y >= j->y && y < j->y + h) {
			*moldura = false;
			return j;
		}
	}
	return NULL;
}

/* O desenho depende de onde está o ponteiro? Com o cursor por hardware
 * (cursor.c), mover o mouse só pede um quadro nestes casos; na dúvida,
 * sim (desenhar à toa só gasta).
 *   - mover ou redimensionar uma janela, arrastar e soltar (o ícone segue
 *     o ponteiro);
 *   - o menu de programas aberto;
 *   - o ponteiro sobre o painel ou sobre a moldura de uma janela (a barra
 *     com as abas e os botões, as bordas);
 *   - a captura que segue o cursor ou copia com ele (captura.c), mesmo
 *     com a tela bloqueada. As camadas são dos programas: o ponteiro
 *     sobre elas não muda o desenho da moldura.
 * Na Lume, nenhuma dessas peças muda de cor sob o ponteiro (o realce é o
 * do foco e o do teclado), mas são as que mudariam. Na Ruptura, mudam: os
 * botões da barra de título mostram os símbolos e o item do menu da barra
 * acende; e o "painel" dela é a barra, a doca, os widgets, o Início e os
 * menus (no_painel pergunta a ruptura_em). */
bool
janelas_ponteiro_redesenha(struct moldura *m)
{
	bool moldura = false;
	if (captura_segue_ponteiro(m))
		return true;
	/* Bloqueada, a moldura só mostra o papel e as superfícies de
	 * bloqueio (dos programas): nada dela segue o ponteiro. */
	if (m->bloqueada)
		return false;
	if (m->inter == I_MOVER || m->inter == I_REDIM || m->arrasto != NULL)
		return true;
	if (m->menu_aberto || no_painel(m, m->px, m->py))
		return true;
	return janela_em(m, m->px, m->py, &moldura) != NULL && moldura;
}

static bool
mod_ativo(struct moldura *m, const char *nome)
{
	return xkb_state_mod_name_is_active(m->est, nome, XKB_STATE_MODS_EFFECTIVE) > 0;
}

/* --- mover e redimensionar ------------------------------------------------ */

void
janelas_mover_inicio(struct moldura *m, struct janela *j)
{
	if (j == NULL || j->cheia || m->bloqueada)
		return;
	m->inter = I_MOVER;
	m->alvo = j;
	m->ix = m->px;
	m->iy = m->py;
	m->jx = j->x;
	m->jy = j->y;
	m->jw = janelas_largura(j);
	m->jh = janelas_altura(j);
}

void
janelas_redim_inicio(struct moldura *m, struct janela *j, uint32_t bordas)
{
	if (j == NULL || j->cheia || j->max || bordas == 0 || m->bloqueada)
		return;
	janelas_mover_inicio(m, j);
	m->inter = I_REDIM;
	m->bordas = bordas;
	j->redimensionando = true;
	janela_configurar(j);
}

void
janelas_arrastar(struct moldura *m)
{
	struct janela *j = m->alvo;
	if (j == NULL)
		return;
	int dx = (int)(m->px - m->ix), dy = (int)(m->py - m->iy);
	/* O alto da tela debaixo do ponteiro (o painel só na principal). */
	int ax, ay, aw, ah;
	telas_area(m, telas_em(m, m->px, m->py), true, &ax, &ay, &aw, &ah);
	int topo = ay + (tem_barra(j) ? BARRA : 0);

	if (m->inter == I_MOVER) {
		if (j->max) {
			/* Arrastar uma janela maximizada a solta, no tamanho de
			 * antes, com o ponteiro na mesma proporção da barra. */
			if (abs(dx) + abs(dy) < 12)
				return;
			double prop = (m->px - j->x) / (double)(janelas_largura(j) > 0 ? janelas_largura(j) : 1);
			j->max = false;
			m->jw = j->antes_w;
			m->jh = j->antes_h;
			m->jx = (int)(m->px - prop * j->antes_w);
			m->jy = j->y;
			m->ix = m->px;
			m->iy = m->py;
			pilha_tamanho(j, j->antes_w, j->antes_h);
			dx = dy = 0;
		}
		j->x = m->jx + dx;
		j->y = m->jy + dy;
		if (j->y < topo)
			j->y = topo;
		if (j->y > ay + ah - 20)
			j->y = ay + ah - 20;
		mesma_geometria(j);
	} else if (m->inter == I_REDIM) {
		int w = m->jw, h = m->jh;
		if (m->bordas & XDG_TOPLEVEL_RESIZE_EDGE_RIGHT)
			w += dx;
		if (m->bordas & XDG_TOPLEVEL_RESIZE_EDGE_LEFT)
			w -= dx;
		if (m->bordas & XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM)
			h += dy;
		if (m->bordas & XDG_TOPLEVEL_RESIZE_EDGE_TOP)
			h -= dy;
		int minw = j->min_w > 0 ? j->min_w : 120, minh = j->min_h > 0 ? j->min_h : 60;
		if (w < minw) w = minw;
		if (h < minh) h = minh;
		if (m->bordas & XDG_TOPLEVEL_RESIZE_EDGE_LEFT)
			j->x = m->jx + m->jw - w;
		if (m->bordas & XDG_TOPLEVEL_RESIZE_EDGE_TOP)
			j->y = m->jy + m->jh - h;
		if (j->y < topo) {
			h -= topo - j->y;
			j->y = topo;
		}
		mesma_geometria(j);
		if (w != j->w || h != j->h)
			pilha_tamanho(j, w, h);
	}
	desenho_mudou(m);
}

static void
soltar(struct moldura *m)
{
	struct janela *j = m->alvo;
	if (m->inter == I_REDIM && j != NULL) {
		j->redimensionando = false;
		janela_configurar(j);
	}
	/* Ctrl ao soltar a barra sobre a barra de outra janela: empilha. */
	if (m->inter == I_MOVER && j != NULL && mod_ativo(m, XKB_MOD_NAME_CTRL)) {
		struct janela *o;
		wl_list_for_each_reverse(o, &m->janelas, link) {
			if (o == j || !janelas_visivel(o) || !tem_barra(o))
				continue;
			if (m->px >= o->x && m->px < o->x + janelas_largura(o) &&
			    m->py >= o->y - BARRA && m->py < o->y) {
				j->x = m->jx;
				j->y = m->jy;
				janelas_empilhar(m, j, o);
				break;
			}
		}
	}
	m->inter = I_NADA;
	m->alvo = NULL;
	desenho_mudou(m);
}

/* A tela foi bloqueada: mover e redimensionar acabam, e o menu fecha. */
void
janelas_bloquear(struct moldura *m)
{
	if (m->inter == I_MOVER || m->inter == I_REDIM) {
		struct janela *j = m->alvo;
		m->inter = I_NADA;
		m->alvo = NULL;
		if (j != NULL && j->redimensionando) {
			j->redimensionando = false;
			janela_configurar(j);
		}
	}
	if (m->menu_aberto)
		janelas_menu(m, false);
	if (m->r != NULL)
		ruptura_fechar_menus(m);
}

/* --- cliques -------------------------------------------------------------- */

static uint32_t
bordas_em(const struct janela *j, double x, double y)
{
	uint32_t b = 0;
	int w = janelas_largura(j), h = janelas_altura(j);
	int topo = tem_barra(j) ? BARRA : 0;
	if (x < j->x)
		b |= XDG_TOPLEVEL_RESIZE_EDGE_LEFT;
	else if (x >= j->x + w)
		b |= XDG_TOPLEVEL_RESIZE_EDGE_RIGHT;
	if (y < j->y - topo)
		b |= XDG_TOPLEVEL_RESIZE_EDGE_TOP;
	else if (y >= j->y + h)
		b |= XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM;
	return b;
}

/* A forma de redimensionar de umas bordas (as do xdg_toplevel). */
static int
forma_das_bordas(uint32_t b)
{
	bool e = b & XDG_TOPLEVEL_RESIZE_EDGE_LEFT, d = b & XDG_TOPLEVEL_RESIZE_EDGE_RIGHT;
	bool c = b & XDG_TOPLEVEL_RESIZE_EDGE_TOP, x = b & XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM;
	if (c && e)
		return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NW_RESIZE;
	if (c && d)
		return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NE_RESIZE;
	if (x && e)
		return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_SW_RESIZE;
	if (x && d)
		return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_SE_RESIZE;
	if (c)
		return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_N_RESIZE;
	if (x)
		return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_S_RESIZE;
	if (e)
		return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_W_RESIZE;
	if (d)
		return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_E_RESIZE;
	return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
}

int
janelas_forma(struct moldura *m)
{
	bool moldura = false;
	if (m->bloqueada)
		return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
	/* Redimensionando: a seta das bordas que se movem, mesmo fora delas. */
	if (m->inter == I_REDIM)
		return forma_das_bordas(m->bordas);
	if (m->inter == I_MOVER || m->arrasto != NULL)
		return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
	/* O painel: a mão no botão do menu e nos itens das janelas. Na
	 * Ruptura, as peças dela (a barra, a doca, os widgets, o Início, os
	 * menus) dizem a sua (ruptura_forma). */
	if (no_painel(m, m->px, m->py)) {
		if (m->r != NULL)
			return ruptura_forma(m);
		if (m->px < 140)
			return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER;
		struct item_painel itens[64];
		int n = janelas_painel(m, itens, 64);
		for (int i = 0; i < n; i++)
			if (m->px >= itens[i].x && m->px < itens[i].x + itens[i].w)
				return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER;
		return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
	}
	/* A moldura de uma janela: fora da barra, as bordas. */
	struct janela *j = janela_em(m, m->px, m->py, &moldura);
	if (j == NULL || !moldura)
		return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
	bool barra = tem_barra(j) && m->py >= j->y - BARRA && m->py < j->y &&
	    m->px >= j->x && m->px < j->x + janelas_largura(j);
	/* Na barra, a seta; na Ruptura, a mão nos três botões à esquerda. */
	if (barra)
		return m->r != NULL && ruptura_no_botao(m, j) ? WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER :
		    WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
	return forma_das_bordas(bordas_em(j, m->px, m->py));
}

void
janelas_fechar(struct janela *j)
{
	if (j == NULL)
		return;
	if (j->xw != NULL)
		xwm_pedir_fechar(j);
	else if (j->res != NULL)
		xdg_toplevel_send_close(j->res);
}

#define fechar janelas_fechar

static void
menu_lancar(struct moldura *m, int i)
{
	if (i < 0 || i > m->nvistos)
		return;
	if (i == m->nvistos) {	/* a última linha: sair */
		moldura_sair(m);
		return;
	}
	lancar(m, m->progs[m->vistos[i]].exec);
	janelas_menu(m, false);
}

static bool
clique_menu(struct moldura *m, bool apertou)
{
	if (!m->menu_aberto)
		return false;
	int alt = janelas_menu_altura(m);
	if (m->px >= MENU_X && m->px < MENU_X + MENU_W && m->py >= PAINEL && m->py < PAINEL + alt) {
		if (apertou) {
			int i = (int)(m->py - PAINEL - MENU_ITEM - 8) / MENU_ITEM;
			if (m->py - PAINEL >= MENU_ITEM + 8)
				menu_lancar(m, i);
		}
		return true;
	}
	if (apertou && !(m->py < PAINEL && m->px < 140)) {
		janelas_menu(m, false);
		return true;
	}
	return false;
}

static bool
clique_painel(struct moldura *m, bool apertou)
{
	if (!no_painel(m, m->px, m->py))
		return false;
	if (!apertou)
		return true;
	if (m->px < 140) {
		janelas_menu(m, !m->menu_aberto);
		return true;
	}
	struct item_painel itens[64];
	int n = janelas_painel(m, itens, 64);
	for (int i = 0; i < n; i++)
		if (m->px >= itens[i].x && m->px < itens[i].x + itens[i].w) {
			struct janela *j = itens[i].j;
			if (j == m->ativa && !j->minimizada)
				janelas_minimizar(m, j);
			else
				janelas_ativar(m, j);
			break;
		}
	return true;
}

static uint32_t ultimo_clique;
static struct janela *ultimo_alvo;

bool
janelas_clique(struct moldura *m, uint32_t botao, bool apertou)
{
	bool moldura = false;

	if (m->bloqueada)
		return true;

	if (!apertou && (m->inter == I_MOVER || m->inter == I_REDIM)) {
		if (m->botoes == 0)
			soltar(m);
		return true;
	}
	/* Sobre uma camada (ou um menu dela), o clique é do cliente: a
	 * overlay fica por cima do menu de programas; as outras, abaixo dele
	 * (e as top, acima do painel). */
	double ox, oy;
	struct sup *s = janelas_sup_em(m, m->px, m->py, &ox, &oy);
	struct camada *c = s != NULL ? camada_de(m, s) : NULL;
	if (c != NULL && c->e.nivel == C_CIMA)
		return false;
	if (m->r != NULL) {
		/* A Ruptura: o Início e os menus da barra fecham com um clique
		 * fora; a barra, a doca e os widgets ficam abaixo das camadas top. */
		if ((c == NULL || c->e.nivel < C_TOPO || ruptura_paineis_abertos(m)) &&
		    ruptura_clique(m, botao, apertou))
			return true;
		if (c != NULL)
			return false;
	} else {
		if (clique_menu(m, apertou))
			return true;
		if (c != NULL)
			return false;
		if (clique_painel(m, apertou))
			return true;
	}
	struct janela *j = janela_em(m, m->px, m->py, &moldura);
	if (j == NULL) {
		if (apertou)
			janelas_ativar(m, NULL);
		return apertou;
	}
	if (!apertou)
		return moldura;
	if (j != m->ativa)
		janelas_ativar(m, j);
	/* Super+arrastar: move por qualquer ponto. */
	if (!moldura) {
		if (botao == BTN_ESQ && mod_ativo(m, XKB_MOD_NAME_LOGO)) {
			janelas_mover_inicio(m, j);
			return true;
		}
		return false;
	}
	uint32_t bordas = bordas_em(j, m->px, m->py);
	bool barra = tem_barra(j) && m->py >= j->y - BARRA && m->py < j->y &&
	    m->px >= j->x && m->px < j->x + janelas_largura(j);
	if (!barra) {
		if (botao == BTN_ESQ)
			janelas_redim_inicio(m, j, bordas);
		return true;
	}
	if (m->r != NULL && ruptura_clique_titulo(m, j, botao))
		return true;
	int bx = (int)(m->px - j->x), w = janelas_largura(j);
	if (m->r != NULL) {
		/* Os botões ficam à esquerda (ruptura.c); as abas, depois deles. */
		bx -= ruptura_abas_x0(m);
		if (bx < 0)
			bx = 0;
	} else if (botao == BTN_ESQ && bx >= w - BARRA) {
		fechar(j);
		return true;
	}
	if (botao == BTN_ESQ && bx >= w - 2 * BARRA) {
		janelas_maximizar(m, j, !j->max);
		return true;
	}
	if (botao == BTN_ESQ && bx >= w - 3 * BARRA) {
		janelas_minimizar(m, j);
		return true;
	}
	/* As abas. */
	int la, n = janelas_abas(j, &la);
	int aba = bx / (la > 0 ? la : 1);
	if (j->pilha != NULL && aba < n) {
		struct janela *alvo = j->pilha->j[aba];
		if (botao == BTN_MEIO) {
			janelas_desempilhar(m, alvo);
			return true;
		}
		if (alvo != j) {
			janelas_ativar(m, alvo);
			j = alvo;
		}
	}
	if (botao == BTN_ESQ) {
		uint32_t agora = moldura_agora_ms();
		if (ultimo_alvo == j && agora - ultimo_clique < 400) {
			janelas_maximizar(m, j, !j->max);
			ultimo_alvo = NULL;
			return true;
		}
		ultimo_clique = agora;
		ultimo_alvo = j;
		janelas_mover_inicio(m, j);
	} else if (botao == BTN_MEIO) {
		/* O botão do meio na barra manda a janela para trás. */
		wl_list_remove(&j->link);
		wl_list_insert(&m->janelas, &j->link);
		janelas_ativar(m, de_cima(m, NULL));
	}
	return true;
}

/* --- o teclado ------------------------------------------------------------ */

static void
proxima(struct moldura *m)
{
	/* A de baixo vem para cima: repetindo, passa por todas (também as
	 * minimizadas). */
	struct janela *j;
	wl_list_for_each(j, &m->janelas, link)
		if (j->mapeada && j != m->ativa &&
		    (j->pilha == NULL || j->pilha->j[j->pilha->atual] == j)) {
			janelas_ativar(m, j);
			return;
		}
}

/* Leva a janela para o monitor ao lado, no mesmo lugar relativo (e
 * maximizada ou em tela cheia de novo lá, se estava). */
void
janelas_para_tela(struct moldura *m, struct janela *j, int passo)
{
	int de = telas_da_janela(m, j);
	int para = ((de + passo) % m->ntelas + m->ntelas) % m->ntelas;
	if (para == de)
		return;
	bool max = j->max, cheia = j->cheia;
	if (cheia)
		janelas_tela_cheia(m, j, false);
	if (max)
		janelas_maximizar(m, j, false);
	int ax, ay, aw, ah, bx, by, bw, bh;
	telas_area(m, de, true, &ax, &ay, &aw, &ah);
	telas_area(m, para, true, &bx, &by, &bw, &bh);
	int w = janelas_largura(j), h = janelas_altura(j);
	int topo = by + (tem_barra(j) ? BARRA : 0);
	j->x = bx + (int)((long)(j->x - ax) * bw / (aw > 0 ? aw : 1));
	j->y = by + (int)((long)(j->y - ay) * bh / (ah > 0 ? ah : 1));
	if (j->x + w > bx + bw)
		j->x = bx + bw - w;
	if (j->x < bx)
		j->x = bx;
	if (j->y + h > by + bh)
		j->y = by + bh - h;
	if (j->y < topo)
		j->y = topo;
	mesma_geometria(j);
	if (max)
		janelas_maximizar(m, j, true);
	if (cheia)
		janelas_tela_cheia(m, j, true);
	desenho_mudou(m);
}

/* --- as telas que saem ---------------------------------------------------- */

int
janelas_soltar_da_tela(struct moldura *m, int t, struct janela_lugar *l, int max)
{
	struct janela *j;
	int n = 0;
	wl_list_for_each(j, &m->janelas, link) {
		if (n >= max)
			break;
		if (!j->mapeada || telas_da_janela(m, j) != t)
			continue;
		if (j->pilha != NULL && j->pilha->j[j->pilha->atual] != j)
			continue;	/* a da pilha que aparece leva as outras */
		struct janela_lugar *x = &l[n++];
		x->j = j;
		x->max = j->max;
		x->cheia = j->cheia;
		if (j->cheia)
			janelas_tela_cheia(m, j, false);
		if (j->max)
			janelas_maximizar(m, j, false);
		int ax, ay, aw, ah;
		telas_area(m, t, true, &ax, &ay, &aw, &ah);
		x->fx = aw > 0 ? (double)(j->x - ax) / aw : 0;
		x->fy = ah > 0 ? (double)(j->y - ay) / ah : 0;
	}
	return n;
}

void
janelas_deslocar(struct moldura *m, int sai, const int *dx)
{
	struct janela *j;
	wl_list_for_each(j, &m->janelas, link) {
		if (!j->mapeada || (j->pilha != NULL && j->pilha->j[j->pilha->atual] != j))
			continue;
		int t = telas_da_janela(m, j);
		if (t == sai || t < 0 || dx[t] == 0)
			continue;
		j->x += dx[t];
		j->antes_x += dx[t];
		mesma_geometria(j);
	}
}

void
janelas_por_na_tela(struct moldura *m, int t, const struct janela_lugar *l, int n)
{
	for (int i = 0; i < n; i++) {
		struct janela *j = l[i].j;
		int bx, by, bw, bh, w = janelas_largura(j), h = janelas_altura(j);
		telas_area(m, t, true, &bx, &by, &bw, &bh);
		int topo = by + (tem_barra(j) ? BARRA : 0);
		j->x = bx + (int)(l[i].fx * bw);
		j->y = by + (int)(l[i].fy * bh);
		if (j->x + w > bx + bw)
			j->x = bx + bw - w;
		if (j->x < bx)
			j->x = bx;
		if (j->y + h > by + bh)
			j->y = by + bh - h;
		if (j->y < topo)
			j->y = topo;
		mesma_geometria(j);
		if (l[i].max)
			janelas_maximizar(m, j, true);
		if (l[i].cheia)
			janelas_tela_cheia(m, j, true);
	}
	desenho_mudou(m);
}

bool
janelas_atalho(struct moldura *m, xkb_keysym_t sym, uint32_t tecla)
{
	bool ctrl = mod_ativo(m, XKB_MOD_NAME_CTRL), alt = mod_ativo(m, XKB_MOD_NAME_ALT);
	bool super = mod_ativo(m, XKB_MOD_NAME_LOGO), shift = mod_ativo(m, XKB_MOD_NAME_SHIFT);
	(void)tecla;

	if (ctrl && alt && sym >= XKB_KEY_XF86Switch_VT_1 && sym <= XKB_KEY_XF86Switch_VT_12) {
		moldura_vt(m, (int)(sym - XKB_KEY_XF86Switch_VT_1) + 1);
		return true;
	}
	if (ctrl && alt && sym >= XKB_KEY_F1 && sym <= XKB_KEY_F12) {
		moldura_vt(m, (int)(sym - XKB_KEY_F1) + 1);
		return true;
	}
	/* Com a tela bloqueada, só a troca de terminal: nem sair da sessão
	 * (voltaria ao console de quem entrou), nem a foto, nem o menu. */
	if (m->bloqueada)
		return false;
	if (ctrl && alt && sym == XKB_KEY_BackSpace) {
		moldura_sair(m);
		return true;
	}
	if (sym == XKB_KEY_Print) {
		janelas_foto(m);
		return true;
	}
	if ((super && sym == XKB_KEY_space) || (alt && sym == XKB_KEY_F1)) {
		janelas_menu(m, !m->menu_aberto);
		return true;
	}
	if (alt && !ctrl && sym == XKB_KEY_Tab) {
		proxima(m);
		return true;
	}
	if (alt && sym == XKB_KEY_F4) {
		fechar(m->ativa);
		return true;
	}
	if (!super)
		return false;
	if (ctrl && (sym == XKB_KEY_e || sym == XKB_KEY_E)) {
		if (shift)
			janelas_desempilhar(m, m->ativa);
		else
			janelas_empilhar(m, m->ativa, m->anterior);
		return true;
	}
	if (ctrl && sym == XKB_KEY_Next) {
		janelas_aba(m, m->ativa, 1);
		return true;
	}
	if (ctrl && sym == XKB_KEY_Prior) {
		janelas_aba(m, m->ativa, -1);
		return true;
	}
	switch (sym) {
	case XKB_KEY_Return:
		lancar(m, m->terminal);
		return true;
	case XKB_KEY_Up:
		if (m->ativa)
			janelas_maximizar(m, m->ativa, !m->ativa->max);
		return true;
	case XKB_KEY_Down:
		if (m->ativa)
			janelas_minimizar(m, m->ativa);
		return true;
	case XKB_KEY_Left:
	case XKB_KEY_Right:
		if (!shift || m->ativa == NULL || m->ntelas < 2)
			return false;
		janelas_para_tela(m, m->ativa, sym == XKB_KEY_Right ? 1 : -1);
		return true;
	case XKB_KEY_t:
	case XKB_KEY_T:
		m->tinta_ligada = !m->tinta_ligada;
		desenho_mudou(m);
		return true;
	default:
		return false;
	}
}

/* --- o menu de programas -------------------------------------------------- */

int
janelas_menu_altura(const struct moldura *m)
{
	/* A busca, os programas e "Sair da sessão". */
	return MENU_ITEM + 8 + (m->nvistos + 1) * MENU_ITEM + 8;
}

/* Sem acentos e em minúsculas, para procurar ("pag" acha "Páginas"). */
static void
dobrar(const char *t, char *saida, size_t n)
{
	static const char *de[] = { "á", "à", "â", "ã", "ä", "é", "ê", "è", "í", "ì", "ó", "ô",
		"õ", "ò", "ö", "ú", "ù", "ü", "ç", "ñ", "Á", "À", "Â", "Ã", "É", "Ê", "Í", "Ó",
		"Ô", "Õ", "Ú", "Ç", "Ñ", NULL };
	static const char para[] = "aaaaaeeeiiooooouuucnaaaaeeiooouc" "n";
	size_t k = 0;
	while (*t && k + 1 < n) {
		int achou = -1;
		for (int i = 0; de[i]; i++)
			if (strncmp(t, de[i], strlen(de[i])) == 0) {
				achou = i;
				break;
			}
		if (achou >= 0) {
			saida[k++] = para[achou];
			t += strlen(de[achou]);
		} else {
			saida[k++] = (char)tolower((unsigned char)*t);
			t++;
		}
	}
	saida[k] = '\0';
}

static bool
contem(const char *texto, const char *busca)
{
	char t[256], b[128];
	if (busca[0] == '\0')
		return true;
	dobrar(texto, t, sizeof(t));
	dobrar(busca, b, sizeof(b));
	return strstr(t, b) != NULL;
}

void
janelas_menu_filtrar(struct moldura *m)
{
	m->nvistos = 0;
	int max = m->r != NULL ? 24 : MENU_ITENS;
	for (int i = 0; i < m->nprogs && m->nvistos < max; i++)
		if (contem(m->progs[i].nome, m->filtro))
			m->vistos[m->nvistos++] = i;
	if (m->sel >= m->nvistos)
		m->sel = m->nvistos > 0 ? m->nvistos - 1 : 0;
	m->menu_sujo = true;
	desenho_mudou(m);
}

void
janelas_menu(struct moldura *m, bool abrir)
{
	if (m->bloqueada)
		abrir = false;
	if (abrir && m->nprogs == 0)
		janelas_programas(m);
	m->menu_aberto = abrir;
	m->filtro[0] = '\0';
	m->sel = 0;
	janelas_menu_filtrar(m);
	desenho_mudou(m);
}

bool
janelas_menu_tecla(struct moldura *m, xkb_keysym_t sym, const char *utf8)
{
	size_t n = strlen(m->filtro);
	switch (sym) {
	case XKB_KEY_Escape:
		janelas_menu(m, false);
		return true;
	case XKB_KEY_Return:
	case XKB_KEY_KP_Enter:
		if (m->nvistos > 0)
			menu_lancar(m, m->sel);
		return true;
	case XKB_KEY_Up:
		if (m->sel > 0)
			m->sel--;
		break;
	case XKB_KEY_Down:
		if (m->sel < m->nvistos - 1)
			m->sel++;
		break;
	case XKB_KEY_BackSpace:
		/* Apaga o último caractere (UTF-8 inteiro). */
		while (n > 0) {
			n--;
			if (((unsigned char)m->filtro[n] & 0xc0) != 0x80)
				break;
		}
		m->filtro[n] = '\0';
		m->sel = 0;
		break;
	default:
		if (utf8[0] != '\0' && (unsigned char)utf8[0] >= 0x20 && utf8[0] != 0x7f &&
		    n + strlen(utf8) < sizeof(m->filtro)) {
			strcat(m->filtro, utf8);
			m->sel = 0;
		}
		break;
	}
	janelas_menu_filtrar(m);
	return true;
}

/* Os programas: os .desktop de applications nas pastas de dados (o nome
 * em português, se houver). */
static void
tirar_codigos(char *exec)
{
	char *e = exec;
	for (char *p = exec; *p; p++) {
		if (*p == '%' && p[1] != '\0') {
			if (p[1] == '%')
				*e++ = '%';
			p++;
			continue;
		}
		*e++ = *p;
	}
	*e = '\0';
	while (e > exec && e[-1] == ' ')
		*--e = '\0';
}

static void
ler_desktop(struct moldura *m, const char *caminho, int *cap)
{
	FILE *f = fopen(caminho, "r");
	char linha[1024], nome[128] = "", nome_pt[128] = "", exec[512] = "", classe[96] = "";
	bool entrada = false, esconder = false, aplicativo = false, terminal = false;

	if (f == NULL)
		return;
	while (fgets(linha, sizeof(linha), f) != NULL) {
		linha[strcspn(linha, "\r\n")] = '\0';
		if (linha[0] == '[') {
			entrada = strcmp(linha, "[Desktop Entry]") == 0;
			continue;
		}
		if (!entrada)
			continue;
		char *v = strchr(linha, '=');
		if (v == NULL)
			continue;
		*v++ = '\0';
		if (strcmp(linha, "Name") == 0)
			snprintf(nome, sizeof(nome), "%s", v);
		else if (strcmp(linha, "Name[pt_BR]") == 0 || (strcmp(linha, "Name[pt]") == 0 && !nome_pt[0]))
			snprintf(nome_pt, sizeof(nome_pt), "%s", v);
		else if (strcmp(linha, "Exec") == 0)
			snprintf(exec, sizeof(exec), "%s", v);
		else if ((strcmp(linha, "NoDisplay") == 0 || strcmp(linha, "Hidden") == 0) &&
		    strcmp(v, "true") == 0)
			esconder = true;
		else if (strcmp(linha, "Type") == 0)
			aplicativo = strcmp(v, "Application") == 0;
		else if (strcmp(linha, "Terminal") == 0)
			terminal = strcmp(v, "true") == 0;
		else if (strcmp(linha, "StartupWMClass") == 0)
			snprintf(classe, sizeof(classe), "%s", v);
	}
	fclose(f);
	if (esconder || !aplicativo || terminal || !exec[0] || !(nome[0] || nome_pt[0]))
		return;
	const char *n = nome_pt[0] ? nome_pt : nome;
	for (int i = 0; i < m->nprogs; i++)
		if (strcmp(m->progs[i].nome, n) == 0)
			return;
	if (m->nprogs == *cap) {
		*cap = *cap ? *cap * 2 : 64;
		struct programa *p = realloc(m->progs, sizeof(*p) * (size_t)*cap);
		if (p == NULL)
			return;
		m->progs = p;
	}
	snprintf(m->progs[m->nprogs].nome, sizeof(m->progs[0].nome), "%s", n);
	snprintf(m->progs[m->nprogs].exec, sizeof(m->progs[0].exec), "%s", exec);
	snprintf(m->progs[m->nprogs].classe, sizeof(m->progs[0].classe), "%s", classe);
	const char *base = strrchr(caminho, '/');
	snprintf(m->progs[m->nprogs].id, sizeof(m->progs[0].id), "%s", base ? base + 1 : caminho);
	char *ponto = strstr(m->progs[m->nprogs].id, ".desktop");
	if (ponto != NULL)
		*ponto = '\0';
	tirar_codigos(m->progs[m->nprogs].exec);
	m->nprogs++;
}

static int
por_nome(const void *a, const void *b)
{
	return strcoll(((const struct programa *)a)->nome, ((const struct programa *)b)->nome);
}

void
janelas_programas(struct moldura *m)
{
	char pastas[8][PATH_MAX];
	int npastas = 0, cap = 0;
	const char *casa = getenv("HOME");
	const char *dados = getenv("XDG_DATA_DIRS");

	m->nprogs = 0;
	if (casa != NULL)
		snprintf(pastas[npastas++], PATH_MAX, "%s/.local/share/applications", casa);
	if (dados == NULL || !*dados)
		dados = "/usr/local/share:/usr/share";
	char copia[1024];
	snprintf(copia, sizeof(copia), "%s", dados);
	for (char *ctx, *p = strtok_r(copia, ":", &ctx); p && npastas < 8; p = strtok_r(NULL, ":", &ctx))
		snprintf(pastas[npastas++], PATH_MAX, "%s/applications", p);
	for (int i = 0; i < npastas; i++) {
		DIR *d = opendir(pastas[i]);
		struct dirent *e;
		if (d == NULL)
			continue;
		while ((e = readdir(d)) != NULL) {
			size_t n = strlen(e->d_name);
			if (n < 9 || strcmp(e->d_name + n - 8, ".desktop") != 0)
				continue;
			char c[PATH_MAX * 2];
			snprintf(c, sizeof(c), "%s/%s", pastas[i], e->d_name);
			ler_desktop(m, c, &cap);
		}
		closedir(d);
	}
	qsort(m->progs, (size_t)m->nprogs, sizeof(m->progs[0]), por_nome);
}

/* Print: a foto da tela em ~/Imagens (ou ~/Pictures). */
void
janelas_foto(struct moldura *m)
{
	const char *casa = getenv("HOME");
	char pasta[PATH_MAX], nome[32];
	struct stat st;
	time_t t = time(NULL);

	if (casa == NULL)
		return;
	snprintf(pasta, sizeof(pasta), "%s/Imagens", casa);
	if (stat(pasta, &st) != 0) {
		snprintf(pasta, sizeof(pasta), "%s/Pictures", casa);
		if (stat(pasta, &st) != 0)
			snprintf(pasta, sizeof(pasta), "%s", casa);
	}
	strftime(nome, sizeof(nome), "%Y-%m-%d_%H-%M-%S", localtime(&t));
	snprintf(m->foto, sizeof(m->foto), "%s/Captura_%s.png", pasta, nome);
	dano_tudo_telas(m);
	desenho_mudou(m);
}
