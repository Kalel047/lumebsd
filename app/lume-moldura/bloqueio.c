/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * A tela de bloqueio do lume-moldura (ext_session_lock_manager_v1).
 *
 * A moldura não traz programa de bloqueio próprio: qualquer um que fale o
 * protocolo serve (o swaylock dos ports, por exemplo). O programa pede o
 * bloqueio (lock) e, na hora, a moldura fica "bloqueada":
 *
 *   - o quadro passa a ter só o papel do fundo e as superfícies de
 *     bloqueio, uma por tela, do tamanho dela; nada da sessão (janelas,
 *     menus, o painel, o menu de programas, as janelas soltas do X11, o
 *     ícone de arrastar) é desenhado, e o quadro não assenta sobre o
 *     anterior (a viscosidade começa de novo);
 *   - o teclado e o ponteiro saem de todos e só vão às superfícies de
 *     bloqueio; mover, redimensionar, arrastar e soltar e o menu acabam;
 *     os atalhos da moldura param, menos a troca de terminal (Ctrl+Alt+Fn);
 *   - a área de transferência e o arrastar não chegam a ninguém.
 *
 * O "locked" só vai quando um quadro sem a sessão chegou à tela (com o DRM,
 * depois da troca de página dele; sem tela, depois do quadro feito; com a
 * tela apagada ou noutro terminal, na hora: nada está à mostra, e o
 * próximo quadro que aparecer já é o bloqueado). O programa usa esse sinal
 * para deixar a máquina (suspender, por exemplo).
 *
 * Só o unlock_and_destroy destrava. Se o programa morre ou larga o
 * bloqueio sem ele, a moldura continua bloqueada e mostra, no lugar das
 * superfícies, o papel com um aviso: troque de terminal, entre e rode
 * lume-moldura --destravar (o comando "destravar" do controle, que só
 * atende o mesmo usuário). Um programa novo pode pedir o bloqueio nesse
 * estado e assume.
 */
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "moldura.h"
#include "ext-session-lock-v1-protocol.h"

enum {
	ESPERA_NADA,
	ESPERA_QUADRO,		/* o locked espera um quadro bloqueado em cada
				   tela (tela.bloq_falta), já trocado */
};

/* Um pedido de bloqueio (ext_session_lock_v1). */
struct bloqueio {
	struct wl_resource *res;
	struct moldura *m;
	bool ativo;		/* é o que segura o bloqueio (m->bloqueio) */
	bool locked;		/* já mandou locked */
};

#define MAX_CONFIG 16

/* Uma superfície de bloqueio (ext_session_lock_surface_v1). */
struct sup_bloqueio {
	struct wl_resource *res;
	struct moldura *m;
	struct sup *s;		/* NULL: a superfície morreu */
	struct bloqueio *b;	/* NULL: o pedido acabou */
	int tela;
	struct {
		uint32_t serial;
		int w, h;
	} cfg[MAX_CONFIG];	/* os configure ainda sem resposta */
	int ncfg;
	bool confirmou;		/* respondeu (ack) a algum configure */
	int aw, ah;		/* o tamanho do último configure respondido */
	bool mapeada;		/* tem buffer: aparece */
	struct wl_list link;	/* moldura.sups_bloqueio */
};

static void
recurso_destruir(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	wl_resource_destroy(r);
}

/* --- o estado bloqueado ---------------------------------------------------- */

static void
mandar_locked(struct moldura *m)
{
	struct bloqueio *b = m->bloqueio;
	m->bloqueio_espera = ESPERA_NADA;
	if (b == NULL || b->locked)
		return;
	b->locked = true;
	ext_session_lock_v1_send_locked(b->res);
	if (getenv("LUME_MOLDURA_DEPURAR"))
		fprintf(stderr, "lume-moldura: a tela está bloqueada (locked)\n");
}

/* Entra no estado bloqueado: daqui em diante nada da sessão aparece nem
 * recebe entrada. */
static void
travar(struct moldura *m)
{
	m->bloqueada = true;
	m->antes_bloqueio = m->ativa;
	popup_fechar_todos(m);
	janelas_bloquear(m);
	assento_bloquear(m);
	m->aviso_sujo = true;
	desenho_tela_mudou(m);
}

