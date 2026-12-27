/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Um cliente Wayland de teste para o horário dos quadros e a ociosidade do
 * lume-moldura (veja tests/moldura.sh). Abre uma janela e confere:
 *
 *   - wp_presentation: o relógio é o CLOCK_MONOTONIC; o feedback de um
 *     commit chega como presented, com o horário entre o commit e a
 *     chegada, o refresh da tela (60 Hz) e o sync_output da tela; dois
 *     pedidos do mesmo commit recebem o mesmo horário; dois commits
 *     seguidos antes do quadro: o primeiro é discarded;
 *   - ext_idle_notifier_v1: uma notificação de 60 s recebe idled quando o
 *     comando de controle "ocioso 61" finge o tempo, e resumed quando
 *     "mover" finge a atividade;
 *   - zwp_idle_inhibit_manager_v1: com um inibidor na janela visível, a
 *     notificação comum não recebe idled e a de entrada (versão 2) recebe;
 *     destruído o inibidor, a comum recebe; com a janela minimizada, um
 *     inibidor novo não vale e a comum recebe;
 *   - a janela minimizada segura o feedback (nada chega), e o próximo
 *     commit o descarta; a superfície destruída descarta o que esperava.
 *
 * O controle é o socket $XDG_RUNTIME_DIR/$WAYLAND_DISPLAY.lume. Escreve
 * "ok ..." ou "FALHOU ..." para cada passo; sai com 0 se tudo deu certo.
 *
 *   tests/ocioso-cliente
 *
 * Compilar: o wayland-scanner gera client-header e private-code do
 * xdg-shell, do presentation-time, do ext-idle-notify-v1 e do
 * idle-inhibit-unstable-v1 (veja o .github/workflows/verificar.yml).
 */
#define _GNU_SOURCE
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>

#include <errno.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <wayland-client.h>

#include "ext-idle-notify-v1-client-protocol.h"
#include "idle-inhibit-unstable-v1-client-protocol.h"
#include "presentation-time-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#define LARGURA	240
#define ALTURA	160

static struct wl_display *dpy;
static struct wl_compositor *comp;
static struct wl_shm *shm;
static struct wl_seat *seat;
static struct wl_output *saida;
static struct xdg_wm_base *wm;
static struct wp_presentation *apres;
static struct ext_idle_notifier_v1 *notificador;
static struct zwp_idle_inhibit_manager_v1 *inibidores;
static uint32_t versao_notificador;
static uint32_t relogio = (uint32_t)-1;
static struct wl_surface *sup;
static int configurado, falhas;

static void
ok(const char *fmt, const char *det)
{
	printf("  ok    ");
	printf(fmt, det);
	printf("\n");
	fflush(stdout);
}

static void
falhou(const char *fmt, const char *det)
{
	printf("  FALHOU ");
	printf(fmt, det);
	printf("\n");
	fflush(stdout);
	falhas++;
}

