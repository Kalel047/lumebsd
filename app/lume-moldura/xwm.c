/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * O Xwayland e o gerente de janelas X do lume-moldura.
 *
 * Os programas que só falam X11 abrem pelo Xwayland, um servidor X que é
 * cliente Wayland da moldura. Cada janela X de cima ganha uma wl_surface do
 * Xwayland; a ligação entre as duas vem numa mensagem do X (WL_SURFACE_ID,
 * com o id da superfície no cliente Xwayland). Daí em diante a janela X é
 * uma janela da moldura como as outras: barra, abas, foco, mover,
 * maximizar, Alt+F4 (WM_DELETE_WINDOW). As janelas soltas (override-
 * redirect: os menus e as dicas) e as de tipo menu ficam no lugar que o
 * app disse, por cima de tudo, sem moldura.
 *
 * O gerente fala com o X pelo xcb, num socket próprio (-wm), e o Xwayland
 * fala Wayland por outro (WAYLAND_SOCKET). Ele escolhe o número do display
 * e o escreve no -displayfd; então a sessão ganha DISPLAY=:N.
 *
 * Ainda não: a área de transferência entre o X e o Wayland, e arrastar e
 * soltar entre os dois mundos.
 */
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <xcb/composite.h>
#include <xcb/xcb.h>

#include "moldura.h"

enum {
	A_WL_SURFACE_ID,
	A_WM_PROTOCOLS,
	A_WM_DELETE_WINDOW,
	A_WM_TAKE_FOCUS,
	A_WM_STATE,
	A_WM_CHANGE_STATE,
	A_WM_NORMAL_HINTS,
	A_WM_S0,
	A_UTF8_STRING,
	A_NET_WM_NAME,
	A_NET_WM_STATE,
	A_NET_WM_STATE_FULLSCREEN,
	A_NET_WM_STATE_MAXIMIZED_VERT,
	A_NET_WM_STATE_MAXIMIZED_HORZ,
	A_NET_WM_STATE_FOCUSED,
	A_NET_WM_STATE_HIDDEN,
	A_NET_WM_WINDOW_TYPE,
	A_NET_WM_WINDOW_TYPE_MENU,
	A_NET_WM_WINDOW_TYPE_DROPDOWN_MENU,
	A_NET_WM_WINDOW_TYPE_POPUP_MENU,
	A_NET_WM_WINDOW_TYPE_TOOLTIP,
	A_NET_WM_WINDOW_TYPE_COMBO,
	A_NET_WM_WINDOW_TYPE_DND,
	A_NET_WM_WINDOW_TYPE_NOTIFICATION,
	A_NET_ACTIVE_WINDOW,
	A_NET_SUPPORTED,
	A_NET_SUPPORTING_WM_CHECK,
	A_NET_WM_MOVERESIZE,
	A_NET_CLIENT_LIST,
	A_NET_WM_CM_S0,
	A_MOTIF_WM_HINTS,
	N_ATOMOS
};

static const char *NOMES[N_ATOMOS] = {
	"WL_SURFACE_ID", "WM_PROTOCOLS", "WM_DELETE_WINDOW", "WM_TAKE_FOCUS",
	"WM_STATE", "WM_CHANGE_STATE", "WM_NORMAL_HINTS", "WM_S0", "UTF8_STRING",
	"_NET_WM_NAME", "_NET_WM_STATE", "_NET_WM_STATE_FULLSCREEN",
	"_NET_WM_STATE_MAXIMIZED_VERT", "_NET_WM_STATE_MAXIMIZED_HORZ",
	"_NET_WM_STATE_FOCUSED", "_NET_WM_STATE_HIDDEN", "_NET_WM_WINDOW_TYPE",
	"_NET_WM_WINDOW_TYPE_MENU", "_NET_WM_WINDOW_TYPE_DROPDOWN_MENU",
	"_NET_WM_WINDOW_TYPE_POPUP_MENU", "_NET_WM_WINDOW_TYPE_TOOLTIP",
	"_NET_WM_WINDOW_TYPE_COMBO", "_NET_WM_WINDOW_TYPE_DND",
	"_NET_WM_WINDOW_TYPE_NOTIFICATION", "_NET_ACTIVE_WINDOW", "_NET_SUPPORTED",
	"_NET_SUPPORTING_WM_CHECK", "_NET_WM_MOVERESIZE", "_NET_CLIENT_LIST",
	"_NET_WM_CM_S0", "_MOTIF_WM_HINTS",
};

struct xwm {
	struct moldura *m;
	pid_t pid;
	int fd_wm;			/* o nosso lado do -wm */
	int fd_display;			/* o -displayfd */
	struct wl_client *cliente;	/* o Xwayland, como cliente Wayland */
	struct wl_listener cliente_saiu;
	struct wl_event_source *f_display, *f_x;
	xcb_connection_t *x;
	xcb_window_t raiz, nossa;
	xcb_atom_t a[N_ATOMOS];
	char display[16];
	bool pronto;
};

