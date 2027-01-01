/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * O protocolo Wayland do lume-moldura: superfícies, regiões,
 * subsuperfícies, a saída (o monitor), o xdg_wm_base (janelas e menus) e a
 * decoração pelo servidor (a moldura é nossa: o cliente não desenha
 * barra).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "moldura.h"

static void
recurso_destruir(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	wl_resource_destroy(r);
}

static void
tirar_da_lista(struct wl_resource *r)
{
	wl_list_remove(wl_resource_get_link(r));
}

/* --- wl_region: a entrada ignora (a superfície toda recebe); a região
 *     opaca guarda os retângulos somados (a tela cheia direto: um buffer
 *     com alfa vai se ela cobre a superfície) ------------------------------ */

static void
regiao_somar(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y,
    int32_t w, int32_t h)
{
	struct regiao *g = wl_resource_get_user_data(r);
	(void)c;
	if (w <= 0 || h <= 0)
		return;
	if (g->n >= MAX_REGIAO) {
		g->complexa = true;
		return;
	}
	g->r[g->n++] = (struct dano_ret){ x, y, w, h };
}

/* Tirar um pedaço: a região deixa de ser só retângulos (não cobre nada,
 * para a conta da região opaca, que fica do lado seguro). */
static void
regiao_tirar(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y,
    int32_t w, int32_t h)
{
	struct regiao *g = wl_resource_get_user_data(r);
	(void)c;
	if (w > 0 && h > 0)
		g->complexa = true;
	(void)x; (void)y;
}

static void
regiao_morreu(struct wl_resource *r)
{
	free(wl_resource_get_user_data(r));
}

static const struct wl_region_interface regiao_impl = {
	.destroy = recurso_destruir,
	.add = regiao_somar,
	.subtract = regiao_tirar,
};

bool
sup_opaca_inteira(const struct sup *s)
{
	if (s->opaca)
		return true;
	if (s->opaca_reg.complexa)
		return false;
	for (int i = 0; i < s->opaca_reg.n; i++) {
		const struct dano_ret *r = &s->opaca_reg.r[i];
		if (r->x <= 0 && r->y <= 0 && r->x + r->w >= s->w && r->y + r->h >= s->h)
			return true;
	}
	return false;
}

/* --- wl_surface ----------------------------------------------------------- */

struct sup *
sup_de(struct wl_resource *r)
{
	return r ? wl_resource_get_user_data(r) : NULL;
}

static void
buf_morreu(struct wl_listener *l, void *dados)
{
	struct sup *s = wl_container_of(l, s, p_buf_morreu);
	(void)dados;
	s->p_buf = NULL;
	wl_list_remove(&s->p_buf_morreu.link);
	wl_list_init(&s->p_buf_morreu.link);
}

static void
sup_anexar(struct wl_client *c, struct wl_resource *r, struct wl_resource *buf,
    int32_t x, int32_t y)
{
	struct sup *s = sup_de(r);
	(void)c;
	if (s->p_buf != NULL) {
		wl_list_remove(&s->p_buf_morreu.link);
		wl_list_init(&s->p_buf_morreu.link);
	}
	s->p_buf = buf;
	s->p_anexou = true;
	s->p_dx = x;
	s->p_dy = y;
	if (buf != NULL)
		wl_resource_add_destroy_listener(buf, &s->p_buf_morreu);
}

/* O dano que o cliente diz (até o commit): no espaço da superfície, ou do
 * buffer (que o commit leva pela escala, a transformação e o viewporter
 * dele). Retângulos enormes (INT32_MAX é comum: "tudo") ficam presos. */
static void
sup_dano(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y,
    int32_t w, int32_t h)
{
	(void)c;
	struct dano_ret d = dano_ret_cortar((struct dano_ret){ x, y, w, h },
	    (struct dano_ret){ -(1 << 20), -(1 << 20), 1 << 21, 1 << 21 });
	dano_somar(&sup_de(r)->p_dano, d.x, d.y, d.w, d.h);
}

static void
sup_dano_buffer(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y,
    int32_t w, int32_t h)
{
	(void)c;
	struct dano_ret d = dano_ret_cortar((struct dano_ret){ x, y, w, h },
	    (struct dano_ret){ 0, 0, 1 << 20, 1 << 20 });
	dano_somar(&sup_de(r)->p_dano_buf, d.x, d.y, d.w, d.h);
}

static void
quadro_morreu(struct wl_resource *r)
{
	tirar_da_lista(r);
}

