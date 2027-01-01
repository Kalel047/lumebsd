/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Um cliente Wayland de teste para a tela cheia direto do lume-moldura
 * (tests/direto.sh sem tela, tests/vkms.sh no DRM): uma janela em tela
 * cheia que manda um quadro novo a cada retorno de quadro (como um vídeo),
 * com três buffers do tamanho que a moldura pediu, todos com as mesmas
 * faixas vermelha, verde e azul. Esconde o cursor sobre ela.
 *
 *   direto-cliente --memfd [opções]   dmabuf de um memfd (o llvmpipe importa)
 *   direto-cliente --gbm NO [opções]  dmabuf alocado com o gbm na placa NO
 *                                     (XRGB8888 linear; sem o gbm, um
 *                                     buffer burro do DRM)
 *   direto-cliente --shm [opções]     wl_shm
 *   direto-cliente --feedback [DISP]  o feedback da versão 4: o padrão e o
 *                                     de uma superfície (a tabela, o
 *                                     main_device, que é o de DISP se
 *                                     dito, as tranches e o done); sai
 *   direto-cliente --crtc NO          o framebuffer de cada CRTC da placa
 *
 *   opções: --alfa (ARGB8888), --opaca (com a região opaca inteira),
 *           --sub (uma subsuperfície de 16x16 por cima), --parado (um
 *           quadro só, sem os seguintes)
 *
 * A cada 20 quadros diz, numa linha "estado ...": os quadros mandados, os
 * presented, quantos com zero_copy, os release e, dos buffers que foram
 * direto (zero_copy), quantos voltaram e quantos voltaram cedo demais
 * (antes do presented do commit que os substituiu na tela).
 *
 * Compilar: o wayland-scanner gera client-header e private-code do
 * xdg-shell, linux-dmabuf-v1 e presentation-time (veja o
 * .github/workflows/verificar.yml); -lgbm -ldrm.
 */
#define _GNU_SOURCE
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#ifdef __linux__
#include <sys/sysmacros.h>
#endif

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <gbm.h>
#include <wayland-client.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include "linux-dmabuf-v1-client-protocol.h"
#include "presentation-time-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#define XRGB8888	0x34325258u	/* 'XR24' */
#define ARGB8888	0x34325241u	/* 'AR24' */
#define MOD_LINEAR	0ull
#define MOD_INVALIDO	0x00ffffffffffffffull
#define NBUF		3
#define MAX_COMMITS	100000

static struct wl_display *d;
static struct wl_compositor *comp;
static struct wl_subcompositor *subcomp;
static struct wl_shm *shm;
static struct xdg_wm_base *wm;
static struct wl_seat *seat;
static struct wp_presentation *apres;
static struct zwp_linux_dmabuf_v1 *dmabuf;
static uint32_t dmabuf_versao;
static int eventos_formato;		/* format e modifier (não na versão 4) */

static int cw, ch;			/* o tamanho do configure */
static bool configurou, fechar, parado;
static uint32_t formato = XRGB8888;

struct buf {
	struct wl_buffer *b;
	bool ocupado;
	int commit;			/* o último commit que o mostrou */
};
static struct buf bufs[NBUF];

/* Cada commit: o buffer, se o presented chegou e com que flags. */
static struct {
	int buf;
	bool presented, zero_copy;
} commits[MAX_COMMITS];
static int ncommits, npresented, nzero, nsoltos, ndiretos_soltos, ncedo, ndescartados;

static struct wl_surface *sup;

/* --- o registro ------------------------------------------------------------- */

static void
dmabuf_formato(void *dd, struct zwp_linux_dmabuf_v1 *z, uint32_t f)
{
	(void)dd; (void)z; (void)f;
	eventos_formato++;
}

static void
dmabuf_mod(void *dd, struct zwp_linux_dmabuf_v1 *z, uint32_t f, uint32_t hi, uint32_t lo)
{
	(void)dd; (void)z; (void)f; (void)hi; (void)lo;
	eventos_formato++;
}