/* --- as janelas ------------------------------------------------------------ */

static struct xjan *
achar(struct moldura *m, xcb_window_t id)
{
	struct xjan *x;
	wl_list_for_each(x, &m->xjans, link)
		if (x->id == id)
			return x;
	return NULL;
}

static void
lista_clientes(struct xwm *w)
{
	struct xjan *x;
	xcb_window_t ids[256];
	int n = 0;
	wl_list_for_each(x, &w->m->xjans, link)
		if (x->j != NULL && n < 256)
			ids[n++] = x->id;
	xcb_change_property(w->x, XCB_PROP_MODE_REPLACE, w->raiz, w->a[A_NET_CLIENT_LIST],
	    XCB_ATOM_WINDOW, 32, (uint32_t)n, ids);
}

static void
estado_wm(struct xwm *w, struct xjan *x, uint32_t estado)
{
	uint32_t v[2] = { estado, XCB_WINDOW_NONE };
	xcb_change_property(w->x, XCB_PROP_MODE_REPLACE, x->id, w->a[A_WM_STATE],
	    w->a[A_WM_STATE], 32, 2, v);
}

/* Lê uma propriedade inteira (até 64 KiB). */
static xcb_get_property_reply_t *
propriedade(struct xwm *w, xcb_window_t id, xcb_atom_t a)
{
	xcb_get_property_cookie_t c = xcb_get_property(w->x, 0, id, a, XCB_ATOM_ANY, 0, 16384);
	return xcb_get_property_reply(w->x, c, NULL);
}

static void
ler_titulo(struct xwm *w, struct xjan *x)
{
	xcb_get_property_reply_t *r = propriedade(w, x->id, w->a[A_NET_WM_NAME]);
	int n;
	if (r == NULL || (n = xcb_get_property_value_length(r)) <= 0) {
		free(r);
		r = propriedade(w, x->id, XCB_ATOM_WM_NAME);
		if (r == NULL)
			return;
		/* WM_NAME é latin-1: para UTF-8 */
		n = xcb_get_property_value_length(r);
		const unsigned char *v = xcb_get_property_value(r);
		size_t k = 0;
		for (int i = 0; i < n && k + 3 < sizeof(x->titulo); i++) {
			if (v[i] < 0x80) {
				x->titulo[k++] = (char)v[i];
			} else {
				x->titulo[k++] = (char)(0xc0 | (v[i] >> 6));
				x->titulo[k++] = (char)(0x80 | (v[i] & 0x3f));
			}
		}
		x->titulo[k] = '\0';
		free(r);
		return;
	}
	if ((size_t)n >= sizeof(x->titulo))
		n = sizeof(x->titulo) - 1;
	memcpy(x->titulo, xcb_get_property_value(r), (size_t)n);
	x->titulo[n] = '\0';
	free(r);
}

static void
ler_classe(struct xwm *w, struct xjan *x)
{
	xcb_get_property_reply_t *r = propriedade(w, x->id, XCB_ATOM_WM_CLASS);
	if (r == NULL)
		return;
	int n = xcb_get_property_value_length(r);
	const char *v = xcb_get_property_value(r);
	/* "instância\0Classe\0": a classe, em minúsculas (como o app_id) */
	int i = 0;
	while (i < n && v[i])
		i++;
	i++;
	const char *c = i < n ? v + i : v;
	int k = 0;
	for (; c + k < v + n && c[k] && k < (int)sizeof(x->classe) - 1; k++)
		x->classe[k] = (char)tolower((unsigned char)c[k]);
	x->classe[k] = '\0';
	free(r);
}

static void
ler_protocolos(struct xwm *w, struct xjan *x)
{
	xcb_get_property_reply_t *r = propriedade(w, x->id, w->a[A_WM_PROTOCOLS]);
	x->deletar = x->tomar_foco = false;
	if (r == NULL)
		return;
	xcb_atom_t *v = xcb_get_property_value(r);
	int n = xcb_get_property_value_length(r) / 4;
	for (int i = 0; i < n; i++) {
		if (v[i] == w->a[A_WM_DELETE_WINDOW])
			x->deletar = true;
		if (v[i] == w->a[A_WM_TAKE_FOCUS])
			x->tomar_foco = true;
	}
	free(r);
}

