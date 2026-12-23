/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Onde o lume-motor desenha:
 *   - DRM/KMS: direto na tela, sem X11 nem Wayland. Abre /dev/dri/cardN,
 *     escolhe os monitores ligados e, em cada um, o modo da resolução
 *     preferida com a maior taxa de atualização (180 Hz, se o painel
 *     tiver), e troca os quadros no vblank (page flip), com GBM e EGL; com
 *     vários monitores, um quadro largo, que cada um mostra a partir do seu
 *     x;
 *   - sem tela (surfaceless): o mesmo motor num contexto EGL sem janela,
 *     para testes e para gerar imagens (PNG).
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>
#include <gbm.h>
#include <png.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include "saida.h"

static char erro[512];

const char *
motor_saida_erro(void)
{
	return erro;
}

static bool
contexto(saida *s, EGLenum plataforma, void *nativo, bool janela)
{
	PFNEGLGETPLATFORMDISPLAYEXTPROC get_display =
	    (void *)eglGetProcAddress("eglGetPlatformDisplayEXT");
	if (get_display == NULL) {
		snprintf(erro, sizeof(erro), "EGL sem eglGetPlatformDisplayEXT");
		return false;
	}
	s->dpy = get_display(plataforma, nativo, NULL);
	if (s->dpy == EGL_NO_DISPLAY || !eglInitialize(s->dpy, NULL, NULL)) {
		snprintf(erro, sizeof(erro), "EGL: não abriu o display (0x%x)",
		    eglGetError());
		return false;
	}
	eglBindAPI(EGL_OPENGL_ES_API);
	EGLint attrs[] = {
		EGL_SURFACE_TYPE, janela ? EGL_WINDOW_BIT : EGL_PBUFFER_BIT,
		EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
		EGL_ALPHA_SIZE, 0,
		EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
		EGL_NONE
	};
	EGLConfig cfgs[64];
	EGLint n = 0;
	eglChooseConfig(s->dpy, attrs, cfgs, 64, &n);
	if (n == 0 && !janela) {
		/* Sem tela, qualquer configuração com GLES 3 serve. */
		EGLint min[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE };
		eglChooseConfig(s->dpy, min, cfgs, 64, &n);
	}
	if (n == 0) {
		snprintf(erro, sizeof(erro), "EGL: nenhuma configuração GLES 3");
		return false;
	}
	s->cfg = cfgs[0];
	if (janela) {
		/* A configuração tem que bater com o formato do GBM (XRGB8888). */
		for (EGLint i = 0; i < n; i++) {
			EGLint id;
			eglGetConfigAttrib(s->dpy, cfgs[i], EGL_NATIVE_VISUAL_ID, &id);
			if ((uint32_t)id == GBM_FORMAT_XRGB8888) {
				s->cfg = cfgs[i];
				break;
			}
		}
	}
	EGLint ctx[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 1,
		EGL_NONE };
	s->ctx = eglCreateContext(s->dpy, janela ? s->cfg : EGL_NO_CONFIG_KHR,
	    EGL_NO_CONTEXT, ctx);
	if (s->ctx == EGL_NO_CONTEXT && !janela)
		s->ctx = eglCreateContext(s->dpy, s->cfg, EGL_NO_CONTEXT, ctx);
	if (s->ctx == EGL_NO_CONTEXT) {
		snprintf(erro, sizeof(erro), "EGL: sem contexto OpenGL ES 3.1 (0x%x)",
		    eglGetError());
		return false;
	}
	return true;
}

/* --- sem tela ----------------------------------------------------------- */

bool
motor_saida_sem_tela(saida *s, int w, int h)
{
	memset(s, 0, sizeof(*s));
	s->w = w;
	s->h = h;
	if (!contexto(s, EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, false))
		return false;
	if (!eglMakeCurrent(s->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, s->ctx)) {
		snprintf(erro, sizeof(erro), "EGL: makeCurrent sem superfície");
		return false;
	}
	/* O destino: um framebuffer comum. */
	glGenRenderbuffers(1, &s->rb);
	glBindRenderbuffer(GL_RENDERBUFFER, s->rb);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, w, h);
	glGenFramebuffers(1, &s->fb);
	glBindFramebuffer(GL_FRAMEBUFFER, s->fb);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
	    GL_RENDERBUFFER, s->rb);
	return true;
}

