/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Um cliente Wayland de teste para as formas do cursor do lume-moldura
 * (wp_cursor_shape_manager_v1) e o tema de cursores; veja tests/moldura.sh,
 * seção 17: a moldura numa tela de 1280x800, com o tema de mentira do
 * tests/xcursor-contas (tema_cursor = lume-teste, tamanho_cursor = 24).
 *
 *   tests/cursor-cliente PASTA
 *
 * Confere pelo --estado (cursor_forma):
 *
 *   - antes de pedir algo, a moldura usa o tema: default, e a mão
 *     (pointer) no botão do menu do painel;
 *   - set_shape com um serial que não é o do enter: ignorado;
 *   - set_shape(text) com o serial do enter: text;
 *   - set_shape(w_resize): o tema só tem o nome antigo, left_side;
 *   - set_shape(help): o arquivo do tema está estragado: a seta;
 *     set_shape(zoom_in): o tema não tem: a seta;
 *   - set_shape(wait): o cursor animado; fotos seguidas (para o
 *     tests/moldura.sh contar as cores dos quadros);
 *   - wl_pointer.set_cursor depois da forma: superficie;
 *   - um aparelho de um wl_pointer já solto fica inerte (o set_shape não
 *     muda nada nem derruba ninguém);
 *   - a moldura nas bordas de uma janela: a seta de redimensionar do tema
 *     (left_side, na borda esquerda);
 *   - uma forma fora do enum, e uma da versão 2 num objeto da versão 1:
 *     o erro invalid_shape.
 *
 * As fotos (PASTA/cursor-*.png) e a posição do ponteiro de cada uma vão em
 * PASTA/cursor-fotos.txt, para o tests/moldura.sh ler as cores.
 *
 * O controle é o socket $XDG_RUNTIME_DIR/$WAYLAND_DISPLAY.lume. Escreve
 * "ok ..." ou "FALHOU ..." para cada passo; sai com 0 se tudo deu certo.
 *
 * Compilar: o wayland-scanner gera client-header e private-code do
 * xdg-shell e do cursor-shape-v1 (veja o .github/workflows/verificar.yml).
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

#include "cursor-shape-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

/* O XML do cursor-shape cita o zwp_tablet_tool_v2 (get_tablet_tool_v2): só
 * o nome da interface, para o código gerado ligar; o teste não o usa. */
const struct wl_interface zwp_tablet_tool_v2_interface = {
	"zwp_tablet_tool_v2", 1, 0, NULL, 0, NULL,
};

static int falhas;
static const char *pasta = ".";
static FILE *fotos;

