/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Os buffers da GPU (zwp_linux_dmabuf_v1, versão 4) no lume-moldura.
 *
 * Um programa que desenha pela GPU (o Firefox, um jogo, o Qt Quick) manda
 * o quadro como dmabuf: descritores da memória da placa. A moldura não
 * copia nada: cada buffer vira uma EGLImage (EGL_EXT_image_dma_buf_import)
 * e a textura da superfície aponta para ela. Por isso o buffer só volta
 * ao programa quando o próximo chega (protocolo.c), ou, se ele está na
 * tela (a tela cheia direto, direto.c), quando sair dela: a troca seguinte
 * termina. Para ir direto, o buffer ganha um framebuffer do KMS na placa
 * da tela (gbm_bo_import e drmModeAddFB2), guardado nele.
 *
 * Só os formatos RGB de 8 bits, com os modificadores que a placa importa
 * sem textura "externa". Sem a extensão (ou com LUME_MOLDURA_SEM_DMABUF),
 * não há o global, e os programas usam wl_shm (a CPU).
 *
 * A versão 4 (com a placa que desenha conhecida): em vez dos eventos
 * format e modifier, o feedback (zwp_linux_dmabuf_feedback_v1). A tabela
 * dos pares formato + modificador num memfd selado; a placa que desenha
 * (main_device) com todos eles; e, no feedback de uma superfície em tela
 * cheia que só não vai direto pelo formato, uma tranche antes, de
 * scanout, com os pares que o plano primário da tela aceita.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <drm_fourcc.h>
#include <gbm.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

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
	/* a tela cheia direto: as referências da tela (o buffer fica, e o
	 * release espera) e o framebuffer do KMS em cada placa */
	int usos;
	bool devolver;			/* o release espera ele sair da tela */
	struct {
		struct gbm_bo *bo;	/* importado pelo gbm... */
		uint32_t alca[MAX_PLANOS];	/* ...ou só os handles (PRIME) */
		uint32_t fb;
		bool tentou;
	} kms[SAIDA_MAX_PLACAS];
};

/* Um feedback (zwp_linux_dmabuf_feedback_v1): o padrão (sem superfície)
 * ou o de uma superfície, com o que foi mandado da última vez. */