bool
motor_saida_png(saida *s, const char *arquivo)
{
	unsigned char *px = malloc((size_t)s->w * s->h * 4);
	if (px == NULL)
		return false;
	glBindFramebuffer(GL_READ_FRAMEBUFFER, s->fb);
	glReadPixels(0, 0, s->w, s->h, GL_RGBA, GL_UNSIGNED_BYTE, px);
	FILE *f = fopen(arquivo, "wb");
	if (f == NULL) {
		free(px);
		return false;
	}
	png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL,
	    NULL, NULL);
	png_infop info = png_create_info_struct(png);
	if (setjmp(png_jmpbuf(png))) {
		png_destroy_write_struct(&png, &info);
		fclose(f);
		free(px);
		return false;
	}
	png_init_io(png, f);
	png_set_IHDR(png, info, s->w, s->h, 8, PNG_COLOR_TYPE_RGBA,
	    PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT,
	    PNG_FILTER_TYPE_DEFAULT);
	png_write_info(png, info);
	/* O OpenGL guarda de baixo para cima. */
	for (int y = s->h - 1; y >= 0; y--)
		png_write_row(png, px + (size_t)y * s->w * 4);
	png_write_end(png, NULL);
	png_destroy_write_struct(&png, &info);
	fclose(f);
	free(px);
	return true;
}

/* --- DRM/KMS ------------------------------------------------------------ */

struct buffer_fb {
	uint32_t fb;
};

static void
fb_destruir(struct gbm_bo *bo, void *dados)
{
	struct buffer_fb *b = dados;
	int fd = gbm_device_get_fd(gbm_bo_get_device(bo));
	if (b->fb)
		drmModeRmFB(fd, b->fb);
	free(b);
}

static uint32_t
fb_de(saida *s, struct gbm_bo *bo)
{
	struct buffer_fb *b = gbm_bo_get_user_data(bo);
	if (b)
		return b->fb;
	b = calloc(1, sizeof(*b));
	uint32_t alca = gbm_bo_get_handle(bo).u32, passo = gbm_bo_get_stride(bo);
	if (drmModeAddFB(s->fd, gbm_bo_get_width(bo), gbm_bo_get_height(bo), 24,
	    32, passo, alca, &b->fb) != 0) {
		free(b);
		return 0;
	}
	gbm_bo_set_user_data(bo, b, fb_destruir);
	return b->fb;
}

static int
taxa(const drmModeModeInfo *m)
{
	/* mHz, como o kernel calcula. */
	return (int)((m->clock * 1000000LL / m->htotal + m->vtotal / 2) / m->vtotal);
}

bool
motor_saida_drm(saida *s, const char *dispositivo)
{
	int fd = open(dispositivo, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		memset(s, 0, sizeof(*s));
		snprintf(erro, sizeof(erro), "%s: %s", dispositivo, strerror(errno));
		return false;
	}
	return motor_saida_drm_fd(s, fd);
}

bool
motor_saida_drm_fd(saida *s, int fd)
{
	return motor_saida_drm_varias(s, fd, 1, NULL);
}

static const char *const TIPOS_CONECTOR[] = { "Unknown", "VGA", "DVI-I", "DVI-D", "DVI-A",
	"Composite", "SVIDEO", "LVDS", "Component", "DIN", "DP", "HDMI-A", "HDMI-B", "TV",
	"eDP", "Virtual", "DSI", "DPI", "Writeback", "SPI", "USB" };

/* O nome do monitor no EDID (o descritor 0xFC). */
static void
modelo_edid(int fd, drmModeConnector *con, char *saida, size_t n)
{
	saida[0] = '\0';
	for (int i = 0; i < con->count_props; i++) {
		drmModePropertyRes *p = drmModeGetProperty(fd, con->props[i]);
		if (p == NULL)
			continue;
		if (strcmp(p->name, "EDID") == 0 && (p->flags & DRM_MODE_PROP_BLOB)) {
			drmModePropertyBlobRes *b = drmModeGetPropertyBlob(fd, (uint32_t)con->prop_values[i]);
			if (b != NULL && b->length >= 128) {
				const unsigned char *e = b->data;
				for (int d = 54; d + 18 <= 126; d += 18)
					if (e[d] == 0 && e[d + 1] == 0 && e[d + 3] == 0xfc) {
						size_t k = 0;
						for (int c = 5; c < 18 && e[d + c] != '\n' && k + 1 < n; c++)
							saida[k++] = (char)e[d + c];
						saida[k] = '\0';
						while (k > 0 && saida[k - 1] == ' ')
							saida[--k] = '\0';
					}
			}
			drmModeFreePropertyBlob(b);
		}
		drmModeFreeProperty(p);
	}
}