static void ok(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void falhou(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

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

/* --- o controle da moldura ------------------------------------------------------ */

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

static bool controle(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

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

/* A linha de uma janela no controle (pelo app_id): x, y, w, h. */
static bool
janela_lugar(const char *app_id, int *x, int *y, int *w, int *h)
{
	char resp[8192];
	int id;
	controle_ler("janelas\n", resp, sizeof(resp));
	for (char *ctx, *l = strtok_r(resp, "\n", &ctx); l; l = strtok_r(NULL, "\n", &ctx)) {
		char app[128], tit[128];
		if (sscanf(l, "%d\t%127[^\t]\t%127[^\t]\t%d\t%d\t%d\t%d", &id, app, tit, x, y, w, h) == 7 &&
		    strcmp(app, app_id) == 0)
			return true;
	}
	return false;
}

/* --- a conexão -------------------------------------------------------------------- */

struct con {
	struct wl_display *dpy;
	struct wl_compositor *comp;
	struct wl_shm *shm;
	struct wl_seat *seat;
	struct wl_pointer *ptr;
	struct xdg_wm_base *wm;
	struct wp_cursor_shape_manager_v1 *formas;
	uint32_t versao_formas;		/* a pedida no bind */
	uint32_t enter_serial;
	int dentro;
	int entradas;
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
		c->seat = wl_registry_bind(r, nome, &wl_seat_interface, 5);
	else if (strcmp(iface, "xdg_wm_base") == 0)
		c->wm = wl_registry_bind(r, nome, &xdg_wm_base_interface, 1);
	else if (strcmp(iface, "wp_cursor_shape_manager_v1") == 0) {
		uint32_t q = c->versao_formas < v ? c->versao_formas : v;
		c->formas = wl_registry_bind(r, nome, &wp_cursor_shape_manager_v1_interface, q);
		if (v != 2)
			falhou("wp_cursor_shape_manager_v1 anunciado na versão %u (esperava 2)", v);
	}
}

static void
global_saiu(void *d, struct wl_registry *r, uint32_t nome)
{
	(void)d; (void)r; (void)nome;
}

static const struct wl_registry_listener registro = { global, global_saiu };

static void
ping(void *d, struct xdg_wm_base *w, uint32_t s)
{
	(void)d;
	xdg_wm_base_pong(w, s);
}

static const struct xdg_wm_base_listener wm_ouvir = { ping };

static void
p_entrou(void *d, struct wl_pointer *p, uint32_t ser, struct wl_surface *s, wl_fixed_t x, wl_fixed_t y)
{
	struct con *c = d;
	(void)p; (void)s; (void)x; (void)y;
	c->enter_serial = ser;
	c->dentro = 1;
	c->entradas++;
}

static void
p_saiu(void *d, struct wl_pointer *p, uint32_t ser, struct wl_surface *s)
{
	(void)p; (void)ser; (void)s;
	((struct con *)d)->dentro = 0;
}

static void
p_andou(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y)
{
	(void)d; (void)p; (void)t; (void)x; (void)y;
}

static void
p_botao(void *d, struct wl_pointer *p, uint32_t ser, uint32_t t, uint32_t b, uint32_t e)
{
	(void)d; (void)p; (void)ser; (void)t; (void)b; (void)e;
}

static void
p_eixo(void *d, struct wl_pointer *p, uint32_t t, uint32_t e, wl_fixed_t v)
{
	(void)d; (void)p; (void)t; (void)e; (void)v;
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
p_parou(void *d, struct wl_pointer *p, uint32_t t, uint32_t e)
{
	(void)d; (void)p; (void)t; (void)e;
}

static void
p_discreto(void *d, struct wl_pointer *p, uint32_t e, int32_t v)
{
	(void)d; (void)p; (void)e; (void)v;
}

static const struct wl_pointer_listener ponteiro_ouvir = {
	.enter = p_entrou,
	.leave = p_saiu,
	.motion = p_andou,
	.button = p_botao,
	.axis = p_eixo,
	.frame = p_quadro,
	.axis_source = p_fonte,
	.axis_stop = p_parou,
	.axis_discrete = p_discreto,
};

static bool
abrir(struct con *c, uint32_t versao_formas)
{
	memset(c, 0, sizeof(*c));
	c->versao_formas = versao_formas;
	c->dpy = wl_display_connect(NULL);
	if (c->dpy == NULL)
		return false;
	struct wl_registry *reg = wl_display_get_registry(c->dpy);
	wl_registry_add_listener(reg, &registro, c);
	wl_display_roundtrip(c->dpy);
	if (c->wm != NULL)
		xdg_wm_base_add_listener(c->wm, &wm_ouvir, c);
	if (c->seat != NULL) {
		c->ptr = wl_seat_get_pointer(c->seat);
		wl_pointer_add_listener(c->ptr, &ponteiro_ouvir, c);
	}
	wl_display_roundtrip(c->dpy);
	return c->comp && c->shm && c->wm && c->ptr && c->formas;
}

/* Despacha até *cond ficar verdadeiro ou o prazo (ms) passar. */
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

/* Move o ponteiro (pelo controle) e espera o quadro. */
static void
mover(struct con *c, int x, int y)
{
	controle("mover %d %d\n", x, y);
	dormir(c, 120);
}

/* Uma foto do controle, com a posição do ponteiro anotada. */
static void
foto(const char *nome, int x, int y)
{
	controle("foto %s/%s\n", pasta, nome);
	if (fotos != NULL) {
		fprintf(fotos, "%s %d %d\n", nome, x, y);
		fflush(fotos);
	}
}

/* --- um buffer sólido ----------------------------------------------------------------- */

static struct wl_buffer *
buffer_solido(struct con *c, int w, int h, uint32_t cor)
{
	size_t tam = (size_t)w * (size_t)h * 4;
	int fd = memfd_create("cursor-cliente", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, (off_t)tam) != 0)
		return NULL;
	uint32_t *px = mmap(NULL, tam, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (px == MAP_FAILED) {
		close(fd);
		return NULL;
	}
	for (size_t i = 0; i < tam / 4; i++)
		px[i] = cor;
	munmap(px, tam);
	struct wl_shm_pool *pool = wl_shm_create_pool(c->shm, fd, (int32_t)tam);
	struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, w, h, w * 4, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	return b;
}

/* --- a janela ------------------------------------------------------------------------- */

static int configurou;
static uint32_t serial_conf;

static void
j_xsup(void *d, struct xdg_surface *x, uint32_t s)
{
	(void)d; (void)x;
	serial_conf = s;
	configurou = 1;
}

static const struct xdg_surface_listener j_xsup_ouvir = { j_xsup };

static void
j_top(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *e)
{
	(void)d; (void)t; (void)w; (void)h; (void)e;
}

static void
j_fechar(void *d, struct xdg_toplevel *t)
{
	(void)d; (void)t;
}

static const struct xdg_toplevel_listener j_top_ouvir = { .configure = j_top, .close = j_fechar };

/* --- os testes ------------------------------------------------------------------------ */

/* Espera o --estado dar cursor_forma=valor (o quadro, a revisão). */
static bool
forma_e(const char *valor)
{
	for (int i = 0; i < 20; i++) {
		if (strcmp(estado("cursor_forma"), valor) == 0)
			return true;
		usleep(25000);
	}
	return false;
}

static void
conferir_forma(const char *valor, const char *o_que)
{
	if (forma_e(valor))
		ok("%s: cursor_forma=%s", o_que, valor);
	else
		falhou("%s: cursor_forma=%s (esperava %s)", o_que, estado("cursor_forma"), valor);
}

int
main(int argc, char **argv)
{
	struct con c;
	char caminho[1024];

	if (argc > 1)
		pasta = argv[1];
	snprintf(caminho, sizeof(caminho), "%s/cursor-fotos.txt", pasta);
	fotos = fopen(caminho, "w");
	if (!abrir(&c, 2)) {
		falhou("faltam globais (wp_cursor_shape_manager_v1?)");
		return 1;
	}
	controle("tinta nao\n");

	/* A moldura com o tema, antes de qualquer pedido. */
	mover(&c, 640, 600);
	conferir_forma("default", "a moldura usa o tema (a área de trabalho)");
	foto("cursor-moldura.png", 640, 600);
	mover(&c, 40, 10);
	conferir_forma("pointer", "a mão no botão do menu do painel");

	/* A janela. */
	struct wl_surface *s = wl_compositor_create_surface(c.comp);
	struct xdg_surface *xs = xdg_wm_base_get_xdg_surface(c.wm, s);
	xdg_surface_add_listener(xs, &j_xsup_ouvir, NULL);
	struct xdg_toplevel *t = xdg_surface_get_toplevel(xs);
	xdg_toplevel_add_listener(t, &j_top_ouvir, NULL);
	xdg_toplevel_set_title(t, "Cursor");
	xdg_toplevel_set_app_id(t, "cursor-cliente");
	wl_surface_commit(s);
	if (!esperar(&c, &configurou, 5000)) {
		falhou("a janela não recebeu configure");
		return 1;
	}
	xdg_surface_ack_configure(xs, serial_conf);
	struct wl_buffer *b = buffer_solido(&c, 400, 300, 0xffe0e0e0u);
	wl_surface_attach(s, b, 0, 0);
	wl_surface_damage_buffer(s, 0, 0, 400, 300);
	wl_surface_commit(s);
	wl_display_roundtrip(c.dpy);
	dormir(&c, 300);
	int x, y, w, h;
	if (!janela_lugar("cursor-cliente", &x, &y, &w, &h)) {
		falhou("a janela não está no controle");
		return 1;
	}
	int cx = x + w / 2, cy = y + h / 2;

	mover(&c, cx, cy);
	if (!esperar(&c, &c.dentro, 3000)) {
		falhou("o ponteiro não entrou na janela");
		return 1;
	}
	conferir_forma("default", "dentro da janela, antes do pedido, a da moldura");

	struct wp_cursor_shape_device_v1 *ap = wp_cursor_shape_manager_v1_get_pointer(c.formas, c.ptr);

	/* O serial errado. */
	wp_cursor_shape_device_v1_set_shape(ap, c.enter_serial + 1000,
	    WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT);
	wl_display_roundtrip(c.dpy);
	dormir(&c, 100);
	if (strcmp(estado("cursor_forma"), "default") == 0)
		ok("set_shape com o serial errado: ignorado (cursor_forma=default)");
	else
		falhou("set_shape com o serial errado mudou para %s", estado("cursor_forma"));

	/* O serial certo. */
	wp_cursor_shape_device_v1_set_shape(ap, c.enter_serial, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT);
	wl_display_roundtrip(c.dpy);
	conferir_forma("text", "set_shape(text) com o serial do enter");
	dormir(&c, 100);
	foto("cursor-texto.png", cx, cy);

	wp_cursor_shape_device_v1_set_shape(ap, c.enter_serial,
	    WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_W_RESIZE);
	wl_display_roundtrip(c.dpy);
	conferir_forma("left_side", "set_shape(w_resize): o nome antigo do tema");

	wp_cursor_shape_device_v1_set_shape(ap, c.enter_serial, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_HELP);
	wl_display_roundtrip(c.dpy);
	conferir_forma("seta", "set_shape(help): o arquivo estragado é pulado, a seta");
	wp_cursor_shape_device_v1_set_shape(ap, c.enter_serial,
	    WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_ZOOM_IN);
	wl_display_roundtrip(c.dpy);
	conferir_forma("seta", "set_shape(zoom_in): o tema não tem, a seta");
	dormir(&c, 100);
	foto("cursor-seta.png", cx, cy);

	/* O animado: fotos seguidas (três quadros de 60 ms). */
	wp_cursor_shape_device_v1_set_shape(ap, c.enter_serial, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_WAIT);
	wl_display_roundtrip(c.dpy);
	conferir_forma("wait", "set_shape(wait): o cursor animado");
	for (int i = 0; i < 6; i++) {
		snprintf(caminho, sizeof(caminho), "cursor-anim-%d.png", i);
		foto(caminho, cx, cy);
		dormir(&c, 45);
	}

	/* O set_cursor depois da forma. */
	struct wl_surface *cs = wl_compositor_create_surface(c.comp);
	struct wl_buffer *cb = buffer_solido(&c, 16, 16, 0xff102030u);
	wl_surface_attach(cs, cb, 0, 0);
	wl_surface_damage_buffer(cs, 0, 0, 16, 16);
	wl_surface_commit(cs);
	wl_pointer_set_cursor(c.ptr, c.enter_serial, cs, 0, 0);
	wl_display_roundtrip(c.dpy);
	conferir_forma("superficie", "wl_pointer.set_cursor depois da forma");

	/* A forma de novo, por cima da superfície. */
	wp_cursor_shape_device_v1_set_shape(ap, c.enter_serial, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT);
	wl_display_roundtrip(c.dpy);
	conferir_forma("text", "set_shape depois do set_cursor");

	/* Um aparelho de um wl_pointer solto: inerte. */
	struct wl_pointer *p2 = wl_seat_get_pointer(c.seat);
	struct wp_cursor_shape_device_v1 *ap2 = wp_cursor_shape_manager_v1_get_pointer(c.formas, p2);
	wl_pointer_release(p2);
	wp_cursor_shape_device_v1_set_shape(ap2, c.enter_serial, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_WAIT);
	wl_display_roundtrip(c.dpy);
	dormir(&c, 100);
	if (wl_display_get_error(c.dpy) == 0 && strcmp(estado("cursor_forma"), "text") == 0)
		ok("o aparelho de um wl_pointer solto fica inerte (nada muda, sem erro)");
	else
		falhou("o aparelho inerte: cursor_forma=%s, erro %d", estado("cursor_forma"),
		    wl_display_get_error(c.dpy));
	wp_cursor_shape_device_v1_destroy(ap2);

	/* A moldura nas bordas: fora da janela, a forma do cliente sai. */
	mover(&c, x - 3, cy);
	conferir_forma("left_side", "na borda esquerda da janela, a seta de redimensionar do tema");
	mover(&c, 640, 780);
	conferir_forma("default", "fora da janela, a da moldura de novo");

	/* Ao voltar, o serial do enter novo vale; o velho, não. */
	uint32_t velho = c.enter_serial;
	int antes = c.entradas;
	mover(&c, cx, cy);
	esperar(&c, &c.dentro, 2000);
	if (c.entradas > antes && c.enter_serial != velho) {
		wp_cursor_shape_device_v1_set_shape(ap, velho, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT);
		wl_display_roundtrip(c.dpy);
		dormir(&c, 100);
		bool ignorou = strcmp(estado("cursor_forma"), "default") == 0;
		wp_cursor_shape_device_v1_set_shape(ap, c.enter_serial,
		    WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT);
		wl_display_roundtrip(c.dpy);
		if (ignorou && forma_e("text"))
			ok("o serial de um enter antigo é ignorado; o do novo vale");
		else
			falhou("os seriais do enter novo e do velho (cursor_forma=%s)",
			    estado("cursor_forma"));
	} else {
		falhou("o ponteiro não entrou de novo na janela");
	}

	/* Uma forma da versão 2 num objeto da versão 1. */
	struct con c1;
	if (abrir(&c1, 1)) {
		struct wp_cursor_shape_device_v1 *a1 = wp_cursor_shape_manager_v1_get_pointer(c1.formas,
		    c1.ptr);
		wp_cursor_shape_device_v1_set_shape(a1, 1, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_ALL_RESIZE);
		wl_display_roundtrip(c1.dpy);
		int e = erro_em(&c1, &wp_cursor_shape_device_v1_interface);
		if (e == WP_CURSOR_SHAPE_DEVICE_V1_ERROR_INVALID_SHAPE)
			ok("all_resize (versão 2) num objeto da versão 1: invalid_shape");
		else
			falhou("all_resize num objeto da versão 1: erro %d", e);
		wl_display_disconnect(c1.dpy);
	} else {
		falhou("a segunda conexão (versão 1) não abriu");
	}

	/* Fora do enum: o erro do protocolo (o último: derruba a conexão). */
	wp_cursor_shape_device_v1_set_shape(ap, c.enter_serial, 999);
	wl_display_roundtrip(c.dpy);
	int e = erro_em(&c, &wp_cursor_shape_device_v1_interface);
	if (e == WP_CURSOR_SHAPE_DEVICE_V1_ERROR_INVALID_SHAPE)
		ok("a forma 999: o erro invalid_shape");
	else
		falhou("a forma 999: erro %d (esperava invalid_shape)", e);
	wl_display_disconnect(c.dpy);
	usleep(200000);
	conferir_forma("default", "o cliente saiu: a da moldura");

	if (fotos != NULL)
		fclose(fotos);
	return falhas ? 1 : 0;
}
