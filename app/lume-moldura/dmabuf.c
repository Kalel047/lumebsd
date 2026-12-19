/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Os buffers da GPU (zwp_linux_dmabuf_v1, versão 3) no lume-moldura.
 *
 * Um programa que desenha pela GPU (o Firefox, um jogo, o Qt Quick) manda
 * o quadro como dmabuf: descritores da memória da placa. A moldura não
 * copia nada: cada buffer vira uma EGLImage (EGL_EXT_image_dma_buf_import)
 * e a textura da superfície aponta para ela. Por isso o buffer só volta
 * ao programa quando o próximo chega (protocolo.c).
 *
 * Só os formatos RGB de 8 bits, com os modificadores que a placa importa
 * sem textura "externa". Sem a extensão (ou com LUME_MOLDURA_SEM_DMABUF),
 * não há o global, e os programas usam wl_shm (a CPU).
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <drm_fourcc.h>

#include "linux-dmabuf-v1-protocol.h"
#include "moldura.h"

#define MAX_PLANOS 4

struct dmabuf {
	struct wl_resource *res;
	int w, h;
	uint32_t formato;
	uint32_t flags;
	int nplanos;
	int fd[MAX_PLANOS];
	uint32_t desvio[MAX_PLANOS], passo[MAX_PLANOS];
	uint64_t mod;
	bool tem_mod;
	EGLImageKHR img;
};

struct params {
	struct dmabuf *b;
	bool usado;
};

static struct moldura *mold;
static PFNEGLCREATEIMAGEKHRPROC criar_imagem;
static PFNEGLDESTROYIMAGEKHRPROC destruir_imagem;
/* glEGLImageTargetTexture2DOES (GL_OES_EGL_image), sem o gl2ext.h */
typedef void (*imagem_textura_t)(GLenum alvo, void *imagem);
static imagem_textura_t imagem_textura;
static PFNEGLQUERYDMABUFFORMATSEXTPROC consultar_formatos;
static PFNEGLQUERYDMABUFMODIFIERSEXTPROC consultar_mods;

static const uint32_t FORMATOS[] = {
	DRM_FORMAT_ARGB8888, DRM_FORMAT_XRGB8888, DRM_FORMAT_ABGR8888, DRM_FORMAT_XBGR8888,
};
#define NFORMATOS (sizeof(FORMATOS) / sizeof(FORMATOS[0]))

static void
recurso_destruir(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	wl_resource_destroy(r);
}

static void
dmabuf_liberar(struct dmabuf *b)
{
	if (b == NULL)
		return;
	if (b->img != EGL_NO_IMAGE_KHR)
		destruir_imagem(mold->tela.dpy, b->img);
	for (int i = 0; i < b->nplanos; i++)
		if (b->fd[i] >= 0)
			close(b->fd[i]);
	free(b);
}

static void
buffer_morreu(struct wl_resource *r)
{
	dmabuf_liberar(wl_resource_get_user_data(r));
}

static const struct wl_buffer_interface buffer_impl = {
	.destroy = recurso_destruir,
};

/* A EGLImage do buffer: a importação de verdade. */
static bool
importar(struct dmabuf *b)
{
	EGLint a[64];
	int k = 0;
	static const EGLint FD[] = { EGL_DMA_BUF_PLANE0_FD_EXT, EGL_DMA_BUF_PLANE1_FD_EXT,
	    EGL_DMA_BUF_PLANE2_FD_EXT, EGL_DMA_BUF_PLANE3_FD_EXT };
	static const EGLint DESVIO[] = { EGL_DMA_BUF_PLANE0_OFFSET_EXT,
	    EGL_DMA_BUF_PLANE1_OFFSET_EXT, EGL_DMA_BUF_PLANE2_OFFSET_EXT,
	    EGL_DMA_BUF_PLANE3_OFFSET_EXT };
	static const EGLint PASSO[] = { EGL_DMA_BUF_PLANE0_PITCH_EXT, EGL_DMA_BUF_PLANE1_PITCH_EXT,
	    EGL_DMA_BUF_PLANE2_PITCH_EXT, EGL_DMA_BUF_PLANE3_PITCH_EXT };
	static const EGLint MOD_LO[] = { EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT,
	    EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE2_MODIFIER_LO_EXT,
	    EGL_DMA_BUF_PLANE3_MODIFIER_LO_EXT };
	static const EGLint MOD_HI[] = { EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT,
	    EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT, EGL_DMA_BUF_PLANE2_MODIFIER_HI_EXT,
	    EGL_DMA_BUF_PLANE3_MODIFIER_HI_EXT };

	a[k++] = EGL_WIDTH;
	a[k++] = b->w;
	a[k++] = EGL_HEIGHT;
	a[k++] = b->h;
	a[k++] = EGL_LINUX_DRM_FOURCC_EXT;
	a[k++] = (EGLint)b->formato;
	for (int i = 0; i < b->nplanos; i++) {
		a[k++] = FD[i];
		a[k++] = b->fd[i];
		a[k++] = DESVIO[i];
		a[k++] = (EGLint)b->desvio[i];
		a[k++] = PASSO[i];
		a[k++] = (EGLint)b->passo[i];
		if (b->tem_mod && b->mod != DRM_FORMAT_MOD_INVALID) {
			a[k++] = MOD_LO[i];
			a[k++] = (EGLint)(b->mod & 0xffffffff);
			a[k++] = MOD_HI[i];
			a[k++] = (EGLint)(b->mod >> 32);
		}
	}
	a[k++] = EGL_IMAGE_PRESERVED_KHR;
	a[k++] = EGL_TRUE;
	a[k] = EGL_NONE;
	b->img = criar_imagem(mold->tela.dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, a);
	return b->img != EGL_NO_IMAGE_KHR;
}