static int64_t
agora_ns(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

/* --- o controle da moldura ---------------------------------------------------- */

static bool
controle(const char *pedido)
{
	const char *dir = getenv("XDG_RUNTIME_DIR"), *w = getenv("WAYLAND_DISPLAY");
	struct sockaddr_un sun = { .sun_family = AF_UNIX };
	char resp[256];
	size_t n = 0;
	ssize_t r;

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
	while (n < sizeof(resp) - 1 && (r = read(s, resp + n, sizeof(resp) - 1 - n)) > 0)
		n += (size_t)r;
	resp[n] = '\0';
	close(s);
	return strncmp(resp, "ok", 2) == 0;
}

/* --- esperar eventos, com um prazo ---------------------------------------------- */

/* Despacha até *cond ficar verdadeiro ou o prazo (ms) passar. */
static bool
esperar(const int *cond, int ms)
{
	int64_t fim = agora_ns() + (int64_t)ms * 1000000;
	wl_display_dispatch_pending(dpy);
	while (!*cond) {
		while (wl_display_prepare_read(dpy) != 0)
			wl_display_dispatch_pending(dpy);
		if (*cond) {
			wl_display_cancel_read(dpy);
			break;
		}
		wl_display_flush(dpy);
		int64_t falta = (fim - agora_ns()) / 1000000;
		if (falta <= 0) {
			wl_display_cancel_read(dpy);
			return false;
		}
		struct pollfd p = { .fd = wl_display_get_fd(dpy), .events = POLLIN };
		if (poll(&p, 1, (int)falta) > 0)
			wl_display_read_events(dpy);
		else
			wl_display_cancel_read(dpy);
		if (wl_display_dispatch_pending(dpy) < 0)
			return false;
	}
	return true;
}

/* Despacha por ms milissegundos (para ver que nada chega). */
static void
dormir(int ms)
{
	int nunca = 0;
	esperar(&nunca, ms);
}

/* --- o registro --------------------------------------------------------------- */

static void
global(void *d, struct wl_registry *r, uint32_t nome, const char *iface, uint32_t v)
{
	(void)d;
	if (strcmp(iface, "wl_compositor") == 0)
		comp = wl_registry_bind(r, nome, &wl_compositor_interface, 4);
	else if (strcmp(iface, "wl_shm") == 0)
		shm = wl_registry_bind(r, nome, &wl_shm_interface, 1);
	else if (strcmp(iface, "wl_seat") == 0)
		seat = wl_registry_bind(r, nome, &wl_seat_interface, 1);
	else if (strcmp(iface, "wl_output") == 0 && saida == NULL)
		saida = wl_registry_bind(r, nome, &wl_output_interface, 1);
	else if (strcmp(iface, "xdg_wm_base") == 0)
		wm = wl_registry_bind(r, nome, &xdg_wm_base_interface, 1);
	else if (strcmp(iface, "wp_presentation") == 0)
		apres = wl_registry_bind(r, nome, &wp_presentation_interface, v < 2 ? v : 2);
	else if (strcmp(iface, "ext_idle_notifier_v1") == 0) {
		versao_notificador = v < 2 ? v : 2;
		notificador = wl_registry_bind(r, nome, &ext_idle_notifier_v1_interface,
		    versao_notificador);
	} else if (strcmp(iface, "zwp_idle_inhibit_manager_v1") == 0)
		inibidores = wl_registry_bind(r, nome, &zwp_idle_inhibit_manager_v1_interface, 1);
}

static void
global_saiu(void *d, struct wl_registry *r, uint32_t nome)
{
	(void)d; (void)r; (void)nome;
}

static const struct wl_registry_listener registro = { global, global_saiu };

static void
relogio_id(void *d, struct wp_presentation *p, uint32_t id)
{
	(void)d; (void)p;
	relogio = id;
}

static const struct wp_presentation_listener apres_ouvir = { relogio_id };

static void
ping(void *d, struct xdg_wm_base *w, uint32_t s)
{
	(void)d;
	xdg_wm_base_pong(w, s);
}

static const struct xdg_wm_base_listener wm_ouvir = { ping };

/* --- a janela ----------------------------------------------------------------- */

/* Um buffer de uma cor (cinza mais claro a cada um, para o conteúdo mudar). */
static void
anexar(void)
{
	static uint32_t tom = 0x40;
	int passo = LARGURA * 4;
	size_t tam = (size_t)passo * ALTURA;
	int fd = memfd_create("ocioso-cliente", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, (off_t)tam) != 0)
		exit(1);
	uint32_t *px = mmap(NULL, tam, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (px == MAP_FAILED)
		exit(1);
	tom = (tom + 0x18) & 0xff;
	for (size_t i = 0; i < tam / 4; i++)
		px[i] = 0xff000000 | tom << 16 | tom << 8 | tom;
	munmap(px, tam);
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int32_t)tam);
	struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, LARGURA, ALTURA, passo,
	    WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	wl_surface_attach(sup, b, 0, 0);
	wl_surface_damage_buffer(sup, 0, 0, LARGURA, ALTURA);
}

static void
xsup_config(void *d, struct xdg_surface *x, uint32_t s)
{
	(void)d;
	xdg_surface_ack_configure(x, s);
	configurado = 1;
}

