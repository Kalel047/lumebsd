/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * As formas do cursor do lume-moldura: o wp_cursor_shape_manager_v1
 * (versão 2) e qual imagem o cursor mostra.
 *
 *   - get_pointer: um wp_cursor_shape_device_v1 por wl_pointer; quando o
 *     wl_pointer some, o objeto fica inerte. A moldura não tem mesa
 *     digitalizadora: get_tablet_tool_v2 cria um objeto inerte (nenhum
 *     cliente consegue um zwp_tablet_tool_v2 daqui).
 *   - set_shape: uma forma fora do enum (as da versão 2 só num objeto da
 *     versão 2) é o erro invalid_shape. Só vale com o serial do último
 *     enter do ponteiro e com o ponteiro numa superfície do cliente (com a
 *     tela bloqueada, só o programa de bloqueio tem o ponteiro); senão é
 *     ignorado, como o XML diz. A forma toma o lugar do cursor de
 *     superfície (wl_pointer.set_cursor), e um set_cursor depois toma o
 *     lugar da forma.
 *   - Cada forma vira os nomes do tema: o do CSS que o XML usa (default,
 *     text, pointer, e-resize, nwse-resize...) e, se o tema não tem, os
 *     nomes antigos dos temas do X (left_ptr, xterm, hand2, right_side,
 *     bd_double_arrow...). Sem nenhum, a seta da moldura.
 *   - A moldura também usa o tema para os cursores dela, quando ele
 *     existe: a seta comum (default), as de redimensionar nas bordas das
 *     janelas e a mão nos itens do painel (janelas_forma).
 *   - A animação: um cursor de vários quadros troca pela ordem, com o
 *     atraso de cada um (um temporizador do laço), só enquanto está à
 *     mostra (a tela acesa, neste terminal); para sozinha nos outros
 *     casos e volta na revisão seguinte.
 *
 * O desenho (desenho_cursor_imagem) e o plano da placa (cursor.c)
 * perguntam aqui (formas_revisar) qual imagem vale.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "moldura.h"
#include "xcursor-contas.h"
#include "cursor-shape-v1-protocol.h"

/* O XML cita o zwp_tablet_tool_v2 (get_tablet_tool_v2), que a moldura não
 * tem: só o nome da interface, para o código gerado ligar. */
const struct wl_interface zwp_tablet_tool_v2_interface = {
	"zwp_tablet_tool_v2", 1, 0, NULL, 0, NULL,
};

#define FORMA_MAX_V1	WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_ZOOM_OUT
#define FORMA_MAX	WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_ALL_RESIZE

/* Os nomes de cada forma no tema, pela ordem de procura. */
static const char *const nomes[FORMA_MAX + 1][4] = {
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT] = { "default", "left_ptr", "arrow" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_CONTEXT_MENU] = { "context-menu", "left_ptr" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_HELP] = { "help", "question_arrow", "whats_this" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER] = { "pointer", "hand2", "hand1", "pointing_hand" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_PROGRESS] = { "progress", "left_ptr_watch", "half-busy" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_WAIT] = { "wait", "watch" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_CELL] = { "cell", "plus" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_CROSSHAIR] = { "crosshair", "cross", "tcross" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT] = { "text", "xterm", "ibeam" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_VERTICAL_TEXT] = { "vertical-text", "xterm" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_ALIAS] = { "alias", "dnd-link", "link" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_COPY] = { "copy", "dnd-copy" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_MOVE] = { "move", "dnd-move", "fleur" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NO_DROP] = { "no-drop", "dnd-none", "circle" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NOT_ALLOWED] = { "not-allowed", "crossed_circle", "forbidden" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_GRAB] = { "grab", "openhand", "hand1" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_GRABBING] = { "grabbing", "closedhand", "fleur" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_E_RESIZE] = { "e-resize", "right_side" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_N_RESIZE] = { "n-resize", "top_side" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NE_RESIZE] = { "ne-resize", "top_right_corner" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NW_RESIZE] = { "nw-resize", "top_left_corner" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_S_RESIZE] = { "s-resize", "bottom_side" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_SE_RESIZE] = { "se-resize", "bottom_right_corner" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_SW_RESIZE] = { "sw-resize", "bottom_left_corner" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_W_RESIZE] = { "w-resize", "left_side" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE] = { "ew-resize", "sb_h_double_arrow", "h_double_arrow" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NS_RESIZE] = { "ns-resize", "sb_v_double_arrow", "v_double_arrow" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NESW_RESIZE] = { "nesw-resize", "fd_double_arrow", "size_bdiag" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NWSE_RESIZE] = { "nwse-resize", "bd_double_arrow", "size_fdiag" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_COL_RESIZE] = { "col-resize", "sb_h_double_arrow", "split_h" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_ROW_RESIZE] = { "row-resize", "sb_v_double_arrow", "split_v" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_ALL_SCROLL] = { "all-scroll", "fleur" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_ZOOM_IN] = { "zoom-in" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_ZOOM_OUT] = { "zoom-out" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DND_ASK] = { "dnd-ask", "copy", "dnd-copy" },
	[WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_ALL_RESIZE] = { "all-resize", "fleur", "move" },
};

