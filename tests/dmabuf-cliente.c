/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Um cliente Wayland de teste que manda o quadro como dmabuf
 * (zwp_linux_dmabuf_v1): um memfd com faixas de cor, em XRGB8888 linear.
 * Serve para conferir, sem placa de vídeo, o caminho do lume-moldura que
 * importa buffers da GPU (o llvmpipe do Mesa importa um memfd como se
 * fosse um dmabuf). Fica aberto até ser fechado (ou SIGTERM).
 *
 *   tests/dmabuf-cliente LARGURA ALTURA
 *
 * Compilar: o wayland-scanner gera client-header e private-code do
 * xdg-shell e do linux-dmabuf-v1 (veja tests/moldura.sh).
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <wayland-client.h>

#include "linux-dmabuf-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#define DRM_FORMAT_XRGB8888 0x34325258	/* 'XR24' */

static struct wl_compositor *comp;
static struct xdg_wm_base *wm;
static struct zwp_linux_dmabuf_v1 *dmabuf;
static int configurado, fechar;

static void
global(void *d, struct wl_registry *r, uint32_t nome, const char *iface, uint32_t v)
{
	(void)d;
	if (strcmp(iface, "wl_compositor") == 0)
		comp = wl_registry_bind(r, nome, &wl_compositor_interface, 4);
	else if (strcmp(iface, "xdg_wm_base") == 0)
		wm = wl_registry_bind(r, nome, &xdg_wm_base_interface, 1);
	else if (strcmp(iface, "zwp_linux_dmabuf_v1") == 0 && v >= 3)
		dmabuf = wl_registry_bind(r, nome, &zwp_linux_dmabuf_v1_interface, 3);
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
	fechar = 1;
}

static const struct xdg_toplevel_listener top_ouvir = { top_config, top_fechar, NULL, NULL };

int
main(int argc, char **argv)
{
	int w = argc > 1 ? atoi(argv[1]) : 320, h = argc > 2 ? atoi(argv[2]) : 200;
	struct wl_display *d = wl_display_connect(NULL);
	if (d == NULL) {
		fprintf(stderr, "dmabuf-cliente: sem Wayland\n");
		return 1;
	}
	struct wl_registry *r = wl_display_get_registry(d);
	wl_registry_add_listener(r, &registro, NULL);
	wl_display_roundtrip(d);
	if (comp == NULL || wm == NULL || dmabuf == NULL) {
		fprintf(stderr, "dmabuf-cliente: o compositor não oferece zwp_linux_dmabuf_v1\n");
		return 2;
	}
	xdg_wm_base_add_listener(wm, &wm_ouvir, NULL);

	/* O quadro: faixas verticais vermelha, verde e azul. */
	int passo = w * 4, tam = passo * h;
	int fd = memfd_create("dmabuf-cliente", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, tam) != 0)
		return 1;
	uint32_t *px = mmap(NULL, (size_t)tam, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
			px[y * w + x] = x < w / 3 ? 0xffd02020 : x < 2 * w / 3 ? 0xff20a020 : 0xff2040d0;
	munmap(px, (size_t)tam);

	struct zwp_linux_buffer_params_v1 *p = zwp_linux_dmabuf_v1_create_params(dmabuf);
	zwp_linux_buffer_params_v1_add(p, fd, 0, 0, (uint32_t)passo, 0, 0);	/* linear */
	struct wl_buffer *buf = zwp_linux_buffer_params_v1_create_immed(p, w, h,
	    DRM_FORMAT_XRGB8888, 0);

	struct wl_surface *s = wl_compositor_create_surface(comp);
	struct xdg_surface *xs = xdg_wm_base_get_xdg_surface(wm, s);
	xdg_surface_add_listener(xs, &xsup_ouvir, NULL);
	struct xdg_toplevel *t = xdg_surface_get_toplevel(xs);
	xdg_toplevel_add_listener(t, &top_ouvir, NULL);
	xdg_toplevel_set_title(t, "dmabuf");
	xdg_toplevel_set_app_id(t, "dmabuf-cliente");
	wl_surface_commit(s);
	while (!configurado && wl_display_dispatch(d) >= 0)
		;
	wl_surface_attach(s, buf, 0, 0);
	wl_surface_damage_buffer(s, 0, 0, w, h);
	wl_surface_commit(s);
	while (!fechar && wl_display_dispatch(d) >= 0)
		;
	return 0;
}
