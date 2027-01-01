/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * As camadas do lume-moldura (zwlr_layer_shell_v1, versão 4): painéis,
 * docks, papéis de parede e avisos de outros programas.
 *
 * Quatro camadas, de baixo para cima: background e bottom (abaixo das
 * janelas), top (o painel da moldura fica nela, desenhado antes) e
 * overlay. Os menus das janelas e das camadas, as janelas soltas do X11
 * e o menu de programas ficam entre top e overlay; os menus de uma
 * overlay, acima dela; o cursor, por cima de tudo. Uma janela em tela
 * cheia cobre as camadas da tela dela, menos a overlay.
 *
 * O lugar: cada superfície fica na sua tela (a do wl_output, ou a do
 * ponteiro), pela âncora e pelas margens. As que têm zona exclusiva
 * positiva (ancoradas numa borda só, ou numa borda e nas duas vizinhas)
 * reservam a faixa da borda, pela ordem em que foram criadas, depois do
 * painel da moldura (na tela principal); a faixa vai da borda até a zona
 * mais a margem daquela borda. As de zona 0 ficam dentro do que sobra; as
 * de zona -1, na tela inteira. O que sobra é a área útil, que as janelas
 * usam para abrir, maximizar e arrastar (a tela cheia usa a tela toda).
 *
 * O tamanho: o que o cliente pediu; 0 numa direção é a área inteira
 * naquela direção, e só vale ancorado nos dois lados dela. O primeiro
 * commit (sem buffer) recebe o configure; depois do ack, o buffer mapeia;
 * um commit sem buffer desmapeia e volta ao começo.
 *
 * O teclado: none nunca recebe; exclusive em top ou overlay toma o
 * teclado e segura enquanto aparecer (a de cima; empatadas, a mais nova);
 * on_demand (e exclusive em background ou bottom) recebe com um clique,
 * como uma janela, e perde com um clique noutra coisa. Os menus de uma
 * camada herdam a regra dela.
 *
 * A tinta do e-ink vale para as camadas e os menus delas, com a mesma
 * chave das janelas. Com a tela bloqueada, nenhuma aparece nem recebe
 * entrada.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "moldura.h"
#include "wlr-layer-shell-unstable-v1-protocol.h"

#define A_CIMA		ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP
#define A_BAIXO		ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM
#define A_ESQ		ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT
#define A_DIR		ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT

enum { B_CIMA, B_BAIXO, B_ESQ, B_DIR };

static void
recurso_destruir(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	wl_resource_destroy(r);
}

/* --- as contas do lugar ------------------------------------------------------ */

/* A borda da zona exclusiva (-1: a âncora não reserva nada). */
static int
borda_de(uint32_t a)
{
	switch (a) {
	case A_CIMA:
	case A_CIMA | A_ESQ | A_DIR:
		return B_CIMA;
	case A_BAIXO:
	case A_BAIXO | A_ESQ | A_DIR:
		return B_BAIXO;
	case A_ESQ:
	case A_ESQ | A_CIMA | A_BAIXO:
		return B_ESQ;
	case A_DIR:
	case A_DIR | A_CIMA | A_BAIXO:
		return B_DIR;
	default:
		return -1;
	}
}

static bool
reserva(const struct camada *c)
{
	return c->e.zona > 0 && borda_de(c->e.ancora) >= 0;
}

/* A faixa reservada: a zona mais a margem da borda (a zona inclui a
 * margem). */
static int
faixa(const struct camada *c)
{
	switch (borda_de(c->e.ancora)) {
	case B_CIMA: return c->e.zona + c->e.mt;
	case B_BAIXO: return c->e.zona + c->e.mb;
	case B_ESQ: return c->e.zona + c->e.me;
	case B_DIR: return c->e.zona + c->e.md;
	default: return 0;
	}
}

static void
reservar(int a[4], int borda, int n)
{
	if (n < 0)
		n = 0;
	switch (borda) {
	case B_CIMA: a[1] += n; a[3] -= n; break;
	case B_BAIXO: a[3] -= n; break;
	case B_ESQ: a[0] += n; a[2] -= n; break;
	case B_DIR: a[2] -= n; break;
	}
	if (a[2] < 0)
		a[2] = 0;
	if (a[3] < 0)
		a[3] = 0;
}