static void
ler_tipo(struct xwm *w, struct xjan *x, bool or)
{
	xcb_get_property_reply_t *r = propriedade(w, x->id, w->a[A_NET_WM_WINDOW_TYPE]);
	x->solta = or;
	if (r == NULL)
		return;
	xcb_atom_t *v = xcb_get_property_value(r);
	int n = xcb_get_property_value_length(r) / 4;
	for (int i = 0; i < n; i++)
		for (int k = A_NET_WM_WINDOW_TYPE_MENU; k <= A_NET_WM_WINDOW_TYPE_NOTIFICATION; k++)
			if (v[i] == w->a[k])
				x->solta = true;
	free(r);
}

static void
ler_dicas(struct xwm *w, struct xjan *x)
{
	xcb_get_property_reply_t *r = propriedade(w, x->id, w->a[A_WM_NORMAL_HINTS]);
	x->min_w = x->min_h = x->max_w = x->max_h = 0;
	if (r != NULL && xcb_get_property_value_length(r) >= 9 * 4) {
		/* flags, x, y, w, h, min_w, min_h, max_w, max_h, ... */
		uint32_t *v = xcb_get_property_value(r);
		if (v[0] & 16) {	/* PMinSize */
			x->min_w = (int)v[5];
			x->min_h = (int)v[6];
		}
		if (v[0] & 32) {	/* PMaxSize */
			x->max_w = (int)v[7];
			x->max_h = (int)v[8];
		}
	}
	free(r);
	r = propriedade(w, x->id, w->a[A_MOTIF_WM_HINTS]);
	x->sem_moldura = false;
	if (r != NULL && xcb_get_property_value_length(r) >= 3 * 4) {
		uint32_t *v = xcb_get_property_value(r);
		if ((v[0] & 2) && v[2] == 0)	/* MWM_HINTS_DECORATIONS, nenhuma */
			x->sem_moldura = true;
	}
	free(r);
}

static void
ler_transiente(struct xwm *w, struct xjan *x)
{
	xcb_get_property_reply_t *r = propriedade(w, x->id, XCB_ATOM_WM_TRANSIENT_FOR);
	x->transiente = 0;
	if (r != NULL && xcb_get_property_value_length(r) >= 4)
		x->transiente = *(xcb_window_t *)xcb_get_property_value(r);
	free(r);
}

/* Passa o que se leu do X para a janela da moldura. */
static void
atualizar_janela(struct xjan *x)
{
	struct janela *j = x->j;
	if (j == NULL)
		return;
	if (strcmp(j->titulo, x->titulo) != 0) {
		snprintf(j->titulo, sizeof(j->titulo), "%s", x->titulo);
		j->barra_suja = true;
		x->m->painel_sujo = true;
	}
	if (strcmp(j->app, x->classe) != 0) {
		snprintf(j->app, sizeof(j->app), "%s", x->classe);
		janelas_tinta_de(x->m, j);
	}
	j->ssd = !x->sem_moldura;
	j->min_w = x->min_w;
	j->min_h = x->min_h;
	j->max_w = x->max_w;
	j->max_h = x->max_h;
	struct xjan *pai = x->transiente ? achar(x->m, x->transiente) : NULL;
	j->pai = pai ? pai->j : NULL;
	desenho_mudou(x->m);
}

static void
ler_tudo(struct xwm *w, struct xjan *x, bool or)
{
	ler_titulo(w, x);
	ler_classe(w, x);
	ler_protocolos(w, x);
	ler_tipo(w, x, or);
	ler_dicas(w, x);
	ler_transiente(w, x);
}

/* A janela X aparece quando tem as duas coisas: foi mapeada e a superfície
 * dela tem um buffer. */
static void
tentar_mapear(struct xwm *w, struct xjan *x)
{
	struct moldura *m = w->m;
	if (!x->mapeada_x || x->s == NULL || !x->s->tem_buffer)
		return;
	if (x->solta) {
		desenho_mudou(m);
		return;
	}
	if (x->j == NULL) {
		x->j = janela_nova(m);
		if (x->j == NULL)
			return;
		x->j->xw = x;
		x->j->ssd = true;
		lista_clientes(w);
	}
	atualizar_janela(x);
	if (!x->j->mapeada) {
		x->j->mapeada = true;
		janelas_mapeou(m, x->j);
	}
	xcb_flush(w->x);
}

static void
desmapear(struct xwm *w, struct xjan *x)
{
	x->mapeada_x = false;
	if (x->j != NULL) {
		struct janela *j = x->j;
		x->j = NULL;
		j->xw = NULL;
		janela_remover(j);
		lista_clientes(w);
	}
	desenho_mudou(w->m);
}

static void
ligar_sup(struct xwm *w, struct xjan *x, struct sup *s)
{
	if (x->s != NULL && x->s != s)
		x->s->xw = NULL;
	x->s = s;
	x->sup_id = 0;
	s->papel = P_XWAYLAND;
	s->xw = x;
	tentar_mapear(w, x);
}