static void
sup_quadro(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
	struct sup *s = sup_de(r);
	struct wl_resource *cb = wl_resource_create(c, &wl_callback_interface, 1, id);
	if (cb == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(cb, NULL, NULL, quadro_morreu);
	wl_list_insert(s->p_quadros.prev, wl_resource_get_link(cb));
}

/* A região de entrada: aceita e ignorada. */
static void
sup_regiao(struct wl_client *c, struct wl_resource *r, struct wl_resource *reg)
{
	(void)c; (void)r; (void)reg;
}

/* A região opaca: copiada agora (o programa pode destruir a wl_region),
 * vale no commit. Nenhuma: nada opaco além do formato. */
static void
sup_regiao_opaca(struct wl_client *c, struct wl_resource *r, struct wl_resource *reg)
{
	struct sup *s = sup_de(r);
	(void)c;
	if (reg != NULL)
		s->p_opaca = *(struct regiao *)wl_resource_get_user_data(reg);
	else
		memset(&s->p_opaca, 0, sizeof(s->p_opaca));
}

static void
sup_transformar(struct wl_client *c, struct wl_resource *r, int32_t t)
{
	(void)c;
	if (t < WL_OUTPUT_TRANSFORM_NORMAL || t > WL_OUTPUT_TRANSFORM_FLIPPED_270) {
		wl_resource_post_error(r, WL_SURFACE_ERROR_INVALID_TRANSFORM, "transformação %d", t);
		return;
	}
	/* O desenho ainda não gira o buffer; o dano conta com ela (a
	 * superfície inteira, dano.c). */
	sup_de(r)->p_transformacao = t;
}

static void
sup_escala(struct wl_client *c, struct wl_resource *r, int32_t e)
{
	(void)c;
	if (e < 1) {
		wl_resource_post_error(r, WL_SURFACE_ERROR_INVALID_SCALE, "escala %d", e);
		return;
	}
	sup_de(r)->p_escala = e;
}

static void
sup_deslocar(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y)
{
	struct sup *s = sup_de(r);
	(void)c;
	s->p_dx = x;
	s->p_dy = y;
}

static void
gpu_morreu(struct wl_listener *l, void *dados)
{
	struct sup *s = wl_container_of(l, s, buf_gpu_morreu);
	(void)dados;
	s->buf_gpu = NULL;
	wl_list_remove(&s->buf_gpu_morreu.link);
	wl_list_init(&s->buf_gpu_morreu.link);
}

/* Segura o dmabuf em uso (ou nenhum). */
static void
gpu_segurar(struct sup *s, struct wl_resource *buf)
{
	if (s->buf_gpu == buf)
		return;
	if (s->buf_gpu != NULL) {
		wl_list_remove(&s->buf_gpu_morreu.link);
		wl_list_init(&s->buf_gpu_morreu.link);
	}
	s->buf_gpu = buf;
	if (buf != NULL)
		wl_resource_add_destroy_listener(buf, &s->buf_gpu_morreu);
}

static void sub_aplicar(struct sup *s);
static void xsup_confirmou_commit(struct xsup *x);

static void
sup_confirmar(struct wl_client *c, struct wl_resource *r)
{
	struct sup *s = sup_de(r);
	struct moldura *m = s->m;
	(void)c;

	/* O que faz o dano ser a superfície inteira: outro tamanho do buffer,
	 * outra escala, transformação ou viewporter (antes e depois: o lugar
	 * antigo vem do retrato do desenho). */
	int antes_tw = s->tw, antes_th = s->th, antes_e = s->escala, antes_t = s->transformacao;
	double antes_v[4] = { s->vsx, s->vsy, s->vsw, s->vsh };
	int antes_vd[2] = { s->vdw, s->vdh };
	bool novo = s->p_anexou && s->p_buf != NULL;
	bool tinha = s->tem_buffer;
	if (s->p_escala > 0)
		s->escala = s->p_escala;
	s->transformacao = s->p_transformacao;
	if (s->p_anexou) {
		struct wl_resource *antes = s->buf_gpu;
		if (s->p_buf != NULL) {
			wl_list_remove(&s->p_buf_morreu.link);
			wl_list_init(&s->p_buf_morreu.link);
			if (dmabuf_textura(s, s->p_buf)) {
				/* Um dmabuf: a textura lê dele até o próximo. */
				gpu_segurar(s, s->p_buf);
				dmabuf_em_uso(s->p_buf);
				cursor_guardar(s, NULL);
			} else {
				/* Os pixels de um cursor, antes de devolver o buffer
				 * (o programa pode reusar). */
				cursor_guardar(s, s->p_buf);
				desenho_enviar(s, s->p_buf);
				wl_buffer_send_release(s->p_buf);
				gpu_segurar(s, NULL);
			}
			s->tem_buffer = true;
		} else {
			gpu_segurar(s, NULL);
			s->tem_buffer = false;
			s->w = s->h = 0;
		}
		/* O anterior volta ao programa, ou, se está na tela (a tela
		 * cheia direto), quando sair dela. */
		if (antes != NULL && antes != s->buf_gpu)
			dmabuf_devolver(antes);
		s->p_buf = NULL;
		s->p_anexou = false;
		if (s->papel == P_CURSOR) {
			s->cursor_hx -= s->p_dx;
			s->cursor_hy -= s->p_dy;
		}
	}
	s->p_dx = s->p_dy = 0;
	s->opaca_reg = s->p_opaca;
	/* O viewporter: a parte do buffer e o tamanho na tela. */
	s->vsx = s->p_vsx;
	s->vsy = s->p_vsy;
	s->vsw = s->p_vsw;
	s->vsh = s->p_vsh;
	s->vdw = s->p_vdw;
	s->vdh = s->p_vdh;
	if (s->tem_buffer) {
		if (s->vdw > 0) {
			s->w = s->vdw;
			s->h = s->vdh;
		} else if (s->vsw > 0) {
			s->w = (int)s->vsw;
			s->h = (int)s->vsh;
		} else {
			s->w = s->tw / (s->escala > 0 ? s->escala : 1);
			s->h = s->th / (s->escala > 0 ? s->escala : 1);
		}
	}
	/* O dano do conteúdo: o que o cliente disse; a superfície inteira se
	 * o buffer é o primeiro, mudou de tamanho, de escala, de
	 * transformação ou de viewporter, ou veio um buffer novo sem dano
	 * nenhum. */
	bool inteira = !tinha || s->tw != antes_tw || s->th != antes_th || s->escala != antes_e ||
	    s->transformacao != antes_t || s->vsx != antes_v[0] || s->vsy != antes_v[1] ||
	    s->vsw != antes_v[2] || s->vsh != antes_v[3] || s->vdw != antes_vd[0] ||
	    s->vdh != antes_vd[1] || (novo && dano_vazio(&s->p_dano) && dano_vazio(&s->p_dano_buf));
	dano_sup_commit(s, inteira);
	wl_list_insert_list(s->quadros.prev, &s->p_quadros);
	wl_list_init(&s->p_quadros);
	/* O horário dos quadros: os pedidos passam ao conteúdo novo. */
	apresentacao_commit(s);

	/* As subsuperfícies filhas aplicam a posição nova junto. */
	struct sub *f;
	wl_list_for_each(f, &s->subs, link)
		sub_aplicar(f->s);
	if (s->papel == P_XDG && s->xdg != NULL)
		xsup_confirmou_commit(s->xdg);
	else if (s->papel == P_XWAYLAND)
		xwm_commit(m, s);
	else if (s->papel == P_BLOQUEIO)
		bloqueio_commit(s);
	else if (s->papel == P_CAMADA)
		camadas_commit(s);
	/* A captura: a janela (ou o cursor) mudou. */
	captura_commit(s);
	if (s == m->cursor)
		cursor_atualizar(m);
	desenho_mudou(m);
}

static const struct wl_surface_interface sup_impl = {
	.destroy = recurso_destruir,
	.attach = sup_anexar,
	.damage = sup_dano,
	.frame = sup_quadro,
	.set_opaque_region = sup_regiao_opaca,
	.set_input_region = sup_regiao,
	.commit = sup_confirmar,
	.set_buffer_transform = sup_transformar,
	.set_buffer_scale = sup_escala,
	.damage_buffer = sup_dano_buffer,
	.offset = sup_deslocar,
};

static void sub_destruir_dados(struct sub *f);

static void
sup_morreu(struct wl_resource *r)
{
	struct sup *s = sup_de(r);
	struct moldura *m = s->m;
	struct wl_resource *cb, *tmp;

	/* A janela ou o menu deixa de apontar para ela antes: assim o foco do
	 * teclado (assento_sup_morreu) não volta para a superfície que morre. */
	if (s->xdg != NULL)
		s->xdg->s = NULL;
	bloqueio_sup_morreu(s);
	camadas_sup_morreu(s);
	assento_sup_morreu(m, s);
	telas_sup_morreu(s);
	apresentacao_sup_morreu(s);
	ocioso_sup_morreu(m, s);
	if (s->xw != NULL)
		xwm_sup_morreu(m, s);
	if (s->p_buf != NULL)
		wl_list_remove(&s->p_buf_morreu.link);
	if (s->buf_gpu != NULL)
		wl_list_remove(&s->buf_gpu_morreu.link);
	wl_resource_for_each_safe(cb, tmp, &s->p_quadros)
		wl_resource_destroy(cb);
	wl_resource_for_each_safe(cb, tmp, &s->quadros)
		wl_resource_destroy(cb);
	/* As filhas ficam sem pai (e somem da tela). */
	struct sub *f, *ft;
	wl_list_for_each_safe(f, ft, &s->subs, link) {
		wl_list_remove(&f->link);
		wl_list_init(&f->link);
		f->pai = NULL;
	}
	if (s->sub != NULL) {
		s->sub->s = NULL;
		sub_destruir_dados(s->sub);
	}
	if (s->tex)
		glDeleteTextures(1, &s->tex);
	cursor_sup_morreu(s);
	wl_list_remove(&s->link);
	free(s);
	desenho_mudou(m);
}

static void
compositor_sup(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
	struct moldura *m = wl_resource_get_user_data(r);
	struct sup *s = calloc(1, sizeof(*s));
	if (s == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	s->res = wl_resource_create(c, &wl_surface_interface,
	    wl_resource_get_version(r), id);
	if (s->res == NULL) {
		free(s);
		wl_client_post_no_memory(c);
		return;
	}
	s->m = m;
	s->escala = 1;
	s->tela = -1;
	/* Quem ela é para o retrato do desenho (um ponteiro pode voltar). */
	if (++m->proxima_serie == 0)
		m->proxima_serie = 1;
	s->serie = m->proxima_serie;
	s->p_vsx = s->p_vsy = s->p_vsw = s->p_vsh = s->vsx = s->vsy = s->vsw = s->vsh = -1;
	s->p_vdw = s->p_vdh = s->vdw = s->vdh = -1;
	wl_list_init(&s->p_quadros);
	wl_list_init(&s->quadros);
	wl_list_init(&s->subs);
	wl_list_init(&s->p_buf_morreu.link);
	s->p_buf_morreu.notify = buf_morreu;
	wl_list_init(&s->buf_gpu_morreu.link);
	s->buf_gpu_morreu.notify = gpu_morreu;
	apresentacao_sup_nova(s);
	wl_list_insert(m->sups.prev, &s->link);
	wl_resource_set_implementation(s->res, &sup_impl, s, sup_morreu);
	xwm_sup_nova(m, s);
}

static void
compositor_regiao(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
	struct regiao *g = calloc(1, sizeof(*g));
	struct wl_resource *reg = g ? wl_resource_create(c, &wl_region_interface, 1, id) : NULL;
	(void)r;
	if (reg == NULL) {
		free(g);
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(reg, &regiao_impl, g, regiao_morreu);
}

static const struct wl_compositor_interface compositor_impl = {
	.create_surface = compositor_sup,
	.create_region = compositor_regiao,
};

static void
compositor_ligar(struct wl_client *c, void *dados, uint32_t versao, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(c, &wl_compositor_interface, versao, id);
	if (r == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(r, &compositor_impl, dados, NULL);
}

void
sup_quadros_feitos(struct moldura *m, int tela, uint32_t ms)
{
	struct sup *s;
	struct wl_resource *cb, *tmp;
	/* Sem tela ainda (um cursor, o ícone do arrasto, uma janela que vai
	 * abrir): a do ponteiro. */
	int do_ponteiro = telas_em(m, m->px, m->py);

	wl_list_for_each(s, &m->sups, link) {
		int principal = s->tela >= 0 && s->tela < m->ntelas ? s->tela : do_ponteiro;
		if (principal != tela)
			continue;	/* no ritmo da tela dela */
		wl_resource_for_each_safe(cb, tmp, &s->quadros) {
			wl_callback_send_done(cb, ms);
			wl_resource_destroy(cb);
		}
	}
}

/* --- wl_subcompositor -------------------------------------------------------
 * Simplificação: toda subsuperfície funciona como "desync" (aplica no
 * próprio commit), e a ordem entre irmãs é a de criação. */

static void
sub_aplicar(struct sup *s)
{
	if (s == NULL || s->sub == NULL)
		return;
	if (s->sub->p_pos) {
		s->sub->x = s->sub->px;
		s->sub->y = s->sub->py;
		s->sub->p_pos = false;
	}
}

static void
sub_destruir_dados(struct sub *f)
{
	if (f->s != NULL) {
		f->s->sub = NULL;
		f->s->papel = P_NENHUM;
	}
	if (f->pai != NULL)
		wl_list_remove(&f->link);
	f->pai = NULL;
	wl_list_init(&f->link);
	if (f->res == NULL)
		free(f);
}

static void
sub_morreu(struct wl_resource *r)
{
	struct sub *f = wl_resource_get_user_data(r);
	struct moldura *m = f->s ? f->s->m : NULL;
	f->res = NULL;
	if (f->s != NULL) {
		f->s->sub = NULL;
		f->s->papel = P_NENHUM;
		f->s = NULL;
	}
	if (f->pai != NULL)
		wl_list_remove(&f->link);
	free(f);
	if (m)
		desenho_mudou(m);
}

static void
sub_posicao(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y)
{
	struct sub *f = wl_resource_get_user_data(r);
	(void)c;
	f->px = x;
	f->py = y;
	f->p_pos = true;
}

static void
sub_ordem(struct wl_client *c, struct wl_resource *r, struct wl_resource *irma)
{
	(void)c; (void)r; (void)irma;
}

static void
sub_nada(struct wl_client *c, struct wl_resource *r)
{
	(void)c; (void)r;
}

static const struct wl_subsurface_interface sub_impl = {
	.destroy = recurso_destruir,
	.set_position = sub_posicao,
	.place_above = sub_ordem,
	.place_below = sub_ordem,
	.set_sync = sub_nada,
	.set_desync = sub_nada,
};

static void
subcomp_criar(struct wl_client *c, struct wl_resource *r, uint32_t id,
    struct wl_resource *rs, struct wl_resource *rp)
{
	struct sup *s = sup_de(rs), *pai = sup_de(rp);
	if (s == pai || s->papel != P_NENHUM) {
		wl_resource_post_error(r, WL_SUBCOMPOSITOR_ERROR_BAD_SURFACE,
		    "a superfície já tem papel");
		return;
	}
	struct sub *f = calloc(1, sizeof(*f));
	if (f == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	f->res = wl_resource_create(c, &wl_subsurface_interface, 1, id);
	if (f->res == NULL) {
		free(f);
		wl_client_post_no_memory(c);
		return;
	}
	f->s = s;
	f->pai = pai;
	s->papel = P_SUB;
	s->sub = f;
	wl_list_insert(pai->subs.prev, &f->link);
	wl_resource_set_implementation(f->res, &sub_impl, f, sub_morreu);
}

static const struct wl_subcompositor_interface subcomp_impl = {
	.destroy = recurso_destruir,
	.get_subsurface = subcomp_criar,
};

static void
subcomp_ligar(struct wl_client *c, void *dados, uint32_t versao, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(c, &wl_subcompositor_interface, versao, id);
	if (r == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(r, &subcomp_impl, dados, NULL);
}

/* --- xdg_positioner ------------------------------------------------------- */

static void
pos_tamanho(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h)
{
	struct posic *p = wl_resource_get_user_data(r);
	(void)c;
	p->w = w;
	p->h = h;
}

static void
pos_ancora_ret(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y,
    int32_t w, int32_t h)
{
	struct posic *p = wl_resource_get_user_data(r);
	(void)c;
	p->ax = x;
	p->ay = y;
	p->aw = w;
	p->ah = h;
}

static void
pos_ancora(struct wl_client *c, struct wl_resource *r, uint32_t a)
{
	(void)c;
	((struct posic *)wl_resource_get_user_data(r))->ancora = a;
}

static void
pos_gravidade(struct wl_client *c, struct wl_resource *r, uint32_t g)
{
	(void)c;
	((struct posic *)wl_resource_get_user_data(r))->gravidade = g;
}

static void
pos_ajuste(struct wl_client *c, struct wl_resource *r, uint32_t a)
{
	(void)c;
	((struct posic *)wl_resource_get_user_data(r))->ajuste = a;
}

static void
pos_desvio(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y)
{
	struct posic *p = wl_resource_get_user_data(r);
	(void)c;
	p->ox = x;
	p->oy = y;
}

static void
pos_reativo(struct wl_client *c, struct wl_resource *r)
{
	(void)c; (void)r;
}

static void
pos_tam_pai(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h)
{
	(void)c; (void)r; (void)w; (void)h;
}

static void
pos_config_pai(struct wl_client *c, struct wl_resource *r, uint32_t s)
{
	(void)c; (void)r; (void)s;
}

static const struct xdg_positioner_interface pos_impl = {
	.destroy = recurso_destruir,
	.set_size = pos_tamanho,
	.set_anchor_rect = pos_ancora_ret,
	.set_anchor = pos_ancora,
	.set_gravity = pos_gravidade,
	.set_constraint_adjustment = pos_ajuste,
	.set_offset = pos_desvio,
	.set_reactive = pos_reativo,
	.set_parent_size = pos_tam_pai,
	.set_parent_configure = pos_config_pai,
};

static void
pos_morreu(struct wl_resource *r)
{
	free(wl_resource_get_user_data(r));
}

/* Onde o menu fica, em relação à geometria do pai (a conta do
 * xdg_positioner), e o ajuste para caber na tela. */
static void
posicionar(struct moldura *m, struct popup *p)
{
	const struct posic *q = &p->pos;
	int x = q->ax, y = q->ay;

	switch (q->ancora) {
	case XDG_POSITIONER_ANCHOR_TOP: x += q->aw / 2; break;
	case XDG_POSITIONER_ANCHOR_BOTTOM: x += q->aw / 2; y += q->ah; break;
	case XDG_POSITIONER_ANCHOR_LEFT: y += q->ah / 2; break;
	case XDG_POSITIONER_ANCHOR_RIGHT: x += q->aw; y += q->ah / 2; break;
	case XDG_POSITIONER_ANCHOR_TOP_LEFT: break;
	case XDG_POSITIONER_ANCHOR_BOTTOM_LEFT: y += q->ah; break;
	case XDG_POSITIONER_ANCHOR_TOP_RIGHT: x += q->aw; break;
	case XDG_POSITIONER_ANCHOR_BOTTOM_RIGHT: x += q->aw; y += q->ah; break;
	default: x += q->aw / 2; y += q->ah / 2; break;
	}
	switch (q->gravidade) {
	case XDG_POSITIONER_GRAVITY_TOP: x -= q->w / 2; y -= q->h; break;
	case XDG_POSITIONER_GRAVITY_BOTTOM: x -= q->w / 2; break;
	case XDG_POSITIONER_GRAVITY_LEFT: x -= q->w; y -= q->h / 2; break;
	case XDG_POSITIONER_GRAVITY_RIGHT: y -= q->h / 2; break;
	case XDG_POSITIONER_GRAVITY_TOP_LEFT: x -= q->w; y -= q->h; break;
	case XDG_POSITIONER_GRAVITY_BOTTOM_LEFT: x -= q->w; break;
	case XDG_POSITIONER_GRAVITY_TOP_RIGHT: y -= q->h; break;
	case XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT: break;
	default: x -= q->w / 2; y -= q->h / 2; break;
	}
	x += q->ox;
	y += q->oy;

	/* Para caber na tela: escorrega (slide) ou vira (flip) para o outro
	 * lado da âncora. */
	int ox = 0, oy = 0;
	if (p->pai != NULL) {
		xsup_origem(p->pai, &ox, &oy);
	} else if (p->camada != NULL) {
		/* O pai é uma camada: o canto dela. */
		ox = p->camada->x;
		oy = p->camada->y;
	}
	int sx = ox + x, sy = oy + y;
	/* A tela do menu: a da âncora (um menu não fica entre dois monitores). */
	int tx, ty, tw, th;
	telas_area(m, telas_em(m, ox + q->ax + q->aw / 2.0, oy + q->ay + q->ah / 2.0), false,
	    &tx, &ty, &tw, &th);
	if (sy + q->h > ty + th && (q->ajuste & XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y) &&
	    oy + q->ay - q->h >= ty)
		sy = oy + q->ay - q->h;
	if (sx + q->w > tx + tw && (q->ajuste & XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_X) &&
	    ox + q->ax - q->w >= tx)
		sx = ox + q->ax - q->w;
	if (q->ajuste & XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X) {
		if (sx + q->w > tx + tw)
			sx = tx + tw - q->w;
		if (sx < tx)
			sx = tx;
	}
	if (q->ajuste & XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y) {
		if (sy + q->h > ty + th)
			sy = ty + th - q->h;
		if (sy < ty)
			sy = ty;
	}
	p->x = sx - ox;
	p->y = sy - oy;
	p->w = q->w;
	p->h = q->h;
}

/* A origem da geometria de um xdg_surface na tela. */
void
xsup_origem(struct xsup *x, int *ox, int *oy)
{
	if (x->j != NULL) {
		*ox = x->j->x;
		*oy = x->j->y;
	} else if (x->p != NULL && x->p->pai != NULL) {
		xsup_origem(x->p->pai, ox, oy);
		*ox += x->p->x;
		*oy += x->p->y;
	} else if (x->p != NULL && x->p->camada != NULL) {
		/* O menu de uma camada: em relação ao canto dela. */
		*ox = x->p->camada->x + x->p->x;
		*oy = x->p->camada->y + x->p->y;
	} else {
		*ox = *oy = 0;
	}
}

/* --- xdg_toplevel --------------------------------------------------------- */

static void
mandar_configure(struct xsup *x)
{
	x->serial = wl_display_next_serial(wl_client_get_display(wl_resource_get_client(x->res)));
	xdg_surface_send_configure(x->res, x->serial);
	x->configurou = true;
}

void
janela_configurar(struct janela *j)
{
	struct wl_array estados;
	uint32_t *e;

	if (j->xw != NULL) {
		xwm_configurar(j);
		return;
	}
	if (j->res == NULL || j->xs == NULL)
		return;
	wl_array_init(&estados);
	if (j->max && (e = wl_array_add(&estados, sizeof(*e))))
		*e = XDG_TOPLEVEL_STATE_MAXIMIZED;
	if (j->cheia && (e = wl_array_add(&estados, sizeof(*e))))
		*e = XDG_TOPLEVEL_STATE_FULLSCREEN;
	if (j->redimensionando && (e = wl_array_add(&estados, sizeof(*e))))
		*e = XDG_TOPLEVEL_STATE_RESIZING;
	if (j->m->ativa == j && (e = wl_array_add(&estados, sizeof(*e))))
		*e = XDG_TOPLEVEL_STATE_ACTIVATED;
	if (j->max && wl_resource_get_version(j->res) >= 2) {
		static const uint32_t lados[] = { XDG_TOPLEVEL_STATE_TILED_LEFT,
		    XDG_TOPLEVEL_STATE_TILED_RIGHT, XDG_TOPLEVEL_STATE_TILED_TOP,
		    XDG_TOPLEVEL_STATE_TILED_BOTTOM };
		for (int i = 0; i < 4; i++)
			if ((e = wl_array_add(&estados, sizeof(*e))))
				*e = lados[i];
	}
	xdg_toplevel_send_configure(j->res, j->w, j->h, &estados);
	wl_array_release(&estados);
	mandar_configure(j->xs);
}

static struct janela *
janela_de(struct wl_resource *r)
{
	return wl_resource_get_user_data(r);
}

static void
top_pai(struct wl_client *c, struct wl_resource *r, struct wl_resource *pai)
{
	(void)c;
	janela_de(r)->pai = pai ? janela_de(pai) : NULL;
}

static void
top_titulo(struct wl_client *c, struct wl_resource *r, const char *t)
{
	struct janela *j = janela_de(r);
	(void)c;
	if (strcmp(j->titulo, t) == 0)
		return;
	snprintf(j->titulo, sizeof(j->titulo), "%s", t);
	j->barra_suja = true;
	if (j->pilha != NULL)
		for (int i = 0; i < j->pilha->n; i++)
			j->pilha->j[i]->barra_suja = true;
	j->m->painel_sujo = true;
	captura_janela_mudou(j);
	desenho_mudou(j->m);
}

static void
top_app(struct wl_client *c, struct wl_resource *r, const char *a)
{
	struct janela *j = janela_de(r);
	(void)c;
	if (strcmp(j->app, a) == 0)
		return;
	snprintf(j->app, sizeof(j->app), "%s", a);
	janelas_tinta_de(j->m, j);
	captura_janela_mudou(j);
}

static void
top_menu(struct wl_client *c, struct wl_resource *r, struct wl_resource *s,
    uint32_t serial, int32_t x, int32_t y)
{
	(void)c; (void)r; (void)s; (void)serial; (void)x; (void)y;
}

static void
top_mover(struct wl_client *c, struct wl_resource *r, struct wl_resource *s,
    uint32_t serial)
{
	(void)c; (void)s; (void)serial;
	janelas_mover_inicio(janela_de(r)->m, janela_de(r));
}

static void
top_redim(struct wl_client *c, struct wl_resource *r, struct wl_resource *s,
    uint32_t serial, uint32_t bordas)
{
	(void)c; (void)s; (void)serial;
	janelas_redim_inicio(janela_de(r)->m, janela_de(r), bordas);
}

static void
top_max_tam(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h)
{
	(void)c;
	janela_de(r)->max_w = w;
	janela_de(r)->max_h = h;
}

static void
top_min_tam(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h)
{
	(void)c;
	janela_de(r)->min_w = w;
	janela_de(r)->min_h = h;
}

static void
top_maximizar(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	janelas_maximizar(janela_de(r)->m, janela_de(r), true);
}

static void
top_desmaximizar(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	janelas_maximizar(janela_de(r)->m, janela_de(r), false);
}

static void
top_cheia(struct wl_client *c, struct wl_resource *r, struct wl_resource *saida)
{
	(void)c; (void)saida;
	janelas_tela_cheia(janela_de(r)->m, janela_de(r), true);
}

static void
top_descheia(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	janelas_tela_cheia(janela_de(r)->m, janela_de(r), false);
}

static void
top_minimizar(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	janelas_minimizar(janela_de(r)->m, janela_de(r));
}

static const struct xdg_toplevel_interface top_impl = {
	.destroy = recurso_destruir,
	.set_parent = top_pai,
	.set_title = top_titulo,
	.set_app_id = top_app,
	.show_window_menu = top_menu,
	.move = top_mover,
	.resize = top_redim,
	.set_max_size = top_max_tam,
	.set_min_size = top_min_tam,
	.set_maximized = top_maximizar,
	.unset_maximized = top_desmaximizar,
	.set_fullscreen = top_cheia,
	.unset_fullscreen = top_descheia,
	.set_minimized = top_minimizar,
};

void
janela_remover(struct janela *j)
{
	struct moldura *m = j->m;
	struct janela *o;

	if (j->mapeada)
		janelas_saiu(m, j);
	if (j->deco != NULL)
		wl_resource_set_user_data(j->deco, NULL);
	wl_list_for_each(o, &m->janelas, link)
		if (o->pai == j)
			o->pai = NULL;
	if (j->barra_tex)
		glDeleteTextures(1, &j->barra_tex);
	wl_list_remove(&j->link);
	if (j->xs != NULL)
		j->xs->j = NULL;
	if (j->xw != NULL)
		j->xw->j = NULL;
	if (m->ativa == j)
		m->ativa = NULL;
	if (m->anterior == j)
		m->anterior = NULL;
	if (m->antes_bloqueio == j)
		m->antes_bloqueio = NULL;
	free(j);
	desenho_mudou(m);
}

static void
top_morreu(struct wl_resource *r)
{
	struct janela *j = janela_de(r);
	j->res = NULL;
	janela_remover(j);
}

struct janela *
janela_nova(struct moldura *m)
{
	struct janela *j = calloc(1, sizeof(*j));
	if (j == NULL)
		return NULL;
	j->m = m;
	j->id = ++m->proximo_id;
	j->tinta = 1.0f;
	j->barra_suja = true;
	wl_list_insert(m->janelas.prev, &j->link);
	return j;
}

/* --- xdg_popup ------------------------------------------------------------ */

static void
popup_grab(struct wl_client *c, struct wl_resource *r, struct wl_resource *seat,
    uint32_t serial)
{
	struct popup *p = wl_resource_get_user_data(r);
	(void)c; (void)seat; (void)serial;
	p->grab = true;
}

static void
popup_configurar(struct popup *p)
{
	xdg_popup_send_configure(p->res, p->x, p->y, p->w, p->h);
	mandar_configure(p->xs);
}

static void
popup_reposicionar(struct wl_client *c, struct wl_resource *r,
    struct wl_resource *rpos, uint32_t token)
{
	struct popup *p = wl_resource_get_user_data(r);
	(void)c;
	p->pos = *(struct posic *)wl_resource_get_user_data(rpos);
	posicionar(p->xs->s->m, p);
	xdg_popup_send_repositioned(r, token);
	popup_configurar(p);
}

void
popup_novo_pai(struct popup *p)
{
	if (p->xs != NULL && p->xs->s != NULL)
		posicionar(p->xs->s->m, p);
}

static const struct xdg_popup_interface popup_impl = {
	.destroy = recurso_destruir,
	.grab = popup_grab,
	.reposition = popup_reposicionar,
};

static void
popup_morreu(struct wl_resource *r)
{
	struct popup *p = wl_resource_get_user_data(r);
	struct moldura *m = NULL;
	if (p->xs != NULL) {
		if (p->xs->s != NULL)
			m = p->xs->s->m;
		p->xs->p = NULL;
	}
	/* Os menus filhos deste perdem o pai. */
	if (m != NULL) {
		struct popup *o;
		wl_list_for_each(o, &m->popups, link)
			if (o->pai == p->xs)
				o->pai = NULL;
	}
	wl_list_remove(&p->link);
	free(p);
	if (m != NULL) {
		/* O foco do teclado volta para o menu de baixo ou a janela. */
		assento_teclado_foco(m, NULL);
		desenho_mudou(m);
	}
}

void
popup_fechar_todos(struct moldura *m)
{
	struct popup *p;
	wl_list_for_each_reverse(p, &m->popups, link)
		if (p->res != NULL)
			xdg_popup_send_popup_done(p->res);
}

struct sup *
sup_raiz(struct sup *s)
{
	for (int i = 0; s != NULL && s->papel == P_SUB && s->sub != NULL && i < 32; i++)
		s = s->sub->pai;
	return s;
}

struct popup *
popup_raiz(struct popup *p)
{
	for (int i = 0; p != NULL && p->pai != NULL && p->pai->p != NULL && i < 16; i++)
		p = p->pai->p;
	return p;
}

bool
popup_e_da_cadeia(struct moldura *m, struct sup *s)
{
	struct popup *p;
	s = sup_raiz(s);
	if (s == NULL || s->xdg == NULL)
		return false;
	wl_list_for_each(p, &m->popups, link)
		if (p->xs == s->xdg)
			return true;
	return false;
}

/* --- xdg_surface ---------------------------------------------------------- */

static struct xsup *
xsup_de(struct wl_resource *r)
{
	return wl_resource_get_user_data(r);
}

static void
xsup_top(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
	struct xsup *x = xsup_de(r);
	struct moldura *m = x->s->m;
	struct janela *j = janela_nova(m);
	if (j == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	j->res = wl_resource_create(c, &xdg_toplevel_interface, wl_resource_get_version(r), id);
	if (j->res == NULL) {
		janela_remover(j);
		wl_client_post_no_memory(c);
		return;
	}
	j->xs = x;
	x->j = j;
	wl_resource_set_implementation(j->res, &top_impl, j, top_morreu);
}

static void
xsup_popup(struct wl_client *c, struct wl_resource *r, uint32_t id,
    struct wl_resource *rpai, struct wl_resource *rpos)
{
	struct xsup *x = xsup_de(r);
	struct moldura *m = x->s->m;
	struct popup *p = calloc(1, sizeof(*p));
	if (p == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	p->res = wl_resource_create(c, &xdg_popup_interface, wl_resource_get_version(r), id);
	if (p->res == NULL) {
		free(p);
		wl_client_post_no_memory(c);
		return;
	}
	p->xs = x;
	p->pai = rpai ? xsup_de(rpai) : NULL;
	p->pos = *(struct posic *)wl_resource_get_user_data(rpos);
	x->p = p;
	wl_list_insert(m->popups.prev, &p->link);
	wl_resource_set_implementation(p->res, &popup_impl, p, popup_morreu);
	posicionar(m, p);
}

static void
xsup_geometria(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y,
    int32_t w, int32_t h)
{
	struct xsup *s = xsup_de(r);
	(void)c;
	s->pgx = x;
	s->pgy = y;
	s->pgw = w;
	s->pgh = h;
	s->p_geo = true;
}

static void
xsup_ack(struct wl_client *c, struct wl_resource *r, uint32_t serial)
{
	struct xsup *x = xsup_de(r);
	(void)c;
	(void)serial;
	x->confirmou = true;
}

static void
xsup_confirmou_commit(struct xsup *x)
{
	struct moldura *m = x->s->m;

	if (x->p_geo) {
		x->gx = x->pgx;
		x->gy = x->pgy;
		x->gw = x->pgw;
		x->gh = x->pgh;
		x->tem_geo = x->gw > 0 && x->gh > 0;
		x->p_geo = false;
	}
	if (!x->tem_geo) {
		x->gx = x->gy = 0;
		x->gw = x->s->w;
		x->gh = x->s->h;
	}
	/* O primeiro commit (sem buffer) pede o primeiro configure. */
	if (!x->configurou) {
		if (x->j != NULL)
			janela_configurar(x->j);
		else if (x->p != NULL)
			popup_configurar(x->p);
		return;
	}
	if (x->j != NULL) {
		struct janela *j = x->j;
		if (x->s->tem_buffer && !j->mapeada) {
			j->mapeada = true;
			janelas_mapeou(m, j);
		} else if (!x->s->tem_buffer && j->mapeada) {
			j->mapeada = false;
			janelas_saiu(m, j);
		}
	} else if (x->p != NULL) {
		struct popup *p = x->p;
		if (x->s->tem_buffer && !p->mapeado) {
			p->mapeado = true;
			if (p->grab)
				assento_teclado_foco(m, x->s);
		} else if (!x->s->tem_buffer) {
			p->mapeado = false;
		}
	}
}

static const struct xdg_surface_interface xsup_impl = {
	.destroy = recurso_destruir,
	.get_toplevel = xsup_top,
	.get_popup = xsup_popup,
	.set_window_geometry = xsup_geometria,
	.ack_configure = xsup_ack,
};

static void
xsup_morreu(struct wl_resource *r)
{
	struct xsup *x = xsup_de(r);
	if (x->s != NULL) {
		x->s->xdg = NULL;
		x->s->papel = P_NENHUM;
	}
	if (x->j != NULL)
		x->j->xs = NULL;
	if (x->p != NULL)
		x->p->xs = NULL;
	free(x);
}

/* --- xdg_wm_base ---------------------------------------------------------- */

static void
wm_posicionador(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
	struct posic *p = calloc(1, sizeof(*p));
	struct wl_resource *pr;
	if (p == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	pr = wl_resource_create(c, &xdg_positioner_interface, wl_resource_get_version(r), id);
	if (pr == NULL) {
		free(p);
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(pr, &pos_impl, p, pos_morreu);
}

static void
wm_xsup(struct wl_client *c, struct wl_resource *r, uint32_t id,
    struct wl_resource *rs)
{
	struct sup *s = sup_de(rs);
	if (s->papel != P_NENHUM) {
		wl_resource_post_error(r, XDG_WM_BASE_ERROR_ROLE, "a superfície já tem papel");
		return;
	}
	struct xsup *x = calloc(1, sizeof(*x));
	if (x == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	x->res = wl_resource_create(c, &xdg_surface_interface, wl_resource_get_version(r), id);
	if (x->res == NULL) {
		free(x);
		wl_client_post_no_memory(c);
		return;
	}
	x->s = s;
	s->papel = P_XDG;
	s->xdg = x;
	wl_resource_set_implementation(x->res, &xsup_impl, x, xsup_morreu);
}

static void
wm_pong(struct wl_client *c, struct wl_resource *r, uint32_t serial)
{
	(void)c; (void)r; (void)serial;
}

static const struct xdg_wm_base_interface wm_impl = {
	.destroy = recurso_destruir,
	.create_positioner = wm_posicionador,
	.get_xdg_surface = wm_xsup,
	.pong = wm_pong,
};

static void
wm_ligar(struct wl_client *c, void *dados, uint32_t versao, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(c, &xdg_wm_base_interface, versao, id);
	if (r == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(r, &wm_impl, dados, NULL);
}

/* --- zxdg_decoration_manager_v1: a moldura é sempre nossa ---------------- */

static void
deco_modo(struct wl_client *c, struct wl_resource *r, uint32_t modo)
{
	(void)c; (void)modo;
	zxdg_toplevel_decoration_v1_send_configure(r,
	    ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
}

static void
deco_sem_modo(struct wl_client *c, struct wl_resource *r)
{
	deco_modo(c, r, 0);
}

static const struct zxdg_toplevel_decoration_v1_interface deco_impl = {
	.destroy = recurso_destruir,
	.set_mode = deco_modo,
	.unset_mode = deco_sem_modo,
};

static void
deco_morreu(struct wl_resource *r)
{
	struct janela *j = wl_resource_get_user_data(r);
	if (j != NULL) {
		j->deco = NULL;
		j->ssd = false;
		desenho_mudou(j->m);
	}
}

static void
decoman_criar(struct wl_client *c, struct wl_resource *r, uint32_t id,
    struct wl_resource *top)
{
	struct janela *j = janela_de(top);
	struct wl_resource *d = wl_resource_create(c,
	    &zxdg_toplevel_decoration_v1_interface, wl_resource_get_version(r), id);
	if (d == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(d, &deco_impl, j, deco_morreu);
	j->deco = d;
	j->ssd = true;
	j->barra_suja = true;
	zxdg_toplevel_decoration_v1_send_configure(d,
	    ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
	desenho_mudou(j->m);
}

static const struct zxdg_decoration_manager_v1_interface decoman_impl = {
	.destroy = recurso_destruir,
	.get_toplevel_decoration = decoman_criar,
};

static void
decoman_ligar(struct wl_client *c, void *dados, uint32_t versao, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(c,
	    &zxdg_decoration_manager_v1_interface, versao, id);
	if (r == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(r, &decoman_impl, dados, NULL);
}

/* --- tudo junto ----------------------------------------------------------- */

bool
protocolo_iniciar(struct moldura *m)
{
	wl_list_init(&m->ponteiros);
	wl_list_init(&m->teclados);
	wl_list_init(&m->saidas);
	wl_list_init(&m->disp_dados);
	wl_list_init(&m->sups);
	wl_list_init(&m->janelas);
	wl_list_init(&m->popups);
	wl_list_init(&m->xjans);
	if (wl_display_init_shm(m->d) != 0)
		return false;
	/* Os programas da caixa não veem os protocolos sensíveis. */
	permissoes_iniciar(m);
	return wl_global_create(m->d, &wl_compositor_interface, 4, m, compositor_ligar) &&
	    wl_global_create(m->d, &wl_subcompositor_interface, 1, m, subcomp_ligar) &&
	    telas_iniciar(m) &&
	    apresentacao_iniciar(m) &&
	    ocioso_iniciar(m) &&
	    bloqueio_iniciar(m) &&
	    camadas_iniciar(m) &&
	    captura_iniciar(m) &&
	    formas_iniciar(m) &&
	    wl_global_create(m->d, &xdg_wm_base_interface, 3, m, wm_ligar) &&
	    wl_global_create(m->d, &zxdg_decoration_manager_v1_interface, 1, m,
	        decoman_ligar);
}