/* A tela inteira, ou sem o painel da moldura (na principal). */
static void
area_inicial(const struct moldura *m, int t, int a[4], bool util)
{
	const struct tela *x = &m->telas[t];
	a[0] = x->lx;
	a[1] = x->ly;
	a[2] = x->lw;
	a[3] = x->lh;
	if (util && m->r != NULL)
		ruptura_area(m, t, &a[0], &a[1], &a[2], &a[3]);	/* a barra, a doca e os widgets */
	else if (util && t == 0)
		reservar(a, B_CIMA, PAINEL);
}

/* Conta numa zona quem está mapeada (uma que ainda não apareceu não
 * empurra as janelas). */
static bool
conta(const struct camada *c, int t)
{
	return c->tela == t && c->s != NULL && c->mapeada && !c->fechada && reserva(c);
}

void
camadas_area(const struct moldura *m, int t, int *x, int *y, int *w, int *h)
{
	const struct camada *c;
	int a[4];
	if (t < 0 || t >= m->ntelas)
		t = 0;
	area_inicial(m, t, a, true);
	wl_list_for_each(c, &m->camadas, link)
		if (conta(c, t))
			reservar(a, borda_de(c->e.ancora), faixa(c));
	*x = a[0];
	*y = a[1];
	*w = a[2];
	*h = a[3];
}

/* O tamanho (o configure, se mudou) e o lugar de uma camada dentro da
 * área "a". */
static void
posicionar(struct camada *c, const int a[4])
{
	const struct camada_estado *e = &c->e;
	bool l = e->ancora & A_ESQ, r = e->ancora & A_DIR;
	bool t = e->ancora & A_CIMA, b = e->ancora & A_BAIXO;
	int me = l ? e->me : 0, md = r ? e->md : 0, mt = t ? e->mt : 0, mb = b ? e->mb : 0;
	int w = e->w ? (int)e->w : a[2] - me - md;
	int h = e->h ? (int)e->h : a[3] - mt - mb;
	if (w < 1)
		w = 1;
	if (h < 1)
		h = 1;
	if (c->configurou && (w != c->cw || h != c->ch)) {
		c->cw = w;
		c->ch = h;
		c->serial = wl_display_next_serial(c->m->d);
		zwlr_layer_surface_v1_send_configure(c->res, c->serial, (uint32_t)w, (uint32_t)h);
	}
	/* O lugar pelo tamanho de verdade (o cliente pode ter escolhido
	 * menor: fica no meio das âncoras). */
	int sw = c->mapeada && c->s != NULL ? c->s->w : w;
	int sh = c->mapeada && c->s != NULL ? c->s->h : h;
	if (l && r)
		c->x = a[0] + me + (a[2] - me - md - sw) / 2;
	else if (l)
		c->x = a[0] + me;
	else if (r)
		c->x = a[0] + a[2] - md - sw;
	else
		c->x = a[0] + (a[2] - sw) / 2;
	if (t && b)
		c->y = a[1] + mt + (a[3] - mt - mb - sh) / 2;
	else if (t)
		c->y = a[1] + mt;
	else if (b)
		c->y = a[1] + a[3] - mb - sh;
	else
		c->y = a[1] + (a[3] - sh) / 2;
}

void
camadas_arranjar(struct moldura *m, int t)
{
	struct camada *c;
	int util[4], cheia[4];
	if (t < 0 || t >= m->ntelas)
		return;
	area_inicial(m, t, util, true);
	area_inicial(m, t, cheia, false);
	/* As zonas, pela ordem de criação. */
	wl_list_for_each(c, &m->camadas, link) {
		if (c->tela != t || c->s == NULL || c->fechada || !c->configurou || !reserva(c))
			continue;
		posicionar(c, util);
		if (c->mapeada)
			reservar(util, borda_de(c->e.ancora), faixa(c));
	}
	/* As outras: dentro do que sobrou, ou a tela inteira (-1). */
	wl_list_for_each(c, &m->camadas, link) {
		if (c->tela != t || c->s == NULL || c->fechada || !c->configurou || reserva(c))
			continue;
		posicionar(c, c->e.zona < 0 ? cheia : util);
	}
	if (memcmp(util, m->util[t], sizeof(util)) != 0) {
		memcpy(m->util[t], util, sizeof(util));
		janelas_area_mudou(m, t);
	}
	desenho_mudou(m);
}