/* --- os eventos do X -------------------------------------------------------- */

static void
ev_criou(struct xwm *w, xcb_create_notify_event_t *e)
{
	if (e->window == w->nossa || achar(w->m, e->window) != NULL)
		return;
	struct xjan *x = calloc(1, sizeof(*x));
	if (x == NULL)
		return;
	x->id = e->window;
	x->m = w->m;
	x->x = e->x;
	x->y = e->y;
	x->w = e->width;
	x->h = e->height;
	x->solta = e->override_redirect;
	wl_list_insert(w->m->xjans.prev, &x->link);
	uint32_t mascara = XCB_EVENT_MASK_PROPERTY_CHANGE | XCB_EVENT_MASK_FOCUS_CHANGE;
	xcb_change_window_attributes(w->x, x->id, XCB_CW_EVENT_MASK, &mascara);
}

static void
ev_destruiu(struct xwm *w, xcb_destroy_notify_event_t *e)
{
	struct xjan *x = achar(w->m, e->window);
	if (x == NULL)
		return;
	desmapear(w, x);
	if (x->s != NULL)
		x->s->xw = NULL;
	wl_list_remove(&x->link);
	free(x);
}

static void
ev_pediu_mapa(struct xwm *w, xcb_map_request_event_t *e)
{
	struct xjan *x = achar(w->m, e->window);
	if (x == NULL)
		return;
	ler_tudo(w, x, false);
	estado_wm(w, x, 1);	/* NormalState */
	xcb_map_window(w->x, x->id);
}

static void
ev_mapeou(struct xwm *w, xcb_map_notify_event_t *e)
{
	struct xjan *x = achar(w->m, e->window);
	if (x == NULL)
		return;
	if (e->override_redirect)
		ler_tudo(w, x, true);
	x->mapeada_x = true;
	tentar_mapear(w, x);
}

static void
ev_desmapeou(struct xwm *w, xcb_unmap_notify_event_t *e)
{
	struct xjan *x = achar(w->m, e->window);
	if (x == NULL)
		return;
	if (!x->solta)
		estado_wm(w, x, 0);	/* WithdrawnState */
	desmapear(w, x);
}

static void
ev_pediu_config(struct xwm *w, xcb_configure_request_event_t *e)
{
	struct xjan *x = achar(w->m, e->window);
	uint32_t v[5];
	uint16_t mascara = 0;
	int i = 0;

	if (x != NULL && x->j != NULL && x->j->mapeada) {
		/* Uma janela da moldura: o tamanho pode mudar (se não estiver
		 * maximizada); o lugar é nosso. */
		struct janela *j = x->j;
		if (!j->max && !j->cheia && (e->value_mask &
		    (XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT))) {
			j->w = e->value_mask & XCB_CONFIG_WINDOW_WIDTH ? e->width : x->w;
			j->h = e->value_mask & XCB_CONFIG_WINDOW_HEIGHT ? e->height : x->h;
		}
		xwm_configurar(j);
		return;
	}
	if (e->value_mask & XCB_CONFIG_WINDOW_X) {
		mascara |= XCB_CONFIG_WINDOW_X;
		v[i++] = (uint32_t)e->x;
	}
	if (e->value_mask & XCB_CONFIG_WINDOW_Y) {
		mascara |= XCB_CONFIG_WINDOW_Y;
		v[i++] = (uint32_t)e->y;
	}
	if (e->value_mask & XCB_CONFIG_WINDOW_WIDTH) {
		mascara |= XCB_CONFIG_WINDOW_WIDTH;
		v[i++] = e->width;
	}
	if (e->value_mask & XCB_CONFIG_WINDOW_HEIGHT) {
		mascara |= XCB_CONFIG_WINDOW_HEIGHT;
		v[i++] = e->height;
	}
	if (mascara)
		xcb_configure_window(w->x, e->window, mascara, v);
}

static void
ev_configurou(struct xwm *w, xcb_configure_notify_event_t *e)
{
	struct xjan *x = achar(w->m, e->window);
	if (x == NULL)
		return;
	x->x = e->x;
	x->y = e->y;
	x->w = e->width;
	x->h = e->height;
	if (x->solta)
		desenho_mudou(w->m);
}

static void
ev_propriedade(struct xwm *w, xcb_property_notify_event_t *e)
{
	struct xjan *x = achar(w->m, e->window);
	if (x == NULL)
		return;
	if (e->atom == XCB_ATOM_WM_NAME || e->atom == w->a[A_NET_WM_NAME])
		ler_titulo(w, x);
	else if (e->atom == XCB_ATOM_WM_CLASS)
		ler_classe(w, x);
	else if (e->atom == w->a[A_WM_PROTOCOLS])
		ler_protocolos(w, x);
	else if (e->atom == w->a[A_WM_NORMAL_HINTS] || e->atom == w->a[A_MOTIF_WM_HINTS])
		ler_dicas(w, x);
	else if (e->atom == XCB_ATOM_WM_TRANSIENT_FOR)
		ler_transiente(w, x);
	else
		return;
	atualizar_janela(x);
}

