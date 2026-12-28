/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Um cliente Wayland de teste para o dano do lume-moldura (tests/dano.sh):
 * janelas e menus de wl_shm com um desenho conhecido, que mudam aos
 * pedaços com um damage_buffer pequeno. Os pedidos vêm pela entrada, um
 * por linha; cada um responde "pronto ..." na saída quando a moldura já
 * mostrou o commit (o retorno de quadro do wl_surface.frame):
 *
 *   janela N L A           abre a janela N (0 a 3) de L x A, título "dano-N"
 *   pedaco N X Y L A       pinta de outra cor o retângulo X, Y, L x A da
 *                          janela N, com o damage_buffer só nele
 *   popup N X Y L A        abre um menu (xdg_popup) de L x A na janela N,
 *                          ancorado em X, Y
 *   fecha                  fecha o menu
 *   sair
 *
 * Compilar: o wayland-scanner gera client-header e private-code do
 * xdg-shell e xdg-decoration (veja o .github/workflows/verificar.yml).
 */
#define _GNU_SOURCE
#include <sys/mman.h>

#include <errno.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <wayland-client.h>

#include "xdg-shell-client-protocol.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"

static struct wl_display *d;
static struct wl_compositor *comp;
static struct wl_shm *shm;
static struct xdg_wm_base *wm;
/* A barra da moldura (a decoração do servidor): o teste arrasta por ela. */
static struct zxdg_decoration_manager_v1 *deco;

/* Uma superfície com o desenho dela na memória (os commits mandam um
 * buffer novo com ele inteiro). */
struct sup {
	struct wl_surface *s;
	struct xdg_surface *xs;
	struct xdg_toplevel *top;
	struct xdg_popup *pop;
	int w, h;
	uint32_t *px;
	bool configurou, aberta;
};

static struct sup janelas[4], menu;
static int quadros;		/* os retornos de quadro que chegaram */
static int cor = 1;

static void
desenhar(struct sup *x, int n)
{
	for (int y = 0; y < x->h; y++)
		for (int i = 0; i < x->w; i++) {
			/* listras, um degradê e um xadrez: cada pixel diferente do
			 * vizinho, para um resto fora do lugar aparecer na foto */
			uint32_t r = (uint32_t)(i * 3 + n * 70) & 0xff, g = (uint32_t)(y * 5 + n * 40) & 0xff;
			uint32_t b = ((i / 8 + y / 8) & 1) ? 0xe0 : 0x30;
			if ((i + y) % 17 == 0)
				r = g = b = 0;
			x->px[y * x->w + i] = 0xff000000u | r << 16 | g << 8 | b;
		}
}

static void
buf_solto(void *dados, struct wl_buffer *b)
{
	(void)dados;
	wl_buffer_destroy(b);
}

static const struct wl_buffer_listener buf_ouvinte = { buf_solto };

static void
quadro_feito(void *dados, struct wl_callback *cb, uint32_t ms)
{
	(void)dados;
	(void)ms;
	wl_callback_destroy(cb);
	quadros++;
}

static const struct wl_callback_listener quadro_ouvinte = { quadro_feito };

/* Um buffer novo com o desenho inteiro, o dano (x, y, w, h; w <= 0: tudo)
 * e o commit, com um retorno de quadro. */
static void
mandar(struct sup *x, int dx, int dy, int dw, int dh)
{
	size_t tam = (size_t)x->w * (size_t)x->h * 4;
	int fd = memfd_create("dano-cliente", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, (off_t)tam) != 0) {
		perror("dano-cliente: memfd");
		exit(1);
	}
	void *p = mmap(NULL, tam, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (p == MAP_FAILED) {
		perror("dano-cliente: mmap");
		exit(1);
	}
	memcpy(p, x->px, tam);
	munmap(p, tam);
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int32_t)tam);
	struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, x->w, x->h, x->w * 4,
	    WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	wl_buffer_add_listener(b, &buf_ouvinte, NULL);
	wl_surface_attach(x->s, b, 0, 0);
	if (dw > 0)
		wl_surface_damage_buffer(x->s, dx, dy, dw, dh);
	else
		wl_surface_damage_buffer(x->s, 0, 0, INT32_MAX, INT32_MAX);
	wl_callback_add_listener(wl_surface_frame(x->s), &quadro_ouvinte, NULL);
	wl_surface_commit(x->s);
}

static void
xsup_configure(void *dados, struct xdg_surface *xs, uint32_t serial)
{
	struct sup *x = dados;
	xdg_surface_ack_configure(xs, serial);
	x->configurou = true;
}

static const struct xdg_surface_listener xsup_ouvinte = { xsup_configure };

static void
top_configure(void *dados, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *e)
{
	(void)dados; (void)t; (void)w; (void)h; (void)e;
}

static void
top_fechar(void *dados, struct xdg_toplevel *t)
{
	(void)dados; (void)t;
}