/* Um wp_cursor_shape_device_v1. */
struct aparelho {
	struct wl_resource *res;
	struct moldura *m;
	struct wl_resource *ponteiro;	/* NULL: inerte */
	struct wl_listener ponteiro_morreu;
};

/* --- qual imagem ------------------------------------------------------------ */

/* O atraso de um quadro, dentro do razoável (0 ou absurdo de um tema
 * estragado não vira um laço sem pausa nem um cursor parado). */
static int
atraso_de(const struct xcursor_quadro *q)
{
	uint32_t a = q->atraso;
	if (a < 20)
		a = a == 0 ? 50 : 20;
	if (a > 10000)
		a = 10000;
	return (int)a;
}

/* A imagem do tema mudou (outra, ou outro quadro). */
static void
nova_imagem(struct moldura *m)
{
	if (++m->ct_serie == 0)
		m->ct_serie = 1;
	m->cap_cursor_ger++;	/* a sessão do cursor da captura copia de novo */
}

static void
animar(struct moldura *m)
{
	bool precisa = m->ct != NULL && m->ct->n > 1 && m->vt_ativa && !m->apagada &&
	    m->ct_tempo != NULL;
	if (!precisa) {
		if (m->ct_animando && m->ct_tempo != NULL)
			wl_event_source_timer_update(m->ct_tempo, 0);
		m->ct_animando = false;
		return;
	}
	if (!m->ct_animando) {
		wl_event_source_timer_update(m->ct_tempo, atraso_de(&m->ct->q[m->ct_quadro]));
		m->ct_animando = true;
	}
}

static int
passo(void *dados)
{
	struct moldura *m = dados;
	m->ct_animando = false;
	/* Só à mostra: apagada ou noutro terminal, para (e volta na próxima
	 * revisão). */
	if (m->ct == NULL || m->ct->n < 2 || !m->vt_ativa || m->apagada)
		return 0;
	m->ct_quadro = (m->ct_quadro + 1) % m->ct->n;
	nova_imagem(m);
	if (cursor_em_hardware(m))
		cursor_atualizar(m);	/* o quadro novo no plano */
	else
		desenho_agendar(m);	/* pintado: um quadro */
	animar(m);
	return 0;
}

/* As imagens de uma forma no tema (e o nome achado), ou NULL. */
static const struct xcursor_img *
achar_forma(struct moldura *m, int forma, const char **nome)
{
	if (m->temas == NULL || xcursor_tema(m) == NULL || forma < 1 || forma > FORMA_MAX)
		return NULL;
	int pedido = (int)lroundf((float)xcursor_tamanho(m) * (m->escala > 0 ? m->escala : 1));
	for (int i = 0; i < 4 && nomes[forma][i] != NULL; i++) {
		const struct xcursor_img *img = xcursor_achar(m, nomes[forma][i], pedido);
		if (img != NULL && img->n > 0) {
			*nome = nomes[forma][i];
			return img;
		}
	}
	return NULL;
}

enum cursor_img
formas_revisar(struct moldura *m)
{
	enum cursor_img ci;
	int forma;
	const char *nome = NULL;

	/* O mesmo critério de antes das formas (o cliente manda enquanto o
	 * ponteiro está nele e pediu algo; senão, o da moldura). */
	if (!m->cursor_nosso && m->cursor_forma > 0) {
		forma = m->cursor_forma;
	} else if (!m->cursor_nosso && m->cursor != NULL) {
		ci = m->cursor->tem_buffer && m->cursor->tex ? CI_CLIENTE : CI_NENHUMA;
		goto sem_tema;
	} else if (!m->cursor_nosso && m->cursor_escondido) {
		ci = CI_NENHUMA;
		goto sem_tema;
	} else {
		forma = m->forma_nossa > 0 ? m->forma_nossa : WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
	}
	const struct xcursor_img *img = achar_forma(m, forma, &nome);
	if (img == NULL) {
		ci = CI_SETA;
		goto sem_tema;
	}
	if (img != m->ct) {
		m->ct = img;
		m->ct_nome = nome;
		m->ct_quadro = 0;
		m->ct_escala = (float)img->nominal / (float)xcursor_tamanho(m);
		if (m->ct_escala <= 0)
			m->ct_escala = 1;
		if (m->ct_animando)
			wl_event_source_timer_update(m->ct_tempo, 0);
		m->ct_animando = false;
		nova_imagem(m);
	}
	animar(m);
	return CI_TEMA;

sem_tema:
	if (m->ct != NULL) {
		m->ct = NULL;
		m->ct_nome = NULL;
		nova_imagem(m);
	}
	animar(m);
	return ci;
}

