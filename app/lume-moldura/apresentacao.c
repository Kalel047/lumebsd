/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * O horário dos quadros do lume-moldura (wp_presentation, do
 * presentation-time): o cliente pede, junto com um commit, para saber
 * quando aquele conteúdo chegou à tela. Serve aos tocadores de vídeo
 * (o áudio e a imagem juntos) e a quem quer prever o próximo vblank.
 *
 * O caminho de um pedido (struct apres):
 *   1. feedback: fica no estado pendente da superfície (sup.p_apres);
 *   2. commit: passa ao conteúdo atual (sup.apres); os do conteúdo
 *      anterior, que não chegou a nenhum quadro, recebem discarded;
 *   3. um quadro da tela principal da superfície (a do enter: a com a
 *      maior parte dela) a desenha: o pedido vai para a lista dos que
 *      esperam a troca de página daquela tela (moldura.apres_voo);
 *   4. com o DRM, quando a troca daquela tela termina (o evento de flip do
 *      lume-motor): sync_output e presented com o horário do vblank dela,
 *      o refresh e a sequência (e zero_copy, se o quadro foi direto: o
 *      buffer do programa no plano, direto.c); sem tela (--sem-tela, os testes), na hora
 *      em que o quadro foi feito, pelo relógio monotônico.
 *
 * Uma superfície que não aparece (minimizada, outra aba da pilha, fora das
 * telas) segura o pedido até aparecer, receber outro commit ou morrer.
 */
#include <stdlib.h>
#include <time.h>

#include "moldura.h"
#include "presentation-time-protocol.h"

struct apres {
	struct wl_resource *res;
	int tela;			/* a tela do sync_output (-1: nenhuma) */
	struct wl_list link;		/* sup.p_apres, sup.apres ou moldura.apres_voo */
};

static void
apres_morreu(struct wl_resource *r)
{
	struct apres *a = wl_resource_get_user_data(r);
	wl_list_remove(&a->link);
	free(a);
}

static void
descartar_lista(struct wl_list *l)
{
	struct apres *a, *t;
	wl_list_for_each_safe(a, t, l, link) {
		wp_presentation_feedback_send_discarded(a->res);
		wl_resource_destroy(a->res);
	}
}

/* O presented de um pedido (e antes o sync_output de cada wl_output do
 * cliente que é a tela dele). */
static void
mandar(struct moldura *m, struct apres *a, const struct timespec *t, uint32_t seq,
    uint32_t flags)
{
	struct wl_client *c = wl_resource_get_client(a->res);
	struct wl_resource *r;
	float hz = m->hz;

	if (a->tela >= 0 && a->tela < m->ntelas) {
		hz = m->telas[a->tela].hz;
		wl_resource_for_each(r, &m->saidas) {
			struct tela *o = wl_resource_get_user_data(r);
			if (o != NULL && o->indice == a->tela && wl_resource_get_client(r) == c)
				wp_presentation_feedback_send_sync_output(a->res, r);
		}
	}
	uint32_t refresh = hz > 0 ? (uint32_t)(1e9 / hz) : 0;
	uint64_t seg = (uint64_t)t->tv_sec;
	wp_presentation_feedback_send_presented(a->res, (uint32_t)(seg >> 32),
	    (uint32_t)(seg & 0xffffffff), (uint32_t)t->tv_nsec, refresh, 0, seq, flags);
	wl_resource_destroy(a->res);
}

/* Os pedidos que esperavam a troca de uma tela. */
static void
mandar_voo(struct moldura *m, int tela, const struct timespec *t, uint32_t seq, uint32_t flags)
{
	struct apres *a, *tmp;
	wl_list_for_each_safe(a, tmp, &m->apres_voo, link)
		if (a->tela == tela)
			mandar(m, a, t, seq, flags);
}

static void
descartar_voo(struct moldura *m, int tela)
{
	struct apres *a, *tmp;
	wl_list_for_each_safe(a, tmp, &m->apres_voo, link)
		if (a->tela == tela) {
			wp_presentation_feedback_send_discarded(a->res);
			wl_resource_destroy(a->res);
		}
}

void
apresentacao_sup_nova(struct sup *s)
{
	wl_list_init(&s->p_apres);
	wl_list_init(&s->apres);
	s->visto_tela = -1;
}

void
apresentacao_commit(struct sup *s)
{
	/* O conteúdo anterior não foi a nenhum quadro: não vai mais. */
	descartar_lista(&s->apres);
	wl_list_insert_list(&s->apres, &s->p_apres);
	wl_list_init(&s->p_apres);
}

void
apresentacao_sup_morreu(struct sup *s)
{
	descartar_lista(&s->p_apres);
	descartar_lista(&s->apres);
}