static void
top_limites(void *dados, struct xdg_toplevel *t, int32_t w, int32_t h)
{
	(void)dados; (void)t; (void)w; (void)h;
}

static void
top_capacidades(void *dados, struct xdg_toplevel *t, struct wl_array *c)
{
	(void)dados; (void)t; (void)c;
}

static const struct xdg_toplevel_listener top_ouvinte = {
	top_configure, top_fechar, top_limites, top_capacidades,
};

static void
pop_configure(void *dados, struct xdg_popup *p, int32_t x, int32_t y, int32_t w, int32_t h)
{
	(void)dados; (void)p; (void)x; (void)y; (void)w; (void)h;
}

static void
pop_fechou(void *dados, struct xdg_popup *p)
{
	struct sup *x = dados;
	(void)p;
	x->aberta = false;
}

static void
pop_reposicionou(void *dados, struct xdg_popup *p, uint32_t token)
{
	(void)dados; (void)p; (void)token;
}

static const struct xdg_popup_listener pop_ouvinte = { pop_configure, pop_fechou, pop_reposicionou };

static void
wm_ping(void *dados, struct xdg_wm_base *w, uint32_t serial)
{
	(void)dados;
	xdg_wm_base_pong(w, serial);
}

static const struct xdg_wm_base_listener wm_ouvinte = { wm_ping };

static void
global(void *dados, struct wl_registry *r, uint32_t nome, const char *iface, uint32_t versao)
{
	(void)dados;
	if (strcmp(iface, wl_compositor_interface.name) == 0)
		comp = wl_registry_bind(r, nome, &wl_compositor_interface, versao < 4 ? versao : 4);
	else if (strcmp(iface, wl_shm_interface.name) == 0)
		shm = wl_registry_bind(r, nome, &wl_shm_interface, 1);
	else if (strcmp(iface, zxdg_decoration_manager_v1_interface.name) == 0)
		deco = wl_registry_bind(r, nome, &zxdg_decoration_manager_v1_interface, 1);
	else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
		wm = wl_registry_bind(r, nome, &xdg_wm_base_interface, 1);
		xdg_wm_base_add_listener(wm, &wm_ouvinte, NULL);
	}
}

static void
global_saiu(void *dados, struct wl_registry *r, uint32_t nome)
{
	(void)dados; (void)r; (void)nome;
}

static const struct wl_registry_listener registro = { global, global_saiu };

/* Um passo do laço: os eventos do Wayland (sem travar a entrada). */
static void
passo(int espera_ms)
{
	while (wl_display_prepare_read(d) != 0)
		wl_display_dispatch_pending(d);
	wl_display_flush(d);
	struct pollfd p = { .fd = wl_display_get_fd(d), .events = POLLIN };
	if (poll(&p, 1, espera_ms) > 0 && (p.revents & POLLIN)) {
		if (wl_display_read_events(d) != 0) {
			fprintf(stderr, "dano-cliente: a conexão caiu\n");
			exit(1);
		}
	} else {
		wl_display_cancel_read(d);
	}
	if (wl_display_dispatch_pending(d) < 0) {
		fprintf(stderr, "dano-cliente: erro do protocolo\n");
		exit(1);
	}
}

/* Espera até "cond" (ou 10 s). */
#define ESPERA(cond) do {							\
	for (int t_ = 0; !(cond) && t_ < 1000; t_++)				\
		passo(10);							\
	if (!(cond)) {								\
		fprintf(stderr, "dano-cliente: esperou demais (%s)\n", #cond);	\
		exit(1);							\
	}									\
} while (0)

static bool
alocar(struct sup *x, int w, int h)
{
	free(x->px);
	x->w = w;
	x->h = h;
	x->px = calloc((size_t)w * (size_t)h, 4);
	return x->px != NULL;
}

