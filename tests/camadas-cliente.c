/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Um cliente Wayland de teste para a tela de bloqueio e as camadas do
 * lume-moldura (veja tests/moldura.sh).
 *
 *   tests/camadas-cliente PASTA        (uma tela de 1280x800)
 *   tests/camadas-cliente --telas PASTA (1280x800 e 1920x1200 em 1,5)
 *   tests/camadas-cliente --hotplug PASTA (duas de 1280x800)
 *
 * Com uma tela, abre uma janela e confere:
 *
 *   - zwlr_layer_shell_v1: um painel no alto (âncora em cima, à esquerda e
 *     à direita, set_size 0x40, zona exclusiva 40) recebe a largura da
 *     tela no configure, e a janela maximizada começa 40 abaixo do painel
 *     da moldura (30 + 40); sem o painel, a área volta; set_size 0 sem a
 *     âncora dos dois lados é erro do protocolo (invalid_size); uma
 *     superfície overlay com o teclado exclusive tira o teclado da janela
 *     (e devolve ao sumir); uma on_demand recebe o teclado com um clique e
 *     o devolve com um clique na janela; um menu (xdg_popup) de uma camada aparece no
 *     lugar do xdg_positioner e recebe o ponteiro;
 *   - ext_session_lock_manager_v1: o lock recebe locked; a janela perde o
 *     teclado; o --estado diz bloqueada=sim bloqueio=cliente; a superfície
 *     de bloqueio recebe o configure com o tamanho da tela e, com o
 *     buffer, o teclado, o ponteiro e as teclas; os atalhos da moldura
 *     (Super+Espaço, Alt+F4, Ctrl+Alt+Backspace) e o menu não valem; a
 *     área de transferência é recusada; um segundo lock recebe finished;
 *     unlock_and_destroy destrava e o teclado volta à janela; o programa
 *     que morre sem unlock deixa bloqueio=sem-programa, um lock novo
 *     assume, e "destravar" pelo controle solta; o tamanho errado é erro
 *     do protocolo (dimensions_mismatch).
 *
 * As fotos (o controle "foto") ficam em PASTA; o tests/moldura.sh confere
 * os pixels pela linha "janela X Y W H" que este programa escreve.
 *
 * Com duas telas: uma superfície de bloqueio por tela, cada uma com o
 * tamanho lógico dela; o teclado fica na da tela onde estava (mover o
 * ponteiro não muda) e passa para a outra com um clique; destruída uma, o
 * teclado volta para a outra e a tela dela fica só com o papel.
 *
 * Com --hotplug, os monitores que saem e chegam com a moldura aberta (o
 * controle "telas menos" e "telas mais", com telas de mentira): a tela de
 * uma janela e de um painel de camada sai (o global_remove do wl_output,
 * o closed do painel, a janela na primeira tela); uma tela nova chega (um
 * wl_output novo); com a tela bloqueada nas duas, uma sai e o bloqueio
 * continua na outra.
 *
 * O controle é o socket $XDG_RUNTIME_DIR/$WAYLAND_DISPLAY.lume. Escreve
 * "ok ..." ou "FALHOU ..." para cada passo; sai com 0 se tudo deu certo.
 *
 * Compilar: o wayland-scanner gera client-header e private-code do
 * xdg-shell, do ext-session-lock-v1 e do wlr-layer-shell-unstable-v1
 * (veja o .github/workflows/verificar.yml).
 */
#define _GNU_SOURCE
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>

#include <errno.h>
#include <poll.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <wayland-client.h>

#include "ext-session-lock-v1-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

static int falhas;
static const char *pasta = ".";

