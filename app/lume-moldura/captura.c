/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * A captura de tela do lume-moldura e a lista das janelas.
 *
 *   - ext_foreign_toplevel_list_v1: cada janela que aparece (Wayland e
 *     Xwayland) vira uma alça em cada lista, com o identifier (único: um
 *     número que nunca volta, novo a cada vez que a janela aparece), o
 *     title e o app_id, e o done; a cada mudança, o title, o app_id e o
 *     done de novo; quando ela some, closed.
 *   - As fontes (ext_image_capture_source_v1): uma tela inteira
 *     (ext_output_image_capture_source_manager_v1), como a pessoa vê: o
 *     quadro final, com a tinta e a viscosidade; ou uma janela
 *     (ext_foreign_toplevel_image_capture_source_manager_v1, pela alça):
 *     a superfície dela só, sem a barra e o fio da moldura, com a tinta
 *     dela, desenhada à parte (mesmo coberta, noutra aba ou minimizada: o
 *     último conteúdo).
 *   - A cópia (ext_image_copy_capture_v1): a sessão manda o tamanho em
 *     pixels de verdade (a tela na escala dela; a janela no tamanho do
 *     buffer dela), ARGB8888 e XRGB8888 em wl_shm (sem dmabuf por
 *     enquanto) e o done; de novo quando o tamanho muda (o frame que
 *     esperava falha com buffer_constraints). O frame espera o próximo
 *     quadro desenhado em que a fonte mudou (a tela: qualquer quadro novo;
 *     a janela: um commit novo dela; o primeiro, o próximo quadro) e então
 *     o glReadPixels copia para o buffer do cliente. Com paint_cursors, o
 *     cursor vai junto (a tela é lida depois do cursor; sem, antes; com
 *     o cursor no plano da placa, ele é pintado numa cópia do quadro).
 *   - O cursor (create_pointer_cursor_session): enter, position, hotspot
 *     e leave conforme o cursor entra e sai da fonte, e uma sessão de cópia
 *     da imagem dele (a seta da moldura ou a do programa).
 *
 * Com a tela bloqueada, a captura de tela copia o que está na tela (o
 * bloqueio: o quadro bloqueado não tem a sessão), e as capturas de janela
 * falham (unknown) sem copiar nada. Com a tela apagada não há quadro: os
 * frames esperam. Sem nenhum cliente capturando, o desenho não muda.
 *
 * Os programas da caixa não veem estes globais (permissoes.c).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "moldura.h"
#include "ext-foreign-toplevel-list-v1-protocol.h"
#include "ext-image-capture-source-v1-protocol.h"
#include "ext-image-copy-capture-v1-protocol.h"

enum tipo {
	F_TELA,
	F_JANELA,
	F_CURSOR,		/* a imagem do cursor (a sessão do cursor) */
};

/* Uma lista de janelas (ext_foreign_toplevel_list_v1). */
struct lista {
	struct wl_resource *res;
	bool parou;
	struct wl_list link;		/* moldura.cap_listas */
};

/* Uma alça de janela (ext_foreign_toplevel_handle_v1). */
struct alca {
	struct wl_resource *res;
	struct janela *j;		/* NULL: a janela sumiu (closed) */
	struct wl_list link;		/* moldura.cap_alcas */
};

/* Uma fonte (ext_image_capture_source_v1). */
struct fonte {
	struct wl_resource *res;
	enum tipo tipo;
	int tela;
	struct janela *j;
	bool morta;			/* a janela sumiu */
	struct wl_list link;		/* moldura.cap_fontes */
};

struct quadro;
struct cursor_cap;

/* Uma sessão de cópia (ext_image_copy_capture_session_v1). */
struct sessao {
	struct wl_resource *res;
	struct moldura *m;
	enum tipo tipo;
	int tela;
	struct janela *j;
	struct cursor_cap *cc;		/* a sessão do cursor dela (F_CURSOR) */
	bool pintar_cursor;
	bool parada;			/* mandou stopped */
	int w, h;			/* o tamanho anunciado */
	bool copiou;			/* já copiou um quadro */
	uint32_t visto;			/* os commits (ou o cursor) da última cópia */
	struct quadro *q;
	GLuint fb, tex;			/* o alvo fora da tela (janela, cursor) */
	int fw, fh;
	/* O dano desde o último ready (em pixels do buffer dela), e o buffer e
	 * a tinta dele: outro buffer, outro tamanho ou outra tinta, inteiro. */
	struct dano dano;
	bool dano_tudo;
	struct wl_resource *ult_buf;
	struct wl_listener ult_buf_morreu;
	uint32_t ult_formato;
	float ult_tinta;
	struct wl_list link;		/* moldura.cap_sessoes */
};

/* Um frame (ext_image_copy_capture_frame_v1). */
struct quadro {
	struct wl_resource *res;
	struct sessao *s;		/* NULL: a sessão acabou */
	struct wl_resource *buf;
	struct wl_listener buf_morreu;
	bool capturou;			/* o capture veio */
	bool acabou;			/* mandou ready ou failed */
};

/* Uma sessão do cursor (ext_image_copy_capture_cursor_session_v1). */
struct cursor_cap {
	struct wl_resource *res;
	struct moldura *m;
	enum tipo tipo;
	int tela;
	struct janela *j;
	bool morta;
	bool pediu;			/* já pediu a sessão de cópia */
	struct sessao *s;
	bool dentro;
	int x, y, hx, hy;		/* o último position e hotspot */
	struct wl_list link;		/* moldura.cap_cursores */
};