struct feedback {
	struct wl_resource *res;
	struct wl_resource *sup;	/* NULL: o padrão, ou a superfície morreu */
	struct wl_listener sup_morreu;
	int tela;			/* a tranche de scanout mandada (-1: nenhuma) */
	uint32_t chave;
	struct wl_list link;		/* feedbacks */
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

/* A versão 4: a tabela (os pares que a moldura anuncia), o memfd dela, a
 * placa que desenha e os feedbacks das superfícies. */
#define MAX_TABELA 512
static struct direto_par tabela[MAX_TABELA];
static int ntabela;
static int tabela_fd = -1;
static size_t tabela_tam;
static dev_t principal;
static bool tem_principal;
static struct wl_list feedbacks;

static void
recurso_destruir(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	wl_resource_destroy(r);
}

/* Os handles do PRIME de uma placa (sem repetir: os planos de um buffer
 * costumam dividir um). */
static void
alcas_fechar(int fd, uint32_t *alca, int n)
{
	for (int i = 0; i < n; i++) {
		bool visto = false;
		for (int k = 0; k < i; k++)
			visto |= alca[k] == alca[i];
		if (alca[i] && !visto)
			drmCloseBufferHandle(fd, alca[i]);
	}
	memset(alca, 0, sizeof(uint32_t) * (size_t)n);
}

static void
kms_soltar(struct dmabuf *b)
{
	for (int p = 0; p < SAIDA_MAX_PLACAS; p++) {
		if (!b->kms[p].tentou)
			continue;
		/* (Sem a placa, já fechada, não há o que soltar nela.) */
		int fd = p < mold->tela.nplacas ? mold->tela.placas[p].fd : -1;
		if (fd >= 0 && b->kms[p].fb)
			drmModeRmFB(fd, b->kms[p].fb);
		if (fd >= 0 && b->kms[p].bo != NULL)
			gbm_bo_destroy(b->kms[p].bo);
		else if (fd >= 0)
			alcas_fechar(fd, b->kms[p].alca, b->nplanos);
		b->kms[p].bo = NULL;
		b->kms[p].fb = 0;
		b->kms[p].tentou = false;
	}
}

static void
dmabuf_liberar(struct dmabuf *b)
{
	if (b == NULL)
		return;
	kms_soltar(b);
	if (b->img != EGL_NO_IMAGE_KHR)
		destruir_imagem(mold->tela.dpy, b->img);
	for (int i = 0; i < b->nplanos; i++)
		if (b->fd[i] >= 0)
			close(b->fd[i]);
	free(b);
}

/* O programa destruiu o wl_buffer: se ele está na tela (ou no ar), o
 * buffer e o framebuffer ficam até sair dela (dmabuf_largar). */
static void
buffer_morreu(struct wl_resource *r)
{
	struct dmabuf *b = wl_resource_get_user_data(r);
	b->res = NULL;
	if (b->usos <= 0)
		dmabuf_liberar(b);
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

/* --- o feedback (a versão 4) ------------------------------------------------ */

/* Os pares que a moldura anuncia: os modificadores que a placa importa
 * (sem os de textura externa) e o implícito, de cada formato. */
static void
montar_tabela(struct moldura *m)
{
	ntabela = 0;
	for (size_t i = 0; i < NFORMATOS; i++) {
		EGLuint64KHR mods[64];
		EGLBoolean externo[64];
		EGLint n = 0;
		if (consultar_mods(m->tela.dpy, (EGLint)FORMATOS[i], 64, mods, externo, &n) && n > 0)
			for (int k = 0; k < n; k++)
				if (!externo[k])
					direto_pares_por(tabela, &ntabela, MAX_TABELA, FORMATOS[i], mods[k]);
		direto_pares_por(tabela, &ntabela, MAX_TABELA, FORMATOS[i], DRM_FORMAT_MOD_INVALID);
	}
}

/* A tabela num arquivo anônimo, selado (o programa só lê; o protocolo pede
 * que ela não mude depois de mandada). */
static bool
tabela_arquivo(void)
{
	tabela_tam = (size_t)ntabela * DIRETO_PAR_BYTES;
	uint8_t *bytes = calloc(1, tabela_tam ? tabela_tam : 1);
	if (bytes == NULL)
		return false;
	direto_tabela(tabela, ntabela, bytes, tabela_tam);
	int fd;
#ifdef MFD_ALLOW_SEALING
	fd = memfd_create("lume-moldura-formatos", MFD_CLOEXEC | MFD_ALLOW_SEALING);
#else
	char nome[] = "/tmp/lume-moldura-formatos-XXXXXX";
	fd = mkostemp(nome, O_CLOEXEC);
	if (fd >= 0)
		unlink(nome);
#endif
	bool ok = fd >= 0 && write(fd, bytes, tabela_tam) == (ssize_t)tabela_tam;
	free(bytes);
	if (!ok) {
		if (fd >= 0)
			close(fd);
		return false;
	}
#ifdef F_ADD_SEALS
	fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE | F_SEAL_SEAL);
#endif
	tabela_fd = fd;
	return true;
}

/* O dev_t de uma placa aberta. */
static bool
dispositivo_de(int fd, dev_t *d)
{
	struct stat st;
	if (fd < 0 || fstat(fd, &st) != 0)
		return false;
	*d = st.st_rdev;
	return true;
}

/* A placa que desenha: a principal do DRM; sem tela, a do EGL (o nó da
 * placa do contexto, se ele tem uma) ou, nos testes, a de
 * LUME_MOLDURA_TESTE_DISPOSITIVO. Sem nenhuma, só a versão 3. */
static bool
achar_principal(struct moldura *m)
{
	if (m->drm)
		return dispositivo_de(m->tela.fd, &principal);
	const char *teste = getenv("LUME_MOLDURA_TESTE_DISPOSITIVO");
	struct stat st;
	if (teste != NULL && stat(teste, &st) == 0) {
		principal = st.st_rdev;
		return true;
	}
	const char *cli = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
	PFNEGLQUERYDISPLAYATTRIBEXTPROC atributo = (PFNEGLQUERYDISPLAYATTRIBEXTPROC)
	    eglGetProcAddress("eglQueryDisplayAttribEXT");
	PFNEGLQUERYDEVICESTRINGEXTPROC texto = (PFNEGLQUERYDEVICESTRINGEXTPROC)
	    eglGetProcAddress("eglQueryDeviceStringEXT");
	EGLAttrib disp = 0;
	if (cli == NULL || strstr(cli, "EGL_EXT_device_query") == NULL || atributo == NULL ||
	    texto == NULL || !atributo(m->tela.dpy, EGL_DEVICE_EXT, &disp) || disp == 0)
		return false;
	const char *ext = texto((EGLDeviceEXT)disp, EGL_EXTENSIONS);
	const char *no = NULL;
	if (ext != NULL && strstr(ext, "EGL_EXT_device_drm_render_node") != NULL)
		no = texto((EGLDeviceEXT)disp, EGL_DRM_RENDER_NODE_FILE_EXT);
	if (no == NULL && ext != NULL && strstr(ext, "EGL_EXT_device_drm") != NULL)
		no = texto((EGLDeviceEXT)disp, EGL_DRM_DEVICE_FILE_EXT);
	if (no == NULL || stat(no, &st) != 0)
		return false;
	principal = st.st_rdev;
	return true;
}

static void
mandar_dispositivo(struct wl_resource *r, dev_t d, bool alvo)
{
	struct wl_array a;
	wl_array_init(&a);
	dev_t *p = wl_array_add(&a, sizeof(d));
	if (p != NULL) {
		memcpy(p, &d, sizeof(d));
		if (alvo)
			zwp_linux_dmabuf_feedback_v1_send_tranche_target_device(r, &a);
		else
			zwp_linux_dmabuf_feedback_v1_send_main_device(r, &a);
	}
	wl_array_release(&a);
}

static void
mandar_tranche(struct wl_resource *r, dev_t d, uint32_t flags, const uint16_t *idx, int n)
{
	struct wl_array a;
	wl_array_init(&a);
	uint16_t *p = wl_array_add(&a, sizeof(uint16_t) * (size_t)n);
	if (p != NULL) {
		memcpy(p, idx, sizeof(uint16_t) * (size_t)n);
		mandar_dispositivo(r, d, true);
		zwp_linux_dmabuf_feedback_v1_send_tranche_flags(r, flags);
		zwp_linux_dmabuf_feedback_v1_send_tranche_formats(r, &a);
		zwp_linux_dmabuf_feedback_v1_send_tranche_done(r);
	}
	wl_array_release(&a);
}

/* Os parâmetros de um feedback: a tabela, a placa que desenha, a tranche
 * de scanout (se "tela" >= 0) e a da placa que desenha; e o done. */
static void
feedback_mandar(struct feedback *f, int tela, uint32_t chave)
{
	struct moldura *m = mold;
	static uint16_t idx[MAX_TABELA];
	f->tela = tela;
	f->chave = chave;
	zwp_linux_dmabuf_feedback_v1_send_format_table(f->res, tabela_fd, (uint32_t)tabela_tam);
	mandar_dispositivo(f->res, principal, false);
	if (tela >= 0 && tela < m->ntelas) {
		const struct tela *t = &m->telas[tela];
		dev_t alvo;
		int n = direto_tranche_scanout(tabela, ntabela, t->dir_plano, t->dir_nplano,
		    t->dir_recusados, t->dir_nrecusados, idx, MAX_TABELA);
		int p = m->tela.telas[tela].placa;
		if (n > 0 && p >= 0 && dispositivo_de(m->tela.placas[p].fd, &alvo))
			mandar_tranche(f->res, alvo, ZWP_LINUX_DMABUF_FEEDBACK_V1_TRANCHE_FLAGS_SCANOUT,
			    idx, n);
	}
	for (int i = 0; i < ntabela; i++)
		idx[i] = (uint16_t)i;
	mandar_tranche(f->res, principal, 0, idx, ntabela);
	zwp_linux_dmabuf_feedback_v1_send_done(f->res);
}

/* A tranche de scanout que a superfície do feedback quer agora. */
static int
feedback_quer(struct feedback *f, uint32_t *chave)
{
	*chave = 0;
	if (f->sup == NULL)
		return -1;
	return direto_scanout_da_sup(mold, sup_de(f->sup), chave);
}

void
dmabuf_feedback_revisar(struct moldura *m)
{
	(void)m;
	if (tabela_fd < 0)
		return;
	struct feedback *f;
	wl_list_for_each(f, &feedbacks, link) {
		if (f->sup == NULL)
			continue;
		uint32_t chave;
		int tela = feedback_quer(f, &chave);
		if (tela != f->tela || (tela >= 0 && chave != f->chave))
			feedback_mandar(f, tela, chave);
	}
}

static void
feedback_destruir(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	wl_resource_destroy(r);
}

static const struct zwp_linux_dmabuf_feedback_v1_interface feedback_impl = {
	.destroy = feedback_destruir,
};

static void
feedback_morreu(struct wl_resource *r)
{
	struct feedback *f = wl_resource_get_user_data(r);
	if (f->sup != NULL)
		wl_list_remove(&f->sup_morreu.link);
	wl_list_remove(&f->link);
	free(f);
}

static void
feedback_sup_morreu(struct wl_listener *l, void *dados)
{
	struct feedback *f = wl_container_of(l, f, sup_morreu);
	(void)dados;
	f->sup = NULL;
	wl_list_remove(&f->sup_morreu.link);
}

static void
feedback_novo(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *sup)
{
	struct feedback *f = calloc(1, sizeof(*f));
	if (f == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	f->res = wl_resource_create(c, &zwp_linux_dmabuf_feedback_v1_interface,
	    wl_resource_get_version(r), id);
	if (f->res == NULL) {
		free(f);
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(f->res, &feedback_impl, f, feedback_morreu);
	wl_list_insert(&feedbacks, &f->link);
	if (sup != NULL) {
		f->sup = sup;
		f->sup_morreu.notify = feedback_sup_morreu;
		wl_resource_add_destroy_listener(sup, &f->sup_morreu);
	}
	uint32_t chave;
	int tela = feedback_quer(f, &chave);
	feedback_mandar(f, tela, chave);
}

static void
dmabuf_feedback_padrao(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
	feedback_novo(c, r, id, NULL);
}

static void
dmabuf_feedback_sup(struct wl_client *c, struct wl_resource *r, uint32_t id,
    struct wl_resource *sup)
{
	feedback_novo(c, r, id, sup);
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
	.get_default_feedback = dmabuf_feedback_padrao,
	.get_surface_feedback = dmabuf_feedback_sup,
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
	/* Da versão 4 em diante, os pares vão pelo feedback (o protocolo não
	 * deixa mandar format e modifier). */
	if (versao >= 4)
		return;
	/* Os formatos e os modificadores que a placa importa (sem os de
	 * textura externa), e cada um sem modificador explícito (o padrão do
	 * driver): a mesma lista da tabela. */
	for (int i = 0; i < ntabela; i++)
		zwp_linux_dmabuf_v1_send_modifier(r, tabela[i].formato, (uint32_t)(tabela[i].mod >> 32),
		    (uint32_t)(tabela[i].mod & 0xffffffff));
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
	wl_list_init(&feedbacks);
	montar_tabela(m);
	/* A versão 4 precisa da placa que desenha (o main_device) e da tabela. */
	int versao = 3;
	tem_principal = achar_principal(m);
	if (tem_principal && tabela_arquivo())
		versao = 4;
	else
		fprintf(stderr, "lume-moldura: o linux-dmabuf na versão 3 (%s)\n",
		    tem_principal ? "a tabela dos formatos não deu" : "sem a placa que desenha");
	return wl_global_create(m->d, &zwp_linux_dmabuf_v1_interface, versao, m, dmabuf_ligar) != NULL;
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

/* --- a tela cheia direto (direto.c) ------------------------------------------ */

struct dmabuf *
dmabuf_de(struct wl_resource *buf)
{
	if (buf == NULL || !wl_resource_instance_of(buf, &wl_buffer_interface, &buffer_impl))
		return NULL;
	return wl_resource_get_user_data(buf);
}

void
dmabuf_dados(const struct dmabuf *b, uint32_t *formato, uint64_t *mod, int *w, int *h)
{
	*formato = b->formato;
	*mod = b->tem_mod ? b->mod : DRM_FORMAT_MOD_INVALID;
	*w = b->w;
	*h = b->h;
}

uint32_t
dmabuf_fb(struct moldura *m, struct dmabuf *b, int placa)
{
	if (placa < 0 || placa >= m->tela.nplacas || placa >= SAIDA_MAX_PLACAS)
		return 0;
	if (b->kms[placa].fb || b->kms[placa].tentou)
		return b->kms[placa].fb;
	b->kms[placa].tentou = true;
	int fd = m->tela.placas[placa].fd;
	struct gbm_device *g = m->tela.placas[placa].gbm;
	uint64_t mod = b->tem_mod ? b->mod : DRM_FORMAT_MOD_INVALID;
	uint32_t alca[MAX_PLANOS] = { 0 }, passo[MAX_PLANOS] = { 0 }, desvio[MAX_PLANOS] = { 0 };
	uint64_t mods[MAX_PLANOS] = { 0 };
	/* A memória do buffer na placa da tela: pelo gbm (o bo segura a
	 * memória mesmo se o programa fechar tudo); sem ele (uma placa só de
	 * mostrar, o kms_swrast), o handle direto pelo PRIME. */
	if (g != NULL) {
		struct gbm_import_fd_modifier_data d = {
			.width = (uint32_t)b->w, .height = (uint32_t)b->h, .format = b->formato,
			.num_fds = (uint32_t)b->nplanos, .modifier = mod,
		};
		for (int i = 0; i < b->nplanos; i++) {
			d.fds[i] = b->fd[i];
			d.strides[i] = (int)b->passo[i];
			d.offsets[i] = (int)b->desvio[i];
		}
		b->kms[placa].bo = gbm_bo_import(g, GBM_BO_IMPORT_FD_MODIFIER, &d, GBM_BO_USE_SCANOUT);
	}
	for (int i = 0; i < b->nplanos; i++) {
		if (b->kms[placa].bo != NULL)
			alca[i] = gbm_bo_get_handle_for_plane(b->kms[placa].bo, i).u32;
		else if (drmPrimeFDToHandle(fd, b->fd[i], &b->kms[placa].alca[i]) == 0)
			alca[i] = b->kms[placa].alca[i];
		passo[i] = b->passo[i];
		desvio[i] = b->desvio[i];
		mods[i] = mod;
	}
	uint64_t cap = 0;
	int r = -1;
	if (alca[0] != 0) {
		if (mod != DRM_FORMAT_MOD_INVALID &&
		    drmGetCap(fd, DRM_CAP_ADDFB2_MODIFIERS, &cap) == 0 && cap)
			r = drmModeAddFB2WithModifiers(fd, (uint32_t)b->w, (uint32_t)b->h, b->formato, alca,
			    passo, desvio, mods, &b->kms[placa].fb, DRM_MODE_FB_MODIFIERS);
		else if (mod == DRM_FORMAT_MOD_INVALID || mod == DRM_FORMAT_MOD_LINEAR)
			r = drmModeAddFB2(fd, (uint32_t)b->w, (uint32_t)b->h, b->formato, alca, passo,
			    desvio, &b->kms[placa].fb, 0);
	}
	if (r != 0) {
		int e = errno;
		b->kms[placa].fb = 0;
		if (b->kms[placa].bo != NULL)
			gbm_bo_destroy(b->kms[placa].bo);
		else
			alcas_fechar(fd, b->kms[placa].alca, b->nplanos);
		b->kms[placa].bo = NULL;
		fprintf(stderr, "lume-moldura: o buffer %.4s:0x%llx não virou framebuffer (%s): %s\n",
		    (const char *)&b->formato, (unsigned long long)mod,
		    alca[0] == 0 ? "não importou" : "drmModeAddFB2", strerror(e));
		return 0;
	}
	return b->kms[placa].fb;
}

void
dmabuf_segurar(struct dmabuf *b)
{
	b->usos++;
}

void
dmabuf_largar(struct dmabuf *b)
{
	if (b == NULL || --b->usos > 0)
		return;
	b->usos = 0;
	if (b->res == NULL) {
		dmabuf_liberar(b);	/* o programa já destruiu o wl_buffer */
		return;
	}
	if (b->devolver) {
		b->devolver = false;
		wl_buffer_send_release(b->res);
	}
}

void
dmabuf_devolver(struct wl_resource *buf)
{
	struct dmabuf *b = dmabuf_de(buf);
	if (b != NULL && b->usos > 0)
		b->devolver = true;
	else
		wl_buffer_send_release(buf);
}

void
dmabuf_em_uso(struct wl_resource *buf)
{
	struct dmabuf *b = dmabuf_de(buf);
	if (b != NULL)
		b->devolver = false;
}