/* --- quem aparece e quem tem o teclado ----------------------------------------- */

bool
camada_visivel(const struct camada *c)
{
	struct moldura *m;
	if (c == NULL || c->s == NULL || !c->mapeada || c->fechada || !c->s->tem_buffer)
		return false;
	m = c->m;
	if (m->bloqueada || c->tela < 0 || c->tela >= m->ntelas)
		return false;
	/* A tela cheia cobre tudo menos a overlay (bottom e background já
	 * ficam embaixo das janelas). */
	if (c->e.nivel == C_TOPO && janelas_cheia_na_tela(m, c->tela))
		return false;
	return true;
}

struct camada *
camada_de(struct moldura *m, struct sup *s)
{
	(void)m;
	s = sup_raiz(s);
	if (s == NULL)
		return NULL;
	if (s->papel == P_CAMADA)
		return s->camada;
	if (s->papel == P_XDG && s->xdg != NULL && s->xdg->p != NULL)
		return popup_raiz(s->xdg->p)->camada;
	return NULL;
}

int
camadas_popup(struct popup *p)
{
	struct popup *r = popup_raiz(p);
	if (r->orfa)
		return -1;	/* a camada dele acabou */
	if (r->camada == NULL)
		return 0;
	if (!camada_visivel(r->camada))
		return -1;
	return r->camada->e.nivel == C_CIMA ? 1 : 0;
}

struct camada *
camadas_exclusiva(struct moldura *m)
{
	struct camada *c, *r = NULL;
	wl_list_for_each(c, &m->camadas, link)
		if (c->e.teclado == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE &&
		    c->e.nivel >= C_TOPO && camada_visivel(c) && (r == NULL || c->e.nivel >= r->e.nivel))
			r = c;
	return r;
}

bool
camadas_teclado_aceita(struct moldura *m, struct sup *s)
{
	struct camada *ex = camadas_exclusiva(m), *c = camada_de(m, s);
	if (ex != NULL && c != ex)
		return false;
	return c == NULL || c->e.teclado != ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE;
}

void
camadas_clique(struct moldura *m, struct sup *s)
{
	struct camada *c = s != NULL ? camada_de(m, s) : NULL;
	struct camada *antes = m->camada_foco;
	if (m->bloqueada)
		return;
	if (c == NULL)
		m->camada_foco = NULL;	/* uma janela, o painel, a área de trabalho */
	else if (c->e.teclado == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND ||
	    (c->e.teclado == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE &&
	    c->e.nivel < C_TOPO))
		m->camada_foco = c;
	if (m->camada_foco != antes)
		assento_teclado_foco(m, NULL);
}

int
camadas_contar(const struct moldura *m)
{
	const struct camada *c;
	int n = 0;
	wl_list_for_each(c, &m->camadas, link)
		n += c->s != NULL && c->mapeada && !c->fechada;
	return n;
}

void
camadas_telas(struct moldura *m)
{
	struct camada *c;
	struct popup *p;
	wl_list_for_each(c, &m->camadas, link)
		if (camada_visivel(c))
			telas_sup(m, c->s, c->tela);
	wl_list_for_each(p, &m->popups, link) {
		c = popup_raiz(p)->camada;
		if (p->mapeado && p->xs != NULL && p->xs->s != NULL && camada_visivel(c))
			telas_sup(m, p->xs->s, c->tela);
	}
}