void
apresentacao_visto(struct moldura *m, struct sup *s, float x, float y)
{
	int i = m->tela_desenho;
	if (wl_list_empty(&s->apres) || i < 0 || i >= m->ntelas || s->w <= 0 || s->h <= 0)
		return;
	const struct tela *t = &m->telas[i];
	float x0 = x > t->lx ? x : (float)t->lx;
	float y0 = y > t->ly ? y : (float)t->ly;
	float x1 = x + s->w < t->lx + t->lw ? x + s->w : (float)(t->lx + t->lw);
	float y1 = y + s->h < t->ly + t->lh ? y + s->h : (float)(t->ly + t->lh);
	if (x1 <= x0 || y1 <= y0)
		return;	/* fora desta tela */
	/* Visto no quadro de agora (cada quadro de cada tela tem o seu
	 * número). */
	s->visto_quadro = m->quadro_n;
	s->visto_tela = i;
}

void
apresentacao_juntar(struct moldura *m, int tela)
{
	struct sup *s;
	struct apres *a, *t;

	wl_list_for_each(s, &m->sups, link) {
		if (s->visto_quadro != m->quadro_n || wl_list_empty(&s->apres))
			continue;
		/* A tela principal da superfície (a do enter: a com a maior parte
		 * dela) é que diz quando o conteúdo chegou; sem uma, esta. Numa
		 * outra tela, o pedido espera o quadro da principal. */
		int principal = s->tela >= 0 && s->tela < m->ntelas ? s->tela : tela;
		if (principal != tela)
			continue;
		wl_list_for_each_safe(a, t, &s->apres, link) {
			a->tela = tela;
			wl_list_remove(&a->link);
			wl_list_insert(m->apres_voo.prev, &a->link);
		}
	}
}

void
apresentacao_quadro(struct moldura *m, int tela, int r)
{
	if (r > 0)
		return;	/* a troca está pendente: apresentacao_virou */
	if (r < 0) {
		descartar_voo(m, tela);
		return;
	}
	/* Sem tela (ou o primeiro quadro, que liga o modo): o quadro está
	 * pronto agora, pelo relógio, sem o vblank. */
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	mandar_voo(m, tela, &t, 0, 0);
}

void
apresentacao_virou(struct moldura *m, int tela)
{
	struct timespec t;
	uint32_t flags = WP_PRESENTATION_FEEDBACK_KIND_VSYNC |
	    WP_PRESENTATION_FEEDBACK_KIND_HW_COMPLETION;

	if (wl_list_empty(&m->apres_voo) || tela < 0 || tela >= m->tela.ntelas)
		return;
	const saida_tela *st = &m->tela.telas[tela];
	/* O quadro foi direto (o buffer do programa no plano): sem cópia. */
	if (st->fora_na_tela)
		flags |= WP_PRESENTATION_FEEDBACK_KIND_ZERO_COPY;
	if (st->placa >= 0 && m->tela.placas[st->placa].relogio_mono) {
		t.tv_sec = (time_t)st->virou_seg;
		t.tv_nsec = (long)st->virou_us * 1000;
		flags |= WP_PRESENTATION_FEEDBACK_KIND_HW_CLOCK;
	} else {
		/* O horário do DRM não é o monotônico: o relógio agora. */
		clock_gettime(CLOCK_MONOTONIC, &t);
	}
	mandar_voo(m, tela, &t, st->virou_seq, flags);
}

void
apresentacao_descartar_voo(struct moldura *m)
{
	descartar_lista(&m->apres_voo);
}

void
apresentacao_tela_saiu(struct moldura *m, int tela)
{
	struct apres *a;
	descartar_voo(m, tela);
	wl_list_for_each(a, &m->apres_voo, link)
		if (a->tela > tela)
			a->tela--;
}

/* --- wp_presentation --------------------------------------------------------- */

static void
apres_destruir(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	wl_resource_destroy(r);
}

static void
apres_pedir(struct wl_client *c, struct wl_resource *r, struct wl_resource *rs, uint32_t id)
{
	struct sup *s = sup_de(rs);
	struct apres *a = calloc(1, sizeof(*a));
	if (a == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	a->res = wl_resource_create(c, &wp_presentation_feedback_interface,
	    wl_resource_get_version(r), id);
	if (a->res == NULL) {
		free(a);
		wl_client_post_no_memory(c);
		return;
	}
	a->tela = -1;
	wl_resource_set_implementation(a->res, NULL, a, apres_morreu);
	wl_list_insert(s->p_apres.prev, &a->link);
}

static const struct wp_presentation_interface apres_impl = {
	.destroy = apres_destruir,
	.feedback = apres_pedir,
};

static void
apres_ligar(struct wl_client *c, void *dados, uint32_t versao, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(c, &wp_presentation_interface, (int)versao, id);
	if (r == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(r, &apres_impl, dados, NULL);
	wp_presentation_send_clock_id(r, CLOCK_MONOTONIC);
}

bool
apresentacao_iniciar(struct moldura *m)
{
	wl_list_init(&m->apres_voo);
	m->tela_desenho = -1;
	return wl_global_create(m->d, &wp_presentation_interface, 2, m, apres_ligar) != NULL;
}