static void
estado_net(struct xwm *w, struct xjan *x, uint32_t acao, xcb_atom_t a)
{
	struct janela *j = x->j;
	if (j == NULL || a == XCB_ATOM_NONE)
		return;
	bool agora;
	if (a == w->a[A_NET_WM_STATE_FULLSCREEN])
		agora = j->cheia;
	else if (a == w->a[A_NET_WM_STATE_MAXIMIZED_VERT] || a == w->a[A_NET_WM_STATE_MAXIMIZED_HORZ])
		agora = j->max;
	else if (a == w->a[A_NET_WM_STATE_HIDDEN])
		agora = j->minimizada;
	else
		return;
	bool quer = acao == 1 ? true : acao == 0 ? false : !agora;
	if (quer == agora)
		return;
	if (a == w->a[A_NET_WM_STATE_FULLSCREEN])
		janelas_tela_cheia(w->m, j, quer);
	else if (a == w->a[A_NET_WM_STATE_HIDDEN])
		quer ? janelas_minimizar(w->m, j) : janelas_ativar(w->m, j);
	else
		janelas_maximizar(w->m, j, quer);
}

static void
ev_mensagem(struct xwm *w, xcb_client_message_event_t *e)
{
	struct xjan *x = achar(w->m, e->window);
	uint32_t *d = e->data.data32;

	if (e->type == w->a[A_WL_SURFACE_ID]) {
		if (x == NULL)
			return;
		struct wl_resource *r = wl_client_get_object(w->cliente, d[0]);
		if (r != NULL)
			ligar_sup(w, x, sup_de(r));
		else
			x->sup_id = d[0];	/* a superfície ainda vem */
	} else if (x == NULL) {
		return;
	} else if (e->type == w->a[A_NET_WM_STATE]) {
		estado_net(w, x, d[0], d[1]);
		estado_net(w, x, d[0], d[2]);
	} else if (e->type == w->a[A_NET_WM_MOVERESIZE] && x->j != NULL) {
		/* Os apps que desenham a própria barra pedem para mover. */
		static const uint32_t bordas[] = {
			XDG_TOPLEVEL_RESIZE_EDGE_TOP_LEFT, XDG_TOPLEVEL_RESIZE_EDGE_TOP,
			XDG_TOPLEVEL_RESIZE_EDGE_TOP_RIGHT, XDG_TOPLEVEL_RESIZE_EDGE_RIGHT,
			XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT, XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM,
			XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_LEFT, XDG_TOPLEVEL_RESIZE_EDGE_LEFT,
		};
		if (d[2] == 8)
			janelas_mover_inicio(w->m, x->j);
		else if (d[2] < 8)
			janelas_redim_inicio(w->m, x->j, bordas[d[2]]);
	} else if (e->type == w->a[A_NET_ACTIVE_WINDOW] && x->j != NULL) {
		janelas_ativar(w->m, x->j);
	} else if (e->type == w->a[A_WM_CHANGE_STATE] && d[0] == 3 && x->j != NULL) {
		janelas_minimizar(w->m, x->j);	/* IconicState */
	}
}

static int
eventos_x(int fd, uint32_t mascara, void *dados)
{
	struct xwm *w = dados;
	xcb_generic_event_t *e;
	(void)fd;

	if (mascara & (WL_EVENT_HANGUP | WL_EVENT_ERROR)) {
		fprintf(stderr, "lume-moldura: o Xwayland saiu\n");
		wl_event_source_remove(w->f_x);
		w->f_x = NULL;
		w->pronto = false;
		return 0;
	}
	while ((e = xcb_poll_for_event(w->x)) != NULL) {
		switch (e->response_type & ~0x80) {
		case XCB_CREATE_NOTIFY:
			ev_criou(w, (void *)e);
			break;
		case XCB_DESTROY_NOTIFY:
			ev_destruiu(w, (void *)e);
			break;
		case XCB_MAP_REQUEST:
			ev_pediu_mapa(w, (void *)e);
			break;
		case XCB_MAP_NOTIFY:
			ev_mapeou(w, (void *)e);
			break;
		case XCB_UNMAP_NOTIFY:
			ev_desmapeou(w, (void *)e);
			break;
		case XCB_CONFIGURE_REQUEST:
			ev_pediu_config(w, (void *)e);
			break;
		case XCB_CONFIGURE_NOTIFY:
			ev_configurou(w, (void *)e);
			break;
		case XCB_PROPERTY_NOTIFY:
			ev_propriedade(w, (void *)e);
			break;
		case XCB_CLIENT_MESSAGE:
			ev_mensagem(w, (void *)e);
			break;
		default:
			break;
		}
		free(e);
	}
	xcb_flush(w->x);
	return 0;
}