/* Os menus de uma camada que some fecham. */
static void
fechar_menus(struct camada *c, bool largar)
{
	struct popup *p;
	wl_list_for_each_reverse(p, &c->m->popups, link) {
		struct popup *r = popup_raiz(p);
		if (r->camada != c)
			continue;
		if (p->res != NULL)
			xdg_popup_send_popup_done(p->res);
		if (largar && r == p) {
			p->camada = NULL;
			p->orfa = true;
		}
	}
}

/* Mudou o que aparece: o teclado, o ponteiro e o lugar das outras. */
static void
revisar(struct camada *c)
{
	struct moldura *m = c->m;
	camadas_arranjar(m, c->tela);
	assento_teclado_foco(m, NULL);
	assento_ponteiro_revisar(m);
}

static void
desmapear(struct camada *c)
{
	struct moldura *m = c->m;
	c->mapeada = false;
	/* Volta ao estado logo depois do get_layer_surface: o próximo commit
	 * sem buffer pede o configure de novo. */
	c->configurou = false;
	c->confirmou = false;
	fechar_menus(c, false);
	if (m->camada_foco == c)
		m->camada_foco = NULL;
	revisar(c);
}

void
camadas_tela_nova(struct moldura *m, int t)
{
	area_inicial(m, t, m->util[t], true);
}

void
camadas_tela_saiu(struct moldura *m, int t)
{
	struct camada *c;
	wl_list_for_each(c, &m->camadas, link) {
		if (c->tela > t) {
			c->tela--;
			continue;
		}
		if (c->tela != t)
			continue;
		/* A tela dela saiu: closed, e nada mais vale (o programa destrói
		 * e pede outra, se quiser). */
		c->tela = -1;
		if (!c->fechada && c->res != NULL) {
			c->fechada = true;
			c->mapeada = false;
			fechar_menus(c, false);
			zwlr_layer_surface_v1_send_closed(c->res);
		}
		if (m->camada_foco == c)
			m->camada_foco = NULL;
	}
	/* A área útil de cada tela: a da que saiu some, as outras descem. */
	memmove(&m->util[t], &m->util[t + 1], sizeof(m->util[0]) * (size_t)(MAX_TELAS - t - 1));
	memset(&m->util[MAX_TELAS - 1], 0, sizeof(m->util[0]));
}

/* --- zwlr_layer_surface_v1 ------------------------------------------------------- */

static struct camada *
camada_res(struct wl_resource *r)
{
	return wl_resource_get_user_data(r);
}

static void
c_tamanho(struct wl_client *k, struct wl_resource *r, uint32_t w, uint32_t h)
{
	struct camada *c = camada_res(r);
	(void)k;
	if (w > 100000 || h > 100000) {
		wl_resource_post_error(r, ZWLR_LAYER_SURFACE_V1_ERROR_INVALID_SIZE, "%ux%u", w, h);
		return;
	}
	c->p.w = w;
	c->p.h = h;
}

static void
c_ancora(struct wl_client *k, struct wl_resource *r, uint32_t a)
{
	(void)k;
	if (a > (A_CIMA | A_BAIXO | A_ESQ | A_DIR)) {
		wl_resource_post_error(r, ZWLR_LAYER_SURFACE_V1_ERROR_INVALID_ANCHOR, "âncora %u", a);
		return;
	}
	camada_res(r)->p.ancora = a;
}

static void
c_zona(struct wl_client *k, struct wl_resource *r, int32_t z)
{
	(void)k;
	camada_res(r)->p.zona = z < -1 ? -1 : z;
}

static void
c_margem(struct wl_client *k, struct wl_resource *r, int32_t t, int32_t d, int32_t b, int32_t e)
{
	struct camada *c = camada_res(r);
	(void)k;
	c->p.mt = t;
	c->p.md = d;
	c->p.mb = b;
	c->p.me = e;
}

static void
c_teclado(struct wl_client *k, struct wl_resource *r, uint32_t t)
{
	(void)k;
	if (t > ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND ||
	    (t == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND &&
	    wl_resource_get_version(r) < 4)) {
		wl_resource_post_error(r, ZWLR_LAYER_SURFACE_V1_ERROR_INVALID_KEYBOARD_INTERACTIVITY,
		    "teclado %u", t);
		return;
	}
	camada_res(r)->p.teclado = t;
}