static void
recurso_destruir(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	wl_resource_destroy(r);
}

/* --- a lista das janelas ---------------------------------------------------- */

static const struct ext_foreign_toplevel_handle_v1_interface alca_impl = {
	.destroy = recurso_destruir,
};

static void
alca_morreu(struct wl_resource *r)
{
	struct alca *a = wl_resource_get_user_data(r);
	wl_list_remove(&a->link);
	free(a);
}

static void
alca_mandar(struct alca *a)
{
	struct janela *j = a->j;
	ext_foreign_toplevel_handle_v1_send_title(a->res, j->titulo);
	ext_foreign_toplevel_handle_v1_send_app_id(a->res, j->app);
	ext_foreign_toplevel_handle_v1_send_done(a->res);
}

static void
alca_nova(struct moldura *m, struct lista *l, struct janela *j)
{
	struct wl_client *c = wl_resource_get_client(l->res);
	struct alca *a = calloc(1, sizeof(*a));
	if (a == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	a->res = wl_resource_create(c, &ext_foreign_toplevel_handle_v1_interface,
	    wl_resource_get_version(l->res), 0);
	if (a->res == NULL) {
		free(a);
		wl_client_post_no_memory(c);
		return;
	}
	a->j = j;
	wl_resource_set_implementation(a->res, &alca_impl, a, alca_morreu);
	wl_list_insert(m->cap_alcas.prev, &a->link);
	ext_foreign_toplevel_list_v1_send_toplevel(l->res, a->res);
	ext_foreign_toplevel_handle_v1_send_identifier(a->res, j->ident);
	alca_mandar(a);
}

static void
lista_parar(struct wl_client *c, struct wl_resource *r)
{
	struct lista *l = wl_resource_get_user_data(r);
	(void)c;
	if (l->parou)
		return;
	l->parou = true;
	ext_foreign_toplevel_list_v1_send_finished(r);
}

static const struct ext_foreign_toplevel_list_v1_interface lista_impl = {
	.stop = lista_parar,
	.destroy = recurso_destruir,
};

static void
lista_morreu(struct wl_resource *r)
{
	struct lista *l = wl_resource_get_user_data(r);
	wl_list_remove(&l->link);
	free(l);
}

static void
lista_ligar(struct wl_client *c, void *dados, uint32_t versao, uint32_t id)
{
	struct moldura *m = dados;
	struct lista *l = calloc(1, sizeof(*l));
	if (l == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	l->res = wl_resource_create(c, &ext_foreign_toplevel_list_v1_interface, (int)versao, id);
	if (l->res == NULL) {
		free(l);
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(l->res, &lista_impl, l, lista_morreu);
	wl_list_insert(m->cap_listas.prev, &l->link);
	struct janela *j;
	wl_list_for_each(j, &m->janelas, link)
		if (j->mapeada)
			alca_nova(m, l, j);
}

void
captura_janela_mapeou(struct moldura *m, struct janela *j)
{
	/* Um número que nunca volta: o identifier não se repete nem quando a
	 * mesma janela some e aparece de novo. */
	static unsigned long long geracao;
	snprintf(j->ident, sizeof(j->ident), "lume-%llx", ++geracao);
	struct lista *l;
	wl_list_for_each(l, &m->cap_listas, link)
		if (!l->parou)
			alca_nova(m, l, j);
}

void
captura_janela_mudou(struct janela *j)
{
	struct alca *a;
	wl_list_for_each(a, &j->m->cap_alcas, link)
		if (a->j == j)
			alca_mandar(a);
}

/* --- as fontes -------------------------------------------------------------- */

static const struct ext_image_capture_source_v1_interface fonte_impl = {
	.destroy = recurso_destruir,
};

static void
fonte_morreu(struct wl_resource *r)
{
	struct fonte *f = wl_resource_get_user_data(r);
	wl_list_remove(&f->link);
	free(f);
}

static struct fonte *
fonte_nova(struct moldura *m, struct wl_client *c, uint32_t id)
{
	struct fonte *f = calloc(1, sizeof(*f));
	if (f == NULL) {
		wl_client_post_no_memory(c);
		return NULL;
	}
	f->res = wl_resource_create(c, &ext_image_capture_source_v1_interface, 1, id);
	if (f->res == NULL) {
		free(f);
		wl_client_post_no_memory(c);
		return NULL;
	}
	wl_resource_set_implementation(f->res, &fonte_impl, f, fonte_morreu);
	wl_list_insert(m->cap_fontes.prev, &f->link);
	return f;
}

static void
fonte_da_tela(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *saida)
{
	struct moldura *m = wl_resource_get_user_data(r);
	struct tela *t = wl_resource_get_user_data(saida);
	struct fonte *f = fonte_nova(m, c, id);
	if (f == NULL)
		return;
	f->tipo = F_TELA;
	f->tela = t != NULL ? t->indice : 0;
}

static const struct ext_output_image_capture_source_manager_v1_interface fontes_telas_impl = {
	.create_source = fonte_da_tela,
	.destroy = recurso_destruir,
};

static void
fonte_da_janela(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *ra)
{
	struct moldura *m = wl_resource_get_user_data(r);
	struct alca *a = wl_resource_get_user_data(ra);
	struct fonte *f = fonte_nova(m, c, id);
	if (f == NULL)
		return;
	f->tipo = F_JANELA;
	f->j = a != NULL ? a->j : NULL;
	f->morta = f->j == NULL;
}

static const struct ext_foreign_toplevel_image_capture_source_manager_v1_interface
    fontes_janelas_impl = {
	.create_source = fonte_da_janela,
	.destroy = recurso_destruir,
};

static void
fontes_telas_ligar(struct wl_client *c, void *dados, uint32_t versao, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(c,
	    &ext_output_image_capture_source_manager_v1_interface, (int)versao, id);
	if (r == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(r, &fontes_telas_impl, dados, NULL);
}

static void
fontes_janelas_ligar(struct wl_client *c, void *dados, uint32_t versao, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(c,
	    &ext_foreign_toplevel_image_capture_source_manager_v1_interface, (int)versao, id);
	if (r == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(r, &fontes_janelas_impl, dados, NULL);
}

/* --- os tamanhos ------------------------------------------------------------ */

/* O buffer da janela em pixels (com a escala e a parte do viewporter). */
static bool
tamanho_janela(const struct janela *j, int *w, int *h)
{
	const struct sup *s = janela_sup(j);
	if (s == NULL || !s->tem_buffer || s->w <= 0 || s->h <= 0 || s->tw <= 0 || s->th <= 0)
		return false;
	double e = s->escala > 0 ? s->escala : 1;
	double bw = s->vsw > 0 ? s->vsw * e : s->tw, bh = s->vsh > 0 ? s->vsh * e : s->th;
	*w = (int)(bw + 0.5);
	*h = (int)(bh + 0.5);
	return *w > 0 && *h > 0;
}

/* O tamanho de agora da fonte da sessão (falso: não há o que copiar). */
static bool
tamanho_sessao(struct sessao *s, int *w, int *h)
{
	struct moldura *m = s->m;
	struct imagem_cursor ic;
	switch (s->tipo) {
	case F_TELA:
		*w = m->telas[s->tela].pw;
		*h = m->telas[s->tela].ph;
		return true;
	case F_JANELA:
		return s->j != NULL && tamanho_janela(s->j, w, h);
	case F_CURSOR:
		if (desenho_cursor_imagem(m, &ic)) {
			*w = ic.tw;
			*h = ic.th;
			return true;
		}
		return false;
	}
	return false;
}

/* A área da fonte na tela (lógica) e os pixels por lógico. */
static bool
area_da_fonte(struct moldura *m, enum tipo tipo, int tela, struct janela *j,
    double *x, double *y, double *w, double *h, double *k)
{
	if (tipo == F_TELA) {
		const struct tela *t = &m->telas[tela];
		*x = t->lx;
		*y = t->ly;
		*w = t->lw;
		*h = t->lh;
		*k = (double)t->pw / t->lw;
		return true;
	}
	int bw, bh;
	const struct sup *s;
	if (j == NULL || !janelas_visivel(j) || (s = janela_sup(j)) == NULL || !tamanho_janela(j, &bw, &bh))
		return false;
	*x = j->x - janela_gx(j);
	*y = j->y - janela_gy(j);
	*w = s->w;
	*h = s->h;
	*k = (double)bw / s->w;
	return true;
}

/* --- os frames -------------------------------------------------------------- */

static void
quadro_falhou(struct quadro *q, enum ext_image_copy_capture_frame_v1_failure_reason motivo)
{
	if (q->acabou)
		return;
	q->acabou = true;
	ext_image_copy_capture_frame_v1_send_failed(q->res, motivo);
}

static void
ult_buf_morreu(struct wl_listener *l, void *dados)
{
	struct sessao *s = wl_container_of(l, s, ult_buf_morreu);
	(void)dados;
	s->ult_buf = NULL;
	wl_list_remove(&s->ult_buf_morreu.link);
	wl_list_init(&s->ult_buf_morreu.link);
}

/* O frame está pronto: o dano desde o último ready (o primeiro da sessão,
 * outro buffer, outro formato ou outro tamanho: inteiro). */
static void
quadro_pronto(struct quadro *q, struct sessao *s)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	q->acabou = true;
	struct wl_shm_buffer *b = q->buf != NULL ? wl_shm_buffer_get(q->buf) : NULL;
	uint32_t formato = b != NULL ? wl_shm_buffer_get_format(b) : 0;
	ext_image_copy_capture_frame_v1_send_transform(q->res, WL_OUTPUT_TRANSFORM_NORMAL);
	if (!s->copiou || s->dano_tudo || q->buf != s->ult_buf || formato != s->ult_formato) {
		ext_image_copy_capture_frame_v1_send_damage(q->res, 0, 0, s->w, s->h);
	} else {
		dano_cortar(&s->dano, 0, 0, s->w, s->h);
		for (int i = 0; i < s->dano.n; i++)
			ext_image_copy_capture_frame_v1_send_damage(q->res, s->dano.r[i].x, s->dano.r[i].y,
			    s->dano.r[i].w, s->dano.r[i].h);
	}
	dano_limpar(&s->dano);
	s->dano_tudo = false;
	if (s->ult_buf != q->buf) {
		wl_list_remove(&s->ult_buf_morreu.link);
		wl_list_init(&s->ult_buf_morreu.link);
		s->ult_buf = q->buf;
		if (q->buf != NULL)
			wl_resource_add_destroy_listener(q->buf, &s->ult_buf_morreu);
	}
	s->ult_formato = formato;
	ext_image_copy_capture_frame_v1_send_presentation_time(q->res,
	    (uint32_t)((uint64_t)t.tv_sec >> 32), (uint32_t)t.tv_sec, (uint32_t)t.tv_nsec);
	ext_image_copy_capture_frame_v1_send_ready(q->res);
}

/* O buffer do frame serve para o tamanho w x h? */
static struct wl_shm_buffer *
buffer_serve(struct quadro *q, int w, int h)
{
	struct wl_shm_buffer *b = q->buf != NULL ? wl_shm_buffer_get(q->buf) : NULL;
	if (b == NULL)
		return NULL;
	uint32_t f = wl_shm_buffer_get_format(b);
	if ((f != WL_SHM_FORMAT_ARGB8888 && f != WL_SHM_FORMAT_XRGB8888) ||
	    wl_shm_buffer_get_width(b) != w || wl_shm_buffer_get_height(b) != h ||
	    wl_shm_buffer_get_stride(b) < w * 4)
		return NULL;
	return b;
}

/* Copia w x h pixels do framebuffer "fb" (a partir de x, y, contados de
 * baixo, como no GL) para o buffer do frame: as linhas de cima para baixo
 * e os bytes na ordem do wl_shm (0xAARRGGBB). */
static bool
copiar(struct quadro *q, GLuint fb, int x, int y, int w, int h, bool opaco)
{
	struct wl_shm_buffer *b = buffer_serve(q, w, h);
	if (b == NULL)
		return false;
	unsigned char *px = malloc((size_t)w * (size_t)h * 4);
	if (px == NULL)
		return false;
	glBindFramebuffer(GL_READ_FRAMEBUFFER, fb);
	glPixelStorei(GL_PACK_ALIGNMENT, 4);
	glReadPixels(x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
	int passo = wl_shm_buffer_get_stride(b);
	wl_shm_buffer_begin_access(b);
	unsigned char *d = wl_shm_buffer_get_data(b);
	for (int l = 0; l < h; l++) {
		const unsigned char *o = px + (size_t)(h - 1 - l) * (size_t)w * 4;
		unsigned char *p = d + (size_t)l * (size_t)passo;
		for (int i = 0; i < w; i++, o += 4, p += 4) {
			uint32_t v = (uint32_t)(opaco ? 255 : o[3]) << 24 | (uint32_t)o[0] << 16 |
			    (uint32_t)o[1] << 8 | o[2];
			memcpy(p, &v, 4);
		}
	}
	wl_shm_buffer_end_access(b);
	free(px);
	return true;
}

static void
quadro_buf_morreu(struct wl_listener *l, void *dados)
{
	struct quadro *q = wl_container_of(l, q, buf_morreu);
	(void)dados;
	q->buf = NULL;
	wl_list_remove(&q->buf_morreu.link);
	wl_list_init(&q->buf_morreu.link);
}

static void
quadro_anexar(struct wl_client *c, struct wl_resource *r, struct wl_resource *buf)
{
	struct quadro *q = wl_resource_get_user_data(r);
	(void)c;
	if (q->capturou) {
		wl_resource_post_error(r, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_ERROR_ALREADY_CAPTURED,
		    "attach_buffer depois do capture");
		return;
	}
	if (q->buf != NULL) {
		wl_list_remove(&q->buf_morreu.link);
		wl_list_init(&q->buf_morreu.link);
	}
	q->buf = buf;
	wl_resource_add_destroy_listener(buf, &q->buf_morreu);
}

static void
quadro_dano(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t w, int32_t h)
{
	struct quadro *q = wl_resource_get_user_data(r);
	(void)c;
	if (q->capturou) {
		wl_resource_post_error(r, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_ERROR_ALREADY_CAPTURED,
		    "damage_buffer depois do capture");
		return;
	}
	/* Neste PR a cópia é sempre do retângulo inteiro: o dano só é
	 * conferido. */
	if (x < 0 || y < 0 || w <= 0 || h <= 0)
		wl_resource_post_error(r, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_ERROR_INVALID_BUFFER_DAMAGE,
		    "dano inválido: %d,%d %dx%d", x, y, w, h);
}

/* A fonte mudou desde a última cópia? */
static bool
mudou(struct sessao *s)
{
	if (!s->copiou)
		return true;
	switch (s->tipo) {
	case F_TELA:
		return false;	/* espera o próximo quadro */
	case F_JANELA:
		return s->j != NULL && s->j->commits != s->visto;
	case F_CURSOR:
		return s->m->cap_cursor_ger != s->visto;
	}
	return false;
}

static void
quadro_capturar(struct wl_client *c, struct wl_resource *r)
{
	struct quadro *q = wl_resource_get_user_data(r);
	(void)c;
	if (q->capturou) {
		wl_resource_post_error(r, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_ERROR_ALREADY_CAPTURED,
		    "capture duas vezes");
		return;
	}
	if (q->buf == NULL) {
		wl_resource_post_error(r, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_ERROR_NO_BUFFER,
		    "capture sem attach_buffer");
		return;
	}
	q->capturou = true;
	struct sessao *s = q->s;
	if (s == NULL || s->parada) {
		quadro_falhou(q, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_STOPPED);
		return;
	}
	if (buffer_serve(q, s->w, s->h) == NULL) {
		quadro_falhou(q, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS);
		return;
	}
	/* A tela bloqueada: nada de janela. */
	if (s->tipo == F_JANELA && s->m->bloqueada) {
		quadro_falhou(q, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_UNKNOWN);
		return;
	}
	/* Já há o que copiar: um quadro logo. Senão, espera a mudança. */
	if (mudou(s))
		desenho_agendar(s->m);
}

static const struct ext_image_copy_capture_frame_v1_interface quadro_impl = {
	.destroy = recurso_destruir,
	.attach_buffer = quadro_anexar,
	.damage_buffer = quadro_dano,
	.capture = quadro_capturar,
};

static void
quadro_morreu(struct wl_resource *r)
{
	struct quadro *q = wl_resource_get_user_data(r);
	if (q->s != NULL)
		q->s->q = NULL;
	if (q->buf != NULL)
		wl_list_remove(&q->buf_morreu.link);
	free(q);
}

/* --- as sessões ------------------------------------------------------------- */

static void
restricoes(struct sessao *s)
{
	ext_image_copy_capture_session_v1_send_buffer_size(s->res, (uint32_t)s->w, (uint32_t)s->h);
	ext_image_copy_capture_session_v1_send_shm_format(s->res, WL_SHM_FORMAT_ARGB8888);
	ext_image_copy_capture_session_v1_send_shm_format(s->res, WL_SHM_FORMAT_XRGB8888);
	ext_image_copy_capture_session_v1_send_done(s->res);
}

/* O tamanho da fonte mudou: as restrições de novo, e o frame que esperava
 * falha. */
static void
sessao_revisar(struct sessao *s)
{
	int w, h;
	if (s->parada || !tamanho_sessao(s, &w, &h) || (w == s->w && h == s->h))
		return;
	s->w = w;
	s->h = h;
	s->dano_tudo = true;
	restricoes(s);
	if (s->q != NULL && s->q->capturou)
		quadro_falhou(s->q, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS);
}

static void
sessao_parar(struct sessao *s)
{
	if (s->parada)
		return;
	s->parada = true;
	s->j = NULL;
	ext_image_copy_capture_session_v1_send_stopped(s->res);
	if (s->q != NULL && s->q->capturou)
		quadro_falhou(s->q, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_STOPPED);
}

static void
sessao_quadro(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
	struct sessao *s = wl_resource_get_user_data(r);
	if (s->q != NULL) {
		wl_resource_post_error(r, EXT_IMAGE_COPY_CAPTURE_SESSION_V1_ERROR_DUPLICATE_FRAME,
		    "create_frame com outro frame vivo");
		return;
	}
	struct quadro *q = calloc(1, sizeof(*q));
	if (q == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	q->res = wl_resource_create(c, &ext_image_copy_capture_frame_v1_interface,
	    wl_resource_get_version(r), id);
	if (q->res == NULL) {
		free(q);
		wl_client_post_no_memory(c);
		return;
	}
	q->s = s;
	q->buf_morreu.notify = quadro_buf_morreu;
	wl_list_init(&q->buf_morreu.link);
	wl_resource_set_implementation(q->res, &quadro_impl, q, quadro_morreu);
	s->q = q;
}

static const struct ext_image_copy_capture_session_v1_interface sessao_impl = {
	.create_frame = sessao_quadro,
	.destroy = recurso_destruir,
};

static void
sessao_morreu(struct wl_resource *r)
{
	struct sessao *s = wl_resource_get_user_data(r);
	if (s->q != NULL) {
		if (s->q->capturou)
			quadro_falhou(s->q, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_STOPPED);
		s->q->s = NULL;
	}
	if (s->cc != NULL)
		s->cc->s = NULL;
	wl_list_remove(&s->ult_buf_morreu.link);
	if (s->fb)
		glDeleteFramebuffers(1, &s->fb);
	if (s->tex)
		glDeleteTextures(1, &s->tex);
	wl_list_remove(&s->link);
	free(s);
}

static struct sessao *
sessao_nova(struct moldura *m, struct wl_client *c, int versao, uint32_t id, enum tipo tipo,
    int tela, struct janela *j, bool morta)
{
	struct sessao *s = calloc(1, sizeof(*s));
	if (s == NULL) {
		wl_client_post_no_memory(c);
		return NULL;
	}
	s->res = wl_resource_create(c, &ext_image_copy_capture_session_v1_interface, versao, id);
	if (s->res == NULL) {
		free(s);
		wl_client_post_no_memory(c);
		return NULL;
	}
	s->m = m;
	s->tipo = tipo;
	s->tela = tela;
	s->j = j;
	s->dano_tudo = true;
	s->ult_buf_morreu.notify = ult_buf_morreu;
	wl_list_init(&s->ult_buf_morreu.link);
	wl_resource_set_implementation(s->res, &sessao_impl, s, sessao_morreu);
	wl_list_insert(m->cap_sessoes.prev, &s->link);
	/* As restrições (uma fonte que já acabou anuncia 1x1 e para). */
	if (morta || !tamanho_sessao(s, &s->w, &s->h)) {
		if (tipo == F_CURSOR && !morta) {
			s->w = 20;
			s->h = 28;
		} else {
			s->w = s->h = 1;
		}
	}
	restricoes(s);
	if (morta)
		sessao_parar(s);
	return s;
}

/* --- o cursor --------------------------------------------------------------- */

static void
cursor_avaliar(struct cursor_cap *cc, const struct imagem_cursor *ic, bool tem)
{
	struct moldura *m = cc->m;
	double x, y, w, h, k;
	bool dentro = !cc->morta && tem &&
	    area_da_fonte(m, cc->tipo, cc->tela, cc->j, &x, &y, &w, &h, &k);
	if (dentro) {
		double cx = m->px - ic->hx, cy = m->py - ic->hy;
		dentro = cx < x + w && cx + ic->w > x && cy < y + h && cy + ic->h > y;
	}
	if (!dentro) {
		if (cc->dentro)
			ext_image_copy_capture_cursor_session_v1_send_leave(cc->res);
		cc->dentro = false;
		return;
	}
	int px = (int)((m->px - x) * k + (m->px >= x ? 0.5 : -0.5));
	int py = (int)((m->py - y) * k + (m->py >= y ? 0.5 : -0.5));
	int hx = (int)(ic->hx * ic->tw / ic->w + 0.5), hy = (int)(ic->hy * ic->th / ic->h + 0.5);
	bool entrou = !cc->dentro;
	if (entrou) {
		ext_image_copy_capture_cursor_session_v1_send_enter(cc->res);
		cc->dentro = true;
	}
	if (entrou || px != cc->x || py != cc->y)
		ext_image_copy_capture_cursor_session_v1_send_position(cc->res, px, py);
	if (entrou || hx != cc->hx || hy != cc->hy)
		ext_image_copy_capture_cursor_session_v1_send_hotspot(cc->res, hx, hy);
	cc->x = px;
	cc->y = py;
	cc->hx = hx;
	cc->hy = hy;
}

static void
cursor_sessao(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
	struct cursor_cap *cc = wl_resource_get_user_data(r);
	if (cc->pediu) {
		wl_resource_post_error(r, EXT_IMAGE_COPY_CAPTURE_CURSOR_SESSION_V1_ERROR_DUPLICATE_SESSION,
		    "get_capture_session duas vezes");
		return;
	}
	cc->pediu = true;
	cc->s = sessao_nova(cc->m, c, wl_resource_get_version(r), id, F_CURSOR, 0, NULL, cc->morta);
	if (cc->s != NULL)
		cc->s->cc = cc;
}

static const struct ext_image_copy_capture_cursor_session_v1_interface cursor_impl = {
	.destroy = recurso_destruir,
	.get_capture_session = cursor_sessao,
};

static void
cursor_morreu(struct wl_resource *r)
{
	struct cursor_cap *cc = wl_resource_get_user_data(r);
	if (cc->s != NULL)
		cc->s->cc = NULL;
	wl_list_remove(&cc->link);
	free(cc);
}

/* --- o gerente da cópia ----------------------------------------------------- */

static void
gerente_sessao(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *rf,
    uint32_t opcoes)
{
	struct moldura *m = wl_resource_get_user_data(r);
	struct fonte *f = wl_resource_get_user_data(rf);
	if (opcoes & ~(uint32_t)EXT_IMAGE_COPY_CAPTURE_MANAGER_V1_OPTIONS_PAINT_CURSORS) {
		wl_resource_post_error(r, EXT_IMAGE_COPY_CAPTURE_MANAGER_V1_ERROR_INVALID_OPTION,
		    "opções inválidas: %u", opcoes);
		return;
	}
	struct sessao *s = sessao_nova(m, c, wl_resource_get_version(r), id, f->tipo, f->tela,
	    f->j, f->morta);
	if (s != NULL)
		s->pintar_cursor = (opcoes & EXT_IMAGE_COPY_CAPTURE_MANAGER_V1_OPTIONS_PAINT_CURSORS) != 0;
}

static void
gerente_cursor(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *rf,
    struct wl_resource *ponteiro)
{
	struct moldura *m = wl_resource_get_user_data(r);
	struct fonte *f = wl_resource_get_user_data(rf);
	(void)ponteiro;	/* um assento só: o ponteiro é o mesmo */
	struct cursor_cap *cc = calloc(1, sizeof(*cc));
	if (cc == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	cc->res = wl_resource_create(c, &ext_image_copy_capture_cursor_session_v1_interface,
	    wl_resource_get_version(r), id);
	if (cc->res == NULL) {
		free(cc);
		wl_client_post_no_memory(c);
		return;
	}
	cc->m = m;
	cc->tipo = f->tipo;
	cc->tela = f->tela;
	cc->j = f->j;
	cc->morta = f->morta;
	wl_resource_set_implementation(cc->res, &cursor_impl, cc, cursor_morreu);
	wl_list_insert(m->cap_cursores.prev, &cc->link);
	struct imagem_cursor ic;
	bool tem = desenho_cursor_imagem(m, &ic);
	cursor_avaliar(cc, &ic, tem);
}

static const struct ext_image_copy_capture_manager_v1_interface gerente_impl = {
	.create_session = gerente_sessao,
	.create_pointer_cursor_session = gerente_cursor,
	.destroy = recurso_destruir,
};

static void
gerente_ligar(struct wl_client *c, void *dados, uint32_t versao, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(c, &ext_image_copy_capture_manager_v1_interface,
	    (int)versao, id);
	if (r == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(r, &gerente_impl, dados, NULL);
}

/* --- o que acontece na moldura ---------------------------------------------- */

void
captura_janela_saiu(struct moldura *m, struct janela *j)
{
	struct alca *a;
	wl_list_for_each(a, &m->cap_alcas, link)
		if (a->j == j) {
			ext_foreign_toplevel_handle_v1_send_closed(a->res);
			a->j = NULL;
		}
	struct fonte *f;
	wl_list_for_each(f, &m->cap_fontes, link)
		if (f->j == j) {
			f->j = NULL;
			f->morta = true;
		}
	struct cursor_cap *cc;
	wl_list_for_each(cc, &m->cap_cursores, link)
		if (cc->j == j) {
			if (cc->dentro)
				ext_image_copy_capture_cursor_session_v1_send_leave(cc->res);
			cc->dentro = false;
			cc->j = NULL;
			cc->morta = true;
			if (cc->s != NULL)
				sessao_parar(cc->s);
		}
	struct sessao *s;
	wl_list_for_each(s, &m->cap_sessoes, link)
		if (s->j == j)
			sessao_parar(s);
	j->ident[0] = '\0';
}

void
captura_commit(struct sup *s)
{
	struct moldura *m = s->m;
	if (s->papel == P_CURSOR)
		m->cap_cursor_ger++;
	struct sup *r = sup_raiz(s);
	struct janela *j = NULL;
	if (r != NULL && r->papel == P_XDG && r->xdg != NULL)
		j = r->xdg->j;
	else if (r != NULL && r->papel == P_XWAYLAND && r->xw != NULL)
		j = r->xw->j;
	if (j == NULL)
		return;
	j->commits++;
	/* Onde a superfície fica na janela (as subsuperfícies somam o lugar
	 * de cada uma até a de cima). */
	int ox = 0, oy = 0;
	for (struct sup *a = s; a != r && a->sub != NULL && a->sub->pai != NULL; a = a->sub->pai) {
		ox += a->sub->x;
		oy += a->sub->y;
	}
	struct sessao *x;
	wl_list_for_each(x, &m->cap_sessoes, link) {
		if (x->j != j)
			continue;
		sessao_revisar(x);
		/* O dano do commit, nos pixels do buffer da captura (a
		 * superfície da janela em w x h pixels). */
		if (s->dano_commit_inteiro || r->w <= 0 || r->h <= 0) {
			x->dano_tudo = true;
			continue;
		}
		double kx = (double)x->w / r->w, ky = (double)x->h / r->h;
		for (int i = 0; i < s->dano_commit.n; i++) {
			const struct dano_ret *d = &s->dano_commit.r[i];
			struct dano_ret px;
			if (dano_logico_px(ox + d->x, oy + d->y, d->w, d->h, 0, 0, kx, ky, x->w, x->h, &px))
				dano_somar(&x->dano, px.x, px.y, px.w, px.h);
		}
	}
}

/* O alvo fora da tela de uma sessão, do tamanho dela. */
static bool
alvo_fora(struct sessao *s, int w, int h)
{
	if (s->fb && s->fw == w && s->fh == h)
		return true;
	if (s->fb)
		glDeleteFramebuffers(1, &s->fb);
	if (s->tex)
		glDeleteTextures(1, &s->tex);
	glGenTextures(1, &s->tex);
	glBindTexture(GL_TEXTURE_2D, s->tex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glGenFramebuffers(1, &s->fb);
	glBindFramebuffer(GL_FRAMEBUFFER, s->fb);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s->tex, 0);
	s->fw = w;
	s->fh = h;
	return glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}

/* Copia o quadro de agora para o frame que espera na sessão. */
static void
sessao_copiar(struct sessao *s)
{
	struct moldura *m = s->m;
	struct quadro *q = s->q;
	bool ok = false;

	if (q->buf == NULL) {
		quadro_falhou(q, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_UNKNOWN);
		return;
	}
	if (buffer_serve(q, s->w, s->h) == NULL) {
		quadro_falhou(q, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS);
		return;
	}
	switch (s->tipo) {
	case F_TELA: {
		/* O quadro como foi para a tela: com o cursor, a tela de verdade
		 * (o cursor já está nela); sem, o quadro assentado de antes do
		 * cursor. A tela fica alinhada no alto (o GL conta de baixo).
		 * Com o cursor no plano da placa, ele não está no quadro: o
		 * assentado vai para um alvo à parte com o cursor por cima. */
		const struct tela *t = &m->telas[s->tela];
		if (s->pintar_cursor && cursor_em_hardware(m)) {
			if (alvo_fora(s, t->pw, t->ph)) {
				desenho_captura_tela(m, s->tela, s->fb);
				ok = copiar(q, s->fb, 0, 0, t->pw, t->ph, true);
			}
			break;
		}
		GLuint fb = s->pintar_cursor ? motor_saida_alvo(&m->tela, s->tela) : t->fb_hist[t->lido];
		ok = copiar(q, fb, 0, 0, t->pw, t->ph, true);
		break;
	}
	case F_JANELA:
		if (s->j != NULL && alvo_fora(s, s->w, s->h)) {
			/* Outra tinta, ou o cursor por cima (que anda): inteiro. */
			float tinta = m->tinta_ligada ? m->tinta * s->j->tinta : 0;
			if (tinta != s->ult_tinta || s->pintar_cursor)
				s->dano_tudo = true;
			s->ult_tinta = tinta;
			desenho_captura_janela(m, s->j, s->fb, s->w, s->h, s->pintar_cursor);
			ok = copiar(q, s->fb, 0, 0, s->w, s->h, false);
			s->visto = s->j->commits;
		}
		break;
	case F_CURSOR:
		if (alvo_fora(s, s->w, s->h)) {
			s->dano_tudo = true;
			desenho_captura_cursor(m, s->fb, s->w, s->h);
			ok = copiar(q, s->fb, 0, 0, s->w, s->h, false);
			s->visto = m->cap_cursor_ger;
		}
		break;
	}
	if (!ok) {
		quadro_falhou(q, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_UNKNOWN);
		return;
	}
	quadro_pronto(q, s);
	s->copiou = true;
}

void
captura_quadro(struct moldura *m, int tela)
{
	if (wl_list_empty(&m->cap_sessoes) && wl_list_empty(&m->cap_cursores))
		return;
	/* O cursor mudou de imagem (a seta, outro programa, outro buffer)? */
	static GLuint antes_tex;
	static int antes_w, antes_h;
	static bool antes_tem;
	struct imagem_cursor ic;
	bool tem = desenho_cursor_imagem(m, &ic);
	if (tem != antes_tem || ic.tex != antes_tex || ic.tw != antes_w || ic.th != antes_h) {
		m->cap_cursor_ger++;
		antes_tem = tem;
		antes_tex = ic.tex;
		antes_w = ic.tw;
		antes_h = ic.th;
	}
	struct cursor_cap *cc;
	wl_list_for_each(cc, &m->cap_cursores, link)
		cursor_avaliar(cc, &ic, tem);

	struct sessao *s;
	bool algum = false;
	/* O dano da saída deste quadro, nas cópias desta tela (o cursor no
	 * plano não está nele: com paint_cursors, inteiro). */
	const struct tela *t = &m->telas[tela];
	wl_list_for_each(s, &m->cap_sessoes, link)
		if (s->tipo == F_TELA && s->tela == tela) {
			if (s->pintar_cursor && cursor_em_hardware(m))
				s->dano_tudo = true;
			else
				dano_unir(&s->dano, &t->ult_saida);
		}
	wl_list_for_each(s, &m->cap_sessoes, link) {
		if (s->tipo == F_CURSOR)
			sessao_revisar(s);
		struct quadro *q = s->q;
		if (q == NULL || !q->capturou || q->acabou)
			continue;
		if (s->parada) {
			quadro_falhou(q, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_STOPPED);
			continue;
		}
		if (s->tipo == F_JANELA && m->bloqueada) {
			quadro_falhou(q, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_UNKNOWN);
			continue;
		}
		/* A cópia de uma tela sai do quadro dela (o desta chamada). */
		if (s->tipo == F_TELA && s->tela != tela)
			continue;
		if (s->tipo != F_TELA && !mudou(s))
			continue;
		sessao_copiar(s);
		algum = true;
	}
	if (algum)
		glBindFramebuffer(GL_FRAMEBUFFER, motor_saida_alvo(&m->tela, tela));
}

void
captura_tela_saiu(struct moldura *m, int tela)
{
	/* As capturas da tela que saiu param (stopped); as fontes dela não
	 * servem mais; as das outras descem um índice. */
	struct fonte *f;
	wl_list_for_each(f, &m->cap_fontes, link)
		if (f->tipo == F_TELA && f->tela == tela) {
			f->morta = true;
			f->tela = 0;
		} else if (f->tipo == F_TELA && f->tela > tela) {
			f->tela--;
		}
	struct cursor_cap *cc;
	wl_list_for_each(cc, &m->cap_cursores, link)
		if (cc->tipo == F_TELA && cc->tela == tela) {
			if (cc->dentro)
				ext_image_copy_capture_cursor_session_v1_send_leave(cc->res);
			cc->dentro = false;
			cc->morta = true;
			cc->tela = 0;
			if (cc->s != NULL)
				sessao_parar(cc->s);
		} else if (cc->tipo == F_TELA && cc->tela > tela) {
			cc->tela--;
		}
	struct sessao *s;
	wl_list_for_each(s, &m->cap_sessoes, link)
		if (s->tipo == F_TELA && s->tela == tela) {
			sessao_parar(s);
			s->tela = 0;
		} else if (s->tipo == F_TELA && s->tela > tela) {
			s->tela--;
		}
}

bool
captura_segue_ponteiro(struct moldura *m)
{
	/* Quem segue o cursor (a sessão do cursor) ou copia com ele só fica
	 * sabendo do ponteiro num quadro (captura_quadro). */
	if (!wl_list_empty(&m->cap_cursores))
		return true;
	struct sessao *s;
	wl_list_for_each(s, &m->cap_sessoes, link)
		if (s->pintar_cursor && !s->parada)
			return true;
	return false;
}

bool
captura_quer_quadro(struct moldura *m, int tela)
{
	struct sessao *s;
	wl_list_for_each(s, &m->cap_sessoes, link) {
		if (s->parada)
			continue;
		if (s->tipo == F_TELA && s->tela == tela)
			return true;
		if (s->tipo == F_JANELA && s->j != NULL && telas_da_janela(m, s->j) == tela)
			return true;
	}
	struct cursor_cap *cc;
	wl_list_for_each(cc, &m->cap_cursores, link)
		if (!cc->morta && cc->tipo == F_TELA && cc->tela == tela)
			return true;
	return false;
}

int
captura_contar(const struct moldura *m)
{
	return wl_list_length(&m->cap_sessoes);
}

bool
captura_iniciar(struct moldura *m)
{
	wl_list_init(&m->cap_listas);
	wl_list_init(&m->cap_alcas);
	wl_list_init(&m->cap_fontes);
	wl_list_init(&m->cap_sessoes);
	wl_list_init(&m->cap_cursores);
	return wl_global_create(m->d, &ext_foreign_toplevel_list_v1_interface, 1, m, lista_ligar) &&
	    wl_global_create(m->d, &ext_output_image_capture_source_manager_v1_interface, 1, m,
	        fontes_telas_ligar) &&
	    wl_global_create(m->d, &ext_foreign_toplevel_image_capture_source_manager_v1_interface, 1,
	        m, fontes_janelas_ligar) &&
	    wl_global_create(m->d, &ext_image_copy_capture_manager_v1_interface, 1, m, gerente_ligar);
}
