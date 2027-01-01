/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Onde o lume-motor desenha:
 *   - DRM/KMS: direto na tela, sem X11 nem Wayland. Abre as placas
 *     /dev/dri/cardN, escolhe os monitores ligados e, em cada um, o modo da
 *     resolução preferida com a maior taxa de atualização (180 Hz, se o
 *     painel tiver), e troca os quadros no vblank (page flip), com GBM e
 *     EGL. Cada monitor tem a sua saída: o seu buffer, a sua troca e o seu
 *     ritmo. A placa principal desenha; os monitores das outras recebem o
 *     quadro importando os buffers delas (PRIME) ou copiando (saida.h);
 *   - sem tela (surfaceless): o mesmo motor num contexto EGL sem janela,
 *     um framebuffer comum por tela, para testes e para gerar imagens
 *     (PNG).
 */
#include <sys/mman.h>
#include <sys/types.h>
#if defined(__FreeBSD__)
#include <sys/sysctl.h>
#endif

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
#include <GLES2/gl2ext.h>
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

double
motor_saida_agora_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}

static bool
tem_extensao(const char *lista, const char *nome)
{
	size_t n = strlen(nome);
	for (const char *p = lista; p != NULL && (p = strstr(p, nome)) != NULL; p += n)
		if ((p == lista || p[-1] == ' ') && (p[n] == ' ' || p[n] == '\0'))
			return true;
	return false;
}

static void
zerar(saida *s)
{
	memset(s, 0, sizeof(*s));
	s->fd = -1;
	s->principal = -1;
	s->atual = -1;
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
	s->sem_superficie = tem_extensao(eglQueryString(s->dpy, EGL_EXTENSIONS),
	    "EGL_KHR_surfaceless_context");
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
	/* Redesenhar só o que mudou: a idade do buffer de trás e a troca que
	 * diz o dano (as telas próprias; sem tela não há superfície). */
	const char *ext = eglQueryString(s->dpy, EGL_EXTENSIONS);
	s->tem_idade = janela && (tem_extensao(ext, "EGL_EXT_buffer_age") ||
	    tem_extensao(ext, "EGL_KHR_partial_update"));
	s->troca_dano = NULL;
	if (janela && tem_extensao(ext, "EGL_KHR_swap_buffers_with_damage"))
		s->troca_dano = (void *)eglGetProcAddress("eglSwapBuffersWithDamageKHR");
	if (janela && s->troca_dano == NULL && tem_extensao(ext, "EGL_EXT_swap_buffers_with_damage"))
		s->troca_dano = (void *)eglGetProcAddress("eglSwapBuffersWithDamageEXT");
	return true;
}

/* O contexto corrente sem precisar de uma tela própria: sem superfície,
 * ou uma pequena de reserva (sem EGL_KHR_surfaceless_context). */
static bool
corrente_sem_tela(saida *s)
{
	if (s->sem_superficie || s->gbm == NULL)
		return eglMakeCurrent(s->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, s->ctx);
	if (s->reserva == EGL_NO_SURFACE || s->reserva == NULL) {
		s->reserva_sup = gbm_surface_create(s->gbm, 16, 16, GBM_FORMAT_XRGB8888,
		    GBM_BO_USE_RENDERING);
		if (s->reserva_sup == NULL)
			return false;
		s->reserva = eglCreateWindowSurface(s->dpy, s->cfg,
		    (EGLNativeWindowType)s->reserva_sup, NULL);
		if (s->reserva == EGL_NO_SURFACE)
			return false;
	}
	return eglMakeCurrent(s->dpy, s->reserva, s->reserva, s->ctx);
}

/* --- os alvos comuns (sem tela, importar, copiar) ------------------------ */

static bool
alvo_comum(saida_tela *t)
{
	glGenRenderbuffers(1, &t->rb);
	glBindRenderbuffer(GL_RENDERBUFFER, t->rb);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, t->w, t->h);
	glGenFramebuffers(1, &t->fb);
	glBindFramebuffer(GL_FRAMEBUFFER, t->fb);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
	    GL_RENDERBUFFER, t->rb);
	bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
	if (!ok)
		snprintf(erro, sizeof(erro), "GL: o framebuffer de %dx%d não ficou completo",
		    t->w, t->h);
	return ok;
}

/* --- sem tela ----------------------------------------------------------- */

bool
motor_saida_sem_tela(saida *s, int w, int h)
{
	saida_tela m;
	memset(&m, 0, sizeof(m));
	snprintf(m.nome, sizeof(m.nome), "Virtual-1");
	m.w = w;
	m.h = h;
	m.hz = 60;
	return motor_saida_sem_tela_varias(s, 1, &m);
}

bool
motor_saida_sem_tela_varias(saida *s, int n, const saida_tela *modelos)
{
	zerar(s);
	if (!contexto(s, EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, false))
		return false;
	if (!eglMakeCurrent(s->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, s->ctx)) {
		snprintf(erro, sizeof(erro), "EGL: makeCurrent sem superfície");
		return false;
	}
	for (int i = 0; i < n; i++)
		if (motor_saida_por(s, &modelos[i]) < 0)
			return false;
	return s->ntelas > 0;
}

bool
motor_png_gravar(const char *arquivo, int w, int h, const void *px)
{
	FILE *f = fopen(arquivo, "wb");
	if (f == NULL)
		return false;
	png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL,
	    NULL, NULL);
	png_infop info = png_create_info_struct(png);
	if (setjmp(png_jmpbuf(png))) {
		png_destroy_write_struct(&png, &info);
		fclose(f);
		return false;
	}
	png_init_io(png, f);
	png_set_IHDR(png, info, w, h, 8, PNG_COLOR_TYPE_RGBA,
	    PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT,
	    PNG_FILTER_TYPE_DEFAULT);
	png_write_info(png, info);
	/* O OpenGL guarda de baixo para cima. */
	const unsigned char *p = px;
	for (int y = h - 1; y >= 0; y--)
		png_write_row(png, (png_const_bytep)(p + (size_t)y * w * 4));
	png_write_end(png, NULL);
	png_destroy_write_struct(&png, &info);
	fclose(f);
	return true;
}