/* --- começar: o gerente de janelas ----------------------------------------- */

static bool
comecar_wm(struct xwm *w)
{
	w->x = xcb_connect_to_fd(w->fd_wm, NULL);
	if (xcb_connection_has_error(w->x)) {
		fprintf(stderr, "lume-moldura: o gerente de janelas X não conectou\n");
		return false;
	}
	xcb_intern_atom_cookie_t c[N_ATOMOS];
	for (int i = 0; i < N_ATOMOS; i++)
		c[i] = xcb_intern_atom(w->x, 0, (uint16_t)strlen(NOMES[i]), NOMES[i]);
	for (int i = 0; i < N_ATOMOS; i++) {
		xcb_intern_atom_reply_t *r = xcb_intern_atom_reply(w->x, c[i], NULL);
		w->a[i] = r ? r->atom : XCB_ATOM_NONE;
		free(r);
	}
	xcb_screen_t *tela = xcb_setup_roots_iterator(xcb_get_setup(w->x)).data;
	w->raiz = tela->root;
	uint32_t mascara = XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY |
	    XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_PROPERTY_CHANGE;
	xcb_void_cookie_t ok = xcb_change_window_attributes_checked(w->x, w->raiz,
	    XCB_CW_EVENT_MASK, &mascara);
	xcb_generic_error_t *erro = xcb_request_check(w->x, ok);
	if (erro != NULL) {
		fprintf(stderr, "lume-moldura: outro gerente de janelas no X\n");
		free(erro);
		return false;
	}
	xcb_composite_redirect_subwindows(w->x, w->raiz, XCB_COMPOSITE_REDIRECT_MANUAL);

	/* A janela que diz quem é o gerente (EWMH) e as seleções. */
	w->nossa = xcb_generate_id(w->x);
	xcb_create_window(w->x, XCB_COPY_FROM_PARENT, w->nossa, w->raiz, 0, 0, 1, 1, 0,
	    XCB_WINDOW_CLASS_INPUT_OUTPUT, XCB_COPY_FROM_PARENT, 0, NULL);
	xcb_change_property(w->x, XCB_PROP_MODE_REPLACE, w->nossa, w->a[A_NET_WM_NAME],
	    w->a[A_UTF8_STRING], 8, 12, "lume-moldura");
	xcb_change_property(w->x, XCB_PROP_MODE_REPLACE, w->raiz, w->a[A_NET_SUPPORTING_WM_CHECK],
	    XCB_ATOM_WINDOW, 32, 1, &w->nossa);
	xcb_change_property(w->x, XCB_PROP_MODE_REPLACE, w->nossa, w->a[A_NET_SUPPORTING_WM_CHECK],
	    XCB_ATOM_WINDOW, 32, 1, &w->nossa);
	xcb_set_selection_owner(w->x, w->nossa, w->a[A_WM_S0], XCB_CURRENT_TIME);
	xcb_set_selection_owner(w->x, w->nossa, w->a[A_NET_WM_CM_S0], XCB_CURRENT_TIME);
	xcb_atom_t suportados[] = {
		w->a[A_NET_WM_NAME], w->a[A_NET_WM_STATE], w->a[A_NET_WM_STATE_FULLSCREEN],
		w->a[A_NET_WM_STATE_MAXIMIZED_VERT], w->a[A_NET_WM_STATE_MAXIMIZED_HORZ],
		w->a[A_NET_WM_STATE_HIDDEN], w->a[A_NET_WM_STATE_FOCUSED],
		w->a[A_NET_ACTIVE_WINDOW], w->a[A_NET_WM_MOVERESIZE], w->a[A_NET_CLIENT_LIST],
		w->a[A_NET_SUPPORTING_WM_CHECK], w->a[A_NET_WM_WINDOW_TYPE],
	};
	xcb_change_property(w->x, XCB_PROP_MODE_REPLACE, w->raiz, w->a[A_NET_SUPPORTED],
	    XCB_ATOM_ATOM, 32, sizeof(suportados) / sizeof(suportados[0]), suportados);
	xcb_flush(w->x);
	w->f_x = wl_event_loop_add_fd(w->m->laco, xcb_get_file_descriptor(w->x),
	    WL_EVENT_READABLE, eventos_x, w);
	w->pronto = true;
	return true;
}

