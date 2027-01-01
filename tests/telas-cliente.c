/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Um cliente Wayland de teste para os vários monitores e a escala
 * fracionária do lume-moldura. Escreve no arquivo LOG:
 *
 *   saida NOME X,Y LxA escala N       cada wl_output, com a posição e o
 *                                     tamanho lógicos do xdg_output
 *   escala E                          a escala fracionária que a tela da
 *                                     janela pede (em 1/120: 180 = 1,5)
 *   entrou NOME / saiu NOME           wl_surface.enter e leave
 *   buffer LxA                        cada buffer desenhado
 *   nova NOME X,Y LxA                 um wl_output que chegou depois
 *   removida NOME                     um wl_output que saiu (global_remove)
 *   posicao NOME X,Y                  a posição lógica de uma tela mudou
 *   ritmo N                           (com "ritmo") os retornos de quadro
 *                                     (wl_surface.frame) de cada segundo
 *
 * A janela tem LARGURA x ALTURA lógicos; o buffer vai na escala pedida
 * (LARGURA x 1,5 numa tela 1,5) e o viewporter diz o tamanho lógico. O
 * desenho: colunas de um pixel, pretas e brancas, para ver na foto que
 * nada foi esticado. Fica aberto até ser fechado (ou SIGTERM).
 *
 *   tests/telas-cliente LOG [LARGURA ALTURA [ritmo]]
 *
 * Com "ritmo", a janela pede um quadro novo a cada retorno de quadro (um
 * vídeo, um jogo): o LOG diz quantos chegaram por segundo, que é o ritmo
 * da tela dela.
 *
 * Compilar: o wayland-scanner gera client-header e private-code do
 * xdg-shell, do viewporter, do fractional-scale-v1 e do
 * xdg-output-unstable-v1 (veja tests/moldura.sh).
 */
#define _GNU_SOURCE
#include <math.h>
#include <time.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <wayland-client.h>

#include "fractional-scale-v1-client-protocol.h"
#include "viewporter-client-protocol.h"
#include "xdg-output-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#define MAX 8

struct saida {
	struct wl_output *o;
	struct zxdg_output_v1 *x;
	uint32_t global;
	char nome[64];
	int x0, y0, w, h, escala;
	int ax, ay;			/* a última posição dita no LOG */
	bool nova, dita, removida;
};

static struct wl_compositor *comp;
static struct wl_shm *shm;
static struct xdg_wm_base *wm;
static struct wp_viewporter *vp;
static struct wp_fractional_scale_manager_v1 *fsm;
static struct zxdg_output_manager_v1 *xom;
static struct saida saidas[MAX];
static int nsaidas, fechar, configurado;
static uint32_t escala = 120, desenhada;
static int largura = 400, altura = 300;
static FILE *log_;
static struct wl_surface *sup;
static struct wp_viewport *viewport;
static bool iniciado, ritmo;
static struct wl_buffer *ultimo;
static int quadros;
static double segundo0;

static void
o_geo(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph, int32_t sp,
    const char *mk, const char *md, int32_t t)
{
	(void)d; (void)o; (void)x; (void)y; (void)pw; (void)ph; (void)sp; (void)mk; (void)md; (void)t;
}

static void
o_modo(void *d, struct wl_output *o, uint32_t f, int32_t w, int32_t h, int32_t r)
{
	(void)d; (void)o; (void)f; (void)w; (void)h; (void)r;
}

static void
o_feito(void *d, struct wl_output *o)
{
	struct saida *s = d;
	(void)o;
	/* Depois da partida: as telas que chegam e as que mudam de lugar. */
	if (!iniciado || s->removida)
		return;
	if (s->nova && !s->dita) {
		/* O primeiro done vem antes do xdg_output (pedido depois do
		 * bind); o dele, com o lugar, vem em seguida. */
		if (s->w <= 0)
			return;
		fprintf(log_, "nova %s %d,%d %dx%d\n", s->nome, s->x0, s->y0, s->w, s->h);
		s->dita = true;
	} else if (s->dita && (s->x0 != s->ax || s->y0 != s->ay)) {
		fprintf(log_, "posicao %s %d,%d\n", s->nome, s->x0, s->y0);
	}
	s->ax = s->x0;
	s->ay = s->y0;
}

static void
o_escala(void *d, struct wl_output *o, int32_t e)
{
	(void)o;
	((struct saida *)d)->escala = e;
}

static void
o_nome(void *d, struct wl_output *o, const char *n)
{
	(void)o;
	snprintf(((struct saida *)d)->nome, sizeof(((struct saida *)d)->nome), "%s", n);
}

static void
o_desc(void *d, struct wl_output *o, const char *n)
{
	(void)d; (void)o; (void)n;
}

static const struct wl_output_listener saida_ouvir = { .geometry = o_geo, .mode = o_modo,
    .done = o_feito, .scale = o_escala, .name = o_nome, .description = o_desc };