/* --- zwp_linux_buffer_params_v1 -------------------------------------------- */

static void
params_somar(struct wl_client *c, struct wl_resource *r, int32_t fd, uint32_t plano,
    uint32_t desvio, uint32_t passo, uint32_t mod_hi, uint32_t mod_lo)
{
	struct params *p = wl_resource_get_user_data(r);
	(void)c;
	if (p->usado) {
		close(fd);
		wl_resource_post_error(r, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_ALREADY_USED, "já usado");
		return;
	}
	if (plano >= MAX_PLANOS) {
		close(fd);
		wl_resource_post_error(r, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_PLANE_IDX,
		    "plano %u", plano);
		return;
	}
	if (p->b->fd[plano] >= 0) {
		close(fd);
		wl_resource_post_error(r, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_PLANE_SET,
		    "plano %u repetido", plano);
		return;
	}
	p->b->fd[plano] = fd;
	p->b->desvio[plano] = desvio;
	p->b->passo[plano] = passo;
	p->b->mod = ((uint64_t)mod_hi << 32) | mod_lo;
	p->b->tem_mod = true;
	if ((int)plano + 1 > p->b->nplanos)
		p->b->nplanos = (int)plano + 1;
}

/* Cria o wl_buffer (id 0: o servidor escolhe, para o "created"). */
static struct wl_resource *
criar(struct wl_client *c, struct wl_resource *r, uint32_t id, int32_t w, int32_t h,
    uint32_t formato, uint32_t flags)
{
	struct params *p = wl_resource_get_user_data(r);
	struct dmabuf *b = p->b;

	if (p->usado) {
		wl_resource_post_error(r, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_ALREADY_USED, "já usado");
		return NULL;
	}
	p->usado = true;
	if (b->nplanos == 0 || w <= 0 || h <= 0) {
		wl_resource_post_error(r, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INCOMPLETE, "incompleto");
		return NULL;
	}
	for (int i = 0; i < b->nplanos; i++)
		if (b->fd[i] < 0) {
			wl_resource_post_error(r, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INCOMPLETE,
			    "falta o plano %d", i);
			return NULL;
		}
	b->w = w;
	b->h = h;
	b->formato = formato;
	b->flags = flags;
	if (!importar(b))
		return NULL;
	b->res = wl_resource_create(c, &wl_buffer_interface, 1, id);
	if (b->res == NULL) {
		wl_client_post_no_memory(c);
		return NULL;
	}
	wl_resource_set_implementation(b->res, &buffer_impl, b, buffer_morreu);
	p->b = NULL;	/* agora é do wl_buffer */
	return b->res;
}

static void
params_criar(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h,
    uint32_t formato, uint32_t flags)
{
	struct wl_resource *buf = criar(c, r, 0, w, h, formato, flags);
	if (buf != NULL)
		zwp_linux_buffer_params_v1_send_created(r, buf);
	else if (wl_resource_get_user_data(r) != NULL)
		zwp_linux_buffer_params_v1_send_failed(r);
}

static void
params_criar_ja(struct wl_client *c, struct wl_resource *r, uint32_t id, int32_t w,
    int32_t h, uint32_t formato, uint32_t flags)
{
	if (criar(c, r, id, w, h, formato, flags) == NULL)
		wl_resource_post_error(r, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INVALID_WL_BUFFER,
		    "a placa não importou o buffer");
}

static const struct zwp_linux_buffer_params_v1_interface params_impl = {
	.destroy = recurso_destruir,
	.add = params_somar,
	.create = params_criar,
	.create_immed = params_criar_ja,
};