/* O Xwayland escreveu o número do display: está pronto. */
static int
display_pronto(int fd, uint32_t mascara, void *dados)
{
	struct xwm *w = dados;
	char buf[16];
	ssize_t n = read(fd, buf, sizeof(buf) - 1);
	(void)mascara;

	wl_event_source_remove(w->f_display);
	w->f_display = NULL;
	close(w->fd_display);
	w->fd_display = -1;
	if (n <= 0) {
		fprintf(stderr, "lume-moldura: o Xwayland não abriu (os programas do X11 não "
		    "vão abrir)\n");
		return 0;
	}
	buf[n] = '\0';
	buf[strcspn(buf, "\n")] = '\0';
	snprintf(w->display, sizeof(w->display), ":%s", buf);
	if (comecar_wm(w)) {
		setenv("DISPLAY", w->display, 1);
		printf("lume-moldura: Xwayland no display %s\n", w->display);
		fflush(stdout);
	}
	return 0;
}

static void
xwayland_saiu(struct wl_listener *l, void *dados)
{
	struct xwm *w = wl_container_of(l, w, cliente_saiu);
	(void)dados;
	w->cliente = NULL;
	w->pronto = false;
	unsetenv("DISPLAY");
}

bool
xwm_iniciar(struct moldura *m)
{
	int wl[2], wm[2], dsp[2];
	struct xwm *w = calloc(1, sizeof(*w));

	if (w == NULL)
		return false;
	w->m = m;
	if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, wl) != 0 ||
	    socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, wm) != 0 ||
	    pipe2(dsp, O_CLOEXEC) != 0) {
		free(w);
		return false;
	}
	w->pid = fork();
	if (w->pid < 0) {
		free(w);
		return false;
	}
	if (w->pid == 0) {
		char s_wl[16], s_wm[16], s_dsp[16];
		/* O filho herda os três descritores (sem o CLOEXEC). */
		int fds[3] = { wl[1], wm[1], dsp[1] };
		for (int i = 0; i < 3; i++)
			fcntl(fds[i], F_SETFD, 0);
		snprintf(s_wl, sizeof(s_wl), "%d", wl[1]);
		snprintf(s_wm, sizeof(s_wm), "%d", wm[1]);
		snprintf(s_dsp, sizeof(s_dsp), "%d", dsp[1]);
		setenv("WAYLAND_SOCKET", s_wl, 1);
		unsetenv("DISPLAY");
		sigset_t tudo;
		sigemptyset(&tudo);
		sigprocmask(SIG_SETMASK, &tudo, NULL);
		/* O Xwayland fala muito (os avisos do xkbcomp): só com
		 * LUME_MOLDURA_DEPURAR. */
		int nulo = open("/dev/null", O_RDWR);
		if (nulo >= 0) {
			dup2(nulo, 0);
			if (getenv("LUME_MOLDURA_DEPURAR") == NULL)
				dup2(nulo, 2);
		}
		execlp("Xwayland", "Xwayland", "-rootless", "-displayfd", s_dsp, "-wm", s_wm,
		    "-nolisten", "tcp", (char *)NULL);
		_exit(127);
	}
	close(wl[1]);
	close(wm[1]);
	close(dsp[1]);
	w->fd_wm = wm[0];
	w->fd_display = dsp[0];
	w->cliente = wl_client_create(m->d, wl[0]);
	if (w->cliente == NULL) {
		close(wl[0]);
		free(w);
		return false;
	}
	w->cliente_saiu.notify = xwayland_saiu;
	wl_client_add_destroy_listener(w->cliente, &w->cliente_saiu);
	w->f_display = wl_event_loop_add_fd(m->laco, w->fd_display, WL_EVENT_READABLE,
	    display_pronto, w);
	m->xwm = w;
	return true;
}

void
xwm_fechar(struct moldura *m)
{
	struct xwm *w = m->xwm;
	if (w == NULL)
		return;
	if (w->x != NULL)
		xcb_disconnect(w->x);
	if (w->pid > 0)
		kill(w->pid, SIGTERM);
}

const char *
xwm_display(struct moldura *m)
{
	return m->xwm != NULL && m->xwm->pronto ? m->xwm->display : NULL;
}

/* --- o que o resto da moldura chama ----------------------------------------- */

void
xwm_sup_nova(struct moldura *m, struct sup *s)
{
	struct xwm *w = m->xwm;
	struct xjan *x;
	if (w == NULL || w->cliente == NULL || wl_resource_get_client(s->res) != w->cliente)
		return;
	uint32_t id = wl_resource_get_id(s->res);
	wl_list_for_each(x, &m->xjans, link)
		if (x->sup_id == id) {
			ligar_sup(w, x, s);
			xcb_flush(w->x);
			return;
		}
}