static const struct xdg_surface_listener xsup_ouvir = { xsup_config };

static void
top_config(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *e)
{
	(void)d; (void)t; (void)w; (void)h; (void)e;
}

static void
top_fechar(void *d, struct xdg_toplevel *t)
{
	(void)d; (void)t;
}

static const struct xdg_toplevel_listener top_ouvir = { .configure = top_config,
    .close = top_fechar };

/* --- o feedback de apresentação ----------------------------------------------- */

struct fb {
	struct wp_presentation_feedback *f;
	int fim;			/* chegou presented ou discarded */
	int apresentado, descartado, sincronizado;
	int64_t t;			/* o horário, em ns */
	uint32_t refresh, flags;
	uint64_t seq;
};

static void
fb_sync(void *d, struct wp_presentation_feedback *f, struct wl_output *o)
{
	(void)f;
	if (o == saida)
		((struct fb *)d)->sincronizado = 1;
}

static void
fb_presented(void *d, struct wp_presentation_feedback *f, uint32_t shi, uint32_t slo,
    uint32_t ns, uint32_t refresh, uint32_t qhi, uint32_t qlo, uint32_t flags)
{
	struct fb *b = d;
	b->apresentado = b->fim = 1;
	b->t = (int64_t)(((uint64_t)shi << 32) | slo) * 1000000000 + ns;
	b->refresh = refresh;
	b->seq = ((uint64_t)qhi << 32) | qlo;
	b->flags = flags;
	wp_presentation_feedback_destroy(f);
}

static void
fb_discarded(void *d, struct wp_presentation_feedback *f)
{
	struct fb *b = d;
	b->descartado = b->fim = 1;
	wp_presentation_feedback_destroy(f);
}

static const struct wp_presentation_feedback_listener fb_ouvir = { .sync_output = fb_sync,
    .presented = fb_presented, .discarded = fb_discarded };

static void
pedir(struct fb *b)
{
	memset(b, 0, sizeof(*b));
	b->f = wp_presentation_feedback(apres, sup);
	wp_presentation_feedback_add_listener(b->f, &fb_ouvir, b);
}

/* --- as notificações de ociosidade -------------------------------------------- */

struct notif {
	struct ext_idle_notification_v1 *n;
	int ociosa, voltou;
};

static void
n_idled(void *d, struct ext_idle_notification_v1 *n)
{
	(void)n;
	((struct notif *)d)->ociosa++;
}

static void
n_resumed(void *d, struct ext_idle_notification_v1 *n)
{
	(void)n;
	((struct notif *)d)->voltou++;
}

static const struct ext_idle_notification_v1_listener n_ouvir = { n_idled, n_resumed };

static void
notificar(struct notif *a, uint32_t ms, bool entrada)
{
	memset(a, 0, sizeof(*a));
	a->n = entrada ?
	    ext_idle_notifier_v1_get_input_idle_notification(notificador, ms, seat) :
	    ext_idle_notifier_v1_get_idle_notification(notificador, ms, seat);
	ext_idle_notification_v1_add_listener(a->n, &n_ouvir, a);
}