static void
ok(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void
falhou(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static void
ok(const char *fmt, ...)
{
	va_list a;
	va_start(a, fmt);
	printf("  ok    ");
	vprintf(fmt, a);
	printf("\n");
	fflush(stdout);
	va_end(a);
}

static void
falhou(const char *fmt, ...)
{
	va_list a;
	va_start(a, fmt);
	printf("  FALHOU ");
	vprintf(fmt, a);
	printf("\n");
	fflush(stdout);
	va_end(a);
	falhas++;
}

static int64_t
agora_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* --- o controle da moldura ---------------------------------------------------- */

/* Manda um pedido e guarda a resposta em "resp" (pode ser NULL). */
static bool
controle_ler(const char *pedido, char *resp, size_t tam)
{
	const char *dir = getenv("XDG_RUNTIME_DIR"), *w = getenv("WAYLAND_DISPLAY");
	struct sockaddr_un sun = { .sun_family = AF_UNIX };
	char buf[8192];
	size_t n = 0;
	ssize_t r;

	if (resp == NULL) {
		resp = buf;
		tam = sizeof(buf);
	}
	resp[0] = '\0';
	if (dir == NULL || w == NULL)
		return false;
	snprintf(sun.sun_path, sizeof(sun.sun_path), "%s/%s.lume", dir, w);
	int s = socket(AF_UNIX, SOCK_STREAM, 0);
	if (s < 0 || connect(s, (struct sockaddr *)&sun, sizeof(sun)) != 0) {
		if (s >= 0)
			close(s);
		return false;
	}
	if (write(s, pedido, strlen(pedido)) < 0) {
		close(s);
		return false;
	}
	while (n < tam - 1 && (r = read(s, resp + n, tam - 1 - n)) > 0)
		n += (size_t)r;
	resp[n] = '\0';
	close(s);
	return strncmp(resp, "ok", 2) == 0 || strstr(resp, "fim\n") != NULL;
}

static bool
controle(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static bool
controle(const char *fmt, ...)
{
	char pedido[512];
	va_list a;
	va_start(a, fmt);
	vsnprintf(pedido, sizeof(pedido), fmt, a);
	va_end(a);
	return controle_ler(pedido, NULL, 0);
}

/* Um campo do --estado (bloqueada=sim): o valor em "v". */
static const char *
estado(const char *campo)
{
	static char resp[2048], v[128];
	char chave[64];
	v[0] = '\0';
	if (!controle_ler("estado\n", resp, sizeof(resp)))
		return v;
	snprintf(chave, sizeof(chave), " %s=", campo);
	const char *p = strstr(resp, chave);
	if (p == NULL)
		return v;
	p += strlen(chave);
	size_t n = strcspn(p, " \n");
	if (n >= sizeof(v))
		n = sizeof(v) - 1;
	memcpy(v, p, n);
	v[n] = '\0';
	return v;
}

static void
tecla(int codigo)
{
	controle("tecla %d 1\n", codigo);
	controle("tecla %d 0\n", codigo);
}

/* Aperta as teclas na ordem e solta ao contrário (um atalho). */
static void
atalho(const int *t, int n)
{
	for (int i = 0; i < n; i++)
		controle("tecla %d 1\n", t[i]);
	for (int i = n - 1; i >= 0; i--)
		controle("tecla %d 0\n", t[i]);
}

/* --- uma conexão com a moldura -------------------------------------------------- */

struct con {
	struct wl_display *dpy;
	struct wl_compositor *comp;
	struct wl_shm *shm;
	struct wl_seat *seat;
	struct wl_keyboard *kbd;
	struct wl_pointer *ptr;
	struct wl_output *saidas[4];
	uint32_t saida_nome[4];		/* o nome do global de cada uma */
	int nsaidas, removidas;
	struct xdg_wm_base *wm;
	struct ext_session_lock_manager_v1 *trancas;
	struct zwlr_layer_shell_v1 *camadas;
	struct wl_data_device_manager *dados;
	struct wl_surface *foco_t, *foco_p;	/* quem tem o teclado e o ponteiro */
	struct wl_surface *ultima_tecla;	/* a superfície da última tecla */
	int teclas;
};

static void
global(void *d, struct wl_registry *r, uint32_t nome, const char *iface, uint32_t v)
{
	struct con *c = d;
	if (strcmp(iface, "wl_compositor") == 0)
		c->comp = wl_registry_bind(r, nome, &wl_compositor_interface, 4);
	else if (strcmp(iface, "wl_shm") == 0)
		c->shm = wl_registry_bind(r, nome, &wl_shm_interface, 1);
	else if (strcmp(iface, "wl_seat") == 0)
		c->seat = wl_registry_bind(r, nome, &wl_seat_interface, v < 5 ? v : 5);
	else if (strcmp(iface, "wl_output") == 0 && c->nsaidas < 4) {
		c->saida_nome[c->nsaidas] = nome;
		c->saidas[c->nsaidas++] = wl_registry_bind(r, nome, &wl_output_interface, 1);
	}
	else if (strcmp(iface, "xdg_wm_base") == 0)
		c->wm = wl_registry_bind(r, nome, &xdg_wm_base_interface, 1);
	else if (strcmp(iface, "ext_session_lock_manager_v1") == 0)
		c->trancas = wl_registry_bind(r, nome, &ext_session_lock_manager_v1_interface, 1);
	else if (strcmp(iface, "zwlr_layer_shell_v1") == 0 && v >= 4)
		c->camadas = wl_registry_bind(r, nome, &zwlr_layer_shell_v1_interface, 4);
	else if (strcmp(iface, "wl_data_device_manager") == 0)
		c->dados = wl_registry_bind(r, nome, &wl_data_device_manager_interface, 3);
}

static void
global_saiu(void *d, struct wl_registry *r, uint32_t nome)
{
	struct con *c = d;
	(void)r;
	for (int i = 0; i < c->nsaidas; i++)
		if (c->saida_nome[i] == nome)
			c->removidas++;
}

static const struct wl_registry_listener registro = { global, global_saiu };

static void
k_mapa(void *d, struct wl_keyboard *k, uint32_t f, int32_t fd, uint32_t t)
{
	(void)d; (void)k; (void)f; (void)t;
	close(fd);
}

static void
k_entrou(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sup, struct wl_array *a)
{
	(void)k; (void)s; (void)a;
	((struct con *)d)->foco_t = sup;
}

static void
k_saiu(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sup)
{
	struct con *c = d;
	(void)k; (void)s;
	if (c->foco_t == sup)
		c->foco_t = NULL;
}

static void
k_tecla(void *d, struct wl_keyboard *k, uint32_t s, uint32_t t, uint32_t tecla, uint32_t e)
{
	struct con *c = d;
	(void)k; (void)s; (void)t; (void)tecla; (void)e;
	c->teclas++;
	c->ultima_tecla = c->foco_t;
}

static void
k_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t a, uint32_t b, uint32_t e, uint32_t g)
{
	(void)d; (void)k; (void)s; (void)a; (void)b; (void)e; (void)g;
}

static void
k_repetir(void *d, struct wl_keyboard *k, int32_t r, int32_t a)
{
	(void)d; (void)k; (void)r; (void)a;
}

static const struct wl_keyboard_listener teclado = { k_mapa, k_entrou, k_saiu, k_tecla,
    k_mods, k_repetir };

static void
p_entrou(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sup, wl_fixed_t x,
    wl_fixed_t y)
{
	(void)p; (void)s; (void)x; (void)y;
	((struct con *)d)->foco_p = sup;
}

static void
p_saiu(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sup)
{
	struct con *c = d;
	(void)p; (void)s;
	if (c->foco_p == sup)
		c->foco_p = NULL;
}

static void
p_moveu(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y)
{
	(void)d; (void)p; (void)t; (void)x; (void)y;
}

static void
p_botao(void *d, struct wl_pointer *p, uint32_t s, uint32_t t, uint32_t b, uint32_t e)
{
	(void)d; (void)p; (void)s; (void)t; (void)b; (void)e;
}

static void
p_eixo(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v)
{
	(void)d; (void)p; (void)t; (void)a; (void)v;
}

static void
p_quadro(void *d, struct wl_pointer *p)
{
	(void)d; (void)p;
}

static void
p_fonte(void *d, struct wl_pointer *p, uint32_t f)
{
	(void)d; (void)p; (void)f;
}

static void
p_parou(void *d, struct wl_pointer *p, uint32_t t, uint32_t a)
{
	(void)d; (void)p; (void)t; (void)a;
}

static void
p_discreto(void *d, struct wl_pointer *p, uint32_t a, int32_t v)
{
	(void)d; (void)p; (void)a; (void)v;
}

static const struct wl_pointer_listener ponteiro = { p_entrou, p_saiu, p_moveu, p_botao,
    p_eixo, p_quadro, p_fonte, p_parou, p_discreto, NULL, NULL };

static void
ping(void *d, struct xdg_wm_base *w, uint32_t s)
{
	(void)d;
	xdg_wm_base_pong(w, s);
}

static const struct xdg_wm_base_listener wm_ouvir = { ping };

static bool
abrir(struct con *c)
{
	memset(c, 0, sizeof(*c));
	c->dpy = wl_display_connect(NULL);
	if (c->dpy == NULL)
		return false;
	struct wl_registry *r = wl_display_get_registry(c->dpy);
	wl_registry_add_listener(r, &registro, c);
	wl_display_roundtrip(c->dpy);
	if (!c->comp || !c->shm || !c->seat || !c->nsaidas || !c->wm || !c->trancas) {
		printf("  FALHOU falta: %s%s%s%s%s%s\n", c->comp ? "" : "wl_compositor ",
		    c->shm ? "" : "wl_shm ", c->seat ? "" : "wl_seat ", c->nsaidas ? "" : "wl_output ",
		    c->wm ? "" : "xdg_wm_base ", c->trancas ? "" : "ext_session_lock_manager_v1");
		return false;
	}
	xdg_wm_base_add_listener(c->wm, &wm_ouvir, c);
	c->kbd = wl_seat_get_keyboard(c->seat);
	wl_keyboard_add_listener(c->kbd, &teclado, c);
	c->ptr = wl_seat_get_pointer(c->seat);
	wl_pointer_add_listener(c->ptr, &ponteiro, c);
	wl_display_roundtrip(c->dpy);
	return true;
}

/* Despacha até *cond ficar verdadeiro ou o prazo (ms) passar. Falso também
 * se a conexão caiu (um erro do protocolo). */
static bool
esperar(struct con *c, const int *cond, int ms)
{
	int64_t fim = agora_ms() + ms;
	if (wl_display_dispatch_pending(c->dpy) < 0)
		return false;
	while (cond == NULL || !*cond) {
		while (wl_display_prepare_read(c->dpy) != 0)
			if (wl_display_dispatch_pending(c->dpy) < 0)
				return false;
		if (cond != NULL && *cond) {
			wl_display_cancel_read(c->dpy);
			break;
		}
		if (wl_display_flush(c->dpy) < 0 && errno != EAGAIN) {
			wl_display_cancel_read(c->dpy);
			return false;
		}
		int64_t falta = fim - agora_ms();
		if (falta <= 0) {
			wl_display_cancel_read(c->dpy);
			return cond == NULL;
		}
		struct pollfd p = { .fd = wl_display_get_fd(c->dpy), .events = POLLIN };
		if (poll(&p, 1, (int)falta) > 0) {
			if (wl_display_read_events(c->dpy) < 0)
				return false;
		} else {
			wl_display_cancel_read(c->dpy);
		}
		if (wl_display_dispatch_pending(c->dpy) < 0)
			return false;
	}
	return true;
}

static void
dormir(struct con *c, int ms)
{
	esperar(c, NULL, ms);
}

/* Espera "foco_t == s" (ou "foco_p", com ponteiro). */
static bool
esperar_foco(struct con *c, struct wl_surface *s, bool ponteiro_, int ms)
{
	int64_t fim = agora_ms() + ms;
	for (;;) {
		struct wl_surface *f = ponteiro_ ? c->foco_p : c->foco_t;
		if (f == s)
			return true;
		if (agora_ms() >= fim)
			return false;
		if (!esperar(c, NULL, 50))
			return false;
	}
}

/* Um buffer de uma cor (XRGB). */
static struct wl_buffer *
buffer(struct con *c, int w, int h, uint32_t cor)
{
	int passo = w * 4;
	size_t tam = (size_t)passo * (size_t)h;
	int fd = memfd_create("camadas-cliente", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, (off_t)tam) != 0)
		exit(1);
	uint32_t *px = mmap(NULL, tam, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (px == MAP_FAILED)
		exit(1);
	for (size_t i = 0; i < tam / 4; i++)
		px[i] = cor;
	munmap(px, tam);
	struct wl_shm_pool *pool = wl_shm_create_pool(c->shm, fd, (int32_t)tam);
	struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, w, h, passo, WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	return b;
}

static void
pintar(struct con *c, struct wl_surface *s, int w, int h, uint32_t cor)
{
	wl_surface_attach(s, buffer(c, w, h, cor), 0, 0);
	wl_surface_damage_buffer(s, 0, 0, w, h);
	wl_surface_commit(s);
}

/* O código do último erro do protocolo, se foi na interface "i". */
static int
erro_em(struct con *c, const struct wl_interface *i)
{
	const struct wl_interface *qual = NULL;
	uint32_t id;
	if (wl_display_get_error(c->dpy) != EPROTO)
		return -1;
	uint32_t cod = wl_display_get_protocol_error(c->dpy, &qual, &id);
	return qual == i ? (int)cod : -2;
}

/* --- uma janela ----------------------------------------------------------------- */

struct janela {
	struct con *c;
	struct wl_surface *s;
	struct xdg_surface *x;
	struct xdg_toplevel *t;
	int configurou, fechar, maximizada;
	int w, h;			/* o último configure do toplevel */
	uint32_t serial;
};

static void
j_xsup(void *d, struct xdg_surface *x, uint32_t s)
{
	struct janela *j = d;
	(void)x;
	j->serial = s;
	j->configurou = 1;
}

static const struct xdg_surface_listener j_xsup_ouvir = { j_xsup };

static void
j_top(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *e)
{
	struct janela *j = d;
	uint32_t *st;
	(void)t;
	j->w = w;
	j->h = h;
	j->maximizada = 0;
	wl_array_for_each(st, e)
		if (*st == XDG_TOPLEVEL_STATE_MAXIMIZED)
			j->maximizada = 1;
}

static void
j_fechar(void *d, struct xdg_toplevel *t)
{
	(void)t;
	((struct janela *)d)->fechar = 1;
}

static const struct xdg_toplevel_listener j_top_ouvir = { .configure = j_top, .close = j_fechar };

static bool
janela_abrir(struct con *c, struct janela *j, int w, int h, uint32_t cor)
{
	memset(j, 0, sizeof(*j));
	j->c = c;
	j->s = wl_compositor_create_surface(c->comp);
	j->x = xdg_wm_base_get_xdg_surface(c->wm, j->s);
	xdg_surface_add_listener(j->x, &j_xsup_ouvir, j);
	j->t = xdg_surface_get_toplevel(j->x);
	xdg_toplevel_add_listener(j->t, &j_top_ouvir, j);
	xdg_toplevel_set_title(j->t, "Camadas");
	xdg_toplevel_set_app_id(j->t, "camadas-cliente");
	wl_surface_commit(j->s);
	if (!esperar(c, &j->configurou, 5000))
		return false;
	xdg_surface_ack_configure(j->x, j->serial);
	j->configurou = 0;
	pintar(c, j->s, w, h, cor);
	return esperar_foco(c, j->s, false, 5000);
}

/* A linha da janela no controle: x, y, w, h. */
static bool
janela_lugar(int *x, int *y, int *w, int *h)
{
	char resp[8192];
	controle_ler("janelas\n", resp, sizeof(resp));
	for (char *ctx, *l = strtok_r(resp, "\n", &ctx); l; l = strtok_r(NULL, "\n", &ctx)) {
		int id;
		char app[128], tit[128];
		if (sscanf(l, "%d\t%127[^\t]\t%127[^\t]\t%d\t%d\t%d\t%d", &id, app, tit, x, y, w, h) == 7 &&
		    strcmp(app, "camadas-cliente") == 0)
			return true;
	}
	return false;
}

/* --- as camadas ------------------------------------------------------------------ */

struct camada {
	struct wl_surface *s;
	struct zwlr_layer_surface_v1 *l;
	int configurou, fechada;
	uint32_t serial, w, h;
};

static void
c_config(void *d, struct zwlr_layer_surface_v1 *l, uint32_t s, uint32_t w, uint32_t h)
{
	struct camada *c = d;
	(void)l;
	c->serial = s;
	c->w = w;
	c->h = h;
	c->configurou = 1;
}

static void
c_fechada(void *d, struct zwlr_layer_surface_v1 *l)
{
	(void)l;
	((struct camada *)d)->fechada = 1;
}

static const struct zwlr_layer_surface_v1_listener c_ouvir = { c_config, c_fechada };

static void
camada_criar(struct con *k, struct camada *c, uint32_t nivel, const char *nome)
{
	memset(c, 0, sizeof(*c));
	c->s = wl_compositor_create_surface(k->comp);
	c->l = zwlr_layer_shell_v1_get_layer_surface(k->camadas, c->s, k->saidas[0], nivel, nome);
	zwlr_layer_surface_v1_add_listener(c->l, &c_ouvir, c);
}

/* O commit inicial, o configure, o ack e o buffer do tamanho dado (0: o do
 * configure). */
static bool
camada_mapear(struct con *k, struct camada *c, int w, int h, uint32_t cor)
{
	wl_surface_commit(c->s);
	if (!esperar(k, &c->configurou, 5000))
		return false;
	zwlr_layer_surface_v1_ack_configure(c->l, c->serial);
	pintar(k, c->s, w ? w : (int)c->w, h ? h : (int)c->h, cor);
	wl_display_roundtrip(k->dpy);
	return true;
}

static void
camada_destruir(struct camada *c)
{
	zwlr_layer_surface_v1_destroy(c->l);
	wl_surface_destroy(c->s);
}

/* --- o bloqueio ------------------------------------------------------------------ */

struct tranca {
	struct ext_session_lock_v1 *l;
	int locked, finished;
};

static void
t_locked(void *d, struct ext_session_lock_v1 *l)
{
	(void)l;
	((struct tranca *)d)->locked = 1;
}

static void
t_finished(void *d, struct ext_session_lock_v1 *l)
{
	(void)l;
	((struct tranca *)d)->finished = 1;
}

static const struct ext_session_lock_v1_listener t_ouvir = { t_locked, t_finished };

static void
trancar(struct con *c, struct tranca *t)
{
	memset(t, 0, sizeof(*t));
	t->l = ext_session_lock_manager_v1_lock(c->trancas);
	ext_session_lock_v1_add_listener(t->l, &t_ouvir, t);
}

struct sup_tranca {
	struct wl_surface *s;
	struct ext_session_lock_surface_v1 *ls;
	int configurou;
	uint32_t serial, w, h;
};

static void
st_config(void *d, struct ext_session_lock_surface_v1 *ls, uint32_t s, uint32_t w, uint32_t h)
{
	struct sup_tranca *t = d;
	(void)ls;
	t->serial = s;
	t->w = w;
	t->h = h;
	t->configurou = 1;
}

static const struct ext_session_lock_surface_v1_listener st_ouvir = { st_config };

static bool
sup_trancar(struct con *c, struct tranca *t, struct sup_tranca *st, struct wl_output *o)
{
	memset(st, 0, sizeof(*st));
	st->s = wl_compositor_create_surface(c->comp);
	st->ls = ext_session_lock_v1_get_lock_surface(t->l, st->s, o);
	ext_session_lock_surface_v1_add_listener(st->ls, &st_ouvir, st);
	return esperar(c, &st->configurou, 5000);
}

/* Uma foto da tela, depois de o quadro assentar (a viscosidade). */
static bool
foto(const char *nome)
{
	usleep(500000);
	return controle("foto %s/%s\n", pasta, nome);
}

/* O lugar que o configure de um menu deu. */
struct lugar {
	int x, y, w, h;
};

static void
m_config(void *d, struct xdg_popup *p, int32_t x, int32_t y, int32_t w, int32_t h)
{
	struct lugar *l = d;
	(void)p;
	l->x = x;
	l->y = y;
	l->w = w;
	l->h = h;
}

static void
m_feito(void *d, struct xdg_popup *p)
{
	(void)d; (void)p;
}

static void
m_reposto(void *d, struct xdg_popup *p, uint32_t t)
{
	(void)d; (void)p; (void)t;
}

static const struct xdg_popup_listener menu_ouvir = { m_config, m_feito, m_reposto };

/* --- os testes das camadas -------------------------------------------------------- */

static struct camada painel;

static void
testar_camadas(struct con *a, struct janela *j)
{
	if (a->camadas == NULL) {
		falhou("sem o zwlr_layer_shell_v1 (versão 4)");
		return;
	}
	/* 1. Um painel no alto, com a zona exclusiva de 40. */
	camada_criar(a, &painel, ZWLR_LAYER_SHELL_V1_LAYER_TOP, "painel");
	zwlr_layer_surface_v1_set_anchor(painel.l, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
	    ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
	zwlr_layer_surface_v1_set_size(painel.l, 0, 40);
	zwlr_layer_surface_v1_set_exclusive_zone(painel.l, 40);
	if (camada_mapear(a, &painel, 0, 0, 0xff000000) && painel.w == 1280 && painel.h == 40)
		ok("o painel de camada: o configure dá a largura da tela (1280x40)");
	else
		falhou("o configure do painel (%ux%u)", painel.w, painel.h);
	if (strcmp(estado("camadas"), "1") == 0)
		ok("o --estado conta a camada (camadas=1)");
	else
		falhou("o --estado das camadas (%s)", estado("camadas"));

	/* 2. A janela maximizada começa abaixo do painel da moldura (30) e da
	 * zona exclusiva (40). */
	j->configurou = 0;
	xdg_toplevel_set_maximized(j->t);
	esperar(a, &j->configurou, 3000);
	int x = -1, y = -1, w = 0, h = 0;
	if (j->configurou && j->maximizada) {
		xdg_surface_ack_configure(j->x, j->serial);
		pintar(a, j->s, j->w, j->h, 0xff000000);
		wl_display_roundtrip(a->dpy);
		dormir(a, 200);
		janela_lugar(&x, &y, &w, &h);
	}
	if (j->maximizada && j->w == 1280 && j->h == 730 && x == 0 && y == 70)
		ok("maximizada com o painel: %dx%d em %d,%d (o painel da moldura, 30, mais a zona, 40)",
		    j->w, j->h, x, y);
	else
		falhou("maximizada com o painel (configure %dx%d max=%d; em %d,%d)", j->w, j->h,
		    j->maximizada, x, y);

	/* Sem o painel, a área volta (a maximizada acompanha). */
	j->configurou = 0;
	camada_destruir(&painel);
	esperar(a, &j->configurou, 3000);
	if (j->configurou && j->h == 770)
		ok("o painel saiu: a maximizada volta a 1280x%d", j->h);
	else
		falhou("o painel saiu: a maximizada ficou em %dx%d", j->w, j->h);
	if (j->configurou) {
		xdg_surface_ack_configure(j->x, j->serial);
		pintar(a, j->s, j->w, j->h, 0xff000000);
	}
	/* De volta ao tamanho de antes. */
	j->configurou = 0;
	xdg_toplevel_unset_maximized(j->t);
	esperar(a, &j->configurou, 3000);
	xdg_surface_ack_configure(j->x, j->serial);
	pintar(a, j->s, j->w > 0 ? j->w : 400, j->h > 0 ? j->h : 300, 0xff000000);
	wl_display_roundtrip(a->dpy);

	/* O painel de novo (fica para as fotos do bloqueio). */
	camada_criar(a, &painel, ZWLR_LAYER_SHELL_V1_LAYER_TOP, "painel");
	zwlr_layer_surface_v1_set_anchor(painel.l, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
	    ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
	zwlr_layer_surface_v1_set_size(painel.l, 0, 40);
	zwlr_layer_surface_v1_set_exclusive_zone(painel.l, 40);
	camada_mapear(a, &painel, 0, 0, 0xff000000);

	/* 3. set_size 0 sem as duas âncoras daquela direção: erro. */
	struct con e;
	if (abrir(&e) && e.camadas != NULL) {
		struct camada c;
		camada_criar(&e, &c, ZWLR_LAYER_SHELL_V1_LAYER_TOP, "errada");
		zwlr_layer_surface_v1_set_anchor(c.l, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP);
		zwlr_layer_surface_v1_set_size(c.l, 0, 40);
		wl_surface_commit(c.s);
		wl_display_roundtrip(e.dpy);
		int cod = erro_em(&e, &zwlr_layer_surface_v1_interface);
		if (cod == ZWLR_LAYER_SURFACE_V1_ERROR_INVALID_SIZE)
			ok("set_size 0 sem a âncora dos dois lados: erro invalid_size");
		else
			falhou("set_size 0 sem âncora dupla: o erro foi %d", cod);
		wl_display_disconnect(e.dpy);
	} else {
		falhou("a segunda conexão (o erro do set_size)");
	}

	/* 4. Uma overlay com o teclado exclusive: o teclado sai da janela. */
	struct camada q;
	camada_criar(a, &q, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "senha");
	zwlr_layer_surface_v1_set_size(q.l, 200, 100);
	zwlr_layer_surface_v1_set_keyboard_interactivity(q.l,
	    ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
	camada_mapear(a, &q, 0, 0, 0xff404040);
	if (esperar_foco(a, q.s, false, 3000)) {
		tecla(30);
		dormir(a, 200);
		if (a->ultima_tecla == q.s)
			ok("exclusive: a overlay tirou o teclado da janela (e recebe as teclas)");
		else
			falhou("exclusive: a tecla foi para outra superfície");
	} else {
		falhou("exclusive: o teclado não foi para a overlay");
	}
	/* Um clique na janela não devolve o teclado (a overlay segura). */
	controle("mover %d %d\n", 380, 220);
	controle("botao esq 1\n");
	controle("botao esq 0\n");
	dormir(a, 200);
	if (a->foco_t == q.s)
		ok("exclusive: um clique na janela não tira o teclado da overlay");
	else
		falhou("exclusive: o clique levou o teclado");
	camada_destruir(&q);
	if (esperar_foco(a, j->s, false, 3000))
		ok("a overlay sumiu: o teclado voltou para a janela");
	else
		falhou("a overlay sumiu, e o teclado não voltou para a janela");

	/* 4b. Uma on_demand: o teclado com um clique nela, e de volta à janela
	 * com um clique na janela. */
	struct camada od;
	camada_criar(a, &od, ZWLR_LAYER_SHELL_V1_LAYER_TOP, "doca");
	zwlr_layer_surface_v1_set_anchor(od.l, ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM);
	zwlr_layer_surface_v1_set_size(od.l, 200, 40);
	zwlr_layer_surface_v1_set_keyboard_interactivity(od.l,
	    ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND);
	camada_mapear(a, &od, 0, 0, 0xff303030);
	dormir(a, 200);
	bool antes = a->foco_t == j->s;
	controle("mover %d %d\n", 640, 800 - 20);	/* no meio, embaixo */
	controle("botao esq 1\n");
	controle("botao esq 0\n");
	bool clicou = esperar_foco(a, od.s, false, 2000);
	controle("mover %d %d\n", 380, 220);
	controle("botao esq 1\n");
	controle("botao esq 0\n");
	if (antes && clicou && esperar_foco(a, j->s, false, 2000))
		ok("on_demand: o teclado vai para a camada com um clique, e volta com um clique na janela");
	else
		falhou("on_demand (sem clique: %s; com clique: %s; depois: %s)", antes ? "janela" : "outra",
		    clicou ? "camada" : "outra", a->foco_t == j->s ? "janela" : "outra");
	camada_destruir(&od);
	wl_display_roundtrip(a->dpy);

	/* 5. Um menu (xdg_popup) de uma camada. */
	struct camada r;
	camada_criar(a, &r, ZWLR_LAYER_SHELL_V1_LAYER_TOP, "barra");
	zwlr_layer_surface_v1_set_anchor(r.l, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
	    ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT);
	zwlr_layer_surface_v1_set_size(r.l, 300, 40);
	camada_mapear(a, &r, 0, 0, 0xff000000);
	struct wl_surface *ps = wl_compositor_create_surface(a->comp);
	struct xdg_surface *px = xdg_wm_base_get_xdg_surface(a->wm, ps);
	struct janela pj = { 0 };
	xdg_surface_add_listener(px, &j_xsup_ouvir, &pj);
	struct xdg_positioner *pos = xdg_wm_base_create_positioner(a->wm);
	xdg_positioner_set_size(pos, 120, 80);
	xdg_positioner_set_anchor_rect(pos, 10, 40, 1, 1);
	xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_TOP_LEFT);
	xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	struct xdg_popup *pp = xdg_surface_get_popup(px, NULL, pos);
	zwlr_layer_surface_v1_get_popup(r.l, pp);
	xdg_positioner_destroy(pos);
	wl_surface_commit(ps);
	esperar(a, &pj.configurou, 3000);
	xdg_surface_ack_configure(px, pj.serial);
	pintar(a, ps, 120, 80, 0xff202020);
	wl_display_roundtrip(a->dpy);
	dormir(a, 200);
	/* A barra fica abaixo da zona do painel (0 se afasta das zonas):
	 * 70; o menu, 40 abaixo dela e 10 à direita. */
	controle("mover %d %d\n", 15, 70 + 45);
	dormir(a, 200);
	if (pj.configurou && strcmp(estado("menus"), "1") == 0 && a->foco_p == ps)
		ok("o menu da camada aparece (menus=1) em 10,110 e recebe o ponteiro");
	else
		falhou("o menu da camada (menus=%s, ponteiro %s)", estado("menus"),
		    a->foco_p == ps ? "nele" : a->foco_p == r.s ? "na barra" : "fora");
	controle("mover %d %d\n", 150, 70 + 20);
	dormir(a, 200);
	if (a->foco_p == r.s)
		ok("a barra de camada recebe o ponteiro (em cima, abaixo da zona do painel)");
	else
		falhou("a barra de camada não recebeu o ponteiro");

	/* 6. O menu de uma camada no canto direito escorrega para caber na
	 * tela (pelo canto da camada, não pelo da tela). */
	struct camada rel;
	camada_criar(a, &rel, ZWLR_LAYER_SHELL_V1_LAYER_TOP, "relogio");
	zwlr_layer_surface_v1_set_anchor(rel.l, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
	    ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
	zwlr_layer_surface_v1_set_size(rel.l, 100, 30);
	camada_mapear(a, &rel, 0, 0, 0xff000000);
	struct wl_surface *ms = wl_compositor_create_surface(a->comp);
	struct xdg_surface *mx = xdg_wm_base_get_xdg_surface(a->wm, ms);
	struct janela mj = { 0 };
	xdg_surface_add_listener(mx, &j_xsup_ouvir, &mj);
	pos = xdg_wm_base_create_positioner(a->wm);
	xdg_positioner_set_size(pos, 200, 50);
	xdg_positioner_set_anchor_rect(pos, 50, 30, 1, 1);
	xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_TOP_LEFT);
	xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	xdg_positioner_set_constraint_adjustment(pos, XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X);
	struct xdg_popup *mp = xdg_surface_get_popup(mx, NULL, pos);
	struct lugar lm = { 0 };
	xdg_popup_add_listener(mp, &menu_ouvir, &lm);
	zwlr_layer_surface_v1_get_popup(rel.l, mp);
	xdg_positioner_destroy(pos);
	wl_surface_commit(ms);
	esperar(a, &mj.configurou, 3000);
	/* A camada fica em 1180,70; o menu iria a 1230 e passa da tela: volta
	 * para 1080, que é -100 em relação à camada. */
	if (mj.configurou && lm.x == -100 && lm.y == 30)
		ok("o menu da camada do canto escorrega para dentro da tela (%d,%d na camada)", lm.x, lm.y);
	else
		falhou("o menu da camada do canto (%d,%d)", lm.x, lm.y);
	xdg_popup_destroy(mp);
	xdg_surface_destroy(mx);
	wl_surface_destroy(ms);
	camada_destruir(&rel);

	controle("mover %d %d\n", 640, 400);
	/* A barra e o menu ficam para as fotos do bloqueio. */
}

/* --- uma fonte da área de transferência (recusada com a tela bloqueada) --- */

static void
f_alvo(void *d, struct wl_data_source *f, const char *t)
{
	(void)d; (void)f; (void)t;
}

static void
f_enviar(void *d, struct wl_data_source *f, const char *t, int32_t fd)
{
	(void)d; (void)f; (void)t;
	close(fd);
}

static void
f_cancelada(void *d, struct wl_data_source *f)
{
	(void)f;
	*(int *)d = 1;
}

static const struct wl_data_source_listener fonte_ouvir = { .target = f_alvo, .send = f_enviar,
    .cancelled = f_cancelada };

/* --- os testes do bloqueio --------------------------------------------------------- */

static void
testar_bloqueio(struct con *a, struct janela *j)
{
	int x, y, w, h;
	if (janela_lugar(&x, &y, &w, &h))
		printf("janela %d %d %d %d\n", x, y, w, h);
	else
		falhou("a janela não está na lista");
	foto("bloqueio-1-antes.png");

	/* 1. O lock: locked, e a janela perde o teclado. */
	struct tranca t1;
	trancar(a, &t1);
	esperar(a, &t1.locked, 5000);
	if (t1.locked && !t1.finished)
		ok("lock: locked chegou (depois de um quadro sem a sessão)");
	else
		falhou("lock: locked não chegou");
	dormir(a, 100);
	if (a->foco_t == NULL && a->foco_p == NULL)
		ok("bloqueada: a janela perdeu o teclado e o ponteiro");
	else
		falhou("bloqueada: a janela ainda tem o %s", a->foco_t ? "teclado" : "ponteiro");
	if (strcmp(estado("bloqueada"), "sim") == 0 && strcmp(estado("bloqueio"), "cliente") == 0)
		ok("o --estado: bloqueada=sim bloqueio=cliente");
	else
		falhou("o --estado (bloqueada=%s bloqueio=%s)", estado("bloqueada"), estado("bloqueio"));
	foto("bloqueio-2-so-papel.png");

	/* 2. A superfície de bloqueio: o tamanho da tela, o teclado. */
	struct sup_tranca st;
	if (sup_trancar(a, &t1, &st, a->saidas[0]) && st.w == 1280 && st.h == 800)
		ok("a superfície de bloqueio: o configure tem o tamanho da tela (%ux%u)", st.w, st.h);
	else
		falhou("o configure da superfície de bloqueio (%ux%u)", st.w, st.h);
	ext_session_lock_surface_v1_ack_configure(st.ls, st.serial);
	pintar(a, st.s, (int)st.w, (int)st.h, 0xff808080);
	if (esperar_foco(a, st.s, false, 3000))
		ok("o teclado foi para a superfície de bloqueio");
	else
		falhou("o teclado não foi para a superfície de bloqueio");
	foto("bloqueio-3-superficie.png");

	/* 3. O ponteiro e as teclas só vão a ela. */
	controle("mover %d %d\n", x + 20, y + 20);
	if (esperar_foco(a, st.s, true, 2000))
		ok("o ponteiro sobre a janela vai para a superfície de bloqueio");
	else
		falhou("o ponteiro sobre a janela (foi para %s)", a->foco_p == j->s ? "a janela" : "ninguém");
	controle("botao esq 1\n");
	controle("botao esq 0\n");
	a->teclas = 0;
	tecla(30);
	tecla(31);
	dormir(a, 200);
	if (a->teclas == 4 && a->ultima_tecla == st.s)
		ok("as teclas vão para a superfície de bloqueio (%d eventos)", a->teclas);
	else
		falhou("as teclas (%d eventos)", a->teclas);

	/* 4. Os atalhos da moldura não valem. */
	static const int menu[] = { 125, 57 }, fechar[] = { 56, 62 }, sair[] = { 29, 56, 14 },
	    foto_[] = { 99 };
	atalho(menu, 2);
	controle("menu sim\n");
	atalho(fechar, 2);
	atalho(foto_, 1);
	atalho(sair, 3);
	dormir(a, 300);
	if (strcmp(estado("menu"), "fechado") == 0 && !j->fechar &&
	    strcmp(estado("bloqueada"), "sim") == 0)
		ok("bloqueada: Super+Espaço, o menu, Alt+F4, Print e Ctrl+Alt+Backspace não valem");
	else
		falhou("os atalhos com a tela bloqueada (menu=%s, fechar=%d, bloqueada=%s)",
		    estado("menu"), j->fechar, estado("bloqueada"));

	/* 5. A área de transferência é recusada. */
	if (a->dados != NULL) {
		struct wl_data_device *dd = wl_data_device_manager_get_data_device(a->dados, a->seat);
		struct wl_data_source *f = wl_data_device_manager_create_data_source(a->dados);
		int cancelada = 0;
		wl_data_source_offer(f, "text/plain");
		wl_data_source_add_listener(f, &fonte_ouvir, &cancelada);
		wl_data_device_set_selection(dd, f, 0);
		esperar(a, &cancelada, 2000);
		if (cancelada)
			ok("bloqueada: set_selection é recusado (cancelled)");
		else
			falhou("bloqueada: a seleção foi aceita");
		wl_data_source_destroy(f);
		wl_data_device_release(dd);
	}

	/* 6. Um segundo lock, com o primeiro segurando: finished. */
	struct tranca t2;
	trancar(a, &t2);
	esperar(a, &t2.finished, 3000);
	if (t2.finished && !t2.locked)
		ok("um segundo lock enquanto o primeiro segura: finished");
	else
		falhou("o segundo lock (locked=%d finished=%d)", t2.locked, t2.finished);
	ext_session_lock_v1_destroy(t2.l);

	/* 7. Destravar: o teclado volta à janela. */
	ext_session_lock_v1_unlock_and_destroy(t1.l);
	wl_display_roundtrip(a->dpy);
	if (strcmp(estado("bloqueada"), "nao") == 0 && strcmp(estado("bloqueio"), "nenhum") == 0)
		ok("unlock_and_destroy: bloqueada=nao bloqueio=nenhum");
	else
		falhou("unlock_and_destroy (bloqueada=%s bloqueio=%s)", estado("bloqueada"),
		    estado("bloqueio"));
	if (esperar_foco(a, j->s, false, 3000))
		ok("destravada: o teclado voltou para a janela");
	else
		falhou("destravada: o teclado não voltou para a janela");
	ext_session_lock_surface_v1_destroy(st.ls);
	wl_surface_destroy(st.s);
	wl_display_roundtrip(a->dpy);
	foto("bloqueio-4-destravada.png");

	/* 8. O programa morre sem unlock: continua bloqueada. */
	struct con b;
	if (!abrir(&b)) {
		falhou("a segunda conexão");
		return;
	}
	struct tranca tb;
	trancar(&b, &tb);
	esperar(&b, &tb.locked, 5000);
	wl_display_disconnect(b.dpy);
	int64_t fim = agora_ms() + 3000;
	while (strcmp(estado("bloqueio"), "sem-programa") != 0 && agora_ms() < fim)
		usleep(50000);
	if (tb.locked && strcmp(estado("bloqueada"), "sim") == 0 &&
	    strcmp(estado("bloqueio"), "sem-programa") == 0)
		ok("o programa morreu sem unlock: bloqueada=sim bloqueio=sem-programa");
	else
		falhou("o programa morreu (locked=%d bloqueada=%s bloqueio=%s)", tb.locked,
		    estado("bloqueada"), estado("bloqueio"));
	dormir(a, 200);
	if (a->foco_t == NULL)
		ok("sem programa: o teclado não volta para a janela");
	else
		falhou("sem programa: a janela recebeu o teclado");
	foto("bloqueio-5-sem-programa.png");

	/* 9. Um programa novo assume o bloqueio sem programa. */
	struct con c;
	if (abrir(&c)) {
		struct tranca tc;
		trancar(&c, &tc);
		esperar(&c, &tc.locked, 5000);
		if (tc.locked && !tc.finished && strcmp(estado("bloqueio"), "cliente") == 0)
			ok("um lock novo assume o bloqueio sem programa (locked, bloqueio=cliente)");
		else
			falhou("o lock novo (locked=%d finished=%d bloqueio=%s)", tc.locked, tc.finished,
			    estado("bloqueio"));
		wl_display_disconnect(c.dpy);
	} else {
		falhou("a terceira conexão");
	}

	/* 10. destravar pelo controle. */
	usleep(200000);
	if (controle("destravar\n") && strcmp(estado("bloqueada"), "nao") == 0 &&
	    strcmp(estado("bloqueio"), "nenhum") == 0)
		ok("destravar pelo controle solta a tela (bloqueada=nao)");
	else
		falhou("destravar pelo controle (bloqueada=%s bloqueio=%s)", estado("bloqueada"),
		    estado("bloqueio"));
	if (esperar_foco(a, j->s, false, 3000))
		ok("destravada pelo controle: o teclado voltou para a janela");
	else
		falhou("destravada pelo controle: o teclado não voltou");

	/* 11. O tamanho errado é erro do protocolo. */
	struct con d;
	if (abrir(&d)) {
		struct tranca td;
		struct sup_tranca sd;
		trancar(&d, &td);
		sup_trancar(&d, &td, &sd, d.saidas[0]);
		ext_session_lock_surface_v1_ack_configure(sd.ls, sd.serial);
		pintar(&d, sd.s, 100, 100, 0xff808080);
		wl_display_roundtrip(d.dpy);
		int cod = erro_em(&d, &ext_session_lock_surface_v1_interface);
		if (cod == EXT_SESSION_LOCK_SURFACE_V1_ERROR_DIMENSIONS_MISMATCH)
			ok("o buffer de 100x100 na tela de 1280x800: erro dimensions_mismatch");
		else
			falhou("o tamanho errado: o erro foi %d", cod);
		wl_display_disconnect(d.dpy);
		usleep(200000);
		controle("destravar\n");
	}
	if (strcmp(estado("bloqueada"), "nao") != 0)
		falhou("no fim, a tela ficou bloqueada");
}

/* --- duas telas ------------------------------------------------------------------- */

static void
testar_telas(struct con *a)
{
	if (a->nsaidas < 2) {
		falhou("duas telas: só %d wl_output", a->nsaidas);
		return;
	}
	/* Uma janela na segunda tela (o ponteiro está nela). */
	struct janela j;
	controle("mover 2000 400\n");
	if (!janela_abrir(a, &j, 400, 300, 0xff000000))
		falhou("a janela na segunda tela");
	int x, y, w, h;
	if (janela_lugar(&x, &y, &w, &h))
		printf("janela %d %d %d %d\n", x, y, w, h);
	controle("mover 640 400\n");

	struct tranca t;
	struct sup_tranca s0, s1;
	trancar(a, &t);
	sup_trancar(a, &t, &s0, a->saidas[0]);
	sup_trancar(a, &t, &s1, a->saidas[1]);
	if (s0.w == 1280 && s0.h == 800 && s1.w == 1280 && s1.h == 800)
		ok("duas telas: uma superfície de bloqueio por tela, com o tamanho lógico de cada (%ux%u, %ux%u)",
		    s0.w, s0.h, s1.w, s1.h);
	else
		falhou("duas telas: os configure (%ux%u, %ux%u)", s0.w, s0.h, s1.w, s1.h);
	ext_session_lock_surface_v1_ack_configure(s0.ls, s0.serial);
	ext_session_lock_surface_v1_ack_configure(s1.ls, s1.serial);
	pintar(a, s0.s, (int)s0.w, (int)s0.h, 0xff808080);
	pintar(a, s1.s, (int)s1.w, (int)s1.h, 0xff606060);
	esperar(a, &t.locked, 5000);
	if (t.locked && esperar_foco(a, s0.s, false, 3000))
		ok("duas telas: locked, e o teclado na superfície da tela do ponteiro");
	else
		falhou("duas telas: locked=%d, teclado %s", t.locked, a->foco_t == s1.s ? "na segunda" : "fora");
	controle("mover 2000 400\n");
	esperar_foco(a, s1.s, true, 2000);
	dormir(a, 200);
	if (a->foco_p == s1.s && a->foco_t == s0.s)
		ok("o ponteiro na segunda tela vai para a superfície dela; o teclado fica onde estava");
	else
		falhou("o ponteiro na segunda tela (ponteiro %s, teclado %s)",
		    a->foco_p == s1.s ? "nela" : "fora", a->foco_t == s0.s ? "na primeira" : "fora");
	controle("botao esq 1\n");
	controle("botao esq 0\n");
	if (esperar_foco(a, s1.s, false, 2000))
		ok("um clique na segunda tela passa o teclado para a superfície dela");
	else
		falhou("o clique na segunda tela não passou o teclado");
	foto("telas-1-bloqueada.png");
	/* Sem a superfície da segunda: o teclado volta para a primeira, e a
	 * segunda tela fica com o papel (a janela não aparece). */
	ext_session_lock_surface_v1_destroy(s1.ls);
	wl_surface_destroy(s1.s);
	if (esperar_foco(a, s0.s, false, 2000))
		ok("destruída a da segunda tela: o teclado voltou para a primeira");
	else
		falhou("destruída a da segunda tela: o teclado não voltou para a primeira");
	dormir(a, 200);
	foto("telas-2-sem-a-segunda.png");
	ext_session_lock_v1_unlock_and_destroy(t.l);
	wl_display_roundtrip(a->dpy);
	if (strcmp(estado("bloqueada"), "nao") == 0 && esperar_foco(a, j.s, false, 3000))
		ok("duas telas: destravada, o teclado volta para a janela");
	else
		falhou("duas telas: destravar (bloqueada=%s)", estado("bloqueada"));
}

/* --- monitores que saem e chegam --------------------------------------------- */

static void
testar_hotplug(struct con *a)
{
	if (a->nsaidas < 2) {
		falhou("hotplug: só %d wl_output", a->nsaidas);
		return;
	}
	/* Uma janela e um painel de camada na segunda tela. */
	struct janela j;
	controle("mover 2000 400\n");
	if (!janela_abrir(a, &j, 400, 300, 0xff000000))
		falhou("hotplug: a janela na segunda tela");
	int x = -1, y, w, h;
	janela_lugar(&x, &y, &w, &h);
	struct camada c;
	memset(&c, 0, sizeof(c));
	c.s = wl_compositor_create_surface(a->comp);
	c.l = zwlr_layer_shell_v1_get_layer_surface(a->camadas, c.s, a->saidas[1],
	    ZWLR_LAYER_SHELL_V1_LAYER_TOP, "painel");
	zwlr_layer_surface_v1_add_listener(c.l, &c_ouvir, &c);
	zwlr_layer_surface_v1_set_anchor(c.l, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
	    ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
	zwlr_layer_surface_v1_set_size(c.l, 0, 40);
	zwlr_layer_surface_v1_set_exclusive_zone(c.l, 40);
	bool mapeou = camada_mapear(a, &c, 0, 0, 0xff336699);
	if (mapeou && x >= 1280 && c.w == 1280)
		ok("hotplug: a janela (x=%d) e um painel de camada (%ux%u) na segunda tela", x, c.w, c.h);
	else
		falhou("hotplug: a janela e o painel na segunda tela (x=%d, painel %d %ux%u)", x,
		    mapeou, c.w, c.h);

	/* A segunda tela sai. */
	controle("telas menos Virtual-2\n");
	esperar(a, &c.fechada, 3000);
	wl_display_roundtrip(a->dpy);
	if (c.fechada && a->removidas == 1 && strcmp(estado("telas"), "1") == 0)
		ok("a tela saiu: o global_remove do wl_output, o closed do painel e telas=1");
	else
		falhou("a tela saiu (closed=%d, removidas=%d, telas=%s)", c.fechada, a->removidas,
		    estado("telas"));
	x = -1;
	janela_lugar(&x, &y, &w, &h);
	if (x >= 0 && x + w <= 1280)
		ok("a janela da tela que saiu foi para a primeira (x=%d)", x);
	else
		falhou("a janela da tela que saiu (x=%d w=%d)", x, w);
	camada_destruir(&c);

	/* Uma tela nova, de 30 Hz. */
	int antes = a->nsaidas;
	controle("telas mais 1280x800:30\n");
	wl_display_roundtrip(a->dpy);
	wl_display_roundtrip(a->dpy);
	if (a->nsaidas == antes + 1 && strcmp(estado("telas"), "2") == 0)
		ok("uma tela nova chegou: um wl_output novo e telas=2");
	else
		falhou("a tela nova (wl_output %d -> %d, telas=%s)", antes, a->nsaidas, estado("telas"));
	struct wl_output *nova = a->saidas[a->nsaidas - 1];

	/* Bloqueada nas duas; a nova sai: o bloqueio continua na outra. */
	struct tranca t;
	struct sup_tranca s0, s1;
	trancar(a, &t);
	bool c0 = sup_trancar(a, &t, &s0, a->saidas[0]), c1 = sup_trancar(a, &t, &s1, nova);
	if (c0 && c1) {
		ext_session_lock_surface_v1_ack_configure(s0.ls, s0.serial);
		ext_session_lock_surface_v1_ack_configure(s1.ls, s1.serial);
		pintar(a, s0.s, (int)s0.w, (int)s0.h, 0xff808080);
		pintar(a, s1.s, (int)s1.w, (int)s1.h, 0xff606060);
	}
	esperar(a, &t.locked, 5000);
	if (c0 && c1 && t.locked)
		ok("bloqueada nas duas telas: locked (as duas trocaram um quadro bloqueado)");
	else
		falhou("o bloqueio nas duas telas (configure %d %d, locked=%d)", c0, c1, t.locked);
	controle("telas menos Virtual-2\n");
	dormir(a, 300);
	if (!t.finished && strcmp(estado("bloqueada"), "sim") == 0 &&
	    strcmp(estado("bloqueio"), "cliente") == 0 && strcmp(estado("telas"), "1") == 0)
		ok("a tela nova saiu bloqueada: a superfície dela foi descartada e o bloqueio continua");
	else
		falhou("o bloqueio depois da saída (finished=%d, bloqueada=%s, bloqueio=%s)", t.finished,
		    estado("bloqueada"), estado("bloqueio"));
	foto("hotplug-bloqueada.png");
	ext_session_lock_surface_v1_destroy(s1.ls);
	wl_surface_destroy(s1.s);
	ext_session_lock_v1_unlock_and_destroy(t.l);
	wl_display_roundtrip(a->dpy);
	if (strcmp(estado("bloqueada"), "nao") == 0)
		ok("hotplug: destravada");
	else
		falhou("hotplug: destravar (bloqueada=%s)", estado("bloqueada"));
}

int
main(int argc, char **argv)
{
	bool telas = argc > 1 && strcmp(argv[1], "--telas") == 0;
	bool hotplug = argc > 1 && strcmp(argv[1], "--hotplug") == 0;
	if (hotplug)
		telas = true;
	if (argc > (telas ? 2 : 1))
		pasta = argv[telas ? 2 : 1];
	struct con a;
	if (!abrir(&a)) {
		printf("  FALHOU sem conexão com o Wayland\n");
		return 1;
	}
	if (hotplug) {
		testar_hotplug(&a);
	} else if (telas) {
		testar_telas(&a);
	} else {
		struct janela j;
		if (!janela_abrir(&a, &j, 400, 300, 0xff000000)) {
			printf("  FALHOU a janela não abriu (ou não recebeu o teclado)\n");
			return 1;
		}
		testar_camadas(&a, &j);
		testar_bloqueio(&a, &j);
	}
	wl_display_roundtrip(a.dpy);
	wl_display_disconnect(a.dpy);
	return falhas == 0 ? 0 : 1;
}