static void
c_menu(struct wl_client *k, struct wl_resource *r, struct wl_resource *rp)
{
	struct camada *c = camada_res(r);
	struct popup *p = wl_resource_get_user_data(rp);
	(void)k;
	/* O menu foi criado sem pai e ainda não fez o commit inicial. */
	if (p == NULL || p->xs == NULL || p->pai != NULL || p->camada != NULL || p->xs->configurou) {
		wl_resource_post_error(r, ZWLR_LAYER_SURFACE_V1_ERROR_INVALID_SURFACE_STATE,
		    "get_popup: o menu já tem pai ou já foi configurado");
		return;
	}
	p->camada = c;
	popup_novo_pai(p);
}

static void
c_ack(struct wl_client *k, struct wl_resource *r, uint32_t serial)
{
	(void)k;
	(void)serial;
	camada_res(r)->confirmou = true;
}

static void
c_nivel(struct wl_client *k, struct wl_resource *r, uint32_t n)
{
	(void)k;
	if (n > C_CIMA) {
		wl_resource_post_error(r, ZWLR_LAYER_SHELL_V1_ERROR_INVALID_LAYER, "camada %u", n);
		return;
	}
	camada_res(r)->p.nivel = n;
}

static const struct zwlr_layer_surface_v1_interface c_impl = {
	.set_size = c_tamanho,
	.set_anchor = c_ancora,
	.set_exclusive_zone = c_zona,
	.set_margin = c_margem,
	.set_keyboard_interactivity = c_teclado,
	.get_popup = c_menu,
	.ack_configure = c_ack,
	.destroy = recurso_destruir,
	.set_layer = c_nivel,
};

void
camadas_commit(struct sup *s)
{
	struct camada *c = s->camada;
	if (c == NULL || c->fechada)
		return;
	/* O pedido vira o que vale; 0 numa direção só com as duas âncoras
	 * dela. */
	if (c->p.w == 0 && (c->p.ancora & (A_ESQ | A_DIR)) != (A_ESQ | A_DIR)) {
		wl_resource_post_error(c->res, ZWLR_LAYER_SURFACE_V1_ERROR_INVALID_SIZE,
		    "largura 0 sem a âncora à esquerda e à direita");
		return;
	}
	if (c->p.h == 0 && (c->p.ancora & (A_CIMA | A_BAIXO)) != (A_CIMA | A_BAIXO)) {
		wl_resource_post_error(c->res, ZWLR_LAYER_SURFACE_V1_ERROR_INVALID_SIZE,
		    "altura 0 sem a âncora em cima e embaixo");
		return;
	}
	bool teclado = c->e.teclado != c->p.teclado || c->e.nivel != c->p.nivel;
	c->e = c->p;
	if (!c->configurou) {
		/* O commit inicial: sem buffer; a resposta é o configure. */
		if (s->tem_buffer) {
			wl_resource_post_error(c->res, ZWLR_LAYER_SURFACE_V1_ERROR_INVALID_SURFACE_STATE,
			    "buffer antes do primeiro configure");
			return;
		}
		c->configurou = true;
		c->cw = c->ch = -1;
		camadas_arranjar(c->m, c->tela);
		return;
	}
	if (s->tem_buffer && !c->mapeada) {
		if (!c->confirmou) {
			wl_resource_post_error(c->res, ZWLR_LAYER_SURFACE_V1_ERROR_INVALID_SURFACE_STATE,
			    "buffer antes do ack_configure");
			return;
		}
		c->mapeada = true;
		telas_sup(c->m, s, c->tela);
		revisar(c);
		return;
	}
	if (!s->tem_buffer && c->mapeada) {
		desmapear(c);
		return;
	}
	if (teclado)
		revisar(c);
	else
		camadas_arranjar(c->m, c->tela);
}