int
main(void)
{
	char det[256];

	dpy = wl_display_connect(NULL);
	if (dpy == NULL) {
		printf("  FALHOU sem conexão com o Wayland\n");
		return 1;
	}
	struct wl_registry *r = wl_display_get_registry(dpy);
	wl_registry_add_listener(r, &registro, NULL);
	wl_display_roundtrip(dpy);
	if (!comp || !shm || !seat || !saida || !wm || !apres || !notificador || !inibidores) {
		printf("  FALHOU falta: %s%s%s%s%s%s%s%s\n", comp ? "" : "wl_compositor ",
		    shm ? "" : "wl_shm ", seat ? "" : "wl_seat ", saida ? "" : "wl_output ",
		    wm ? "" : "xdg_wm_base ", apres ? "" : "wp_presentation ",
		    notificador ? "" : "ext_idle_notifier_v1 ",
		    inibidores ? "" : "zwp_idle_inhibit_manager_v1");
		return 1;
	}
	wp_presentation_add_listener(apres, &apres_ouvir, NULL);
	xdg_wm_base_add_listener(wm, &wm_ouvir, NULL);
	wl_display_roundtrip(dpy);
	snprintf(det, sizeof(det), "%u", relogio);
	if (relogio == CLOCK_MONOTONIC)
		ok("wp_presentation: o relógio é o CLOCK_MONOTONIC (%s)", det);
	else
		falhou("wp_presentation: o relógio é %s, não o CLOCK_MONOTONIC", det);

	/* A janela. */
	sup = wl_compositor_create_surface(comp);
	struct xdg_surface *x = xdg_wm_base_get_xdg_surface(wm, sup);
	xdg_surface_add_listener(x, &xsup_ouvir, NULL);
	struct xdg_toplevel *top = xdg_surface_get_toplevel(x);
	xdg_toplevel_add_listener(top, &top_ouvir, NULL);
	xdg_toplevel_set_title(top, "Ocioso");
	xdg_toplevel_set_app_id(top, "ocioso-cliente");
	wl_surface_commit(sup);
	if (!esperar(&configurado, 5000)) {
		printf("  FALHOU a janela não recebeu o configure\n");
		return 1;
	}

	/* 1. O feedback do primeiro conteúdo (o que mapeia a janela). */
	struct fb a, b, c;
	anexar();
	pedir(&a);
	pedir(&b);
	int64_t antes = agora_ns();
	wl_surface_commit(sup);
	esperar(&a.fim, 3000);
	esperar(&b.fim, 1000);
	int64_t depois = agora_ns();
	snprintf(det, sizeof(det), "%.1f ms depois do commit, refresh %u ns, seq %llu, flags %u%s",
	    (double)(a.t - antes) / 1e6, a.refresh, (unsigned long long)a.seq, a.flags,
	    a.sincronizado ? ", sync_output" : "");
	if (a.apresentado && a.t >= antes && a.t <= depois && a.refresh >= 16000000 &&
	    a.refresh <= 17000000 && a.sincronizado && a.flags == 0 && a.seq == 0)
		ok("presented: %s", det);
	else
		falhou("presented (%s)", a.fim ? det : "nada chegou");
	if (b.apresentado && b.t == a.t && b.sincronizado)
		ok("dois pedidos no mesmo commit: o mesmo horário%s", "");
	else
		falhou("o segundo pedido do mesmo commit%s", b.descartado ? " foi descartado" : "");

	/* 2. Dois commits seguidos antes do quadro: o primeiro é descartado. */
	anexar();
	pedir(&a);
	wl_surface_commit(sup);
	anexar();
	pedir(&b);
	wl_surface_commit(sup);
	esperar(&a.fim, 3000);
	esperar(&b.fim, 3000);
	if (a.descartado && b.apresentado)
		ok("dois commits antes do quadro: o primeiro discarded, o segundo presented%s", "");
	else
		falhou("discarded (o primeiro: %s)", a.descartado ? "discarded" :
		    a.apresentado ? "presented" : "nada");

	/* 3. Uma notificação comum: idled com o tempo fingido, resumed com a
	 * atividade fingida. */
	struct notif comum, entrada;
	notificar(&comum, 60000, false);
	wl_display_roundtrip(dpy);
	dormir(300);
	if (comum.ociosa)
		falhou("idled antes da hora%s", "");
	controle("ocioso 61\n");
	esperar(&comum.ociosa, 3000);
	if (comum.ociosa == 1)
		ok("ext_idle_notifier_v1: idled depois de 60 s sem atividade (ocioso 61)%s", "");
	else
		falhou("idled não chegou%s", "");
	controle("mover 20 20\n");
	esperar(&comum.voltou, 3000);
	if (comum.voltou == 1 && comum.ociosa == 1)
		ok("resumed na atividade (mover)%s", "");
	else
		falhou("resumed não chegou%s", "");
	ext_idle_notification_v1_destroy(comum.n);

	/* 4. Um inibidor na janela visível: a comum não fica ociosa, a de
	 * entrada fica. */
	if (versao_notificador < 2) {
		falhou("o ext_idle_notifier_v1 não tem a versão 2%s", "");
		return 1;
	}
	struct zwp_idle_inhibitor_v1 *ini = zwp_idle_inhibit_manager_v1_create_inhibitor(inibidores, sup);
	notificar(&comum, 60000, false);
	notificar(&entrada, 60000, true);
	wl_display_roundtrip(dpy);
	controle("ocioso 61\n");
	esperar(&entrada.ociosa, 3000);
	dormir(500);
	if (entrada.ociosa == 1)
		ok("com o inibidor: a notificação de entrada (v2) recebeu idled%s", "");
	else
		falhou("com o inibidor: a de entrada não recebeu idled%s", "");
	if (comum.ociosa == 0)
		ok("com o inibidor: a notificação comum não recebeu idled%s", "");
	else
		falhou("com o inibidor: a comum recebeu idled%s", "");

	/* 4b. Sem o inibidor, a comum fica ociosa. */
	zwp_idle_inhibitor_v1_destroy(ini);
	wl_display_roundtrip(dpy);
	controle("ocioso 61\n");
	esperar(&comum.ociosa, 3000);
	if (comum.ociosa == 1)
		ok("destruído o inibidor: a comum recebeu idled%s", "");
	else
		falhou("destruído o inibidor: a comum não recebeu idled%s", "");
	controle("mover 30 30\n");
	esperar(&comum.voltou, 3000);
	esperar(&entrada.voltou, 3000);
	if (comum.voltou != 1 || entrada.voltou != 1)
		falhou("resumed nas duas notificações%s", "");
	comum.ociosa = 0;

	/* 5. Minimizada, a janela não aparece: um inibidor nela não vale, e a
	 * comum fica ociosa (a contagem recomeça quando ele deixa de valer). */
	ini = zwp_idle_inhibit_manager_v1_create_inhibitor(inibidores, sup);
	wl_display_roundtrip(dpy);
	controle("ocioso 61\n");
	dormir(300);
	if (comum.ociosa != 0)
		falhou("o inibidor novo, com a janela visível, não segurou a comum%s", "");
	xdg_toplevel_set_minimized(top);
	wl_display_roundtrip(dpy);
	dormir(300);
	controle("ocioso 61\n");
	esperar(&comum.ociosa, 3000);
	if (comum.ociosa == 1)
		ok("minimizada, o inibidor não vale: a comum recebeu idled%s", "");
	else
		falhou("minimizada: a comum não recebeu idled%s", "");

	/* 6. O feedback de uma janela minimizada espera; o próximo commit o
	 * descarta. */
	anexar();
	pedir(&c);
	wl_surface_commit(sup);
	dormir(500);
	if (!c.fim)
		ok("minimizada: o feedback espera (nada chegou em 500 ms)%s", "");
	else
		falhou("minimizada: o feedback chegou (%s)", c.apresentado ? "presented" : "discarded");
	anexar();
	wl_surface_commit(sup);
	esperar(&c.fim, 3000);
	if (c.descartado)
		ok("minimizada: o commit seguinte descartou o feedback%s", "");
	else
		falhou("minimizada: o feedback não foi descartado%s", "");

	/* 7. A superfície destruída descarta o feedback que esperava. */
	anexar();
	pedir(&c);
	wl_surface_commit(sup);
	dormir(200);
	zwp_idle_inhibitor_v1_destroy(ini);
	xdg_toplevel_destroy(top);
	xdg_surface_destroy(x);
	wl_surface_destroy(sup);
	esperar(&c.fim, 3000);
	if (c.descartado)
		ok("a superfície destruída descartou o feedback%s", "");
	else
		falhou("a superfície destruída: o feedback %s", c.apresentado ? "veio presented" : "não chegou");

	ext_idle_notification_v1_destroy(comum.n);
	ext_idle_notification_v1_destroy(entrada.n);
	wl_display_roundtrip(dpy);
	wl_display_disconnect(dpy);
	return falhas == 0 ? 0 : 1;
}