/* A posição do nome em "ordem" (ou um número grande). */
static int
posicao_em(const char *ordem, const char *nome)
{
	if (ordem == NULL)
		return 1000;
	char t[256];
	snprintf(t, sizeof(t), "%s", ordem);
	int i = 0;
	for (char *ctx, *x = strtok_r(t, " ,;", &ctx); x; x = strtok_r(NULL, " ,;", &ctx), i++)
		if (strcmp(x, nome) == 0)
			return i;
	return 1000;
}

bool
motor_saida_drm_varias(saida *s, int fd, int max, const char *ordem)
{
	memset(s, 0, sizeof(*s));
	s->fd = fd;
	if (max < 1)
		max = 1;
	if (max > SAIDA_MAX_TELAS)
		max = SAIDA_MAX_TELAS;
	drmModeRes *res = drmModeGetResources(s->fd);
	if (res == NULL) {
		snprintf(erro, sizeof(erro), "não é um dispositivo KMS (o driver de vídeo está carregado? lume video)");
		return false;
	}
	/* Os monitores ligados, com nome, modo e tamanho. */
	saida_tela achadas[16];
	int nachadas = 0;
	for (int i = 0; i < res->count_connectors && nachadas < 16; i++) {
		drmModeConnector *con = drmModeGetConnector(s->fd, res->connectors[i]);
		if (con == NULL || con->connection != DRM_MODE_CONNECTED || con->count_modes == 0) {
			drmModeFreeConnector(con);
			continue;
		}
		saida_tela *t = &achadas[nachadas];
		memset(t, 0, sizeof(*t));
		const char *tipo = con->connector_type < sizeof(TIPOS_CONECTOR) / sizeof(TIPOS_CONECTOR[0]) ?
		    TIPOS_CONECTOR[con->connector_type] : "Unknown";
		snprintf(t->nome, sizeof(t->nome), "%s-%u", tipo, con->connector_type_id);
		t->interna = con->connector_type == DRM_MODE_CONNECTOR_eDP ||
		    con->connector_type == DRM_MODE_CONNECTOR_LVDS || con->connector_type == DRM_MODE_CONNECTOR_DSI;
		t->conector = con->connector_id;
		t->mm_w = (int)con->mmWidth;
		t->mm_h = (int)con->mmHeight;
		modelo_edid(s->fd, con, t->modelo, sizeof(t->modelo));
		/* A resolução preferida, na maior taxa que o painel tem nela. */
		drmModeModeInfo *pref = &con->modes[0];
		for (int k = 0; k < con->count_modes; k++)
			if (con->modes[k].type & DRM_MODE_TYPE_PREFERRED) {
				pref = &con->modes[k];
				break;
			}
		t->modo = *pref;
		for (int k = 0; k < con->count_modes; k++) {
			drmModeModeInfo *mo = &con->modes[k];
			if (mo->hdisplay == pref->hdisplay && mo->vdisplay == pref->vdisplay &&
			    taxa(mo) > taxa(&t->modo))
				t->modo = *mo;
		}
		t->hz = taxa(&t->modo) / 1000.0f;
		t->w = t->modo.hdisplay;
		t->h = t->modo.vdisplay;
		/* Os encoders que servem (para achar um CRTC livre). */
		t->crtc = 0;
		drmModeEncoder *enc = con->encoder_id ? drmModeGetEncoder(s->fd, con->encoder_id) : NULL;
		if (enc && enc->crtc_id)
			t->crtc = enc->crtc_id; /* o atual, se ninguém mais pegar */
		drmModeFreeEncoder(enc);
		nachadas++;
		drmModeFreeConnector(con);
	}
	if (nachadas == 0) {
		drmModeFreeResources(res);
		snprintf(erro, sizeof(erro), "nenhum monitor ligado");
		return false;
	}
	/* A ordem: a que a pessoa disse; depois a tela do notebook; depois a
	 * ordem dos conectores. */
	for (int i = 1; i < nachadas; i++)
		for (int k = i; k > 0; k--) {
			saida_tela *a = &achadas[k - 1], *b = &achadas[k];
			int pa = posicao_em(ordem, a->nome), pb = posicao_em(ordem, b->nome);
			bool trocar = pb < pa || (pb == pa && b->interna && !a->interna);
			if (!trocar)
				break;
			saida_tela x = *a;
			*a = *b;
			*b = x;
		}
	/* Um CRTC para cada (o atual, se livre; senão o primeiro que o encoder
	 * aceita e ninguém usa). */
	uint32_t usados[SAIDA_MAX_TELAS];
	int nusados = 0;
	for (int i = 0; i < nachadas && s->ntelas < max; i++) {
		saida_tela *t = &achadas[i];
		bool livre = t->crtc != 0;
		for (int u = 0; u < nusados; u++)
			if (usados[u] == t->crtc)
				livre = false;
		if (!livre) {
			t->crtc = 0;
			drmModeConnector *con = drmModeGetConnector(s->fd, t->conector);
			for (int e = 0; con && e < con->count_encoders && !t->crtc; e++) {
				drmModeEncoder *x = drmModeGetEncoder(s->fd, con->encoders[e]);
				for (int c = 0; x && c < res->count_crtcs && !t->crtc; c++) {
					if (!(x->possible_crtcs & (1u << c)))
						continue;
					bool usado = false;
					for (int u = 0; u < nusados; u++)
						usado |= usados[u] == res->crtcs[c];
					if (!usado)
						t->crtc = res->crtcs[c];
				}
				drmModeFreeEncoder(x);
			}
			drmModeFreeConnector(con);
		}
		if (!t->crtc)
			continue; /* sem CRTC (a placa tem menos que os monitores) */
		usados[nusados++] = t->crtc;
		s->telas[s->ntelas++] = *t;
	}
	if (s->ntelas == 0) {
		drmModeFreeResources(res);
		snprintf(erro, sizeof(erro), "nenhum CRTC para o monitor");
		return false;
	}
	/* O quadro: lado a lado, alinhados no alto; se passar do que a placa
	 * aceita, fica com os que couberem. */
	int x = 0, h = 0;
	for (int i = 0; i < s->ntelas; i++) {
		saida_tela *t = &s->telas[i];
		if (res->max_width > 0 && (uint32_t)(x + t->w) > res->max_width) {
			s->ntelas = i;
			break;
		}
		t->x = x;
		x += t->w;
		if (t->h > h)
			h = t->h;
	}
	drmModeFreeResources(res);
	for (int i = 0; i < s->ntelas; i++)
		s->telas[i].antes = drmModeGetCrtc(s->fd, s->telas[i].crtc);
	s->w = x;
	s->h = h;
	s->conector = s->telas[0].conector;
	s->crtc = s->telas[0].crtc;
	s->modo = s->telas[0].modo;
	s->hz = s->telas[0].hz;
	for (int i = 1; i < s->ntelas; i++)
		if (s->telas[i].hz < s->hz)
			s->hz = s->telas[i].hz; /* o quadro vai no ritmo do mais lento */

	s->gbm = gbm_create_device(s->fd);
	s->superficie = gbm_surface_create(s->gbm, s->w, s->h, GBM_FORMAT_XRGB8888,
	    GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
	if (s->superficie == NULL) {
		snprintf(erro, sizeof(erro), "GBM: não criou a superfície");
		return false;
	}
	if (!contexto(s, EGL_PLATFORM_GBM_KHR, s->gbm, true))
		return false;
	s->surf = eglCreateWindowSurface(s->dpy, s->cfg,
	    (EGLNativeWindowType)s->superficie, NULL);
	if (s->surf == EGL_NO_SURFACE || !eglMakeCurrent(s->dpy, s->surf, s->surf, s->ctx)) {
		snprintf(erro, sizeof(erro), "EGL: superfície da tela (0x%x)", eglGetError());
		return false;
	}
	return true;
}

/* Liga o modo em todos os monitores (o mesmo buffer, cada um no seu x).
 * Falso se nem o primeiro ligou. */
static bool
ligar_modos(saida *s, uint32_t fb)
{
	for (int i = 0; i < s->ntelas; i++) {
		saida_tela *t = &s->telas[i];
		if (drmModeSetCrtc(s->fd, t->crtc, fb, (uint32_t)t->x, 0, &t->conector, 1, &t->modo) != 0) {
			if (i == 0)
				return false;
			/* Um monitor a mais que não ligou: fica de fora. */
			fprintf(stderr, "lume-motor: o monitor %s não ligou: %s\n", t->nome, strerror(errno));
		}
	}
	return true;
}

/* A troca em todos os monitores; quantas ficaram pendentes. */
static int
trocar_todos(saida *s, uint32_t fb, void *dados)
{
	int n = 0;
	for (int i = 0; i < s->ntelas; i++)
		if (drmModePageFlip(s->fd, s->telas[i].crtc, fb, DRM_MODE_PAGE_FLIP_EVENT, dados) == 0)
			n++;
	return n;
}

static void
virou(int fd, unsigned int seq, unsigned int seg, unsigned int us, void *dados)
{
	(void)fd;
	(void)seq;
	(void)seg;
	(void)us;
	(*(int *)dados)--;
}

double
motor_saida_agora_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}