bool
motor_saida_png(saida *s, const char *arquivo)
{
	if (s->ntelas == 0)
		return false;
	const saida_tela *t = &s->telas[0];
	unsigned char *px = malloc((size_t)t->w * t->h * 4);
	if (px == NULL)
		return false;
	bool ok = motor_saida_ler(s, 0, px) && motor_png_gravar(arquivo, t->w, t->h, px);
	free(px);
	return ok;
}

/* --- DRM/KMS: os framebuffers dos buffers GBM ---------------------------- */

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
fb_de(int fd, struct gbm_bo *bo)
{
	struct buffer_fb *b = gbm_bo_get_user_data(bo);
	if (b)
		return b->fb;
	b = calloc(1, sizeof(*b));
	if (b == NULL)
		return 0;
	uint32_t alca = gbm_bo_get_handle(bo).u32, passo = gbm_bo_get_stride(bo);
	if (drmModeAddFB(fd, gbm_bo_get_width(bo), gbm_bo_get_height(bo), 24,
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
	if (m->htotal == 0 || m->vtotal == 0)
		return 0;
	return (int)((m->clock * 1000000LL / m->htotal + m->vtotal / 2) / m->vtotal);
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

/* Os monitores ligados numa placa, com nome, modo e tamanho (o CRTC é o
 * atual, se houver: quem escolhe confere se está livre). */
static int
listar(int fd, int placa, saida_tela *achadas, int max)
{
	drmModeRes *res = drmModeGetResources(fd);
	int n = 0;
	if (res == NULL)
		return -1;
	for (int i = 0; i < res->count_connectors && n < max; i++) {
		drmModeConnector *con = drmModeGetConnector(fd, res->connectors[i]);
		if (con == NULL || con->connection != DRM_MODE_CONNECTED || con->count_modes == 0) {
			drmModeFreeConnector(con);
			continue;
		}
		saida_tela *t = &achadas[n];
		memset(t, 0, sizeof(*t));
		t->placa = placa;
		const char *tipo = con->connector_type < sizeof(TIPOS_CONECTOR) / sizeof(TIPOS_CONECTOR[0]) ?
		    TIPOS_CONECTOR[con->connector_type] : "Unknown";
		snprintf(t->nome, sizeof(t->nome), "%s-%u", tipo, con->connector_type_id);
		t->interna = con->connector_type == DRM_MODE_CONNECTOR_eDP ||
		    con->connector_type == DRM_MODE_CONNECTOR_LVDS || con->connector_type == DRM_MODE_CONNECTOR_DSI;
		t->conector = con->connector_id;
		t->mm_w = (int)con->mmWidth;
		t->mm_h = (int)con->mmHeight;
		modelo_edid(fd, con, t->modelo, sizeof(t->modelo));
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
		drmModeEncoder *enc = con->encoder_id ? drmModeGetEncoder(fd, con->encoder_id) : NULL;
		if (enc && enc->crtc_id)
			t->crtc = enc->crtc_id; /* o atual, se ninguém mais pegar */
		drmModeFreeEncoder(enc);
		n++;
		drmModeFreeConnector(con);
	}
	drmModeFreeResources(res);
	return n;
}

int
motor_saida_ligados(int fd)
{
	saida_tela t[SAIDA_MAX_TELAS];
	int n = listar(fd, 0, t, SAIDA_MAX_TELAS);
	return n > 0 ? n : 0;
}

/* A ordem do arranjo: a que a pessoa disse; depois a tela do notebook;
 * depois as da placa principal; depois a ordem das placas e dos
 * conectores. */
static void
ordenar(saida_tela *a, int n, const char *ordem, int principal)
{
	for (int i = 1; i < n; i++)
		for (int k = i; k > 0; k--) {
			saida_tela *x = &a[k - 1], *y = &a[k];
			int px = posicao_em(ordem, x->nome), py = posicao_em(ordem, y->nome);
			bool trocar = py < px;
			if (py == px && y->interna != x->interna)
				trocar = y->interna;
			else if (py == px && y->interna == x->interna &&
			    (y->placa == principal) != (x->placa == principal))
				trocar = y->placa == principal;
			if (!trocar)
				break;
			saida_tela z = *x;
			*x = *y;
			*y = z;
		}
}

static bool
crtc_usado(const saida *s, int placa, uint32_t crtc)
{
	for (int i = 0; i < s->ntelas; i++)
		if (s->telas[i].placa == placa && s->telas[i].crtc == crtc)
			return true;
	return false;
}

/* Um CRTC para a tela: o atual, se livre; senão o primeiro que um encoder
 * do conector aceita e ninguém usa. */
static uint32_t
crtc_livre(const saida *s, const saida_tela *t)
{
	int fd = s->placas[t->placa].fd;
	if (t->crtc && !crtc_usado(s, t->placa, t->crtc))
		return t->crtc;
	drmModeRes *res = drmModeGetResources(fd);
	drmModeConnector *con = res ? drmModeGetConnector(fd, t->conector) : NULL;
	uint32_t achou = 0;
	for (int e = 0; con && e < con->count_encoders && !achou; e++) {
		drmModeEncoder *x = drmModeGetEncoder(fd, con->encoders[e]);
		for (int c = 0; x && c < res->count_crtcs && !achou; c++)
			if ((x->possible_crtcs & (1u << c)) && !crtc_usado(s, t->placa, res->crtcs[c]))
				achou = res->crtcs[c];
		drmModeFreeEncoder(x);
	}
	drmModeFreeConnector(con);
	drmModeFreeResources(res);
	return achou;
}

/* --- importar (PRIME) e copiar -------------------------------------------- */

static PFNEGLCREATEIMAGEKHRPROC criar_imagem;
static PFNEGLDESTROYIMAGEKHRPROC destruir_imagem;
static PFNGLEGLIMAGETARGETRENDERBUFFERSTORAGEOESPROC rb_da_imagem;
static bool com_modificadores;

static bool
extensoes_importar(saida *s)
{
	const char *e = eglQueryString(s->dpy, EGL_EXTENSIONS);
	const char *g = (const char *)glGetString(GL_EXTENSIONS);
	criar_imagem = (void *)eglGetProcAddress("eglCreateImageKHR");
	destruir_imagem = (void *)eglGetProcAddress("eglDestroyImageKHR");
	rb_da_imagem = (void *)eglGetProcAddress("glEGLImageTargetRenderbufferStorageOES");
	com_modificadores = tem_extensao(e, "EGL_EXT_image_dma_buf_import_modifiers");
	return tem_extensao(e, "EGL_EXT_image_dma_buf_import") && g != NULL &&
	    tem_extensao(g, "GL_OES_EGL_image") && criar_imagem && destruir_imagem && rb_da_imagem;
}

static void
buf_soltar(saida *s, int fd, saida_buf *b)
{
	if (b->fb_drm && fd >= 0)
		drmModeRmFB(fd, b->fb_drm);
	if (b->fb)
		glDeleteFramebuffers(1, &b->fb);
	if (b->rb)
		glDeleteRenderbuffers(1, &b->rb);
	if (b->img && destruir_imagem)
		destruir_imagem(s->dpy, (EGLImageKHR)b->img);
	if (b->bo)
		gbm_bo_destroy(b->bo);
	if (b->mapa)
		munmap(b->mapa, b->tam);
	if (b->alca && fd >= 0) {
		struct drm_mode_destroy_dumb d = { .handle = b->alca };
		drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &d);
	}
	memset(b, 0, sizeof(*b));
}

/* Um buffer na placa da tela, importado na principal: o alvo da cópia
 * (b->fb) e, se "kms", o framebuffer do KMS para a troca. */
static bool
buf_importar(saida *s, int placa, int w, int h, saida_buf *b, bool kms)
{
	saida_placa *p = &s->placas[placa];
	memset(b, 0, sizeof(*b));
	/* Linear: entre placas diferentes, o arranjo dos pixels em blocos de
	 * uma não é o da outra. */
	b->bo = gbm_bo_create(p->gbm, (uint32_t)w, (uint32_t)h, GBM_FORMAT_XRGB8888,
	    GBM_BO_USE_SCANOUT | GBM_BO_USE_LINEAR);
	if (b->bo == NULL && !kms)
		b->bo = gbm_bo_create(p->gbm, (uint32_t)w, (uint32_t)h, GBM_FORMAT_XRGB8888,
		    GBM_BO_USE_LINEAR);
	if (b->bo == NULL)
		return false;
	int dfd = gbm_bo_get_fd(b->bo);
	uint32_t passo = gbm_bo_get_stride(b->bo), desloc = gbm_bo_get_offset(b->bo, 0);
	if (dfd < 0)
		return false;
	EGLint a[24] = {
		EGL_WIDTH, w, EGL_HEIGHT, h,
		EGL_LINUX_DRM_FOURCC_EXT, (EGLint)GBM_FORMAT_XRGB8888,
		EGL_DMA_BUF_PLANE0_FD_EXT, dfd,
		EGL_DMA_BUF_PLANE0_OFFSET_EXT, (EGLint)desloc,
		EGL_DMA_BUF_PLANE0_PITCH_EXT, (EGLint)passo,
	};
	int k = 12;
	if (com_modificadores) {
		/* DRM_FORMAT_MOD_LINEAR: zero nas duas metades. */
		a[k++] = EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT;
		a[k++] = 0;
		a[k++] = EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT;
		a[k++] = 0;
	}
	a[k] = EGL_NONE;
	b->img = criar_imagem(s->dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, a);
	close(dfd);
	if (b->img == EGL_NO_IMAGE_KHR) {
		b->img = NULL;
		return false;
	}
	glGenRenderbuffers(1, &b->rb);
	glBindRenderbuffer(GL_RENDERBUFFER, b->rb);
	rb_da_imagem(GL_RENDERBUFFER, (GLeglImageOES)b->img);
	glGenFramebuffers(1, &b->fb);
	glBindFramebuffer(GL_FRAMEBUFFER, b->fb);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, b->rb);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		return false;
	if (kms) {
		uint32_t alcas[4] = { gbm_bo_get_handle(b->bo).u32 }, passos[4] = { passo };
		uint32_t descs[4] = { desloc };
		if (drmModeAddFB2(p->fd, (uint32_t)w, (uint32_t)h, GBM_FORMAT_XRGB8888, alcas, passos,
		    descs, &b->fb_drm, 0) != 0)
			return false;
	}
	return true;
}

/* O teste de importar de uma placa: um buffer pequeno da placa, pintado
 * pela principal, lido de volta pela placa. Fica guardado na placa. */
static bool
testar_importacao(saida *s, int placa)
{
	saida_placa *p = &s->placas[placa];
	if (p->importa >= 0)
		return p->importa == 1;
	p->importa = 0;
	if (!s->importa || p->gbm == NULL)
		return false;
	saida_buf b;
	bool ok = false;
	if (buf_importar(s, placa, 16, 16, &b, false)) {
		glBindFramebuffer(GL_FRAMEBUFFER, b.fb);
		glViewport(0, 0, 16, 16);
		glClearColor(1, 0, 0, 1);
		glClear(GL_COLOR_BUFFER_BIT);
		glFinish();
		uint32_t passo = 0;
		void *dados = NULL;
		uint8_t *px = gbm_bo_map(b.bo, 0, 0, 16, 16, GBM_BO_TRANSFER_READ, &passo, &dados);
		if (px != NULL) {
			/* XRGB8888: B, G, R, X na memória. */
			const uint8_t *q = px + 8 * passo + 8 * 4;
			ok = q[0] < 8 && q[1] < 8 && q[2] > 247;
			gbm_bo_unmap(b.bo, dados);
		}
	}
	buf_soltar(s, p->fd, &b);
	p->importa = ok ? 1 : 0;
	return ok;
}

/* Um buffer burro (DRM_IOCTL_MODE_CREATE_DUMB) na placa da tela, mapeado. */
static bool
buf_burro(int fd, int w, int h, saida_buf *b)
{
	memset(b, 0, sizeof(*b));
	struct drm_mode_create_dumb c = { .width = (uint32_t)w, .height = (uint32_t)h, .bpp = 32 };
	if (drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &c) != 0)
		return false;
	b->alca = c.handle;
	b->passo = c.pitch;
	b->tam = (size_t)c.size;
	struct drm_mode_map_dumb mp = { .handle = c.handle };
	if (drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &mp) != 0)
		return false;
	void *m = mmap(NULL, b->tam, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)mp.offset);
	if (m == MAP_FAILED)
		return false;
	b->mapa = m;
	memset(b->mapa, 0, b->tam);
	return drmModeAddFB(fd, (uint32_t)w, (uint32_t)h, 24, 32, b->passo, b->alca, &b->fb_drm) == 0;
}