const struct xcursor_quadro *
formas_quadro(const struct moldura *m)
{
	return m->ct != NULL && m->ct_quadro < m->ct->n ? &m->ct->q[m->ct_quadro] : NULL;
}

const char *
formas_estado(struct moldura *m)
{
	switch (formas_revisar(m)) {
	case CI_TEMA:
		return m->ct_nome;
	case CI_CLIENTE:
		return "superficie";
	case CI_SETA:
		return "seta";
	case CI_NENHUMA:
		break;
	}
	return "nenhum";
}

void
formas_enter(struct moldura *m, struct wl_client *c, uint32_t serial)
{
	m->enter_cliente = c;
	m->enter_serial = serial;
}

/* --- o protocolo ------------------------------------------------------------ */

static void
recurso_destruir(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	wl_resource_destroy(r);
}

static void
aparelho_soltar(struct aparelho *a)
{
	if (a->ponteiro != NULL) {
		wl_list_remove(&a->ponteiro_morreu.link);
		a->ponteiro = NULL;
	}
}

static void
ponteiro_morreu(struct wl_listener *l, void *dados)
{
	struct aparelho *a = wl_container_of(l, a, ponteiro_morreu);
	(void)dados;
	aparelho_soltar(a);	/* inerte */
}

static void
aparelho_forma(struct wl_client *c, struct wl_resource *r, uint32_t ser, uint32_t forma)
{
	struct aparelho *a = wl_resource_get_user_data(r);
	struct moldura *m = a->m;
	uint32_t max = wl_resource_get_version(r) >= 2 ? FORMA_MAX : FORMA_MAX_V1;
	if (forma < 1 || forma > max) {
		wl_resource_post_error(r, WP_CURSOR_SHAPE_DEVICE_V1_ERROR_INVALID_SHAPE,
		    "a forma %u não existe", forma);
		return;
	}
	/* Inerte, outro serial, ou o ponteiro não está no cliente: ignora. */
	if (a->ponteiro == NULL || m->foco_p == NULL ||
	    wl_resource_get_client(m->foco_p->res) != c || m->enter_cliente != c ||
	    ser != m->enter_serial || !bloqueio_aceita(m, m->foco_p))
		return;
	m->cursor = NULL;	/* a forma toma o lugar da superfície */
	m->cursor_forma = (int)forma;
	m->cursor_nosso = false;
	m->cursor_escondido = false;
	cursor_atualizar(m);
	if (!cursor_em_hardware(m))
		desenho_mudou(m);
}

static const struct wp_cursor_shape_device_v1_interface aparelho_impl = {
	.destroy = recurso_destruir,
	.set_shape = aparelho_forma,
};

static void
aparelho_morreu(struct wl_resource *r)
{
	struct aparelho *a = wl_resource_get_user_data(r);
	aparelho_soltar(a);
	free(a);
}

static void
criar_aparelho(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *p)
{
	struct moldura *m = wl_resource_get_user_data(r);
	struct aparelho *a = calloc(1, sizeof(*a));
	if (a == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	a->m = m;
	a->res = wl_resource_create(c, &wp_cursor_shape_device_v1_interface,
	    wl_resource_get_version(r), id);
	if (a->res == NULL) {
		free(a);
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(a->res, &aparelho_impl, a, aparelho_morreu);
	if (p != NULL) {
		a->ponteiro = p;
		a->ponteiro_morreu.notify = ponteiro_morreu;
		wl_resource_add_destroy_listener(p, &a->ponteiro_morreu);
	}
}

static void
gerente_ponteiro(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *p)
{
	criar_aparelho(c, r, id, p);
}

static void
gerente_mesa(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *t)
{
	(void)t;
	criar_aparelho(c, r, id, NULL);	/* sem mesa: inerte */
}

static const struct wp_cursor_shape_manager_v1_interface gerente_impl = {
	.destroy = recurso_destruir,
	.get_pointer = gerente_ponteiro,
	.get_tablet_tool_v2 = gerente_mesa,
};

static void
gerente_ligar(struct wl_client *c, void *dados, uint32_t versao, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(c, &wp_cursor_shape_manager_v1_interface,
	    (int)versao, id);
	if (r == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(r, &gerente_impl, dados, NULL);
}

bool
formas_iniciar(struct moldura *m)
{
	m->ct_tempo = wl_event_loop_add_timer(m->laco, passo, m);
	return wl_global_create(m->d, &wp_cursor_shape_manager_v1_interface, 2, m,
	    gerente_ligar) != NULL;
}

void
formas_fechar(struct moldura *m)
{
	if (m->ct_tempo != NULL)
		wl_event_source_remove(m->ct_tempo);
	m->ct_tempo = NULL;
	m->ct_animando = false;
	m->ct = NULL;
}