bool
motor_saida_mostrar(saida *s)
{
	if (s->gbm == NULL)
		return true; /* sem tela: o quadro fica no framebuffer */
	eglSwapBuffers(s->dpy, s->surf);
	struct gbm_bo *bo = gbm_surface_lock_front_buffer(s->superficie);
	uint32_t fb = fb_de(s, bo);
	if (!fb) {
		snprintf(erro, sizeof(erro), "DRM: não criou o framebuffer");
		return false;
	}
	if (!s->modo_ligado) {
		if (!ligar_modos(s, fb)) {
			snprintf(erro, sizeof(erro), "DRM: não ligou o modo (outro programa usa a tela? rode num console sem o X)");
			return false;
		}
		s->modo_ligado = true;
	} else {
		int esperando = trocar_todos(s, fb, &esperando);
		if (esperando == 0) {
			snprintf(erro, sizeof(erro), "DRM: page flip: %s", strerror(errno));
			return false;
		}
		drmEventContext ev = { .version = 2, .page_flip_handler = virou };
		while (esperando > 0) {
			struct pollfd p = { .fd = s->fd, .events = POLLIN };
			if (poll(&p, 1, 1000) <= 0)
				break;
			drmHandleEvent(s->fd, &ev);
		}
	}
	if (s->bo_anterior)
		gbm_surface_release_buffer(s->superficie, s->bo_anterior);
	s->bo_anterior = bo;
	return true;
}