/* --- uma tela a mais, uma a menos ----------------------------------------- */

static void
tela_soltar(saida *s, saida_tela *t)
{
	int fd = t->placa >= 0 ? s->placas[t->placa].fd : -1;
	if (t->superficie) {
		if (t->bo_proximo)
			gbm_surface_release_buffer(t->superficie, t->bo_proximo);
		if (t->bo_anterior)
			gbm_surface_release_buffer(t->superficie, t->bo_anterior);
		if (t->surf != EGL_NO_SURFACE && t->surf != NULL)
			eglDestroySurface(s->dpy, t->surf);
		gbm_surface_destroy(t->superficie);
	}
	t->superficie = NULL;
	t->surf = EGL_NO_SURFACE;
	t->bo_proximo = t->bo_anterior = NULL;
	for (int k = 0; k < 2; k++)
		buf_soltar(s, fd, &t->buf[k]);
	if (t->fb)
		glDeleteFramebuffers(1, &t->fb);
	if (t->rb)
		glDeleteRenderbuffers(1, &t->rb);
	t->fb = t->rb = 0;
	free(t->copia);
	t->copia = NULL;
}

/* Os buffers burros e a cópia de uma tela de outra placa (o caminho
 * copiar). */
/* Os dois buffers de outra placa sem o conteúdo de nenhum quadro: o
 * primeiro de cada um vai inteiro. */