/* Sai do estado bloqueado: a janela que tinha o teclado o recebe de novo,
 * e a tela inteira é desenhada outra vez. */
static void
soltar(struct moldura *m)
{
	struct janela *j = m->antes_bloqueio;
	m->bloqueada = false;
	m->bloqueio = NULL;
	m->bloqueio_espera = ESPERA_NADA;
	m->antes_bloqueio = NULL;
	if (j != NULL && janelas_visivel(j))
		janelas_ativar(m, j);
	else
		assento_teclado_foco(m, NULL);
	/* O cursor do programa de bloqueio fica com ele. */
	m->cursor = NULL;
	m->cursor_nosso = true;
	m->cursor_escondido = false;
	m->cursor_forma = 0;
	assento_ponteiro_revisar(m);
	m->painel_sujo = true;
	desenho_tela_mudou(m);
	if (getenv("LUME_MOLDURA_DEPURAR"))
		fprintf(stderr, "lume-moldura: a tela foi destravada\n");
}

/* O pedido que segurava o bloqueio acabou sem unlock: continua bloqueada,
 * agora sem programa (o aviso no lugar das superfícies). */
static void
sem_programa(struct moldura *m)
{
	struct bloqueio *b = m->bloqueio;
	if (b != NULL)
		b->ativo = false;
	m->bloqueio = NULL;
	m->bloqueio_espera = ESPERA_NADA;
	m->aviso_sujo = true;
	assento_teclado_foco(m, NULL);
	assento_ponteiro_revisar(m);
	desenho_tela_mudou(m);
	fprintf(stderr, "lume-moldura: o programa de bloqueio parou; a tela continua bloqueada "
	    "(lume-moldura --destravar)\n");
}

bool
bloqueio_aceita(struct moldura *m, struct sup *s)
{
	if (!m->bloqueada)
		return true;
	s = sup_raiz(s);
	return s != NULL && s->papel == P_BLOQUEIO && s->bloq != NULL && s->bloq->mapeada &&
	    s->bloq->b != NULL && s->bloq->b == m->bloqueio && s->tem_buffer;
}

struct sup *
bloqueio_sup_da_tela(struct moldura *m, int t)
{
	struct sup_bloqueio *sb;
	if (!m->bloqueada || m->bloqueio == NULL || t < 0 || t >= m->ntelas)
		return NULL;
	wl_list_for_each(sb, &m->sups_bloqueio, link)
		if (sb->b == m->bloqueio && sb->tela == t && sb->mapeada && sb->s != NULL &&
		    sb->s->tem_buffer)
			return sb->s;
	return NULL;
}

struct sup *
bloqueio_foco(struct moldura *m)
{
	/* Fica onde está (um clique noutra tela muda); senão, a da tela do
	 * ponteiro, ou a primeira que houver. */
	if (m->foco_t != NULL && bloqueio_aceita(m, m->foco_t))
		return m->foco_t;
	struct sup *s = bloqueio_sup_da_tela(m, telas_em(m, m->px, m->py));
	for (int i = 0; s == NULL && i < m->ntelas; i++)
		s = bloqueio_sup_da_tela(m, i);
	return s;
}

const char *
bloqueio_estado(const struct moldura *m)
{
	if (!m->bloqueada)
		return "nenhum";
	return m->bloqueio != NULL ? "cliente" : "sem-programa";
}

/* O locked sai quando todas as telas já mostram um quadro bloqueado. */
static void
talvez_locked(struct moldura *m)
{
	if (!m->bloqueada || m->bloqueio_espera != ESPERA_QUADRO)
		return;
	for (int i = 0; i < m->ntelas; i++)
		if (m->telas[i].bloq_falta)
			return;
	mandar_locked(m);
}

void
bloqueio_quadro(struct moldura *m, int tela, int r)
{
	if (!m->bloqueada || m->bloqueio_espera != ESPERA_QUADRO || tela < 0 || tela >= m->ntelas)
		return;
	struct tela *t = &m->telas[tela];
	if (r > 0) {
		t->bloq_troca = true;	/* na tela quando a troca terminar */
		return;
	}
	/* Sem troca pendente: já está na tela (ou a troca falhou: a tela
	 * não mostra nada da sessão). */
	t->bloq_falta = t->bloq_troca = false;
	talvez_locked(m);
}