static void
virou_contar(int fd, unsigned int seq, unsigned int seg, unsigned int us, void *dados)
{
	saida *s = dados;
	(void)fd;
	/* O horário do vblank: o do último monitor que trocou fica. */
	s->virou_seq = seq;
	s->virou_seg = seg;
	s->virou_us = us;
	/* Com vários monitores, o quadro só termina quando todos trocaram. */
	if (--s->pendentes > 0)
		return;
	if (s->bo_anterior)
		gbm_surface_release_buffer(s->superficie, s->bo_anterior);
	s->bo_anterior = s->bo_proximo;
	s->bo_proximo = NULL;
	s->viradas++;
}

int
motor_saida_trocar(saida *s)
{
	if (s->gbm == NULL)
		return 0;
	eglSwapBuffers(s->dpy, s->surf);
	struct gbm_bo *bo = gbm_surface_lock_front_buffer(s->superficie);
	uint32_t fb = bo ? fb_de(s, bo) : 0;
	if (!fb) {
		if (bo)
			gbm_surface_release_buffer(s->superficie, bo);
		snprintf(erro, sizeof(erro), "DRM: não criou o framebuffer");
		return -1;
	}
	if (!s->modo_ligado) {
		if (!ligar_modos(s, fb)) {
			gbm_surface_release_buffer(s->superficie, bo);
			snprintf(erro, sizeof(erro), "DRM: não ligou o modo: %s", strerror(errno));
			return -1;
		}
		s->modo_ligado = true;
		/* Sem troca pendente: o quadro já está na tela. */
		s->bo_proximo = bo;
		s->pendentes = 1;
		virou_contar(s->fd, 0, 0, 0, s);
		s->viradas--;
		return 0;
	}
	s->bo_proximo = bo;
	s->pendentes = trocar_todos(s, fb, s);
	if (s->pendentes == 0) {
		s->bo_proximo = NULL;
		gbm_surface_release_buffer(s->superficie, bo);
		snprintf(erro, sizeof(erro), "DRM: page flip: %s", strerror(errno));
		return -1;
	}
	return 1;
}

int
motor_saida_eventos(saida *s)
{
	drmEventContext ev = { .version = 2, .page_flip_handler = virou_contar };
	int antes = s->viradas;
	drmHandleEvent(s->fd, &ev);
	return s->viradas - antes;
}

void
motor_saida_religar(saida *s)
{
	s->modo_ligado = false;
}

void
motor_saida_fechar(saida *s)
{
	for (int i = 0; i < s->ntelas; i++) {
		drmModeCrtc *c = s->telas[i].antes;
		if (c == NULL)
			continue;
		drmModeSetCrtc(s->fd, c->crtc_id, c->buffer_id, c->x, c->y,
		    &s->telas[i].conector, 1, &c->mode);
		drmModeFreeCrtc(c);
	}
	if (s->dpy != EGL_NO_DISPLAY && s->dpy) {
		eglMakeCurrent(s->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
		if (s->surf)
			eglDestroySurface(s->dpy, s->surf);
		if (s->ctx)
			eglDestroyContext(s->dpy, s->ctx);
		eglTerminate(s->dpy);
	}
	if (s->superficie)
		gbm_surface_destroy(s->superficie);
	if (s->gbm)
		gbm_device_destroy(s->gbm);
	if (s->fd > 0)
		close(s->fd);
}