static void
x_pos(void *d, struct zxdg_output_v1 *x, int32_t a, int32_t b)
{
	(void)x;
	((struct saida *)d)->x0 = a;
	((struct saida *)d)->y0 = b;
}

static void
x_tam(void *d, struct zxdg_output_v1 *x, int32_t a, int32_t b)
{
	(void)x;
	((struct saida *)d)->w = a;
	((struct saida *)d)->h = b;
}

static void
x_feito(void *d, struct zxdg_output_v1 *x)
{
	(void)d; (void)x;
}

static void
x_nome(void *d, struct zxdg_output_v1 *x, const char *n)
{
	(void)d; (void)x; (void)n;
}

static const struct zxdg_output_v1_listener xsaida_ouvir = { .logical_position = x_pos,
    .logical_size = x_tam, .done = x_feito, .name = x_nome, .description = x_nome };

static void
global(void *d, struct wl_registry *r, uint32_t nome, const char *iface, uint32_t v)
{
	(void)d;
	if (strcmp(iface, "wl_compositor") == 0)
		comp = wl_registry_bind(r, nome, &wl_compositor_interface, 4);
	else if (strcmp(iface, "wl_shm") == 0)
		shm = wl_registry_bind(r, nome, &wl_shm_interface, 1);
	else if (strcmp(iface, "xdg_wm_base") == 0)
		wm = wl_registry_bind(r, nome, &xdg_wm_base_interface, 1);
	else if (strcmp(iface, "wp_viewporter") == 0)
		vp = wl_registry_bind(r, nome, &wp_viewporter_interface, 1);
	else if (strcmp(iface, "wp_fractional_scale_manager_v1") == 0)
		fsm = wl_registry_bind(r, nome, &wp_fractional_scale_manager_v1_interface, 1);
	else if (strcmp(iface, "zxdg_output_manager_v1") == 0)
		xom = wl_registry_bind(r, nome, &zxdg_output_manager_v1_interface, v < 3 ? v : 3);
	else if (strcmp(iface, "wl_output") == 0 && nsaidas < MAX && v >= 4) {
		struct saida *s = &saidas[nsaidas++];
		s->global = nome;
		s->o = wl_registry_bind(r, nome, &wl_output_interface, 4);
		wl_output_add_listener(s->o, &saida_ouvir, s);
		if (iniciado) {
			/* Uma tela que chegou com o cliente aberto. */
			s->nova = true;
			s->x = zxdg_output_manager_v1_get_xdg_output(xom, s->o);
			zxdg_output_v1_add_listener(s->x, &xsaida_ouvir, s);
		}
	}
}

static void
global_saiu(void *d, struct wl_registry *r, uint32_t nome)
{
	(void)d; (void)r;
	for (int i = 0; i < nsaidas; i++)
		if (saidas[i].global == nome && !saidas[i].removida) {
			saidas[i].removida = true;
			fprintf(log_, "removida %s\n", saidas[i].nome);
		}
}

static const struct wl_registry_listener registro = { global, global_saiu };

static void
ping(void *d, struct xdg_wm_base *w, uint32_t s)
{
	(void)d;
	xdg_wm_base_pong(w, s);
}

static const struct xdg_wm_base_listener wm_ouvir = { ping };

static const char *
nome_de(struct wl_output *o)
{
	for (int i = 0; i < nsaidas; i++)
		if (saidas[i].o == o)
			return saidas[i].nome;
	return "?";
}


static void
s_entrou(void *d, struct wl_surface *s, struct wl_output *o)
{
	(void)d; (void)s;
	fprintf(log_, "entrou %s\n", nome_de(o));
}

static void
s_saiu(void *d, struct wl_surface *s, struct wl_output *o)
{
	(void)d; (void)s;
	fprintf(log_, "saiu %s\n", nome_de(o));
}

static const struct wl_surface_listener sup_ouvir = { .enter = s_entrou, .leave = s_saiu };