static const struct zwp_linux_dmabuf_v1_listener dmabuf_ouvir = { dmabuf_formato, dmabuf_mod };

static void
global(void *dd, struct wl_registry *r, uint32_t nome, const char *iface, uint32_t v)
{
	(void)dd;
	if (strcmp(iface, "wl_compositor") == 0)
		comp = wl_registry_bind(r, nome, &wl_compositor_interface, 4);
	else if (strcmp(iface, "wl_subcompositor") == 0)
		subcomp = wl_registry_bind(r, nome, &wl_subcompositor_interface, 1);
	else if (strcmp(iface, "wl_shm") == 0)
		shm = wl_registry_bind(r, nome, &wl_shm_interface, 1);
	else if (strcmp(iface, "xdg_wm_base") == 0)
		wm = wl_registry_bind(r, nome, &xdg_wm_base_interface, 1);
	else if (strcmp(iface, "wl_seat") == 0)
		seat = wl_registry_bind(r, nome, &wl_seat_interface, 1);
	else if (strcmp(iface, "wp_presentation") == 0)
		apres = wl_registry_bind(r, nome, &wp_presentation_interface, 1);
	else if (strcmp(iface, "zwp_linux_dmabuf_v1") == 0 && v >= 3) {
		dmabuf_versao = v < 4 ? v : 4;
		dmabuf = wl_registry_bind(r, nome, &zwp_linux_dmabuf_v1_interface, dmabuf_versao);
		zwp_linux_dmabuf_v1_add_listener(dmabuf, &dmabuf_ouvir, NULL);
	}
}

static void
global_saiu(void *dd, struct wl_registry *r, uint32_t nome)
{
	(void)dd; (void)r; (void)nome;
}

static const struct wl_registry_listener registro = { global, global_saiu };

static void
ping(void *dd, struct xdg_wm_base *w, uint32_t s)
{
	(void)dd;
	xdg_wm_base_pong(w, s);
}

static const struct xdg_wm_base_listener wm_ouvir = { ping };

/* --- o cursor: escondido sobre a janela ---------------------------------------- */

static void
p_entrou(void *dd, struct wl_pointer *p, uint32_t s, struct wl_surface *su, wl_fixed_t x,
    wl_fixed_t y)
{
	(void)dd; (void)su; (void)x; (void)y;
	wl_pointer_set_cursor(p, s, NULL, 0, 0);
}

static void
p_saiu(void *dd, struct wl_pointer *p, uint32_t s, struct wl_surface *su)
{
	(void)dd; (void)p; (void)s; (void)su;
}

static void
p_moveu(void *dd, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y)
{
	(void)dd; (void)p; (void)t; (void)x; (void)y;
}

static void
p_botao(void *dd, struct wl_pointer *p, uint32_t s, uint32_t t, uint32_t b, uint32_t e)
{
	(void)dd; (void)p; (void)s; (void)t; (void)b; (void)e;
}

static void
p_eixo(void *dd, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v)
{
	(void)dd; (void)p; (void)t; (void)a; (void)v;
}

static const struct wl_pointer_listener ponteiro_ouvir = {
	.enter = p_entrou, .leave = p_saiu, .motion = p_moveu, .button = p_botao, .axis = p_eixo,
};

/* --- a janela ------------------------------------------------------------------ */

static void
xsup_config(void *dd, struct xdg_surface *x, uint32_t s)
{
	(void)dd;
	xdg_surface_ack_configure(x, s);
	configurou = true;
}

static const struct xdg_surface_listener xsup_ouvir = { xsup_config };

static void
top_config(void *dd, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *e)
{
	(void)dd; (void)t; (void)e;
	if (w > 0 && h > 0) {
		cw = w;
		ch = h;
	}
}

static void
top_fechar(void *dd, struct xdg_toplevel *t)
{
	(void)dd; (void)t;
	fechar = true;
}

static const struct xdg_toplevel_listener top_ouvir = { top_config, top_fechar, NULL, NULL };

/* --- os buffers ------------------------------------------------------------------ */