void
camadas_sup_morreu(struct sup *s)
{
	struct camada *c = s->camada;
	if (c == NULL)
		return;
	/* Antes do assento: o foco não pode voltar para ela. */
	c->s = NULL;
	c->mapeada = false;
	s->camada = NULL;
	if (c->m->camada_foco == c)
		c->m->camada_foco = NULL;
	fechar_menus(c, false);
	camadas_arranjar(c->m, c->tela);
}

static void
c_morreu(struct wl_resource *r)
{
	struct camada *c = camada_res(r);
	struct moldura *m = c->m;
	bool via = c->mapeada && c->s != NULL;
	if (c->s != NULL)
		c->s->camada = NULL;	/* o papel fica */
	c->s = NULL;
	c->mapeada = false;
	fechar_menus(c, true);
	if (m->camada_foco == c)
		m->camada_foco = NULL;
	wl_list_remove(&c->link);
	int t = c->tela;
	free(c);
	camadas_arranjar(m, t);
	if (via) {
		assento_teclado_foco(m, NULL);
		assento_ponteiro_revisar(m);
	}
}

/* --- zwlr_layer_shell_v1 ----------------------------------------------------------- */

static void
casca_camada(struct wl_client *k, struct wl_resource *r, uint32_t id, struct wl_resource *rs,
    struct wl_resource *saida, uint32_t nivel, const char *nome)
{
	struct moldura *m = wl_resource_get_user_data(r);
	struct sup *s = sup_de(rs);

	if (nivel > C_CIMA) {
		wl_resource_post_error(r, ZWLR_LAYER_SHELL_V1_ERROR_INVALID_LAYER, "camada %u", nivel);
		return;
	}
	if (s->papel != P_NENHUM) {
		wl_resource_post_error(r, ZWLR_LAYER_SHELL_V1_ERROR_ROLE, "a superfície já tem papel");
		return;
	}
	if (s->tem_buffer || s->p_anexou) {
		wl_resource_post_error(r, ZWLR_LAYER_SHELL_V1_ERROR_ALREADY_CONSTRUCTED,
		    "a superfície já tem buffer");
		return;
	}
	struct camada *c = calloc(1, sizeof(*c));
	if (c == NULL) {
		wl_client_post_no_memory(k);
		return;
	}
	c->res = wl_resource_create(k, &zwlr_layer_surface_v1_interface, wl_resource_get_version(r), id);
	if (c->res == NULL) {
		free(c);
		wl_client_post_no_memory(k);
		return;
	}
	c->m = m;
	c->s = s;
	/* Sem tela: a do ponteiro. */
	struct tela *t = saida != NULL ? wl_resource_get_user_data(saida) : NULL;
	c->tela = t != NULL ? t->indice : telas_em(m, m->px, m->py);
	snprintf(c->nome, sizeof(c->nome), "%s", nome);
	c->p.nivel = nivel;
	c->e = c->p;
	c->cw = c->ch = -1;
	s->papel = P_CAMADA;
	s->camada = c;
	wl_list_insert(m->camadas.prev, &c->link);
	wl_resource_set_implementation(c->res, &c_impl, c, c_morreu);
	/* Em que tela ela está, já antes do primeiro buffer (a escala). */
	telas_sup(m, s, c->tela);
}

static const struct zwlr_layer_shell_v1_interface casca_impl = {
	.get_layer_surface = casca_camada,
	.destroy = recurso_destruir,
};

static void
casca_ligar(struct wl_client *k, void *dados, uint32_t versao, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(k, &zwlr_layer_shell_v1_interface, (int)versao, id);
	if (r == NULL) {
		wl_client_post_no_memory(k);
		return;
	}
	wl_resource_set_implementation(r, &casca_impl, dados, NULL);
}

bool
camadas_iniciar(struct moldura *m)
{
	wl_list_init(&m->camadas);
	for (int t = 0; t < m->ntelas; t++)
		area_inicial(m, t, m->util[t], true);
	return wl_global_create(m->d, &zwlr_layer_shell_v1_interface, 4, m, casca_ligar) != NULL;
}