void
xwm_sup_morreu(struct moldura *m, struct sup *s)
{
	struct xjan *x = s->xw;
	(void)m;
	if (x != NULL && x->s == s)
		x->s = NULL;
	s->xw = NULL;
}

void
xwm_commit(struct moldura *m, struct sup *s)
{
	if (m->xwm != NULL && s->xw != NULL)
		tentar_mapear(m->xwm, s->xw);
}

void
xwm_configurar(struct janela *j)
{
	struct xwm *w = j->m->xwm;
	struct xjan *x = j->xw;
	if (w == NULL || x == NULL || w->x == NULL)
		return;
	uint32_t v[4] = { (uint32_t)j->x, (uint32_t)j->y,
	    (uint32_t)(j->w > 0 ? j->w : x->w), (uint32_t)(j->h > 0 ? j->h : x->h) };
	xcb_configure_window(w->x, x->id, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y |
	    XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT, v);
	xcb_atom_t est[4];
	uint32_t n = 0;
	if (j->cheia)
		est[n++] = w->a[A_NET_WM_STATE_FULLSCREEN];
	if (j->max) {
		est[n++] = w->a[A_NET_WM_STATE_MAXIMIZED_VERT];
		est[n++] = w->a[A_NET_WM_STATE_MAXIMIZED_HORZ];
	}
	if (j->m->ativa == j)
		est[n++] = w->a[A_NET_WM_STATE_FOCUSED];
	xcb_change_property(w->x, XCB_PROP_MODE_REPLACE, x->id, w->a[A_NET_WM_STATE],
	    XCB_ATOM_ATOM, 32, n, est);
	xcb_flush(w->x);
}

void
xwm_mover(struct janela *j)
{
	struct xwm *w = j->m->xwm;
	if (w == NULL || j->xw == NULL || w->x == NULL)
		return;
	uint32_t v[2] = { (uint32_t)j->x, (uint32_t)j->y };
	xcb_configure_window(w->x, j->xw->id, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, v);
	xcb_flush(w->x);
}

void
xwm_foco(struct moldura *m, struct janela *j)
{
	struct xwm *w = m->xwm;
	if (w == NULL || w->x == NULL || !w->pronto)
		return;
	xcb_window_t id = j != NULL && j->xw != NULL ? j->xw->id : XCB_WINDOW_NONE;
	xcb_change_property(w->x, XCB_PROP_MODE_REPLACE, w->raiz, w->a[A_NET_ACTIVE_WINDOW],
	    XCB_ATOM_WINDOW, 32, 1, &id);
	if (id != XCB_WINDOW_NONE) {
		struct xjan *x = j->xw;
		uint32_t acima = XCB_STACK_MODE_ABOVE;
		xcb_configure_window(w->x, id, XCB_CONFIG_WINDOW_STACK_MODE, &acima);
		xcb_set_input_focus(w->x, XCB_INPUT_FOCUS_POINTER_ROOT, id, XCB_CURRENT_TIME);
		if (x->tomar_foco) {
			xcb_client_message_event_t e = { 0 };
			e.response_type = XCB_CLIENT_MESSAGE;
			e.format = 32;
			e.window = id;
			e.type = w->a[A_WM_PROTOCOLS];
			e.data.data32[0] = w->a[A_WM_TAKE_FOCUS];
			e.data.data32[1] = XCB_CURRENT_TIME;
			xcb_send_event(w->x, 0, id, XCB_EVENT_MASK_NO_EVENT, (const char *)&e);
		}
	} else {
		xcb_set_input_focus(w->x, XCB_INPUT_FOCUS_POINTER_ROOT, XCB_NONE, XCB_CURRENT_TIME);
	}
	/* O estado (_NET_WM_STATE_FOCUSED) de cada janela X. */
	struct xjan *x;
	wl_list_for_each(x, &m->xjans, link)
		if (x->j != NULL)
			xwm_configurar(x->j);
	xcb_flush(w->x);
}

void
xwm_pedir_fechar(struct janela *j)
{
	struct xwm *w = j->m->xwm;
	struct xjan *x = j->xw;
	if (w == NULL || x == NULL || w->x == NULL)
		return;
	if (x->deletar) {
		xcb_client_message_event_t e = { 0 };
		e.response_type = XCB_CLIENT_MESSAGE;
		e.format = 32;
		e.window = x->id;
		e.type = w->a[A_WM_PROTOCOLS];
		e.data.data32[0] = w->a[A_WM_DELETE_WINDOW];
		e.data.data32[1] = XCB_CURRENT_TIME;
		xcb_send_event(w->x, 0, x->id, XCB_EVENT_MASK_NO_EVENT, (const char *)&e);
	} else {
		xcb_kill_client(w->x, x->id);
	}
	xcb_flush(w->x);
}
