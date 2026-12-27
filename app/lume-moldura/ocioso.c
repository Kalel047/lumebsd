/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * A ociosidade do lume-moldura: um relógio só (monotônico) desde a última
 * atividade da pessoa (uma tecla, o mouse, a rolagem, um toque: o que a
 * libinput entrega em assento.c).
 *
 *   - Apagar a tela: depois de "apagar = N" minutos (~/.config/lume/moldura;
 *     10 se não disser, 0 nunca) sem atividade e sem inibidor, com o DRM,
 *     os monitores desligam pela propriedade DPMS do conector. Apagada, a
 *     moldura não desenha nem pede troca de página. A primeira atividade
 *     liga e redesenha a tela inteira. Sem tela, só conta o tempo.
 *   - ext_idle_notifier_v1: o cliente pede um aviso (idled) depois de tantos
 *     milissegundos sem atividade, e outro (resumed) quando ela volta. As
 *     comuns respeitam os inibidores; as de entrada (a versão 2) não.
 *   - zwp_idle_inhibit_manager_v1: um inibidor vale enquanto a superfície
 *     dele estiver visível (mapeada, numa janela que aparece numa tela);
 *     as subsuperfícies e os menus seguem a janela.
 *
 * Um temporizador só, para o próximo vencimento (de uma notificação ou de
 * apagar). Quando o último inibidor deixa de valer, a contagem das
 * notificações comuns e do apagar recomeça dali (um vídeo que acabou não
 * apaga a tela no mesmo instante).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <xf86drm.h>
#include <xf86drmMode.h>

#include "moldura.h"
#include "ext-idle-notify-v1-protocol.h"
#include "idle-inhibit-unstable-v1-protocol.h"

struct notificacao {
	struct wl_resource *res;
	struct moldura *m;
	uint32_t espera;		/* ms sem atividade */
	bool entrada;			/* get_input_idle_notification: sem inibidores */
	bool ociosa;			/* já mandou idled (espera o resumed) */
	int64_t criada;			/* ms */
	struct wl_list link;		/* moldura.notificacoes */
};

struct inibidor {
	struct wl_resource *res;
	struct moldura *m;
	struct sup *s;			/* NULL: a superfície morreu */
	struct wl_list link;		/* moldura.inibidores */
};