static void
pintar(uint8_t *px, int w, int h, int passo)
{
	for (int y = 0; y < h; y++) {
		uint32_t *l = (uint32_t *)(px + (size_t)y * (size_t)passo);
		for (int x = 0; x < w; x++)
			l[x] = x < w / 3 ? 0xffd02020 : x < 2 * w / 3 ? 0xff20a020 : 0xff2040d0;
	}
}

static void
buf_solto(void *dd, struct wl_buffer *b)
{
	struct buf *k = dd;
	(void)b;
	k->ocupado = false;
	nsoltos++;
	/* Foi direto? Então o commit que o tirou da tela (o seguinte) já
	 * teve de chegar à tela antes. */
	int c = k->commit;
	if (c >= 0 && c < ncommits && commits[c].zero_copy) {
		ndiretos_soltos++;
		if (c + 1 >= ncommits || !commits[c + 1].presented)
			ncedo++;
	}
}

static const struct wl_buffer_listener buf_ouvir = { buf_solto };

static struct wl_buffer *
de_dmabuf(int fd, uint32_t passo, uint32_t desvio, uint64_t mod, int w, int h)
{
	struct zwp_linux_buffer_params_v1 *p = zwp_linux_dmabuf_v1_create_params(dmabuf);
	zwp_linux_buffer_params_v1_add(p, fd, 0, desvio, passo, (uint32_t)(mod >> 32),
	    (uint32_t)(mod & 0xffffffff));
	struct wl_buffer *b = zwp_linux_buffer_params_v1_create_immed(p, w, h, formato, 0);
	zwp_linux_buffer_params_v1_destroy(p);
	close(fd);
	return b;
}

static struct wl_buffer *
buf_memfd(int w, int h)
{
	int passo = w * 4;
	size_t tam = (size_t)passo * (size_t)h;
	int fd = memfd_create("direto-cliente", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, (off_t)tam) != 0)
		return NULL;
	uint8_t *px = mmap(NULL, tam, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (px == MAP_FAILED)
		return NULL;
	pintar(px, w, h, passo);
	munmap(px, tam);
	return de_dmabuf(fd, (uint32_t)passo, 0, MOD_LINEAR, w, h);
}

static struct wl_buffer *
buf_shm(int w, int h, int cor)
{
	int passo = w * 4;
	size_t tam = (size_t)passo * (size_t)h;
	int fd = memfd_create("direto-cliente-shm", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, (off_t)tam) != 0)
		return NULL;
	uint8_t *px = mmap(NULL, tam, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (px == MAP_FAILED)
		return NULL;
	if (cor)
		for (size_t i = 0; i < tam / 4; i++)
			((uint32_t *)px)[i] = (uint32_t)cor;
	else
		pintar(px, w, h, passo);
	munmap(px, tam);
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int32_t)tam);
	struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, w, h, passo,
	    formato == ARGB8888 ? WL_SHM_FORMAT_ARGB8888 : WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	return b;
}

static int placa_fd = -1;
static struct gbm_device *gbm;