void
bloqueio_virou(struct moldura *m, int tela)
{
	if (!m->bloqueada || m->bloqueio_espera != ESPERA_QUADRO || tela < 0 || tela >= m->ntelas)
		return;
	struct tela *t = &m->telas[tela];
	if (!t->bloq_troca)
		return;	/* a troca de um quadro de antes do bloqueio */
	t->bloq_falta = t->bloq_troca = false;
	talvez_locked(m);
}

void
bloqueio_tela_saiu(struct moldura *m, int tela)
{
	struct sup_bloqueio *sb;
	/* A superfície de bloqueio da tela que saiu é descartada (não aparece
	 * mais); o bloqueio continua nas outras. */
	wl_list_for_each(sb, &m->sups_bloqueio, link)
		if (sb->tela == tela)
			sb->tela = -1;
		else if (sb->tela > tela)
			sb->tela--;
}

void
bloqueio_telas_mudaram(struct moldura *m)
{
	/* Uma tela que saiu não segura mais o locked; uma nova (ainda sem
	 * quadro) também não: ela já nasce bloqueada. */
	talvez_locked(m);
}

void
bloqueio_vt(struct moldura *m)
{
	/* Outro terminal na tela: nada da sessão está à mostra, e a volta
	 * desenha um quadro bloqueado antes de tudo. */
	if (m->bloqueada && m->bloqueio_espera != ESPERA_NADA)
		mandar_locked(m);
}

void
bloqueio_destravar(struct moldura *m)
{
	if (!m->bloqueada)
		return;
	/* O programa que ainda segura o bloqueio fica sabendo que acabou. */
	if (m->bloqueio != NULL) {
		m->bloqueio->ativo = false;
		ext_session_lock_v1_send_finished(m->bloqueio->res);
	}
	soltar(m);
}

/* --- ext_session_lock_surface_v1 ---------------------------------------------- */

static void
sb_configurar(struct sup_bloqueio *sb)
{
	struct moldura *m = sb->m;
	if (sb->tela < 0 || sb->tela >= m->ntelas)
		return;
	const struct tela *t = &m->telas[sb->tela];
	uint32_t serial = wl_display_next_serial(m->d);
	if (sb->ncfg == MAX_CONFIG) {
		memmove(&sb->cfg[0], &sb->cfg[1], sizeof(sb->cfg[0]) * (MAX_CONFIG - 1));
		sb->ncfg--;
	}
	sb->cfg[sb->ncfg].serial = serial;
	sb->cfg[sb->ncfg].w = t->lw;
	sb->cfg[sb->ncfg].h = t->lh;
	sb->ncfg++;
	ext_session_lock_surface_v1_send_configure(sb->res, serial, (uint32_t)t->lw, (uint32_t)t->lh);
}

static void
sb_ack(struct wl_client *c, struct wl_resource *r, uint32_t serial)
{
	struct sup_bloqueio *sb = wl_resource_get_user_data(r);
	(void)c;
	if (sb == NULL)
		return;
	for (int i = 0; i < sb->ncfg; i++)
		if (sb->cfg[i].serial == serial) {
			sb->confirmou = true;
			sb->aw = sb->cfg[i].w;
			sb->ah = sb->cfg[i].h;
			/* Este e os mais velhos foram consumidos. */
			memmove(&sb->cfg[0], &sb->cfg[i + 1], sizeof(sb->cfg[0]) * (size_t)(sb->ncfg - i - 1));
			sb->ncfg -= i + 1;
			return;
		}
	wl_resource_post_error(r, EXT_SESSION_LOCK_SURFACE_V1_ERROR_INVALID_SERIAL,
	    "o serial %u não é de um configure sem resposta", serial);
}

static const struct ext_session_lock_surface_v1_interface sb_impl = {
	.destroy = recurso_destruir,
	.ack_configure = sb_ack,
};