int64_t
ocioso_agora(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int64_t
maior(int64_t a, int64_t b)
{
	return a > b ? a : b;
}

/* --- apagar e acender os monitores (DPMS) ----------------------------------- */

static uint32_t
prop_dpms(int fd, uint32_t conector)
{
	drmModeObjectProperties *p = drmModeObjectGetProperties(fd, conector,
	    DRM_MODE_OBJECT_CONNECTOR);
	uint32_t id = 0;
	if (p == NULL)
		return 0;
	for (uint32_t i = 0; i < p->count_props && id == 0; i++) {
		drmModePropertyRes *q = drmModeGetProperty(fd, p->props[i]);
		if (q != NULL && strcmp(q->name, "DPMS") == 0)
			id = q->prop_id;
		drmModeFreeProperty(q);
	}
	drmModeFreeObjectProperties(p);
	return id;
}

/* Liga ou desliga todos os monitores; falso se nenhum aceitou. */
static bool
dpms(struct moldura *m, uint64_t modo)
{
	bool algum = false;
	for (int i = 0; i < m->tela.ntelas; i++) {
		const saida_tela *t = &m->tela.telas[i];
		if (t->placa < 0)
			continue;
		int fd = m->tela.placas[t->placa].fd;
		uint32_t c = t->conector, id = prop_dpms(fd, c);
		if (id != 0 && drmModeConnectorSetProperty(fd, c, id, modo) == 0)
			algum = true;
	}
	return algum;
}

static void
apagar(struct moldura *m)
{
	if (!dpms(m, DRM_MODE_DPMS_OFF)) {
		fprintf(stderr, "lume-moldura: os monitores não desligam (sem a propriedade DPMS)\n");
		m->sem_dpms = true;
		return;
	}
	m->apagada = true;
	cursor_apagar(m);
	if (getenv("LUME_MOLDURA_DEPURAR"))
		fprintf(stderr, "lume-moldura: tela apagada por ociosidade\n");
}

static void
acender(struct moldura *m)
{
	m->apagada = false;
	if (m->drm && m->vt_ativa) {
		/* O modo de novo no próximo quadro (liga o CRTC, se o driver o
		 * desligou junto), e a tela inteira; o cursor do plano, a
		 * imagem e a posição de novo depois dele. */
		motor_saida_religar(&m->tela);
		cursor_religar(m);
		/* Bloqueada, o que ficou na tela quando apagou pode ser de antes
		 * do bloqueio (o bloqueio veio com ela apagada): os monitores só
		 * ligam depois do primeiro quadro novo. */
		if (m->bloqueada)
			m->acender_depois = true;
		else
			dpms(m, DRM_MODE_DPMS_ON);
	}
	desenho_tela_mudou(m);
}

void
ocioso_quadro_feito(struct moldura *m)
{
	if (!m->acender_depois)
		return;
	m->acender_depois = false;
	dpms(m, DRM_MODE_DPMS_ON);
}

/* --- quem está visível ------------------------------------------------------ */

static bool
numa_tela(const struct moldura *m, int x, int y, int w, int h)
{
	for (int i = 0; i < m->ntelas; i++) {
		const struct tela *t = &m->telas[i];
		if (x < t->lx + t->lw && x + w > t->lx && y < t->ly + t->lh && y + h > t->ly)
			return true;
	}
	return false;
}

static bool
sup_visivel(struct moldura *m, struct sup *s)
{
	struct janela *j = NULL;

	if (s == NULL || !s->tem_buffer)
		return false;
	/* Uma subsuperfície segue a superfície de cima. */
	for (int i = 0; s->papel == P_SUB && i < 32; i++) {
		if (s->sub == NULL || (s = s->sub->pai) == NULL || !s->tem_buffer)
			return false;
	}
	/* Com a tela bloqueada, só as superfícies de bloqueio aparecem (um
	 * vídeo parado atrás dela não segura a tela acesa). */
	if (m->bloqueada)
		return s->papel == P_BLOQUEIO && bloqueio_aceita(m, s);
	if (s->papel == P_CAMADA)
		return camada_visivel(s->camada);
	if (s->papel == P_XDG && s->xdg != NULL) {
		/* Um menu segue a janela (ou a camada) dele, pela cadeia de menus. */
		struct xsup *x = s->xdg;
		for (int i = 0; x != NULL && x->p != NULL && i < 16; i++) {
			if (!x->p->mapeado)
				return false;
			if (x->p->pai == NULL && x->p->camada != NULL)
				return camadas_popup(x->p) >= 0;
			x = x->p->pai;
		}
		if (x == NULL || x->j == NULL)
			return false;
		j = x->j;
	} else if (s->papel == P_XWAYLAND && s->xw != NULL) {
		if (s->xw->solta)
			return s->xw->mapeada_x && numa_tela(m, s->xw->x, s->xw->y, s->xw->w, s->xw->h);
		j = s->xw->j;
	}
	if (j == NULL || !janelas_visivel(j))
		return false;
	return numa_tela(m, j->x, j->y, janelas_largura(j), janelas_altura(j));
}

static bool
inibido(struct moldura *m)
{
	const struct inibidor *i;
	wl_list_for_each(i, &m->inibidores, link)
		if (sup_visivel(m, i->s))
			return true;
	return false;
}

/* --- o relógio ---------------------------------------------------------------- */

/* Manda os idled vencidos, apaga se for a hora, e programa o temporizador
 * para o próximo vencimento. */
static void
avaliar(struct moldura *m)
{
	int64_t agora = ocioso_agora(), proximo = INT64_MAX;
	/* Para as notificações comuns e o apagar: a contagem recomeça quando
	 * o último inibidor deixa de valer. */
	int64_t desde = maior(m->atividade, m->fim_inibicao);
	struct notificacao *n;

	wl_list_for_each(n, &m->notificacoes, link) {
		if (n->ociosa || (!n->entrada && m->inibido))
			continue;
		int64_t vence = maior(n->criada, n->entrada ? m->atividade : desde) + n->espera;
		if (agora >= vence) {
			ext_idle_notification_v1_send_idled(n->res);
			n->ociosa = true;
		} else if (vence < proximo) {
			proximo = vence;
		}
	}
	if (m->drm && m->vt_ativa && m->apagar > 0 && !m->apagada && !m->inibido && !m->sem_dpms) {
		int64_t vence = desde + (int64_t)m->apagar * 60000;
		if (agora < vence) {
			if (vence < proximo)
				proximo = vence;
		} else if (desenho_esperando(m)) {
			/* Uma troca pendente: apaga logo depois dela. */
			if (agora + 20 < proximo)
				proximo = agora + 20;
		} else {
			apagar(m);
		}
	}
	if (proximo == INT64_MAX) {
		wl_event_source_timer_update(m->t_ocioso, 0);
	} else {
		int64_t falta = proximo - agora;
		if (falta > 0x7fffffff)
			falta = 0x7fffffff;
		wl_event_source_timer_update(m->t_ocioso, falta < 1 ? 1 : (int)falta);
	}
}

static int
venceu(void *dados)
{
	avaliar(dados);
	return 0;
}

void
ocioso_atividade(struct moldura *m)
{
	struct notificacao *n;
	bool mudou = false;

	m->atividade = ocioso_agora();
	if (m->apagada) {
		acender(m);
		mudou = true;
	}
	wl_list_for_each(n, &m->notificacoes, link)
		if (n->ociosa) {
			ext_idle_notification_v1_send_resumed(n->res);
			n->ociosa = false;
			mudou = true;
		}
	/* Sem nada para desfazer, o temporizador que já está programado
	 * vence antes da hora, e avaliar() conta de novo a partir daqui. */
	if (mudou)
		avaliar(m);
}

void
ocioso_simular(struct moldura *m, int s)
{
	struct notificacao *n;
	if (s <= 0) {
		ocioso_atividade(m);
		return;
	}
	int64_t antes = ocioso_agora() - (int64_t)s * 1000;
	m->atividade = antes;
	if (m->fim_inibicao > antes)
		m->fim_inibicao = antes;
	wl_list_for_each(n, &m->notificacoes, link)
		if (n->criada > antes)
			n->criada = antes;
	avaliar(m);
}

void
ocioso_revisar(struct moldura *m)
{
	bool agora = inibido(m);
	if (agora == m->inibido)
		return;
	m->inibido = agora;
	if (!agora)
		m->fim_inibicao = ocioso_agora();
	avaliar(m);
}

void
ocioso_vt(struct moldura *m, bool voltou)
{
	if (voltou) {
		/* A volta conta como atividade (e liga a tela, se apagada). */
		ocioso_atividade(m);
		avaliar(m);
	} else if (m->apagada || m->acender_depois) {
		/* O outro terminal precisa da tela ligada. */
		dpms(m, DRM_MODE_DPMS_ON);
		m->apagada = false;
		m->acender_depois = false;
	}
}

void
ocioso_sup_morreu(struct moldura *m, struct sup *s)
{
	struct inibidor *i;
	bool tinha = false;
	wl_list_for_each(i, &m->inibidores, link)
		if (i->s == s) {
			i->s = NULL;
			tinha = true;
		}
	if (tinha)
		ocioso_revisar(m);
}

/* --- ext_idle_notifier_v1 ----------------------------------------------------- */

static void
recurso_destruir(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	wl_resource_destroy(r);
}

static const struct ext_idle_notification_v1_interface notif_impl = {
	.destroy = recurso_destruir,
};

static void
notif_morreu(struct wl_resource *r)
{
	struct notificacao *n = wl_resource_get_user_data(r);
	wl_list_remove(&n->link);
	free(n);
}

static void
notif_criar(struct wl_client *c, struct wl_resource *r, uint32_t id, uint32_t espera,
    bool entrada)
{
	struct moldura *m = wl_resource_get_user_data(r);
	struct notificacao *n = calloc(1, sizeof(*n));
	if (n == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	n->res = wl_resource_create(c, &ext_idle_notification_v1_interface,
	    wl_resource_get_version(r), id);
	if (n->res == NULL) {
		free(n);
		wl_client_post_no_memory(c);
		return;
	}
	n->m = m;
	n->espera = espera;
	n->entrada = entrada;
	n->criada = ocioso_agora();
	wl_resource_set_implementation(n->res, &notif_impl, n, notif_morreu);
	wl_list_insert(m->notificacoes.prev, &n->link);
	avaliar(m);
}

static void
notificador_comum(struct wl_client *c, struct wl_resource *r, uint32_t id, uint32_t espera,
    struct wl_resource *seat)
{
	(void)seat;	/* um assento só */
	notif_criar(c, r, id, espera, false);
}

static void
notificador_entrada(struct wl_client *c, struct wl_resource *r, uint32_t id, uint32_t espera,
    struct wl_resource *seat)
{
	(void)seat;
	notif_criar(c, r, id, espera, true);
}

static const struct ext_idle_notifier_v1_interface notificador_impl = {
	.destroy = recurso_destruir,
	.get_idle_notification = notificador_comum,
	.get_input_idle_notification = notificador_entrada,
};

static void
notificador_ligar(struct wl_client *c, void *dados, uint32_t versao, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(c, &ext_idle_notifier_v1_interface, (int)versao, id);
	if (r == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(r, &notificador_impl, dados, NULL);
}

/* --- zwp_idle_inhibit_manager_v1 ---------------------------------------------- */

static const struct zwp_idle_inhibitor_v1_interface inibidor_impl = {
	.destroy = recurso_destruir,
};

static void
inibidor_morreu(struct wl_resource *r)
{
	struct inibidor *i = wl_resource_get_user_data(r);
	struct moldura *m = i->m;
	wl_list_remove(&i->link);
	free(i);
	ocioso_revisar(m);
}

static void
inibidor_criar(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *rs)
{
	struct moldura *m = wl_resource_get_user_data(r);
	struct inibidor *i = calloc(1, sizeof(*i));
	if (i == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	i->res = wl_resource_create(c, &zwp_idle_inhibitor_v1_interface,
	    wl_resource_get_version(r), id);
	if (i->res == NULL) {
		free(i);
		wl_client_post_no_memory(c);
		return;
	}
	i->m = m;
	i->s = sup_de(rs);
	wl_resource_set_implementation(i->res, &inibidor_impl, i, inibidor_morreu);
	wl_list_insert(m->inibidores.prev, &i->link);
	ocioso_revisar(m);
}

static const struct zwp_idle_inhibit_manager_v1_interface inibidores_impl = {
	.destroy = recurso_destruir,
	.create_inhibitor = inibidor_criar,
};

static void
inibidores_ligar(struct wl_client *c, void *dados, uint32_t versao, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(c, &zwp_idle_inhibit_manager_v1_interface,
	    (int)versao, id);
	if (r == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(r, &inibidores_impl, dados, NULL);
}

bool
ocioso_iniciar(struct moldura *m)
{
	wl_list_init(&m->notificacoes);
	wl_list_init(&m->inibidores);
	m->atividade = ocioso_agora();
	m->fim_inibicao = 0;
	m->t_ocioso = wl_event_loop_add_timer(m->laco, venceu, m);
	if (m->t_ocioso == NULL)
		return false;
	avaliar(m);
	return wl_global_create(m->d, &ext_idle_notifier_v1_interface, 2, m, notificador_ligar) &&
	    wl_global_create(m->d, &zwp_idle_inhibit_manager_v1_interface, 1, m, inibidores_ligar);
}