/* Na placa: com o gbm (linear, para o plano), senão um buffer burro. */
static struct wl_buffer *
buf_placa(int w, int h)
{
	if (gbm != NULL) {
		struct gbm_bo *bo = gbm_bo_create(gbm, (uint32_t)w, (uint32_t)h, formato,
		    GBM_BO_USE_SCANOUT | GBM_BO_USE_LINEAR);
		if (bo != NULL) {
			uint32_t passo = 0;
			void *dados = NULL;
			uint8_t *px = gbm_bo_map(bo, 0, 0, (uint32_t)w, (uint32_t)h, GBM_BO_TRANSFER_WRITE,
			    &passo, &dados);
			if (px != NULL) {
				pintar(px, w, h, (int)passo);
				gbm_bo_unmap(bo, dados);
				uint64_t mod = gbm_bo_get_modifier(bo);
				return de_dmabuf(gbm_bo_get_fd(bo), gbm_bo_get_stride(bo),
				    gbm_bo_get_offset(bo, 0), mod, w, h);
			}
			fprintf(stderr, "direto-cliente: o gbm não mapeou o buffer: um burro\n");
			gbm_bo_destroy(bo);
		} else {
			fprintf(stderr, "direto-cliente: o gbm não alocou: um buffer burro\n");
		}
	}
	uint32_t alca = 0, passo = 0;
	uint64_t tam = 0, desvio = 0;
	int prime = -1;
	if (drmModeCreateDumbBuffer(placa_fd, (uint32_t)w, (uint32_t)h, 32, 0, &alca, &passo, &tam) ||
	    drmModeMapDumbBuffer(placa_fd, alca, &desvio))
		return NULL;
	uint8_t *px = mmap(NULL, (size_t)tam, PROT_READ | PROT_WRITE, MAP_SHARED, placa_fd,
	    (off_t)desvio);
	if (px == MAP_FAILED)
		return NULL;
	pintar(px, w, h, (int)passo);
	munmap(px, (size_t)tam);
	if (drmPrimeHandleToFD(placa_fd, alca, DRM_CLOEXEC | DRM_RDWR, &prime) != 0)
		return NULL;
	return de_dmabuf(prime, passo, 0, MOD_LINEAR, w, h);
}

/* --- os quadros ------------------------------------------------------------------- */

static void
mostrar(void)
{
	printf("estado quadros=%d presented=%d zero_copy=%d soltos=%d diretos_soltos=%d cedo=%d "
	    "descartados=%d\n", ncommits, npresented, nzero, nsoltos, ndiretos_soltos, ncedo,
	    ndescartados);
	fflush(stdout);
}

static void
ap_saida(void *dd, struct wp_presentation_feedback *f, struct wl_output *o)
{
	(void)dd; (void)f; (void)o;
}

static void
ap_presented(void *dd, struct wp_presentation_feedback *f, uint32_t sh, uint32_t sl, uint32_t ns,
    uint32_t refresh, uint32_t sqh, uint32_t sql, uint32_t flags)
{
	int c = (int)(intptr_t)dd;
	(void)sh; (void)sl; (void)ns; (void)refresh; (void)sqh; (void)sql;
	commits[c].presented = true;
	commits[c].zero_copy = (flags & WP_PRESENTATION_FEEDBACK_KIND_ZERO_COPY) != 0;
	npresented++;
	nzero += commits[c].zero_copy;
	wp_presentation_feedback_destroy(f);
}

static void
ap_descartado(void *dd, struct wp_presentation_feedback *f)
{
	(void)dd;
	ndescartados++;
	wp_presentation_feedback_destroy(f);
}

static const struct wp_presentation_feedback_listener ap_ouvir = { ap_saida, ap_presented,
	ap_descartado };

static void quadro(void);

static void
quadro_feito(void *dd, struct wl_callback *cb, uint32_t t)
{
	(void)dd; (void)t;
	wl_callback_destroy(cb);
	if (!parado)
		quadro();
}

static const struct wl_callback_listener quadro_ouvir = { quadro_feito };

/* O próximo quadro: um buffer livre (os três podem estar presos: um na
 * tela, um no ar; o terceiro sempre volta). */
static void
quadro(void)
{
	int k = -1;
	for (int i = 0; i < NBUF && k < 0; i++)
		if (!bufs[(ncommits + i) % NBUF].ocupado)
			k = (ncommits + i) % NBUF;
	struct wl_callback *cb = wl_surface_frame(sup);
	wl_callback_add_listener(cb, &quadro_ouvir, NULL);
	if (k < 0 || ncommits >= MAX_COMMITS) {
		wl_surface_commit(sup);	/* só o retorno de quadro */
		return;
	}
	bufs[k].ocupado = true;
	bufs[k].commit = ncommits;
	commits[ncommits].buf = k;
	if (apres != NULL) {
		struct wp_presentation_feedback *f = wp_presentation_feedback(apres, sup);
		wp_presentation_feedback_add_listener(f, &ap_ouvir, (void *)(intptr_t)ncommits);
	}
	wl_surface_attach(sup, bufs[k].b, 0, 0);
	wl_surface_damage_buffer(sup, 0, 0, cw, ch);
	wl_surface_commit(sup);
	if (++ncommits % 20 == 0)
		mostrar();
}