static void
sb_largar(struct sup_bloqueio *sb)
{
	struct moldura *m = sb->m;
	struct sup *s = sb->s;
	bool via = sb->mapeada;
	sb->mapeada = false;
	if (s != NULL)
		s->bloq = NULL;	/* o papel fica (não serve para outra coisa) */
	sb->s = NULL;
	if (via && m->bloqueada) {
		/* Sem ela, o papel no lugar; o teclado e o ponteiro saem dela. */
		assento_teclado_foco(m, NULL);
		assento_ponteiro_revisar(m);
		desenho_mudou(m);
	}
}

static void
sb_morreu(struct wl_resource *r)
{
	struct sup_bloqueio *sb = wl_resource_get_user_data(r);
	if (sb == NULL)
		return;
	sb_largar(sb);
	wl_list_remove(&sb->link);
	free(sb);
}

void
bloqueio_sup_morreu(struct sup *s)
{
	struct sup_bloqueio *sb = s->bloq;
	if (sb == NULL)
		return;
	/* Antes do assento: o foco não pode voltar para ela. */
	sb->mapeada = false;
	sb->s = NULL;
	s->bloq = NULL;
	desenho_mudou(sb->m);
}

void
bloqueio_commit(struct sup *s)
{
	struct sup_bloqueio *sb = s->bloq;
	struct moldura *m = s->m;
	if (sb == NULL)
		return;	/* o objeto do papel foi destruído: nada mais vale */
	if (!sb->confirmou) {
		wl_resource_post_error(sb->res, EXT_SESSION_LOCK_SURFACE_V1_ERROR_COMMIT_BEFORE_FIRST_ACK,
		    "commit antes do primeiro ack_configure");
		return;
	}
	if (!s->tem_buffer) {
		wl_resource_post_error(sb->res, EXT_SESSION_LOCK_SURFACE_V1_ERROR_NULL_BUFFER,
		    "commit sem buffer");
		return;
	}
	if (s->w != sb->aw || s->h != sb->ah) {
		wl_resource_post_error(sb->res, EXT_SESSION_LOCK_SURFACE_V1_ERROR_DIMENSIONS_MISMATCH,
		    "a superfície tem %dx%d; o configure pediu %dx%d", s->w, s->h, sb->aw, sb->ah);
		return;
	}
	if (!sb->mapeada) {
		sb->mapeada = true;
		if (m->bloqueada && sb->b != NULL && sb->b == m->bloqueio) {
			/* Apareceu: o teclado (se ninguém tem) e o ponteiro. */
			assento_teclado_foco(m, NULL);
			assento_ponteiro_revisar(m);
		}
	}
}

/* --- ext_session_lock_v1 ------------------------------------------------------- */

static void
b_superficie(struct wl_client *c, struct wl_resource *r, uint32_t id,
    struct wl_resource *rs, struct wl_resource *saida)
{
	struct bloqueio *b = wl_resource_get_user_data(r);
	struct moldura *m = b->m;
	struct sup *s = sup_de(rs);
	struct tela *t = wl_resource_get_user_data(saida);
	struct sup_bloqueio *o;