static void
faltam_inteiros(saida_tela *t)
{
	for (int k = 0; k < 2; k++)
		t->falta[k] = (struct saida_caixa){ 0, 0, t->w, t->h };
}

static bool
preparar_copiar(saida *s, saida_tela *t)
{
	int fd = s->placas[t->placa].fd;
	t->caminho = SAIDA_COPIAR;
	t->buf_tela = -1;
	t->buf_prox = 0;
	faltam_inteiros(t);
	t->copia = malloc((size_t)t->w * (size_t)t->h * 4);
	if (t->copia != NULL && buf_burro(fd, t->w, t->h, &t->buf[0]) &&
	    buf_burro(fd, t->w, t->h, &t->buf[1]))
		return true;
	snprintf(erro, sizeof(erro), "DRM: os buffers burros de %s: %s", t->nome, strerror(errno));
	return false;
}

/* Prepara a saída de uma tela de uma placa (o caminho dela). */
static bool
tela_preparar(saida *s, saida_tela *t)
{
	int fd = s->placas[t->placa].fd;
	bool mesma = t->placa == s->principal;
	t->caminho = saida_caminho_escolher(mesma, false,
	    !mesma && testar_importacao(s, t->placa));
	if (t->caminho == SAIDA_PROPRIA) {
		t->superficie = gbm_surface_create(s->gbm, (uint32_t)t->w, (uint32_t)t->h,
		    GBM_FORMAT_XRGB8888, GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
		if (t->superficie == NULL) {
			snprintf(erro, sizeof(erro), "GBM: não criou a superfície de %s", t->nome);
			return false;
		}
		t->surf = eglCreateWindowSurface(s->dpy, s->cfg,
		    (EGLNativeWindowType)t->superficie, NULL);
		if (t->surf == EGL_NO_SURFACE) {
			snprintf(erro, sizeof(erro), "EGL: superfície de %s (0x%x)", t->nome,
			    eglGetError());
			return false;
		}
		return true;
	}
	/* De outra placa: o quadro é desenhado num framebuffer da principal. */
	if (!alvo_comum(t))
		return false;
	if (t->caminho == SAIDA_IMPORTAR) {
		faltam_inteiros(t);
		if (buf_importar(s, t->placa, t->w, t->h, &t->buf[0], true) &&
		    buf_importar(s, t->placa, t->w, t->h, &t->buf[1], true))
			return true;
		for (int k = 0; k < 2; k++)
			buf_soltar(s, fd, &t->buf[k]);
		fprintf(stderr, "lume-motor: %s: importar não deu, copiando\n", t->nome);
	}
	return preparar_copiar(s, t);
}

static void
arranjar(saida *s)
{
	int x = 0, h = 0;
	for (int i = 0; i < s->ntelas; i++) {
		s->telas[i].x = x;
		x += s->telas[i].w;
		if (s->telas[i].h > h)
			h = s->telas[i].h;
	}
	s->w = x;
	s->h = h;
	s->hz = s->ntelas > 0 ? s->telas[0].hz : 60;
	s->fb = s->rb = 0;
	if (s->ntelas > 0 && s->telas[0].caminho == SAIDA_SEM_TELA) {
		s->fb = s->telas[0].fb;
		s->rb = s->telas[0].rb;
	}
}

int
motor_saida_por(saida *s, const saida_tela *modelo)
{
	if (s->ntelas >= SAIDA_MAX_TELAS) {
		snprintf(erro, sizeof(erro), "telas demais (o máximo é %d)", SAIDA_MAX_TELAS);
		return -1;
	}
	saida_tela *t = &s->telas[s->ntelas];
	memset(t, 0, sizeof(*t));
	memcpy(t->nome, modelo->nome, sizeof(t->nome));
	memcpy(t->modelo, modelo->modelo, sizeof(t->modelo));
	t->placa = s->principal >= 0 ? modelo->placa : -1;
	t->conector = modelo->conector;
	t->crtc = modelo->crtc;
	t->modo = modelo->modo;
	t->w = modelo->w;
	t->h = modelo->h;
	t->mm_w = modelo->mm_w;
	t->mm_h = modelo->mm_h;
	t->hz = modelo->hz > 0 ? modelo->hz : 60;
	t->interna = modelo->interna;
	t->buf_tela = -1;
	t->id = ++s->proximo_id;
	bool ok;
	if (t->placa < 0) {
		t->caminho = SAIDA_SEM_TELA;
		ok = alvo_comum(t);
	} else if (t->placa >= s->nplacas) {
		snprintf(erro, sizeof(erro), "%s: placa %d não existe", t->nome, t->placa);
		ok = false;
	} else {
		t->crtc = crtc_livre(s, t);
		if (t->crtc == 0) {
			snprintf(erro, sizeof(erro), "%s: nenhum CRTC livre na placa %s", t->nome,
			    s->placas[t->placa].nome);
			ok = false;
		} else {
			t->antes = drmModeGetCrtc(s->placas[t->placa].fd, t->crtc);
			ok = tela_preparar(s, t);
		}
	}
	if (!ok) {
		tela_soltar(s, t);
		drmModeFreeCrtc(t->antes);
		memset(t, 0, sizeof(*t));
		return -1;
	}
	s->ntelas++;
	arranjar(s);
	return s->ntelas - 1;
}

int
motor_saida_indice(const saida *s, uint32_t id)
{
	for (int i = 0; i < s->ntelas; i++)
		if (s->telas[i].id == id)
			return i;
	return -1;
}

void
motor_saida_tirar(saida *s, int i)
{
	if (i < 0 || i >= s->ntelas)
		return;
	saida_tela *t = &s->telas[i];
	/* Desliga o CRTC: o modeset espera uma troca dela no ar terminar, e
	 * depois dele os buffers já não estão na tela. Os eventos da placa
	 * não são lidos aqui (os das outras telas se perderiam); o desta, se
	 * vier, acha a tela fora e não conta. Sem o "master" (outro
	 * terminal), o modeset falha, e soltar os buffers ainda é seguro: o
	 * kernel segura os que estão na tela. */
	if (t->placa >= 0 && (t->modo_ligado || t->pendente))
		drmModeSetCrtc(s->placas[t->placa].fd, t->crtc, 0, 0, 0, NULL, 0, NULL);
	if (s->atual == i) {
		/* A EGLSurface corrente vai embora: outra fica. */
		s->atual = -1;
		corrente_sem_tela(s);
	} else if (s->atual > i) {
		s->atual--;
	}
	tela_soltar(s, t);
	drmModeFreeCrtc(t->antes);
	memmove(&s->telas[i], &s->telas[i + 1], sizeof(s->telas[0]) * (size_t)(s->ntelas - i - 1));
	s->ntelas--;
	memset(&s->telas[s->ntelas], 0, sizeof(s->telas[0]));
	arranjar(s);
}

/* --- DRM/KMS: abrir ------------------------------------------------------- */

bool
motor_saida_drm(saida *s, const char *dispositivo)
{
	int fd = open(dispositivo, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		zerar(s);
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

bool
motor_saida_drm_varias(saida *s, int fd, int max, const char *ordem)
{
	const char *nome = "card";
	return motor_saida_drm_placas(s, &fd, &nome, 1, 0, max, ordem);
}

bool
motor_saida_drm_placas(saida *s, const int *fds, const char *const *nomes, int n,
    int principal, int max, const char *ordem)
{
	zerar(s);
	if (n > SAIDA_MAX_PLACAS)
		n = SAIDA_MAX_PLACAS;
	if (max < 1)
		max = 1;
	if (max > SAIDA_MAX_TELAS)
		max = SAIDA_MAX_TELAS;
	if (principal < 0 || principal >= n) {
		snprintf(erro, sizeof(erro), "nenhuma placa para desenhar");
		return false;
	}
	s->nplacas = n;
	s->principal = principal;
	/* Os monitores de todas as placas. */
	saida_tela achadas[16];
	int nachadas = 0;
	for (int k = 0; k < n; k++) {
		saida_placa *p = &s->placas[k];
		snprintf(p->nome, sizeof(p->nome), "%s", nomes[k]);
		p->fd = fds[k];
		p->importa = -1;
		uint64_t v = 0;
		p->relogio_mono = drmGetCap(p->fd, DRM_CAP_TIMESTAMP_MONOTONIC, &v) == 0 && v == 1;
		int l = listar(p->fd, k, achadas + nachadas, 16 - nachadas);
		if (l < 0) {
			if (k == principal) {
				snprintf(erro, sizeof(erro), "não é um dispositivo KMS (o driver de vídeo está carregado? lume video)");
				return false;
			}
			l = 0;
		}
		p->ligados = l;
		nachadas += l;
		p->gbm = gbm_create_device(p->fd);
	}
	s->fd = s->placas[principal].fd;
	s->gbm = s->placas[principal].gbm;
	if (nachadas == 0) {
		snprintf(erro, sizeof(erro), "nenhum monitor ligado");
		return false;
	}
	if (s->gbm == NULL) {
		snprintf(erro, sizeof(erro), "GBM: não abriu a placa principal");
		return false;
	}
	ordenar(achadas, nachadas, ordem, principal);
	if (!contexto(s, EGL_PLATFORM_GBM_KHR, s->gbm, true))
		return false;
	/* As extensões de importar precisam do contexto corrente. */
	if (corrente_sem_tela(s))
		s->importa = extensoes_importar(s);
	/* Uma placa sem GBM (só mostra) ainda recebe o quadro copiando, pelos
	 * buffers burros. */
	for (int i = 0; i < nachadas && s->ntelas < max; i++) {
		if (motor_saida_por(s, &achadas[i]) < 0)
			fprintf(stderr, "lume-motor: %s fica de fora: %s\n", achadas[i].nome, erro);
	}
	if (s->ntelas == 0) {
		snprintf(erro, sizeof(erro), "nenhum monitor ligou (sem CRTC?)");
		return false;
	}
	motor_saida_alvo(s, 0);
	return true;
}

int
motor_saida_conectores(saida *s, saida_tela *lidos, int max)
{
	int n = 0;
	for (int k = 0; k < s->nplacas && n < max; k++) {
		int l = listar(s->placas[k].fd, k, lidos + n, max - n);
		if (l < 0)
			l = 0;
		s->placas[k].ligados = l;
		n += l;
	}
	return n;
}

bool
motor_saida_placa_boot(int fd, const char *nome)
{
#if defined(__linux__)
	(void)fd;
	char c[128], v[4] = "";
	const char *e = strrchr(nome, '/');
	snprintf(c, sizeof(c), "/sys/class/drm/%s/device/boot_vga", e ? e + 1 : nome);
	int f = open(c, O_RDONLY | O_CLOEXEC);
	if (f < 0)
		return false;
	ssize_t r = read(f, v, sizeof(v) - 1);
	close(f);
	return r > 0 && v[0] == '1';
#elif defined(__FreeBSD__)
	(void)nome;
	int unidade = -1;
	size_t tam = sizeof(unidade);
	if (sysctlbyname("hw.pci.default_vgapci_unit", &unidade, &tam, NULL, 0) != 0 || unidade < 0)
		return false;
	char chave[64], local[256] = "";
	snprintf(chave, sizeof(chave), "dev.vgapci.%d.%%location", unidade);
	tam = sizeof(local) - 1;
	if (sysctlbyname(chave, local, &tam, NULL, 0) != 0)
		return false;
	local[tam < sizeof(local) ? tam : sizeof(local) - 1] = '\0';
	drmDevicePtr d = NULL;
	if (drmGetDevice2(fd, 0, &d) != 0 || d == NULL)
		return false;
	bool sim = d->bustype == DRM_BUS_PCI && d->businfo.pci != NULL &&
	    saida_dbsf_casar(local, d->businfo.pci->domain, d->businfo.pci->bus,
	        d->businfo.pci->dev, d->businfo.pci->func);
	drmFreeDevice(&d);
	return sim;
#else
	(void)fd;
	(void)nome;
	return false;
#endif
}

/* --- o quadro de cada tela ------------------------------------------------ */

GLuint
motor_saida_alvo(saida *s, int i)
{
	if (i < 0 || i >= s->ntelas)
		return 0;
	saida_tela *t = &s->telas[i];
	if (t->caminho == SAIDA_PROPRIA) {
		if (s->atual != i) {
			eglMakeCurrent(s->dpy, t->surf, t->surf, s->ctx);
			s->atual = i;
		}
		return 0;
	}
	/* As outras desenham num framebuffer comum: qualquer EGLSurface
	 * corrente serve (ou nenhuma). */
	return t->fb;
}

bool
motor_saida_ler(saida *s, int i, void *px)
{
	if (i < 0 || i >= s->ntelas)
		return false;
	saida_tela *t = &s->telas[i];
	glBindFramebuffer(GL_READ_FRAMEBUFFER, motor_saida_alvo(s, i));
	glReadPixels(0, 0, t->w, t->h, GL_RGBA, GL_UNSIGNED_BYTE, px);
	return glGetError() == GL_NO_ERROR;
}

/* Os dados de cada troca de página: o id da tela (o índice pode mudar com
 * uma tela a menos) e a geração dela (uma troca esquecida por
 * motor_saida_religar não conta quando o evento chega). */
static void *
dados_da_troca(const saida_tela *t)
{
	return (void *)(uintptr_t)(((uint32_t)t->geracao << 16) | (t->id & 0xffffu));
}

/* Liga o modo (o primeiro quadro, ou a volta de outro terminal). */
static bool
ligar_modo(saida *s, saida_tela *t, uint32_t fb)
{
	int fd = s->placas[t->placa].fd;
	if (drmModeSetCrtc(fd, t->crtc, fb, 0, 0, &t->conector, 1, &t->modo) != 0) {
		t->erro = errno;
		snprintf(erro, sizeof(erro), "DRM: %s não ligou o modo: %s", t->nome, strerror(errno));
		return false;
	}
	t->modo_ligado = true;
	return true;
}

/* A troca de um buffer de outra placa (importar, copiar). */
static int
trocar_buf(saida *s, saida_tela *t)
{
	saida_buf *b = &t->buf[t->buf_prox];
	if (!t->modo_ligado) {
		if (!ligar_modo(s, t, b->fb_drm))
			return -1;
		t->buf_tela = t->buf_prox;
		t->buf_prox = 1 - t->buf_prox;
		return 0;
	}
	if (drmModePageFlip(s->placas[t->placa].fd, t->crtc, b->fb_drm, DRM_MODE_PAGE_FLIP_EVENT,
	    dados_da_troca(t)) != 0) {
		t->erro = errno;
		snprintf(erro, sizeof(erro), "DRM: page flip de %s: %s", t->nome, strerror(errno));
		return -1;
	}
	t->pendente = true;
	return 1;
}

int
motor_saida_idade(saida *s, int i)
{
	if (i < 0 || i >= s->ntelas)
		return 0;
	saida_tela *t = &s->telas[i];
	if (t->caminho != SAIDA_PROPRIA)
		return 1;
	if (!s->tem_idade)
		return -1;
	motor_saida_alvo(s, i);
	EGLint idade = 0;
	if (!eglQuerySurface(s->dpy, t->surf, EGL_BUFFER_AGE_EXT, &idade))
		return 0;
	return idade;
}

/* Importar e copiar: o dano deste quadro entra no que falta nos dois
 * buffers; devolve o que falta no da vez (e ele fica em dia). */
static struct saida_caixa
caixa_da_vez(saida_tela *t, const int *ret, int n)
{
	struct saida_caixa este = saida_caixa_dos(ret, n, t->w, t->h);
	for (int k = 0; k < 2; k++)
		t->falta[k] = saida_caixa_unir(t->falta[k], este);
	struct saida_caixa c = t->falta[t->buf_prox];
	t->falta[t->buf_prox] = (struct saida_caixa){ 0, 0, 0, 0 };
	return c;
}

int
motor_saida_trocar_tela(saida *s, int i)
{
	return motor_saida_trocar_tela_dano(s, i, NULL, 0);
}

int
motor_saida_trocar_tela_dano(saida *s, int i, const int *ret, int n)
{
	if (i < 0 || i >= s->ntelas)
		return -1;
	saida_tela *t = &s->telas[i];
	t->erro = 0;
	switch (t->caminho) {
	case SAIDA_SEM_TELA:
		return 0;
	case SAIDA_IMPORTAR: {
		/* A cópia pela GPU para o buffer da placa da tela, virada (no
		 * buffer, a primeira linha é a de cima): só a caixa que falta
		 * nele. */
		saida_buf *b = &t->buf[t->buf_prox];
		struct saida_caixa c = caixa_da_vez(t, ret, n);
		if (!saida_caixa_vazia(c)) {
			glBindFramebuffer(GL_READ_FRAMEBUFFER, t->fb);
			glBindFramebuffer(GL_DRAW_FRAMEBUFFER, b->fb);
			glBlitFramebuffer(c.x0, t->h - c.y1, c.x1, t->h - c.y0, c.x0, c.y1, c.x1, c.y0,
			    GL_COLOR_BUFFER_BIT, GL_NEAREST);
		}
		/* Entre duas placas, a cerca implícita do dmabuf nem sempre
		 * existe: o quadro termina antes de a outra placa ler. */
		glFinish();
		int r = trocar_buf(s, t);
		/* O teste de importar não liga o modo: a placa da tela pode
		 * recusar mostrar o buffer importado (o modeset ou a troca).
		 * Então copiar, que sempre funciona (sem o "master", não é
		 * recusa). */
		int e = t->erro;
		if (r < 0 && e != EACCES && e != EPERM && e != EINTR && e != EAGAIN && e != EBUSY) {
			char antes[sizeof(erro)];
			snprintf(antes, sizeof(antes), "%s", erro);
			if (t->modo_ligado)
				drmModeSetCrtc(s->placas[t->placa].fd, t->crtc, 0, 0, 0, NULL, 0, NULL);
			t->modo_ligado = false;
			for (int k = 0; k < 2; k++)
				buf_soltar(s, s->placas[t->placa].fd, &t->buf[k]);
			if (!preparar_copiar(s, t))
				return -1;
			s->placas[t->placa].importa = 0;
			fprintf(stderr, "lume-motor: %s (%s): copiando\n", t->nome, antes);
			return motor_saida_trocar_tela(s, i);
		}
		return r;
	}
	case SAIDA_COPIAR: {
		/* Só as linhas e as colunas da caixa que falta no buffer da vez:
		 * lidas no lugar delas no quadro (t->copia, de baixo para cima)
		 * e passadas de RGBA de baixo para cima para XRGB8888 (B, G, R,
		 * X) de cima para baixo. */
		saida_buf *b = &t->buf[t->buf_prox];
		struct saida_caixa c = caixa_da_vez(t, ret, n);
		if (!saida_caixa_vazia(c)) {
			glBindFramebuffer(GL_READ_FRAMEBUFFER, t->fb);
			glPixelStorei(GL_PACK_ALIGNMENT, 4);
			glPixelStorei(GL_PACK_ROW_LENGTH, t->w);
			glReadPixels(c.x0, t->h - c.y1, c.x1 - c.x0, c.y1 - c.y0, GL_RGBA, GL_UNSIGNED_BYTE,
			    t->copia + ((size_t)(t->h - c.y1) * (size_t)t->w + (size_t)c.x0) * 4);
			glPixelStorei(GL_PACK_ROW_LENGTH, 0);
			for (int y = c.y0; y < c.y1; y++) {
				const uint8_t *o = t->copia + ((size_t)(t->h - 1 - y) * (size_t)t->w +
				    (size_t)c.x0) * 4;
				uint8_t *d = b->mapa + (size_t)y * b->passo + (size_t)c.x0 * 4;
				for (int x = c.x0; x < c.x1; x++, o += 4, d += 4) {
					d[0] = o[2];
					d[1] = o[1];
					d[2] = o[0];
					d[3] = 0xff;
				}
			}
		}
		return trocar_buf(s, t);
	}
	case SAIDA_PROPRIA:
		break;
	}
	motor_saida_alvo(s, i);
	/* A troca com o dano (os retângulos com a origem embaixo, como o EGL
	 * pede), se a placa aceita; senão, a troca de sempre. */
	EGLint egl[4 * 64];
	int k = ret != NULL && n > 0 && n <= 64 && s->troca_dano != NULL ?
	    saida_dano_egl(ret, n, t->w, t->h, egl) : 0;
	if (k > 0)
		((PFNEGLSWAPBUFFERSWITHDAMAGEKHRPROC)s->troca_dano)(s->dpy, t->surf, egl, k);
	else
		eglSwapBuffers(s->dpy, t->surf);
	struct gbm_bo *bo = gbm_surface_lock_front_buffer(t->superficie);
	uint32_t fb = bo ? fb_de(s->placas[t->placa].fd, bo) : 0;
	if (!fb) {
		if (bo)
			gbm_surface_release_buffer(t->superficie, bo);
		t->erro = errno ? errno : EIO;
		snprintf(erro, sizeof(erro), "DRM: não criou o framebuffer de %s", t->nome);
		return -1;
	}
	if (!t->modo_ligado) {
		if (!ligar_modo(s, t, fb)) {
			gbm_surface_release_buffer(t->superficie, bo);
			return -1;
		}
		/* Sem troca pendente: o quadro já está na tela. O modeset
		 * esperou a troca esquecida (motor_saida_religar), se havia:
		 * o buffer dela também sai. */
		if (t->bo_anterior)
			gbm_surface_release_buffer(t->superficie, t->bo_anterior);
		if (t->bo_proximo)
			gbm_surface_release_buffer(t->superficie, t->bo_proximo);
		t->bo_anterior = bo;
		t->bo_proximo = NULL;
		t->fora_no_ar = t->fora_na_tela = false;
		return 0;
	}
	if (drmModePageFlip(s->placas[t->placa].fd, t->crtc, fb, DRM_MODE_PAGE_FLIP_EVENT,
	    dados_da_troca(t)) != 0) {
		t->erro = errno;
		gbm_surface_release_buffer(t->superficie, bo);
		snprintf(erro, sizeof(erro), "DRM: page flip de %s: %s", t->nome, strerror(errno));
		return -1;
	}
	t->bo_proximo = bo;
	t->pendente = true;
	t->fora_no_ar = false;
	return 1;
}

bool
motor_saida_pode_trocar_fb(const saida *s, int i)
{
	if (i < 0 || i >= s->ntelas)
		return false;
	const saida_tela *t = &s->telas[i];
	return t->caminho == SAIDA_PROPRIA && t->placa >= 0 && t->modo_ligado && !t->pendente;
}

int
motor_saida_trocar_fb(saida *s, int i, uint32_t fb)
{
	if (i < 0 || i >= s->ntelas)
		return -1;
	saida_tela *t = &s->telas[i];
	t->erro = 0;
	if (!motor_saida_pode_trocar_fb(s, i) || fb == 0) {
		t->erro = t->pendente ? EBUSY : EINVAL;
		snprintf(erro, sizeof(erro), "DRM: %s não troca para um framebuffer de fora agora",
		    t->nome);
		return -1;
	}
	if (drmModePageFlip(s->placas[t->placa].fd, t->crtc, fb, DRM_MODE_PAGE_FLIP_EVENT,
	    dados_da_troca(t)) != 0) {
		t->erro = errno;
		snprintf(erro, sizeof(erro), "DRM: page flip direto de %s: %s", t->nome,
		    strerror(errno));
		return -1;
	}
	/* O buffer GBM na tela (bo_anterior) sai quando esta troca terminar
	 * (virou): bo_proximo fica vazio. */
	t->bo_proximo = NULL;
	t->pendente = true;
	t->fora_no_ar = true;
	return 1;
}

/* Os eventos de troca (os dados de cada um: dados_da_troca). */
static saida *eventos_de;
static uint32_t eventos_telas;

static void
virou(int fd, unsigned int seq, unsigned int seg, unsigned int us, void *dados)
{
	(void)fd;
	uint32_t v = (uint32_t)(uintptr_t)dados;
	int i = -1;
	for (int k = 0; k < eventos_de->ntelas; k++)
		if ((eventos_de->telas[k].id & 0xffffu) == (v & 0xffffu))
			i = k;
	if (i < 0)
		return;	/* a tela saiu */
	saida_tela *t = &eventos_de->telas[i];
	if (!t->pendente || t->geracao != (uint16_t)(v >> 16))
		return;	/* uma troca esquecida (motor_saida_religar) */
	t->virou_seq = seq;
	t->virou_seg = seg;
	t->virou_us = us;
	t->pendente = false;
	t->viradas++;
	if (t->caminho == SAIDA_PROPRIA) {
		/* O que estava na tela sai: o buffer GBM anterior (depois de uma
		 * troca direta, bo_proximo é vazio e nenhum fica). */
		if (t->bo_anterior)
			gbm_surface_release_buffer(t->superficie, t->bo_anterior);
		t->bo_anterior = t->bo_proximo;
		t->bo_proximo = NULL;
		t->fora_na_tela = t->fora_no_ar;
		t->fora_no_ar = false;
	} else {
		t->buf_tela = t->buf_prox;
		t->buf_prox = 1 - t->buf_prox;
	}
	eventos_telas |= 1u << i;
}

uint32_t
motor_saida_eventos_placa(saida *s, int placa)
{
	if (placa < 0 || placa >= s->nplacas)
		return 0;
	drmEventContext ev = { .version = 2, .page_flip_handler = virou };
	eventos_de = s;
	eventos_telas = 0;
	drmHandleEvent(s->placas[placa].fd, &ev);
	return eventos_telas;
}

bool
motor_saida_mostrar(saida *s)
{
	if (s->principal < 0)
		return true; /* sem tela: o quadro fica no framebuffer */
	for (int i = 0; i < s->ntelas; i++)
		if (motor_saida_trocar_tela(s, i) < 0)
			return false;
	for (int espera = 0; espera < 50; espera++) {
		bool falta = false;
		for (int i = 0; i < s->ntelas; i++)
			falta |= s->telas[i].pendente;
		if (!falta)
			break;
		struct pollfd p[SAIDA_MAX_PLACAS];
		for (int k = 0; k < s->nplacas; k++)
			p[k] = (struct pollfd){ .fd = s->placas[k].fd, .events = POLLIN };
		if (poll(p, (nfds_t)s->nplacas, 1000) <= 0)
			break;
		for (int k = 0; k < s->nplacas; k++)
			if (p[k].revents & POLLIN)
				motor_saida_eventos_placa(s, k);
	}
	motor_saida_alvo(s, 0);
	return true;
}

void
motor_saida_religar(saida *s)
{
	for (int i = 0; i < s->ntelas; i++) {
		saida_tela *t = &s->telas[i];
		t->modo_ligado = false;
		/* Os buffers de outra placa podem ter sido limpos pelo outro
		 * terminal: o próximo quadro de cada um vai inteiro. */
		if (t->caminho == SAIDA_IMPORTAR || t->caminho == SAIDA_COPIAR)
			faltam_inteiros(t);
		/* Uma troca no ar (a saída para outro terminal no meio dela): o
		 * evento pode não vir, ou vir depois do modo novo; nos dois
		 * casos não conta. O buffer dela é solto quando o modo liga
		 * (o modeset espera a troca terminar). */
		if (t->pendente) {
			t->pendente = false;
			t->geracao++;
		}
		t->fora_no_ar = false;
	}
}

void
motor_saida_fechar(saida *s)
{
	for (int i = 0; i < s->ntelas; i++) {
		saida_tela *t = &s->telas[i];
		drmModeCrtc *c = t->antes;
		if (c != NULL && t->placa >= 0) {
			drmModeSetCrtc(s->placas[t->placa].fd, c->crtc_id, c->buffer_id, c->x, c->y,
			    &t->conector, 1, &c->mode);
			drmModeFreeCrtc(c);
		}
		t->antes = NULL;
	}
	if (s->dpy != EGL_NO_DISPLAY && s->dpy) {
		for (int i = 0; i < s->ntelas; i++)
			tela_soltar(s, &s->telas[i]);
		eglMakeCurrent(s->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
		if (s->reserva != EGL_NO_SURFACE && s->reserva != NULL)
			eglDestroySurface(s->dpy, s->reserva);
		if (s->ctx)
			eglDestroyContext(s->dpy, s->ctx);
		eglTerminate(s->dpy);
	}
	if (s->reserva_sup)
		gbm_surface_destroy(s->reserva_sup);
	for (int k = 0; k < s->nplacas; k++) {
		if (s->placas[k].gbm)
			gbm_device_destroy(s->placas[k].gbm);
		if (s->placas[k].fd >= 0)
			close(s->placas[k].fd);
	}
	s->ntelas = 0;
	s->nplacas = 0;
}