static void
janela(int n, int w, int h)
{
	struct sup *x = &janelas[n];
	char titulo[32];
	if (!alocar(x, w, h))
		exit(1);
	desenhar(x, n);
	x->s = wl_compositor_create_surface(comp);
	x->xs = xdg_wm_base_get_xdg_surface(wm, x->s);
	xdg_surface_add_listener(x->xs, &xsup_ouvinte, x);
	x->top = xdg_surface_get_toplevel(x->xs);
	if (deco != NULL)
		zxdg_toplevel_decoration_v1_set_mode(
		    zxdg_decoration_manager_v1_get_toplevel_decoration(deco, x->top),
		    ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
	xdg_toplevel_add_listener(x->top, &top_ouvinte, x);
	snprintf(titulo, sizeof(titulo), "dano-%d", n);
	xdg_toplevel_set_title(x->top, titulo);
	xdg_toplevel_set_app_id(x->top, "dano-cliente");
	wl_surface_commit(x->s);
	ESPERA(x->configurou);
	int q = quadros;
	mandar(x, 0, 0, 0, 0);
	ESPERA(quadros > q);
	printf("pronto janela %d %dx%d\n", n, w, h);
}

static void
pedaco(int n, int px, int py, int w, int h)
{
	struct sup *x = &janelas[n];
	if (x->s == NULL)
		return;
	/* Uma cor nova a cada pedido. */
	cor++;
	uint32_t c = 0xff000000u | (uint32_t)(cor * 53 & 0xff) << 16 | (uint32_t)(cor * 97 & 0xff) << 8 |
	    (uint32_t)(cor * 31 & 0xff);
	for (int y = py; y < py + h && y < x->h; y++)
		for (int i = px; i < px + w && i < x->w; i++)
			x->px[y * x->w + i] = (i + y) % 3 == 0 ? 0xff000000u : c;
	int q = quadros;
	mandar(x, px, py, w, h);
	ESPERA(quadros > q);
	printf("pronto pedaco %d\n", n);
}

static void
popup(int n, int ax, int ay, int w, int h)
{
	struct sup *pai = &janelas[n];
	if (pai->s == NULL || menu.s != NULL)
		return;
	if (!alocar(&menu, w, h))
		exit(1);
	desenhar(&menu, 3);
	menu.configurou = false;
	menu.s = wl_compositor_create_surface(comp);
	menu.xs = xdg_wm_base_get_xdg_surface(wm, menu.s);
	xdg_surface_add_listener(menu.xs, &xsup_ouvinte, &menu);
	struct xdg_positioner *pos = xdg_wm_base_create_positioner(wm);
	xdg_positioner_set_size(pos, w, h);
	xdg_positioner_set_anchor_rect(pos, ax, ay, 1, 1);
	xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_TOP_LEFT);
	xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	menu.pop = xdg_surface_get_popup(menu.xs, pai->xs, pos);
	xdg_positioner_destroy(pos);
	xdg_popup_add_listener(menu.pop, &pop_ouvinte, &menu);
	menu.aberta = true;
	wl_surface_commit(menu.s);
	ESPERA(menu.configurou);
	int q = quadros;
	mandar(&menu, 0, 0, 0, 0);
	ESPERA(quadros > q);
	printf("pronto popup\n");
}

static void
sincronizou(void *dados, struct wl_callback *cb, uint32_t v)
{
	(void)v;
	*(bool *)dados = true;
	wl_callback_destroy(cb);
}

static const struct wl_callback_listener sinc_ouvinte = { sincronizou };

static void
fecha(void)
{
	if (menu.s != NULL) {
		xdg_popup_destroy(menu.pop);
		xdg_surface_destroy(menu.xs);
		wl_surface_destroy(menu.s);
		menu.s = NULL;
		menu.xs = NULL;
		menu.pop = NULL;
	}
	bool feito = false;
	wl_callback_add_listener(wl_display_sync(d), &sinc_ouvinte, &feito);
	ESPERA(feito);
	printf("pronto fecha\n");
}

int
main(void)
{
	d = wl_display_connect(NULL);
	if (d == NULL) {
		fprintf(stderr, "dano-cliente: sem a moldura\n");
		return 1;
	}
	struct wl_registry *r = wl_display_get_registry(d);
	wl_registry_add_listener(r, &registro, NULL);
	wl_display_roundtrip(d);
	if (comp == NULL || shm == NULL || wm == NULL) {
		fprintf(stderr, "dano-cliente: faltam globais\n");
		return 1;
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	printf("pronto inicio\n");
	char linha[256];
	struct pollfd p[2] = {
		{ .fd = 0, .events = POLLIN },
		{ .fd = wl_display_get_fd(d), .events = POLLIN },
	};
	for (;;) {
		/* Os eventos (os pings, o menu fechado) enquanto espera o pedido. */
		wl_display_flush(d);
		if (poll(p, 2, -1) < 0 && errno != EINTR)
			return 1;
		if (p[1].revents & (POLLIN | POLLHUP | POLLERR))
			passo(0);
		if (!(p[0].revents & (POLLIN | POLLHUP)))
			continue;
		if (fgets(linha, sizeof(linha), stdin) == NULL)
			break;
		int n, x, y, w, h;
		if (sscanf(linha, "janela %d %d %d", &n, &w, &h) == 3 && n >= 0 && n < 4 && w > 0 && h > 0)
			janela(n, w, h);
		else if (sscanf(linha, "pedaco %d %d %d %d %d", &n, &x, &y, &w, &h) == 5 && n >= 0 && n < 4)
			pedaco(n, x, y, w, h);
		else if (sscanf(linha, "popup %d %d %d %d %d", &n, &x, &y, &w, &h) == 5 && n >= 0 && n < 4)
			popup(n, x, y, w, h);
		else if (strncmp(linha, "fecha", 5) == 0)
			fecha();
		else if (strncmp(linha, "sair", 4) == 0)
			break;
		else
			printf("erro: pedido '%s'\n", linha);
	}
	wl_display_disconnect(d);
	return 0;
}