	if (s->papel != P_NENHUM) {
		wl_resource_post_error(r, EXT_SESSION_LOCK_V1_ERROR_ROLE, "a superfície já tem papel");
		return;
	}
	if (s->tem_buffer || s->p_anexou) {
		wl_resource_post_error(r, EXT_SESSION_LOCK_V1_ERROR_ALREADY_CONSTRUCTED,
		    "a superfície já tem buffer");
		return;
	}
	/* Uma tela que já saiu (o wl_output ficou inerte): a superfície
	 * existe, mas não aparece em lugar nenhum. */
	int tela = t != NULL ? t->indice : -1;
	wl_list_for_each(o, &m->sups_bloqueio, link)
		if (tela >= 0 && o->b == b && o->tela == tela) {
			wl_resource_post_error(r, EXT_SESSION_LOCK_V1_ERROR_DUPLICATE_OUTPUT,
			    "a tela %s já tem uma superfície de bloqueio", m->telas[tela].nome);
			return;
		}
	struct sup_bloqueio *sb = calloc(1, sizeof(*sb));
	if (sb == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	sb->res = wl_resource_create(c, &ext_session_lock_surface_v1_interface,
	    wl_resource_get_version(r), id);
	if (sb->res == NULL) {
		free(sb);
		wl_client_post_no_memory(c);
		return;
	}
	sb->m = m;
	sb->s = s;
	sb->b = b;
	sb->tela = tela;
	s->papel = P_BLOQUEIO;
	s->bloq = sb;
	wl_list_insert(m->sups_bloqueio.prev, &sb->link);
	wl_resource_set_implementation(sb->res, &sb_impl, sb, sb_morreu);
	/* Em que tela ela está (o enter e a escala fracionária, antes do
	 * primeiro buffer) e o tamanho lógico dela. */
	telas_sup(m, s, tela);
	sb_configurar(sb);
}

static void
b_destruir(struct wl_client *c, struct wl_resource *r)
{
	struct bloqueio *b = wl_resource_get_user_data(r);
	(void)c;
	if (b->locked && b->ativo) {
		wl_resource_post_error(r, EXT_SESSION_LOCK_V1_ERROR_INVALID_DESTROY,
		    "destroy depois do locked: use unlock_and_destroy");
		return;
	}
	wl_resource_destroy(r);
}

static void
b_destravar(struct wl_client *c, struct wl_resource *r)
{
	struct bloqueio *b = wl_resource_get_user_data(r);
	(void)c;
	if (!b->locked) {
		wl_resource_post_error(r, EXT_SESSION_LOCK_V1_ERROR_INVALID_UNLOCK,
		    "unlock_and_destroy antes do locked");
		return;
	}
	if (b->ativo) {
		b->ativo = false;
		soltar(b->m);
	}
	wl_resource_destroy(r);
}

static const struct ext_session_lock_v1_interface b_impl = {
	.destroy = b_destruir,
	.get_lock_surface = b_superficie,
	.unlock_and_destroy = b_destravar,
};

static void
b_morreu(struct wl_resource *r)
{
	struct bloqueio *b = wl_resource_get_user_data(r);
	struct moldura *m = b->m;
	struct sup_bloqueio *sb;

	wl_list_for_each(sb, &m->sups_bloqueio, link)
		if (sb->b == b)
			sb->b = NULL;
	/* Acabou sem unlock (o programa morreu, ou largou): continua
	 * bloqueada. */
	if (b->ativo && m->bloqueio == b)
		sem_programa(m);
	free(b);
}

/* --- ext_session_lock_manager_v1 ------------------------------------------------ */

static void
gerente_bloquear(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
	struct moldura *m = wl_resource_get_user_data(r);
	struct bloqueio *b = calloc(1, sizeof(*b));
	if (b == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	b->m = m;
	b->res = wl_resource_create(c, &ext_session_lock_v1_interface, wl_resource_get_version(r), id);
	if (b->res == NULL) {
		free(b);
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(b->res, &b_impl, b, b_morreu);
	/* Outro programa segura o bloqueio: este não vai valer. */
	if (m->bloqueada && m->bloqueio != NULL) {
		ext_session_lock_v1_send_finished(b->res);
		return;
	}
	/* Bloqueia na hora (ou assume um bloqueio sem programa). */
	b->ativo = true;
	m->bloqueio = b;
	if (!m->bloqueada)
		travar(m);
	m->bloqueio_espera = ESPERA_QUADRO;
	for (int i = 0; i < m->ntelas; i++) {
		m->telas[i].bloq_falta = true;
		m->telas[i].bloq_troca = false;
	}
	if (!m->vt_ativa || m->apagada)
		mandar_locked(m);
	desenho_tela_mudou(m);
}

static const struct ext_session_lock_manager_v1_interface gerente_impl = {
	.destroy = recurso_destruir,
	.lock = gerente_bloquear,
};

static void
gerente_ligar(struct wl_client *c, void *dados, uint32_t versao, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(c, &ext_session_lock_manager_v1_interface,
	    (int)versao, id);
	if (r == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(r, &gerente_impl, dados, NULL);
}

bool
bloqueio_iniciar(struct moldura *m)
{
	wl_list_init(&m->sups_bloqueio);
	return wl_global_create(m->d, &ext_session_lock_manager_v1_interface, 1, m,
	    gerente_ligar) != NULL;
}