static double
agora(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static void pedir_quadro(void);

/* O ritmo: cada retorno de quadro pede outro (um commit com o mesmo
 * buffer); a cada segundo, quantos vieram. */
static void
quadro_feito(void *d, struct wl_callback *cb, uint32_t ms)
{
	(void)d; (void)ms;
	wl_callback_destroy(cb);
	quadros++;
	double t = agora();
	if (t - segundo0 >= 1.0) {
		fprintf(log_, "ritmo %d\n", quadros);
		quadros = 0;
		segundo0 = t;
	}
	pedir_quadro();
}

static const struct wl_callback_listener quadro_ouvir = { quadro_feito };

static void
pedir_quadro(void)
{
	struct wl_callback *cb = wl_surface_frame(sup);
	wl_callback_add_listener(cb, &quadro_ouvir, NULL);
	wl_surface_attach(sup, ultimo, 0, 0);
	wl_surface_damage(sup, 0, 0, 1, 1);
	wl_surface_commit(sup);
}

static void
desenhar(void)
{
	int w = (int)lround(largura * escala / 120.0), h = (int)lround(altura * escala / 120.0);
	int passo = w * 4;
	size_t tam = (size_t)passo * h;
	int fd = memfd_create("telas-cliente", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, (off_t)tam) != 0)
		exit(1);
	uint32_t *px = mmap(NULL, tam, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (px == MAP_FAILED)
		exit(1);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
			px[y * w + x] = (x & 1) ? 0xff000000 : 0xffffffff;
	munmap(px, tam);
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int32_t)tam);
	struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, w, h, passo, WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	ultimo = b;
	wl_surface_attach(sup, b, 0, 0);
	wp_viewport_set_destination(viewport, largura, altura);
	wl_surface_damage_buffer(sup, 0, 0, w, h);
	wl_surface_commit(sup);
	desenhada = escala;
	fprintf(log_, "buffer %dx%d\n", w, h);
	if (ritmo && segundo0 == 0) {
		segundo0 = agora();
		pedir_quadro();
	}
}

static void
preferida(void *d, struct wp_fractional_scale_v1 *f, uint32_t e)
{
	(void)d; (void)f;
	escala = e;
	fprintf(log_, "escala %u\n", e);
	if (configurado && e != desenhada)
		desenhar();
}

static const struct wp_fractional_scale_v1_listener frac_ouvir = { preferida };

static void
xsup_config(void *d, struct xdg_surface *x, uint32_t s)
{
	(void)d;
	xdg_surface_ack_configure(x, s);
	if (!configurado) {
		configurado = 1;
		desenhar();
	} else {
		wl_surface_commit(sup);
	}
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
	fechar = 1;
}

static const struct xdg_toplevel_listener top_ouvir = { .configure = top_config, .close = top_fechar };

int
main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "uso: telas-cliente LOG [LARGURA ALTURA]\n");
		return 2;
	}
	log_ = fopen(argv[1], "w");
	if (log_ == NULL)
		return 1;
	setvbuf(log_, NULL, _IOLBF, 0);
	if (argc > 3) {
		largura = atoi(argv[2]);
		altura = atoi(argv[3]);
	}
	ritmo = argc > 4 && strcmp(argv[4], "ritmo") == 0;
	struct wl_display *dpy = wl_display_connect(NULL);
	if (dpy == NULL)
		return 1;
	struct wl_registry *r = wl_display_get_registry(dpy);
	wl_registry_add_listener(r, &registro, NULL);
	wl_display_roundtrip(dpy);
	if (!comp || !shm || !wm || !vp || !fsm || !xom) {
		fprintf(log_, "falta: %s%s%s%s%s%s\n", comp ? "" : "wl_compositor ", shm ? "" : "wl_shm ",
		    wm ? "" : "xdg_wm_base ", vp ? "" : "wp_viewporter ",
		    fsm ? "" : "wp_fractional_scale_manager_v1 ", xom ? "" : "zxdg_output_manager_v1");
		return 1;
	}
	for (int i = 0; i < nsaidas; i++) {
		saidas[i].x = zxdg_output_manager_v1_get_xdg_output(xom, saidas[i].o);
		zxdg_output_v1_add_listener(saidas[i].x, &xsaida_ouvir, &saidas[i]);
	}
	wl_display_roundtrip(dpy);
	for (int i = 0; i < nsaidas; i++) {
		fprintf(log_, "saida %s %d,%d %dx%d escala %d\n", saidas[i].nome, saidas[i].x0,
		    saidas[i].y0, saidas[i].w, saidas[i].h, saidas[i].escala);
		saidas[i].dita = true;
		saidas[i].ax = saidas[i].x0;
		saidas[i].ay = saidas[i].y0;
	}
	iniciado = true;

	xdg_wm_base_add_listener(wm, &wm_ouvir, NULL);
	sup = wl_compositor_create_surface(comp);
	wl_surface_add_listener(sup, &sup_ouvir, NULL);
	viewport = wp_viewporter_get_viewport(vp, sup);
	struct wp_fractional_scale_v1 *f = wp_fractional_scale_manager_v1_get_fractional_scale(fsm, sup);
	wp_fractional_scale_v1_add_listener(f, &frac_ouvir, NULL);
	struct xdg_surface *x = xdg_wm_base_get_xdg_surface(wm, sup);
	xdg_surface_add_listener(x, &xsup_ouvir, NULL);
	struct xdg_toplevel *t = xdg_surface_get_toplevel(x);
	xdg_toplevel_add_listener(t, &top_ouvir, NULL);
	xdg_toplevel_set_title(t, "Telas");
	xdg_toplevel_set_app_id(t, "telas-cliente");
	wl_surface_commit(sup);
	while (!fechar && wl_display_dispatch(dpy) >= 0)
		;
	return 0;
}