static void
params_morreu(struct wl_resource *r)
{
	struct params *p = wl_resource_get_user_data(r);
	if (p->b != NULL)
		dmabuf_liberar(p->b);
	free(p);
}

/* --- zwp_linux_dmabuf_v1 ---------------------------------------------------- */

static void
dmabuf_params(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
	struct params *p = calloc(1, sizeof(*p));
	if (p == NULL || (p->b = calloc(1, sizeof(*p->b))) == NULL) {
		free(p);
		wl_client_post_no_memory(c);
		return;
	}
	for (int i = 0; i < MAX_PLANOS; i++)
		p->b->fd[i] = -1;
	p->b->img = EGL_NO_IMAGE_KHR;
	struct wl_resource *pr = wl_resource_create(c, &zwp_linux_buffer_params_v1_interface,
	    wl_resource_get_version(r), id);
	if (pr == NULL) {
		free(p->b);
		free(p);
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(pr, &params_impl, p, params_morreu);
}

static const struct zwp_linux_dmabuf_v1_interface dmabuf_impl = {
	.destroy = recurso_destruir,
	.create_params = dmabuf_params,
};

static void
dmabuf_ligar(struct wl_client *c, void *dados, uint32_t versao, uint32_t id)
{
	struct moldura *m = dados;
	struct wl_resource *r = wl_resource_create(c, &zwp_linux_dmabuf_v1_interface, versao, id);
	if (r == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(r, &dmabuf_impl, m, NULL);
	/* Os formatos e os modificadores que a placa importa (sem os de
	 * textura externa). */
	for (size_t i = 0; i < NFORMATOS; i++) {
		EGLuint64KHR mods[64];
		EGLBoolean externo[64];
		EGLint n = 0;
		if (consultar_mods(m->tela.dpy, (EGLint)FORMATOS[i], 64, mods, externo, &n) && n > 0) {
			for (int k = 0; k < n; k++) {
				if (externo[k])
					continue;
				zwp_linux_dmabuf_v1_send_modifier(r, FORMATOS[i],
				    (uint32_t)(mods[k] >> 32), (uint32_t)(mods[k] & 0xffffffff));
			}
		}
		/* Sem modificador explícito (o padrão do driver). */
		zwp_linux_dmabuf_v1_send_modifier(r, FORMATOS[i],
		    (uint32_t)(DRM_FORMAT_MOD_INVALID >> 32),
		    (uint32_t)(DRM_FORMAT_MOD_INVALID & 0xffffffff));
	}
}

bool
dmabuf_iniciar(struct moldura *m)
{
	const char *ext = eglQueryString(m->tela.dpy, EGL_EXTENSIONS);
	mold = m;
	if (getenv("LUME_MOLDURA_SEM_DMABUF") != NULL || ext == NULL ||
	    strstr(ext, "EGL_EXT_image_dma_buf_import_modifiers") == NULL)
		return false;
	criar_imagem = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
	destruir_imagem = (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
	imagem_textura = (imagem_textura_t)eglGetProcAddress("glEGLImageTargetTexture2DOES");
	consultar_formatos = (PFNEGLQUERYDMABUFFORMATSEXTPROC)
	    eglGetProcAddress("eglQueryDmaBufFormatsEXT");
	consultar_mods = (PFNEGLQUERYDMABUFMODIFIERSEXTPROC)
	    eglGetProcAddress("eglQueryDmaBufModifiersEXT");
	if (!criar_imagem || !destruir_imagem || !imagem_textura || !consultar_mods)
		return false;
	return wl_global_create(m->d, &zwp_linux_dmabuf_v1_interface, 3, m, dmabuf_ligar) != NULL;
}

/* Se o buffer é um dmabuf, liga a textura da superfície à imagem dele e
 * devolve true. */
bool
dmabuf_textura(struct sup *s, struct wl_resource *buf)
{
	if (imagem_textura == NULL || !wl_resource_instance_of(buf, &wl_buffer_interface, &buffer_impl))
		return false;
	struct dmabuf *b = wl_resource_get_user_data(buf);
	if (!s->tex)
		glGenTextures(1, &s->tex);
	glBindTexture(GL_TEXTURE_2D, s->tex);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	imagem_textura(GL_TEXTURE_2D, b->img);
	s->tw = b->w;
	s->th = b->h;
	s->opaca = b->formato == DRM_FORMAT_XRGB8888 || b->formato == DRM_FORMAT_XBGR8888;
	s->gpu = true;
	s->invertida = (b->flags & ZWP_LINUX_BUFFER_PARAMS_V1_FLAGS_Y_INVERT) != 0;
	return true;
}
