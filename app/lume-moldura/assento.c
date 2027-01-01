/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * O assento (wl_seat) do lume-moldura: o teclado e o ponteiro dos
 * clientes, a área de transferência (wl_data_device), a entrada pela
 * libinput e o serviço "assento" do vigia, que entrega a placa de vídeo, o
 * teclado e o mouse a quem não é root.
 */
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/un.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <libinput.h>
#include <xf86drm.h>

#include "moldura.h"

static void
recurso_destruir(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	wl_resource_destroy(r);
}

static void
tirar_da_lista(struct wl_resource *r)
{
	wl_list_remove(wl_resource_get_link(r));
}

static uint32_t
serial(struct moldura *m)
{
	return wl_display_next_serial(m->d);
}

/* --- o mapa do teclado ---------------------------------------------------- */

static int
arquivo_anonimo(size_t tam)
{
	int fd;
#ifdef SHM_ANON
	fd = shm_open(SHM_ANON, O_RDWR | O_CLOEXEC, 0600);
#else
	char nome[] = "/tmp/lume-moldura-XXXXXX";
	fd = mkostemp(nome, O_CLOEXEC);
	if (fd >= 0)
		unlink(nome);
#endif
	if (fd >= 0 && ftruncate(fd, (off_t)tam) != 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static bool
teclado_mapa(struct moldura *m)
{
	struct xkb_rule_names nomes = {
		.layout = m->teclado[0] ? m->teclado : NULL,
		.variant = m->variante[0] ? m->variante : NULL,
	};
	m->xkb = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	if (m->xkb == NULL)
		return false;
	m->mapa = xkb_keymap_new_from_names(m->xkb, &nomes, XKB_KEYMAP_COMPILE_NO_FLAGS);
	if (m->mapa == NULL) {
		fprintf(stderr, "lume-moldura: teclado '%s' não encontrado; usando o padrão\n",
		    m->teclado);
		m->mapa = xkb_keymap_new_from_names(m->xkb, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
	}
	if (m->mapa == NULL)
		return false;
	m->est = xkb_state_new(m->mapa);
	char *texto = xkb_keymap_get_as_string(m->mapa, XKB_KEYMAP_FORMAT_TEXT_V1);
	if (texto == NULL)
		return false;
	m->mapa_tam = (uint32_t)strlen(texto) + 1;
	m->mapa_fd = arquivo_anonimo(m->mapa_tam);
	if (m->mapa_fd < 0) {
		free(texto);
		return false;
	}
	void *p = mmap(NULL, m->mapa_tam, PROT_READ | PROT_WRITE, MAP_SHARED, m->mapa_fd, 0);
	if (p == MAP_FAILED) {
		free(texto);
		return false;
	}
	memcpy(p, texto, m->mapa_tam);
	munmap(p, m->mapa_tam);
	free(texto);
	return true;
}

/* --- wl_keyboard ---------------------------------------------------------- */

static const struct wl_keyboard_interface teclado_impl = {
	.release = recurso_destruir,
};

static void
mandar_selecao(struct moldura *m, struct wl_client *c);

static void
teclado_entrar(struct moldura *m, struct wl_resource *k, struct sup *s)
{
	struct wl_array teclas;
	wl_array_init(&teclas);
	for (int i = 0; i < m->nteclas; i++) {
		uint32_t *t = wl_array_add(&teclas, sizeof(*t));
		if (t)
			*t = m->teclas[i];
	}
	wl_keyboard_send_enter(k, serial(m), s->res, &teclas);
	wl_array_release(&teclas);
	wl_keyboard_send_modifiers(k, serial(m), m->mods[0], m->mods[1], m->mods[2], m->mods[3]);
}

/* A superfície que deve ter o teclado: com a tela bloqueada, a de bloqueio;
 * senão, o menu de cima que pegou o teclado (grab), ou a janela ativa. */
static struct sup *
foco_padrao(struct moldura *m)
{
	struct popup *p;
	if (m->bloqueada)
		return bloqueio_foco(m);
	/* Uma camada com o teclado exclusive segura (só os menus dela). */
	struct camada *ex = camadas_exclusiva(m);
	wl_list_for_each_reverse(p, &m->popups, link)
		if (p->grab && p->mapeado && p->xs != NULL && p->xs->s != NULL &&
		    camadas_popup(p) >= 0 && camadas_teclado_aceita(m, p->xs->s))
			return p->xs->s;
	if (ex != NULL)
		return ex->s;
	/* A camada on_demand que a pessoa clicou. */
	if (m->camada_foco != NULL && camada_visivel(m->camada_foco) &&
	    camadas_teclado_aceita(m, m->camada_foco->s))
		return m->camada_foco->s;
	if (m->ativa != NULL && janela_sup(m->ativa) != NULL && janelas_visivel(m->ativa))
		return janela_sup(m->ativa);
	return NULL;
}

void
assento_teclado_foco(struct moldura *m, struct sup *s)
{
	struct wl_resource *k;

	/* Com a tela bloqueada, ninguém além das superfícies de bloqueio. */
	if (s != NULL && (!bloqueio_aceita(m, s) || !camadas_teclado_aceita(m, s)))
		s = NULL;
	if (s == NULL)
		s = foco_padrao(m);
	if (s == m->foco_t)
		return;
	if (m->foco_t != NULL) {
		struct wl_client *c = wl_resource_get_client(m->foco_t->res);
		wl_resource_for_each(k, &m->teclados)
			if (wl_resource_get_client(k) == c)
				wl_keyboard_send_leave(k, serial(m), m->foco_t->res);
	}
	m->foco_t = s;
	if (s != NULL) {
		struct wl_client *c = wl_resource_get_client(s->res);
		wl_resource_for_each(k, &m->teclados)
			if (wl_resource_get_client(k) == c)
				teclado_entrar(m, k, s);
		mandar_selecao(m, c);
	}
}

static void
seat_teclado(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
	struct moldura *m = wl_resource_get_user_data(r);
	struct wl_resource *k = wl_resource_create(c, &wl_keyboard_interface,
	    wl_resource_get_version(r), id);
	if (k == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(k, &teclado_impl, m, tirar_da_lista);
	wl_list_insert(&m->teclados, wl_resource_get_link(k));
	wl_keyboard_send_keymap(k, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, m->mapa_fd, m->mapa_tam);
	if (wl_resource_get_version(k) >= WL_KEYBOARD_REPEAT_INFO_SINCE_VERSION)
		wl_keyboard_send_repeat_info(k, 30, 500);
	if (m->foco_t != NULL && wl_resource_get_client(m->foco_t->res) == c)
		teclado_entrar(m, k, m->foco_t);
}

/* --- wl_pointer ----------------------------------------------------------- */

static void
ponteiro_cursor(struct wl_client *c, struct wl_resource *r, uint32_t ser,
    struct wl_resource *rs, int32_t hx, int32_t hy)
{
	struct moldura *m = wl_resource_get_user_data(r);
	struct sup *s = sup_de(rs);
	(void)ser;
	if (m->foco_p == NULL || wl_resource_get_client(m->foco_p->res) != c)
		return;
	if (s != NULL) {
		if (s->papel != P_NENHUM && s->papel != P_CURSOR) {
			wl_resource_post_error(r, WL_POINTER_ERROR_ROLE, "a superfície já tem papel");
			return;
		}
		s->papel = P_CURSOR;
		s->cursor_hx = hx;
		s->cursor_hy = hy;
	}
	m->cursor = s;
	m->cursor_escondido = s == NULL;
	m->cursor_nosso = false;
	m->cursor_forma = 0;	/* a superfície toma o lugar da forma */
	/* Com o cursor por hardware, a imagem nova vai no plano; o quadro só
	 * se ela for pintada. */
	cursor_atualizar(m);
	if (!cursor_em_hardware(m))
		desenho_mudou(m);
}

static const struct wl_pointer_interface ponteiro_impl = {
	.set_cursor = ponteiro_cursor,
	.release = recurso_destruir,
};

static void
seat_ponteiro(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
	struct moldura *m = wl_resource_get_user_data(r);
	struct wl_resource *p = wl_resource_create(c, &wl_pointer_interface,
	    wl_resource_get_version(r), id);
	if (p == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(p, &ponteiro_impl, m, tirar_da_lista);
	wl_list_insert(&m->ponteiros, wl_resource_get_link(p));
}

static void
seat_toque(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
	(void)c; (void)r; (void)id;
}

static const struct wl_seat_interface seat_impl = {
	.get_pointer = seat_ponteiro,
	.get_keyboard = seat_teclado,
	.get_touch = seat_toque,
	.release = recurso_destruir,
};

static void
seat_ligar(struct wl_client *c, void *dados, uint32_t versao, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(c, &wl_seat_interface, versao, id);
	if (r == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(r, &seat_impl, dados, NULL);
	wl_seat_send_capabilities(r, WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);
	if (versao >= WL_SEAT_NAME_SINCE_VERSION)
		wl_seat_send_name(r, "seat0");
}

static void
ponteiro_quadro(struct wl_resource *p)
{
	if (wl_resource_get_version(p) >= WL_POINTER_FRAME_SINCE_VERSION)
		wl_pointer_send_frame(p);
}

static void
ponteiro_foco(struct moldura *m, struct sup *s, double ox, double oy, uint32_t ms)
{
	struct wl_resource *p;

	(void)ms;
	if (s != NULL && !bloqueio_aceita(m, s))
		s = NULL;
	if (s != m->foco_p) {
		if (m->foco_p != NULL) {
			struct wl_client *c = wl_resource_get_client(m->foco_p->res);
			wl_resource_for_each(p, &m->ponteiros)
				if (wl_resource_get_client(p) == c) {
					wl_pointer_send_leave(p, serial(m), m->foco_p->res);
					ponteiro_quadro(p);
				}
		}
		m->foco_p = s;
		if (s != NULL) {
			/* Um serial só para o enter em todos os wl_pointer do
			 * cliente: é ele que o set_shape confere (formas.c). */
			struct wl_client *c = wl_resource_get_client(s->res);
			uint32_t ser = serial(m);
			formas_enter(m, c, ser);
			wl_resource_for_each(p, &m->ponteiros)
				if (wl_resource_get_client(p) == c) {
					wl_pointer_send_enter(p, ser, s->res,
					    wl_fixed_from_double(m->px - ox),
					    wl_fixed_from_double(m->py - oy));
					ponteiro_quadro(p);
				}
		} else {
			formas_enter(m, NULL, 0);
			if (!m->cursor_nosso) {
				m->cursor = NULL;
				m->cursor_escondido = false;
				m->cursor_nosso = true;
				m->cursor_forma = 0;
			}
		}
	}
	m->fx = ox;
	m->fy = oy;
}

/* O ponteiro andou: arrastar, o foco, o enter, o leave e o motion. */
static void
ponteiro_andou(struct moldura *m, double x, double y, uint32_t ms)
{
	struct wl_resource *p;
	double ox = 0, oy = 0;
	struct sup *s;

	if (m->inter == I_MOVER || m->inter == I_REDIM) {
		janelas_arrastar(m);
		return;
	}
	if (assento_arrasto_mover(m, ms))
		return;
	/* Com um botão apertado sobre um cliente, ele continua com o ponteiro
	 * (o "grab" implícito: arrastar uma seleção para fora da janela). */
	if (m->inter == I_CLIENTE && m->foco_p != NULL && bloqueio_aceita(m, m->foco_p)) {
		s = m->foco_p;
		ox = m->fx;
		oy = m->fy;
	} else {
		s = janelas_sup_em(m, x, y, &ox, &oy);
		ponteiro_foco(m, s, ox, oy, ms);
	}
	if (s == NULL)
		return;
	struct wl_client *c = wl_resource_get_client(s->res);
	wl_resource_for_each(p, &m->ponteiros)
		if (wl_resource_get_client(p) == c) {
			wl_pointer_send_motion(p, ms, wl_fixed_from_double(x - ox),
			    wl_fixed_from_double(y - oy));
			ponteiro_quadro(p);
		}
}

void
assento_ponteiro_mover(struct moldura *m, double x, double y, uint32_t ms)
{
	/* Dentro de alguma tela (entre dois monitores de alturas diferentes,
	 * o ponteiro passa pela parte que existe). */
	telas_prender(m, &x, &y);
	m->px = x;
	m->py = y;
	ponteiro_andou(m, x, y, ms);
	/* A forma da moldura onde o ponteiro está (as bordas, o painel),
	 * para o tema. */
	m->forma_nossa = janelas_forma(m);

	/* O cursor: no plano da placa, só a posição (e a imagem, se o foco
	 * trocou); o quadro só se o desenho depende do ponteiro (e um a mais
	 * quando deixa de depender, para apagar o que dependia). Pintado, o
	 * quadro sempre, como antes. */
	cursor_atualizar(m);
	if (cursor_em_hardware(m)) {
		bool depende = janelas_ponteiro_redesenha(m);
		if (depende || m->cur_dependia) {
			desenho_agendar(m);
			m->sujo = true;
		}
		m->cur_dependia = depende;
	} else {
		desenho_agendar(m);	/* o cursor */
		m->sujo = true;
		m->cur_dependia = true;
	}
}

void
assento_ponteiro_botao(struct moldura *m, uint32_t botao, bool apertou, uint32_t ms)
{
	struct wl_resource *p;

	m->botoes += apertou ? 1 : -1;
	if (m->botoes < 0)
		m->botoes = 0;
	if (m->bloqueada) {
		/* Bloqueada: nada da moldura (barras, painel, menus); um clique
		 * numa tela passa o teclado para a superfície de bloqueio dela. */
		if (apertou) {
			struct sup *b = bloqueio_sup_da_tela(m, telas_em(m, m->px, m->py));
			if (b != NULL)
				assento_teclado_foco(m, b);
		}
	} else {
		/* Uma camada on_demand clicada ganha o teclado; um clique noutra
		 * coisa tira. */
		if (apertou && m->arrasto == NULL) {
			double ox, oy;
			camadas_clique(m, janelas_sup_em(m, m->px, m->py, &ox, &oy));
		}
		if (m->arrasto != NULL) {
			if (!apertou && m->botoes == 0) {
				assento_arrasto_soltar(m);
				assento_ponteiro_mover(m, m->px, m->py, ms);
			}
			return;
		}

		/* Um clique fora dos menus abertos fecha todos. */
		if (apertou && !wl_list_empty(&m->popups)) {
			double ox, oy;
			struct sup *s = janelas_sup_em(m, m->px, m->py, &ox, &oy);
			if (s == NULL || !popup_e_da_cadeia(m, s)) {
				popup_fechar_todos(m);
				if (s == NULL)
					return;
			}
		}
		if (m->inter != I_CLIENTE && janelas_clique(m, botao, apertou))
			return;
	}
	if (m->foco_p == NULL || !bloqueio_aceita(m, m->foco_p)) {
		if (!apertou && m->botoes == 0 && m->inter == I_CLIENTE)
			m->inter = I_NADA;
		return;
	}
	if (apertou)
		m->inter = I_CLIENTE;
	else if (m->botoes == 0) {
		m->inter = I_NADA;
	}
	struct wl_client *c = wl_resource_get_client(m->foco_p->res);
	wl_resource_for_each(p, &m->ponteiros)
		if (wl_resource_get_client(p) == c) {
			wl_pointer_send_button(p, serial(m), ms, botao,
			    apertou ? WL_POINTER_BUTTON_STATE_PRESSED :
			    WL_POINTER_BUTTON_STATE_RELEASED);
			ponteiro_quadro(p);
		}
	if (!apertou && m->botoes == 0) {
		/* Soltou fora: o foco vai para o que está debaixo agora. */
		assento_ponteiro_mover(m, m->px, m->py, ms);
	}
}

void
assento_ponteiro_rolar(struct moldura *m, double v, double hz, uint32_t ms)
{
	struct wl_resource *p;
	if (m->foco_p == NULL || !bloqueio_aceita(m, m->foco_p))
		return;
	struct wl_client *c = wl_resource_get_client(m->foco_p->res);
	wl_resource_for_each(p, &m->ponteiros) {
		if (wl_resource_get_client(p) != c)
			continue;
		if (wl_resource_get_version(p) >= WL_POINTER_AXIS_SOURCE_SINCE_VERSION)
			wl_pointer_send_axis_source(p, WL_POINTER_AXIS_SOURCE_WHEEL);
		if (v != 0) {
			if (wl_resource_get_version(p) >= WL_POINTER_AXIS_DISCRETE_SINCE_VERSION)
				wl_pointer_send_axis_discrete(p, WL_POINTER_AXIS_VERTICAL_SCROLL,
				    v > 0 ? 1 : -1);
			wl_pointer_send_axis(p, ms, WL_POINTER_AXIS_VERTICAL_SCROLL,
			    wl_fixed_from_double(v));
		}
		if (hz != 0) {
			if (wl_resource_get_version(p) >= WL_POINTER_AXIS_DISCRETE_SINCE_VERSION)
				wl_pointer_send_axis_discrete(p, WL_POINTER_AXIS_HORIZONTAL_SCROLL,
				    hz > 0 ? 1 : -1);
			wl_pointer_send_axis(p, ms, WL_POINTER_AXIS_HORIZONTAL_SCROLL,
			    wl_fixed_from_double(hz));
		}
		ponteiro_quadro(p);
	}
}

/* --- as teclas ------------------------------------------------------------ */

static void
mandar_mods(struct moldura *m)
{
	uint32_t d = xkb_state_serialize_mods(m->est, XKB_STATE_MODS_DEPRESSED);
	uint32_t l = xkb_state_serialize_mods(m->est, XKB_STATE_MODS_LATCHED);
	uint32_t t = xkb_state_serialize_mods(m->est, XKB_STATE_MODS_LOCKED);
	uint32_t g = xkb_state_serialize_layout(m->est, XKB_STATE_LAYOUT_EFFECTIVE);
	if (d == m->mods[0] && l == m->mods[1] && t == m->mods[2] && g == m->mods[3])
		return;
	m->mods[0] = d;
	m->mods[1] = l;
	m->mods[2] = t;
	m->mods[3] = g;
	if (m->foco_t == NULL || !bloqueio_aceita(m, m->foco_t))
		return;
	struct wl_client *c = wl_resource_get_client(m->foco_t->res);
	struct wl_resource *k;
	wl_resource_for_each(k, &m->teclados)
		if (wl_resource_get_client(k) == c)
			wl_keyboard_send_modifiers(k, serial(m), d, l, t, g);
}

void
assento_tecla(struct moldura *m, uint32_t tecla, bool apertou, uint32_t ms)
{
	struct wl_resource *k;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(m->est, tecla + 8);
	static uint32_t engolidas[MAX_TECLAS];
	static int nengolidas;

	/* As teclas que a moldura usou (atalhos, o menu) não vão ao cliente,
	 * nem quando são soltas. */
	if (apertou) {
		char utf8[16] = "";
		xkb_state_key_get_utf8(m->est, tecla + 8, utf8, sizeof(utf8));
		/* Bloqueada, só a troca de terminal (janelas_atalho sabe). */
		bool nossa = janelas_atalho(m, sym, tecla) ||
		    (!m->bloqueada && (m->r != NULL ? ruptura_paineis_abertos(m) && ruptura_tecla(m, sym, utf8) :
		    m->menu_aberto && janelas_menu_tecla(m, sym, utf8)));
		if (nossa) {
			if (nengolidas < MAX_TECLAS)
				engolidas[nengolidas++] = tecla;
			xkb_state_update_key(m->est, tecla + 8, XKB_KEY_DOWN);
			mandar_mods(m);
			return;
		}
	} else {
		for (int i = 0; i < nengolidas; i++)
			if (engolidas[i] == tecla) {
				engolidas[i] = engolidas[--nengolidas];
				xkb_state_update_key(m->est, tecla + 8, XKB_KEY_UP);
				mandar_mods(m);
				return;
			}
	}
	if (apertou) {
		if (m->nteclas < MAX_TECLAS)
			m->teclas[m->nteclas++] = tecla;
	} else {
		for (int i = 0; i < m->nteclas; i++)
			if (m->teclas[i] == tecla) {
				m->teclas[i] = m->teclas[--m->nteclas];
				break;
			}
	}
	if (m->foco_t != NULL && bloqueio_aceita(m, m->foco_t)) {
		struct wl_client *c = wl_resource_get_client(m->foco_t->res);
		wl_resource_for_each(k, &m->teclados)
			if (wl_resource_get_client(k) == c)
				wl_keyboard_send_key(k, serial(m), ms, tecla,
				    apertou ? WL_KEYBOARD_KEY_STATE_PRESSED :
				    WL_KEYBOARD_KEY_STATE_RELEASED);
	}
	xkb_state_update_key(m->est, tecla + 8, apertou ? XKB_KEY_DOWN : XKB_KEY_UP);
	mandar_mods(m);
}

void
assento_sup_morreu(struct moldura *m, struct sup *s)
{
	if (m->foco_t == s) {
		m->foco_t = NULL;
		assento_teclado_foco(m, NULL);
	}
	if (m->foco_p == s) {
		m->foco_p = NULL;
		if (m->inter == I_CLIENTE)
			m->inter = I_NADA;
		m->cursor = NULL;
		m->cursor_nosso = true;
		m->cursor_escondido = false;
		m->cursor_forma = 0;
	}
	if (m->cursor == s) {
		m->cursor = NULL;
		m->cursor_nosso = true;
		m->cursor_forma = 0;
	}
	if (m->arrasto != NULL) {
		if (m->arrasto->icone == s)
			m->arrasto->icone = NULL;
		if (m->arrasto->alvo == s) {
			m->arrasto->alvo = NULL;
			m->arrasto->disp = NULL;
		}
	}
	/* A seta volta, se era o cursor dela. */
	cursor_atualizar(m);
}

/* --- a área de transferência (wl_data_device) ------------------------------
 * Só a seleção (copiar e colar); arrastar e soltar entre programas fica
 * para depois (o arrasto é cancelado). */

static void
fonte_oferecer(struct wl_client *c, struct wl_resource *r, const char *tipo)
{
	struct fonte_dados *f = wl_resource_get_user_data(r);
	(void)c;
	if (f->ntipos < 32)
		f->tipos[f->ntipos++] = strdup(tipo);
}

static void
fonte_acoes(struct wl_client *c, struct wl_resource *r, uint32_t a)
{
	(void)c;
	((struct fonte_dados *)wl_resource_get_user_data(r))->acoes = a;
}

static const struct wl_data_source_interface fonte_impl = {
	.offer = fonte_oferecer,
	.destroy = recurso_destruir,
	.set_actions = fonte_acoes,
};

static void
fonte_morreu(struct wl_resource *r)
{
	struct fonte_dados *f = wl_resource_get_user_data(r);
	assento_fonte_morreu(f->m, f);
	if (f->arrasto != NULL) {
		f->arrasto->f = NULL;
		f->arrasto = NULL;
	}
	for (int i = 0; i < f->ntipos; i++)
		free(f->tipos[i]);
	free(f);
}

static void
oferta_aceitar(struct wl_client *c, struct wl_resource *r, uint32_t ser, const char *t)
{
	(void)c; (void)r; (void)ser; (void)t;
}

static void
oferta_receber(struct wl_client *c, struct wl_resource *r, const char *tipo, int32_t fd)
{
	struct moldura *m = wl_resource_get_user_data(r);
	(void)c;
	/* Com a tela bloqueada, a área de transferência não sai para ninguém
	 * (nem por uma oferta antiga). */
	if (m->bloqueada) {
		close(fd);
		return;
	}
	if (m->selecao != NULL && m->selecao->res != NULL)
		wl_data_source_send_send(m->selecao->res, tipo, fd);
	else if (m->selecao != NULL && m->selecao->enviar != NULL) {
		m->selecao->enviar(m->selecao, tipo, fd);
		return;	/* a fonte fica com o fd */
	}
	close(fd);
}

static void
oferta_fim(struct wl_client *c, struct wl_resource *r)
{
	(void)c; (void)r;
}

static void
oferta_acoes(struct wl_client *c, struct wl_resource *r, uint32_t a, uint32_t p)
{
	(void)c; (void)r; (void)a; (void)p;
}

static const struct wl_data_offer_interface oferta_impl = {
	.accept = oferta_aceitar,
	.receive = oferta_receber,
	.destroy = recurso_destruir,
	.finish = oferta_fim,
	.set_actions = oferta_acoes,
};

static void
mandar_selecao(struct moldura *m, struct wl_client *c)
{
	struct wl_resource *d;
	if (m->bloqueada)
		return;
	wl_resource_for_each(d, &m->disp_dados) {
		if (wl_resource_get_client(d) != c)
			continue;
		if (m->selecao == NULL) {
			wl_data_device_send_selection(d, NULL);
			continue;
		}
		struct wl_resource *o = wl_resource_create(c, &wl_data_offer_interface,
		    wl_resource_get_version(d), 0);
		if (o == NULL)
			continue;
		wl_resource_set_implementation(o, &oferta_impl, m, NULL);
		wl_data_device_send_data_offer(d, o);
		for (int i = 0; i < m->selecao->ntipos; i++)
			wl_data_offer_send_offer(o, m->selecao->tipos[i]);
		wl_data_device_send_selection(d, o);
	}
}

static void arrasto_sair(struct arrasto *a);

void
assento_fonte_morreu(struct moldura *m, struct fonte_dados *f)
{
	if (m->arrasto != NULL && m->arrasto->f == f) {
		/* A fonte sumiu no meio do arrasto: cancela. */
		struct arrasto *ar = m->arrasto;
		ar->f = NULL;
		f->arrasto = NULL;
		arrasto_sair(ar);
		m->arrasto = NULL;
		free(ar);
	}
	if (m->selecao != f)
		return;
	m->selecao = NULL;
	if (m->foco_t != NULL)
		mandar_selecao(m, wl_resource_get_client(m->foco_t->res));
	xwm_selecao_mudou(m);
}

/* --- arrastar e soltar ------------------------------------------------------
 * O programa de origem pede start_drag com o botão apertado. Enquanto
 * arrasta, o ponteiro não vai aos programas: a superfície debaixo dele
 * recebe enter/motion/leave pelo wl_data_device, com uma oferta dos tipos
 * da fonte; ela aceita um tipo e escolhe a ação (copiar ou mover). Ao
 * soltar sobre quem aceitou, "drop": o alvo pede os dados (receive) e
 * avisa que terminou (finish). Sem alvo, o arrasto é cancelado. */

static uint32_t
escolher_acao(uint32_t fonte, uint32_t alvo, uint32_t preferida)
{
	uint32_t comum = fonte & alvo;
	if (preferida & comum)
		return preferida;
	if (comum & WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY)
		return WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY;
	if (comum & WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE)
		return WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE;
	if (comum & WL_DATA_DEVICE_MANAGER_DND_ACTION_ASK)
		return WL_DATA_DEVICE_MANAGER_DND_ACTION_ASK;
	return 0;
}

static void
arrasto_fim(struct arrasto *a)
{
	struct moldura *m = a->m;
	if (a->f != NULL)
		a->f->arrasto = NULL;
	if (a->oferta != NULL)
		wl_resource_set_user_data(a->oferta, NULL);
	if (m->arrasto == a)
		m->arrasto = NULL;
	free(a);
	desenho_mudou(m);
}

static void
dnd_aceitar(struct wl_client *c, struct wl_resource *r, uint32_t ser, const char *tipo)
{
	struct arrasto *a = wl_resource_get_user_data(r);
	(void)c; (void)ser;
	if (a == NULL)
		return;
	a->aceito = tipo != NULL;
	if (a->f != NULL)
		wl_data_source_send_target(a->f->res, tipo);
}

static void
dnd_receber(struct wl_client *c, struct wl_resource *r, const char *tipo, int32_t fd)
{
	struct arrasto *a = wl_resource_get_user_data(r);
	(void)c;
	if (a != NULL && a->f != NULL)
		wl_data_source_send_send(a->f->res, tipo, fd);
	close(fd);
}

static void
dnd_terminar(struct wl_client *c, struct wl_resource *r)
{
	struct arrasto *a = wl_resource_get_user_data(r);
	(void)c;
	if (a == NULL)
		return;
	if (a->f != NULL && wl_resource_get_version(a->f->res) >=
	    WL_DATA_SOURCE_DND_FINISHED_SINCE_VERSION)
		wl_data_source_send_dnd_finished(a->f->res);
	a->oferta = NULL;
	wl_resource_set_user_data(r, NULL);
	if (a->soltou)
		arrasto_fim(a);
}

static void
dnd_acoes(struct wl_client *c, struct wl_resource *r, uint32_t acoes, uint32_t preferida)
{
	struct arrasto *a = wl_resource_get_user_data(r);
	(void)c;
	if (a == NULL || a->f == NULL)
		return;
	uint32_t fonte = a->f->acoes ? a->f->acoes : WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY;
	a->acao = escolher_acao(fonte, acoes, preferida);
	if (wl_resource_get_version(r) >= WL_DATA_OFFER_ACTION_SINCE_VERSION)
		wl_data_offer_send_action(r, a->acao);
	if (wl_resource_get_version(a->f->res) >= WL_DATA_SOURCE_ACTION_SINCE_VERSION)
		wl_data_source_send_action(a->f->res, a->acao);
}

static const struct wl_data_offer_interface dnd_impl = {
	.accept = dnd_aceitar,
	.receive = dnd_receber,
	.destroy = recurso_destruir,
	.finish = dnd_terminar,
	.set_actions = dnd_acoes,
};

static void
dnd_oferta_morreu(struct wl_resource *r)
{
	struct arrasto *a = wl_resource_get_user_data(r);
	if (a == NULL)
		return;
	a->oferta = NULL;
	/* Soltou e o alvo largou a oferta sem terminar: acabou. */
	if (a->soltou)
		arrasto_fim(a);
}

static void
arrasto_sair(struct arrasto *a)
{
	if (a->alvo != NULL && a->disp != NULL)
		wl_data_device_send_leave(a->disp);
	if (a->oferta != NULL) {
		wl_resource_set_user_data(a->oferta, NULL);
		a->oferta = NULL;
	}
	a->alvo = NULL;
	a->disp = NULL;
	a->aceito = false;
	a->acao = 0;
}

static void
arrasto_entrar(struct moldura *m, struct arrasto *a, struct sup *s, double ox, double oy)
{
	struct wl_client *c = wl_resource_get_client(s->res);
	struct wl_resource *d;

	if (a->f == NULL && c != a->origem)
		return;
	wl_resource_for_each(d, &m->disp_dados) {
		if (wl_resource_get_client(d) != c)
			continue;
		struct wl_resource *o = NULL;
		if (a->f != NULL) {
			o = wl_resource_create(c, &wl_data_offer_interface, wl_resource_get_version(d), 0);
			if (o == NULL)
				return;
			wl_resource_set_implementation(o, &dnd_impl, a, dnd_oferta_morreu);
			wl_data_device_send_data_offer(d, o);
			for (int i = 0; i < a->f->ntipos; i++)
				wl_data_offer_send_offer(o, a->f->tipos[i]);
			if (wl_resource_get_version(o) >= WL_DATA_OFFER_SOURCE_ACTIONS_SINCE_VERSION)
				wl_data_offer_send_source_actions(o, a->f->acoes ? a->f->acoes :
				    WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
		}
		wl_data_device_send_enter(d, wl_display_next_serial(m->d), s->res,
		    wl_fixed_from_double(m->px - ox), wl_fixed_from_double(m->py - oy), o);
		a->alvo = s;
		a->disp = d;
		a->oferta = o;
		return;	/* um wl_data_device por programa basta */
	}
}

/* O ponteiro andou durante um arrasto (devolve false se não há arrasto). */
bool
assento_arrasto_mover(struct moldura *m, uint32_t ms)
{
	struct arrasto *a = m->arrasto;
	double ox = 0, oy = 0;
	if (a == NULL || a->soltou)
		return false;
	struct sup *s = janelas_sup_em(m, m->px, m->py, &ox, &oy);
	if (s != a->alvo) {
		arrasto_sair(a);
		if (s != NULL)
			arrasto_entrar(m, a, s, ox, oy);
	} else if (a->disp != NULL) {
		wl_data_device_send_motion(a->disp, ms, wl_fixed_from_double(m->px - ox),
		    wl_fixed_from_double(m->py - oy));
	}
	m->fx = ox;
	m->fy = oy;
	desenho_mudou(m);	/* o ícone */
	return true;
}

/* O botão soltou: drop ou cancelar. */
bool
assento_arrasto_soltar(struct moldura *m)
{
	struct arrasto *a = m->arrasto;
	if (a == NULL || a->soltou)
		return false;
	m->arrasto = NULL;
	if (a->alvo != NULL && a->disp != NULL && (a->f == NULL || (a->aceito &&
	    (a->acao != 0 || wl_resource_get_version(a->f->res) <
	    WL_DATA_SOURCE_DND_DROP_PERFORMED_SINCE_VERSION)))) {
		wl_data_device_send_drop(a->disp);
		if (a->f != NULL && wl_resource_get_version(a->f->res) >=
		    WL_DATA_SOURCE_DND_DROP_PERFORMED_SINCE_VERSION)
			wl_data_source_send_dnd_drop_performed(a->f->res);
		wl_data_device_send_leave(a->disp);
		a->soltou = true;
		m->soltos++;
		if (a->oferta == NULL)
			arrasto_fim(a);
	} else {
		arrasto_sair(a);
		if (a->f != NULL)
			wl_data_source_send_cancelled(a->f->res);
		arrasto_fim(a);
	}
	desenho_mudou(m);
	return true;
}

/* A tela foi bloqueada: o arrasto acaba (a fonte fica sabendo), e o
 * ponteiro e o teclado saem de todos. */
void
assento_bloquear(struct moldura *m)
{
	if (m->arrasto != NULL) {
		struct arrasto *a = m->arrasto;
		arrasto_sair(a);
		if (a->f != NULL && a->f->res != NULL)
			wl_data_source_send_cancelled(a->f->res);
		arrasto_fim(a);
	}
	if (m->inter == I_CLIENTE)
		m->inter = I_NADA;
	ponteiro_foco(m, NULL, 0, 0, moldura_agora_ms());
	m->cursor = NULL;
	m->cursor_nosso = true;
	m->cursor_escondido = false;
	m->cursor_forma = 0;
	/* A seta já, também no plano da placa: o cursor de uma janela não
	 * fica na tela bloqueada. */
	cursor_atualizar(m);
	assento_teclado_foco(m, NULL);
}

void
assento_ponteiro_revisar(struct moldura *m)
{
	double ox = 0, oy = 0;
	if (m->arrasto != NULL || m->inter == I_MOVER || m->inter == I_REDIM)
		return;
	if (m->inter == I_CLIENTE) {
		/* O botão continua apertado sobre o mesmo cliente. */
		if (m->foco_p != NULL && bloqueio_aceita(m, m->foco_p))
			return;
		m->inter = I_NADA;
	}
	struct sup *s = janelas_sup_em(m, m->px, m->py, &ox, &oy);
	ponteiro_foco(m, s, ox, oy, moldura_agora_ms());
	/* O foco pode ter voltado à seta (o plano troca a imagem). */
	cursor_atualizar(m);
}

static void
disp_arrastar(struct wl_client *c, struct wl_resource *r, struct wl_resource *fonte,
    struct wl_resource *origem, struct wl_resource *icone, uint32_t ser)
{
	struct moldura *m = wl_resource_get_user_data(r);
	struct fonte_dados *f = fonte ? wl_resource_get_user_data(fonte) : NULL;
	(void)origem; (void)ser;

	/* Só com o botão apertado, sem outro arrasto e sem a tela bloqueada. */
	if (m->bloqueada || m->botoes == 0 || m->arrasto != NULL ||
	    (f != NULL && f->arrasto != NULL)) {
		if (fonte != NULL)
			wl_data_source_send_cancelled(fonte);
		return;
	}
	struct arrasto *a = calloc(1, sizeof(*a));
	if (a == NULL) {
		if (fonte != NULL)
			wl_data_source_send_cancelled(fonte);
		return;
	}
	a->m = m;
	a->f = f;
	a->origem = c;
	a->icone = sup_de(icone);
	if (a->icone != NULL && a->icone->papel == P_NENHUM)
		a->icone->papel = P_CURSOR;
	if (f != NULL)
		f->arrasto = a;
	m->arrasto = a;
	/* O ponteiro sai do programa enquanto arrasta. */
	if (m->foco_p != NULL) {
		struct wl_resource *p;
		struct wl_client *fc = wl_resource_get_client(m->foco_p->res);
		wl_resource_for_each(p, &m->ponteiros)
			if (wl_resource_get_client(p) == fc) {
				wl_pointer_send_leave(p, serial(m), m->foco_p->res);
				ponteiro_quadro(p);
			}
		m->foco_p = NULL;
	}
	m->inter = I_NADA;
	assento_arrasto_mover(m, moldura_agora_ms());
}

static void
disp_selecao(struct wl_client *c, struct wl_resource *r, struct wl_resource *fonte,
    uint32_t ser)
{
	struct moldura *m = wl_resource_get_user_data(r);
	(void)c; (void)ser;
	/* Bloqueada, ninguém troca a seleção (ninguém tem o teclado). */
	if (m->bloqueada) {
		if (fonte != NULL)
			wl_data_source_send_cancelled(fonte);
		return;
	}
	assento_selecao(m, fonte ? wl_resource_get_user_data(fonte) : NULL);
	xwm_selecao_mudou(m);
}

/* A seleção nova (de um programa Wayland ou do X11): a anterior é
 * cancelada, e o programa com o teclado recebe a oferta. */
void
assento_selecao(struct moldura *m, struct fonte_dados *f)
{
	if (m->selecao == f)
		return;
	if (m->selecao != NULL) {
		if (m->selecao->res != NULL)
			wl_data_source_send_cancelled(m->selecao->res);
		else if (m->selecao->cancelar != NULL)
			m->selecao->cancelar(m->selecao);
	}
	m->selecao = f;
	if (m->foco_t != NULL)
		mandar_selecao(m, wl_resource_get_client(m->foco_t->res));
}

static const struct wl_data_device_interface disp_impl = {
	.start_drag = disp_arrastar,
	.set_selection = disp_selecao,
	.release = recurso_destruir,
};

static void
dados_fonte(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
	struct moldura *m = wl_resource_get_user_data(r);
	struct fonte_dados *f = calloc(1, sizeof(*f));
	if (f == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	f->m = m;
	f->res = wl_resource_create(c, &wl_data_source_interface, wl_resource_get_version(r), id);
	if (f->res == NULL) {
		free(f);
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(f->res, &fonte_impl, f, fonte_morreu);
}

static void
dados_disp(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *seat)
{
	struct moldura *m = wl_resource_get_user_data(r);
	struct wl_resource *d = wl_resource_create(c, &wl_data_device_interface,
	    wl_resource_get_version(r), id);
	(void)seat;
	if (d == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(d, &disp_impl, m, tirar_da_lista);
	wl_list_insert(&m->disp_dados, wl_resource_get_link(d));
	if (m->foco_t != NULL && wl_resource_get_client(m->foco_t->res) == c)
		mandar_selecao(m, c);
}

static const struct wl_data_device_manager_interface dados_impl = {
	.create_data_source = dados_fonte,
	.get_data_device = dados_disp,
};

static void
dados_ligar(struct wl_client *c, void *dados, uint32_t versao, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(c, &wl_data_device_manager_interface, versao, id);
	if (r == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(r, &dados_impl, dados, NULL);
}

bool
assento_iniciar(struct moldura *m)
{
	m->assento = -1;
	m->cursor_nosso = true;
	if (!teclado_mapa(m))
		return false;
	return wl_global_create(m->d, &wl_seat_interface, 7, m, seat_ligar) &&
	    wl_global_create(m->d, &wl_data_device_manager_interface, 3, m, dados_ligar);
}

/* --- o serviço "assento" do vigia ------------------------------------------
 * Quem não é root não abre a placa de vídeo nem o /dev/input. O vigia
 * (pedir assento) confere a lista de acesso do serviço e entrega um socket
 * ligado ao lume-assento, que abre os dispositivos e manda os descritores
 * (SCM_RIGHTS). Ele também solta e pega a placa (o "master" do DRM) na
 * troca de terminal. */

static int
ler_linha_fd(int s, char *buf, size_t tam, int *fd)
{
	struct msghdr msg = { 0 };
	struct iovec iov = { buf, tam - 1 };
	union {
		struct cmsghdr c;
		char espaco[CMSG_SPACE(sizeof(int))];
	} u;
	ssize_t n;

	if (fd != NULL)
		*fd = -1;
	msg.msg_iov = &iov;
	msg.msg_iovlen = 1;
	msg.msg_control = u.espaco;
	msg.msg_controllen = sizeof(u.espaco);
	n = recvmsg(s, &msg, 0);
	if (n <= 0)
		return -1;
	buf[n] = '\0';
	struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
	if (fd != NULL && c != NULL && c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS)
		memcpy(fd, CMSG_DATA(c), sizeof(int));
	return (int)n;
}

/* Pede um serviço ao vigia pelo nome; devolve o socket ligado a ele. */
static int
vigia_pedir(const char *servico, int espera)
{
	struct sockaddr_un sun = { .sun_family = AF_UNIX };
	char linha[256];
	int s, fd;

	snprintf(sun.sun_path, sizeof(sun.sun_path), "%s",
	    getenv("LUME_VIGIA") ? getenv("LUME_VIGIA") : "/var/run/vigia.sock");
	if ((s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0)) < 0)
		return -1;
	if (connect(s, (struct sockaddr *)&sun, sizeof(sun)) != 0) {
		close(s);
		return -1;
	}
	dprintf(s, "pedir %s %d\n", servico, espera);
	if (ler_linha_fd(s, linha, sizeof(linha), &fd) <= 0 || strncmp(linha, "ok", 2) != 0) {
		if (fd >= 0)
			close(fd);
		fprintf(stderr, "lume-moldura: o vigia não deu o serviço %s: %s", servico,
		    linha[0] ? linha : "sem resposta\n");
		close(s);
		return -1;
	}
	close(s);
	return fd;
}

int
assento_abrir(struct moldura *m, const char *caminho, int flags)
{
	char linha[256];
	int fd;

	if (geteuid() == 0 || getenv("LUME_MOLDURA_SEM_ASSENTO") != NULL) {
		fd = open(caminho, flags | O_CLOEXEC);
		return fd < 0 ? -errno : fd;
	}
	if (m->assento < 0) {
		m->assento = vigia_pedir("assento", 20);
		if (m->assento < 0)
			return -EACCES;
	}
	dprintf(m->assento, "abrir %s\n", caminho);
	if (ler_linha_fd(m->assento, linha, sizeof(linha), &fd) <= 0) {
		close(m->assento);
		m->assento = -1;
		return -EIO;
	}
	if (strncmp(linha, "ok", 2) != 0 || fd < 0) {
		if (fd >= 0)
			close(fd);
		return -EACCES;
	}
	if (!(flags & O_NONBLOCK)) {
		int fl = fcntl(fd, F_GETFL);
		fcntl(fd, F_SETFL, fl & ~O_NONBLOCK);
	}
	return fd;
}

void
assento_drm(struct moldura *m, bool pegar)
{
	char linha[64];
	if (m->assento < 0) {
		/* root: a placa foi aberta aqui mesmo */
		for (int p = 0; m->drm && p < m->tela.nplacas; p++) {
			int fd = m->tela.placas[p].fd;
			(void)(pegar ? drmSetMaster(fd) : drmDropMaster(fd));
		}
		return;
	}
	dprintf(m->assento, "%s\n", pegar ? "pegar" : "soltar");
	ler_linha_fd(m->assento, linha, sizeof(linha), NULL);
}

/* --- a libinput ----------------------------------------------------------- */

static int
abrir_restrito(const char *caminho, int flags, void *dados)
{
	return assento_abrir(dados, caminho, flags);
}

static void
fechar_restrito(int fd, void *dados)
{
	(void)dados;
	close(fd);
}

static const struct libinput_interface li_impl = {
	.open_restricted = abrir_restrito,
	.close_restricted = fechar_restrito,
};

/* A libinput pelo caminho (sem udev): os /dev/input/event* que aparecem;
 * de tempos em tempos procura os novos (um mouse ligado depois). */
static void
procurar_dispositivos(struct moldura *m)
{
	DIR *d = opendir("/dev/input");
	struct dirent *e;
	if (d == NULL)
		return;
	while ((e = readdir(d)) != NULL) {
		if (strncmp(e->d_name, "event", 5) != 0)
			continue;
		bool visto = false;
		for (int i = 0; i < m->ndisp; i++)
			if (strcmp(m->vistos_disp[i], e->d_name) == 0)
				visto = true;
		if (visto || m->ndisp >= 64)
			continue;
		snprintf(m->vistos_disp[m->ndisp++], 32, "%s", e->d_name);
		char caminho[64];
		snprintf(caminho, sizeof(caminho), "/dev/input/%s", e->d_name);
		struct libinput_device *dev = libinput_path_add_device(m->li, caminho);
		if (dev != NULL) {
			if (libinput_device_config_tap_get_finger_count(dev) > 0)
				libinput_device_config_tap_set_enabled(dev, LIBINPUT_CONFIG_TAP_ENABLED);
			libinput_device_set_user_data(dev, strdup(e->d_name));
		}
	}
	closedir(d);
}

static void
esquecer(struct moldura *m, struct libinput_device *dev)
{
	char *nome = libinput_device_get_user_data(dev);
	for (int i = 0; nome && i < m->ndisp; i++)
		if (strcmp(m->vistos_disp[i], nome) == 0) {
			/* Some da lista: se voltar, entra de novo. */
			memmove(m->vistos_disp[i], m->vistos_disp[m->ndisp - 1], 32);
			m->ndisp--;
			break;
		}
	free(nome);
	libinput_device_set_user_data(dev, NULL);
}

static int
entrada_pronta(int fd, uint32_t mascara, void *dados)
{
	struct moldura *m = dados;
	struct libinput_event *ev;
	(void)fd; (void)mascara;

	libinput_dispatch(m->li);
	while ((ev = libinput_get_event(m->li)) != NULL) {
		uint32_t ms = moldura_agora_ms();
		enum libinput_event_type tipo = libinput_event_get_type(ev);
		/* Tudo o que vem da pessoa (teclado, mouse, rolagem, toque) conta
		 * como atividade para a ociosidade; ligar e tirar um aparelho, não. */
		if (tipo != LIBINPUT_EVENT_DEVICE_ADDED && tipo != LIBINPUT_EVENT_DEVICE_REMOVED)
			ocioso_atividade(m);
		switch (tipo) {
		case LIBINPUT_EVENT_DEVICE_REMOVED:
			esquecer(m, libinput_event_get_device(ev));
			break;
		case LIBINPUT_EVENT_KEYBOARD_KEY: {
			struct libinput_event_keyboard *k = libinput_event_get_keyboard_event(ev);
			assento_tecla(m, libinput_event_keyboard_get_key(k),
			    libinput_event_keyboard_get_key_state(k) == LIBINPUT_KEY_STATE_PRESSED, ms);
			break;
		}
		case LIBINPUT_EVENT_POINTER_MOTION: {
			struct libinput_event_pointer *p = libinput_event_get_pointer_event(ev);
			assento_ponteiro_mover(m, m->px + libinput_event_pointer_get_dx(p),
			    m->py + libinput_event_pointer_get_dy(p), ms);
			break;
		}
		case LIBINPUT_EVENT_POINTER_MOTION_ABSOLUTE: {
			struct libinput_event_pointer *p = libinput_event_get_pointer_event(ev);
			assento_ponteiro_mover(m,
			    libinput_event_pointer_get_absolute_x_transformed(p, (uint32_t)m->w),
			    libinput_event_pointer_get_absolute_y_transformed(p, (uint32_t)m->h), ms);
			break;
		}
		case LIBINPUT_EVENT_POINTER_BUTTON: {
			struct libinput_event_pointer *p = libinput_event_get_pointer_event(ev);
			assento_ponteiro_botao(m, libinput_event_pointer_get_button(p),
			    libinput_event_pointer_get_button_state(p) == LIBINPUT_BUTTON_STATE_PRESSED, ms);
			break;
		}
		case LIBINPUT_EVENT_POINTER_AXIS: {
			struct libinput_event_pointer *p = libinput_event_get_pointer_event(ev);
			double v = 0, h = 0;
			if (libinput_event_pointer_has_axis(p, LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL))
				v = libinput_event_pointer_get_axis_value(p, LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL);
			if (libinput_event_pointer_has_axis(p, LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL))
				h = libinput_event_pointer_get_axis_value(p, LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL);
			assento_ponteiro_rolar(m, v, h, ms);
			break;
		}
		default:
			break;
		}
		libinput_event_destroy(ev);
	}
	return 0;
}

static int
entrada_procurar(void *dados)
{
	struct moldura *m = dados;
	if (m->li != NULL && m->vt_ativa) {
		procurar_dispositivos(m);
		entrada_pronta(0, 0, m);
	}
	wl_event_source_timer_update(m->t_entrada, 3000);
	return 0;
}

bool
entrada_iniciar(struct moldura *m)
{
	m->li = libinput_path_create_context(&li_impl, m);
	if (m->li == NULL)
		return false;
	procurar_dispositivos(m);
	m->f_entrada = wl_event_loop_add_fd(m->laco, libinput_get_fd(m->li),
	    WL_EVENT_READABLE, entrada_pronta, m);
	m->t_entrada = wl_event_loop_add_timer(m->laco, entrada_procurar, m);
	wl_event_source_timer_update(m->t_entrada, 3000);
	return true;
}

void
entrada_suspender(struct moldura *m, bool suspender)
{
	if (m->li == NULL)
		return;
	if (suspender) {
		libinput_suspend(m->li);
	} else {
		libinput_resume(m->li);
		m->nteclas = 0;
	}
}