/* --- o feedback (a versão 4) ----------------------------------------------------- */

struct fb_estado {
	bool done, tabela;
	uint32_t tam;
	int pares, tranches, scanout, idx_fora, com_xrgb;
	bool tem_main;
	dev_t main, alvo;
	bool alvo_main;			/* a última tranche é a do main_device */
	uint32_t flags;
	int formatos_tranche;
	struct { uint32_t f, pad; uint64_t mod; } *t;
};

static void
fb_done(void *dd, struct zwp_linux_dmabuf_feedback_v1 *f)
{
	struct fb_estado *e = dd;
	(void)f;
	e->done = true;
}

static void
fb_tabela(void *dd, struct zwp_linux_dmabuf_feedback_v1 *f, int32_t fd, uint32_t tam)
{
	struct fb_estado *e = dd;
	(void)f;
	e->tabela = true;
	e->tam = tam;
	e->pares = (int)(tam / 16);
	void *p = tam > 0 ? mmap(NULL, tam, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
	if (p != MAP_FAILED) {
		e->t = malloc(tam);
		if (e->t != NULL)
			memcpy(e->t, p, tam);
		munmap(p, tam);
	}
	close(fd);
}

static void
fb_main(void *dd, struct zwp_linux_dmabuf_feedback_v1 *f, struct wl_array *a)
{
	struct fb_estado *e = dd;
	(void)f;
	if (a->size == sizeof(dev_t)) {
		memcpy(&e->main, a->data, sizeof(dev_t));
		e->tem_main = true;
	}
}

static void
fb_tranche_fim(void *dd, struct zwp_linux_dmabuf_feedback_v1 *f)
{
	struct fb_estado *e = dd;
	(void)f;
	e->tranches++;
	if (e->flags & ZWP_LINUX_DMABUF_FEEDBACK_V1_TRANCHE_FLAGS_SCANOUT)
		e->scanout++;
	e->alvo_main = e->tem_main && e->alvo == e->main;
	e->flags = 0;
}

static void
fb_alvo(void *dd, struct zwp_linux_dmabuf_feedback_v1 *f, struct wl_array *a)
{
	struct fb_estado *e = dd;
	(void)f;
	if (a->size == sizeof(dev_t))
		memcpy(&e->alvo, a->data, sizeof(dev_t));
}

static void
fb_formatos(void *dd, struct zwp_linux_dmabuf_feedback_v1 *f, struct wl_array *a)
{
	struct fb_estado *e = dd;
	uint16_t *i;
	(void)f;
	wl_array_for_each(i, a) {
		e->formatos_tranche++;
		if ((int)*i >= e->pares)
			e->idx_fora++;
		else if (e->t != NULL && e->t[*i].f == XRGB8888)
			e->com_xrgb++;
	}
}

static void
fb_flags(void *dd, struct zwp_linux_dmabuf_feedback_v1 *f, uint32_t flags)
{
	struct fb_estado *e = dd;
	(void)f;
	e->flags = flags;
}

static const struct zwp_linux_dmabuf_feedback_v1_listener fb_ouvir = { fb_done, fb_tabela,
	fb_main, fb_tranche_fim, fb_alvo, fb_formatos, fb_flags };

/* Confere um feedback que acabou; true se está certo. */
static bool
fb_conferir(const char *nome, struct fb_estado *e, const char *disp)
{
	bool pad = true;
	for (int i = 0; e->t != NULL && i < e->pares; i++)
		pad &= e->t[i].pad == 0;
	bool ok = e->done && e->tabela && e->tam > 0 && e->tam % 16 == 0 && pad && e->tem_main &&
	    e->tranches >= 1 && e->alvo_main && e->idx_fora == 0 && e->com_xrgb > 0;
	if (disp != NULL) {
		struct stat st;
		ok &= stat(disp, &st) == 0 && st.st_rdev == e->main;
	}
	printf("%s %s tabela=%u pares=%d main=%u:%u tranches=%d scanout=%d indices=%d fora=%d "
	    "xrgb=%d\n", nome, ok ? "ok" : "ERRADO", e->tam, e->pares, major(e->main), minor(e->main),
	    e->tranches, e->scanout, e->formatos_tranche, e->idx_fora, e->com_xrgb);
	return ok;
}

static int
feedback(const char *disp)
{
	if (dmabuf == NULL) {
		printf("feedback pulou: sem zwp_linux_dmabuf_v1\n");
		return 3;
	}
	if (dmabuf_versao < 4) {
		printf("feedback pulou: o linux-dmabuf na versão %u\n", dmabuf_versao);
		return 3;
	}
	struct fb_estado padrao, desup;
	memset(&padrao, 0, sizeof(padrao));
	memset(&desup, 0, sizeof(desup));
	struct zwp_linux_dmabuf_feedback_v1 *f = zwp_linux_dmabuf_v1_get_default_feedback(dmabuf);
	zwp_linux_dmabuf_feedback_v1_add_listener(f, &fb_ouvir, &padrao);
	struct wl_surface *s = wl_compositor_create_surface(comp);
	struct zwp_linux_dmabuf_feedback_v1 *fs = zwp_linux_dmabuf_v1_get_surface_feedback(dmabuf, s);
	zwp_linux_dmabuf_feedback_v1_add_listener(fs, &fb_ouvir, &desup);
	for (int i = 0; i < 50 && (!padrao.done || !desup.done); i++)
		if (wl_display_roundtrip(d) < 0)
			break;
	bool ok = fb_conferir("feedback-padrao", &padrao, disp);
	ok &= fb_conferir("feedback-superficie", &desup, disp);
	printf("feedback eventos-format-modifier=%d\n", eventos_formato);
	ok &= eventos_formato == 0;
	printf("feedback %s\n", ok ? "certo" : "errado");
	return ok ? 0 : 1;
}

/* --- os CRTCs ---------------------------------------------------------------------- */

static int
crtcs(const char *no)
{
	int fd = open(no, O_RDWR | O_CLOEXEC);
	drmModeRes *r = fd >= 0 ? drmModeGetResources(fd) : NULL;
	if (r == NULL) {
		fprintf(stderr, "direto-cliente: %s: %s\n", no, strerror(errno));
		return 1;
	}
	for (int i = 0; i < r->count_crtcs; i++) {
		drmModeCrtc *c = drmModeGetCrtc(fd, r->crtcs[i]);
		if (c != NULL)
			printf("crtc %u fb=%u\n", c->crtc_id, c->buffer_id);
		drmModeFreeCrtc(c);
	}
	drmModeFreeResources(r);
	return 0;
}

int
main(int argc, char **argv)
{
	enum { MEMFD, PLACA, SHM, FEEDBACK } modo = MEMFD;
	const char *no = NULL;
	bool com_sub = false, opaca = false;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--memfd") == 0)
			modo = MEMFD;
		else if (strcmp(argv[i], "--shm") == 0)
			modo = SHM;
		else if (strcmp(argv[i], "--gbm") == 0 && i + 1 < argc) {
			modo = PLACA;
			no = argv[++i];
		} else if (strcmp(argv[i], "--feedback") == 0) {
			modo = FEEDBACK;
			if (i + 1 < argc && argv[i + 1][0] != '-')
				no = argv[++i];
		} else if (strcmp(argv[i], "--crtc") == 0 && i + 1 < argc)
			return crtcs(argv[i + 1]);
		else if (strcmp(argv[i], "--alfa") == 0)
			formato = ARGB8888;
		else if (strcmp(argv[i], "--opaca") == 0)
			opaca = true;
		else if (strcmp(argv[i], "--sub") == 0)
			com_sub = true;
		else if (strcmp(argv[i], "--parado") == 0)
			parado = true;
		else {
			fprintf(stderr, "direto-cliente: opção %s?\n", argv[i]);
			return 2;
		}
	}
	d = wl_display_connect(NULL);
	if (d == NULL) {
		fprintf(stderr, "direto-cliente: sem Wayland\n");
		return 1;
	}
	struct wl_registry *r = wl_display_get_registry(d);
	wl_registry_add_listener(r, &registro, NULL);
	wl_display_roundtrip(d);
	wl_display_roundtrip(d);
	if (modo == FEEDBACK)
		return feedback(no);
	if (comp == NULL || wm == NULL || shm == NULL || (modo != SHM && dmabuf == NULL)) {
		printf("direto-cliente: pulou: o compositor não oferece %s\n",
		    modo != SHM && dmabuf == NULL ? "zwp_linux_dmabuf_v1" : "o básico");
		return 3;
	}
	if (modo == PLACA) {
		placa_fd = open(no, O_RDWR | O_CLOEXEC);
		if (placa_fd < 0) {
			fprintf(stderr, "direto-cliente: %s: %s\n", no, strerror(errno));
			return 1;
		}
		gbm = gbm_create_device(placa_fd);
	}
	xdg_wm_base_add_listener(wm, &wm_ouvir, NULL);
	if (seat != NULL) {
		struct wl_pointer *p = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(p, &ponteiro_ouvir, NULL);
	}

	sup = wl_compositor_create_surface(comp);
	struct xdg_surface *xs = xdg_wm_base_get_xdg_surface(wm, sup);
	xdg_surface_add_listener(xs, &xsup_ouvir, NULL);
	struct xdg_toplevel *t = xdg_surface_get_toplevel(xs);
	xdg_toplevel_add_listener(t, &top_ouvir, NULL);
	xdg_toplevel_set_title(t, "direto");
	xdg_toplevel_set_app_id(t, "direto-cliente");
	xdg_toplevel_set_fullscreen(t, NULL);
	wl_surface_commit(sup);
	while (!configurou && wl_display_dispatch(d) >= 0)
		;
	/* O tamanho da tela cheia (o configure pode vir em dois: o primeiro
	 * sem o tamanho). */
	for (int i = 0; i < 20 && (cw <= 0 || ch <= 0); i++)
		wl_display_roundtrip(d);
	if (cw <= 0 || ch <= 0) {
		fprintf(stderr, "direto-cliente: a moldura não disse o tamanho da tela cheia\n");
		return 1;
	}
	for (int k = 0; k < NBUF; k++) {
		bufs[k].b = modo == SHM ? buf_shm(cw, ch, 0) : modo == PLACA ? buf_placa(cw, ch) :
		    buf_memfd(cw, ch);
		if (bufs[k].b == NULL) {
			printf("direto-cliente: pulou: o buffer %dx%d não foi criado\n", cw, ch);
			return 3;
		}
		bufs[k].commit = -1;
		wl_buffer_add_listener(bufs[k].b, &buf_ouvir, &bufs[k]);
	}
	if (opaca) {
		struct wl_region *g = wl_compositor_create_region(comp);
		wl_region_add(g, 0, 0, cw, ch);
		wl_surface_set_opaque_region(sup, g);
		wl_region_destroy(g);
	}
	if (com_sub && subcomp != NULL) {
		struct wl_surface *ss = wl_compositor_create_surface(comp);
		struct wl_subsurface *sb = wl_subcompositor_get_subsurface(subcomp, ss, sup);
		wl_subsurface_set_position(sb, 20, 20);
		wl_subsurface_set_desync(sb);
		wl_surface_attach(ss, buf_shm(16, 16, (int)0xff000000), 0, 0);
		wl_surface_commit(ss);
	}
	printf("direto-cliente: %dx%d, %s, dmabuf v%u\n", cw, ch,
	    modo == SHM ? "wl_shm" : modo == PLACA ? (gbm != NULL ? "gbm" : "burro") : "memfd",
	    dmabuf_versao);
	fflush(stdout);
	quadro();
	while (!fechar && wl_display_dispatch(d) >= 0)
		;
	mostrar();
	return 0;
}
