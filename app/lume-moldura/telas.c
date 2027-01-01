/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Os monitores do lume-moldura.
 *
 * As telas ficam lado a lado, da esquerda para a direita, alinhadas no
 * alto: a principal primeiro (a do notebook, ou a primeira da "ordem" da
 * configuração), com o painel e o menu de programas. Cada uma tem a sua
 * escala, inteira ou fracionária (1, 1,25, 1,5, 1,75, 2...); o espaço das
 * janelas é lógico, e cada tela o mostra na sua densidade.
 *
 * Para os clientes:
 *   - wl_output (v4): um por tela, com o nome (eDP-1, HDMI-A-1), o modelo,
 *     o modo e a escala inteira (a fracionária, arredondada para cima);
 *   - zxdg_output_manager_v1 (v3): a posição e o tamanho lógicos de cada
 *     tela (o Qt e o GTK arranjam as janelas por eles);
 *   - wl_surface.enter e leave: em que tela está cada superfície;
 *   - wp_viewporter (v1): o cliente diz o tamanho na tela de um buffer de
 *     outro tamanho (e a parte do buffer);
 *   - wp_fractional_scale_v1 (v1): a escala fracionária que a tela da
 *     janela quer; o cliente desenha um buffer nela e diz pelo viewporter
 *     o tamanho lógico. Fica nítido em 1,5 sem desenhar em 2 e reduzir.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <wayland-server-core.h>

#include "moldura.h"
#include "fractional-scale-v1-protocol.h"
#include "viewporter-protocol.h"
#include "xdg-output-unstable-v1-protocol.h"

/* --- o arranjo ------------------------------------------------------------ */

float
telas_arredondar(float e)
{
	if (!(e >= 1.0f))
		e = 1.0f;
	if (e > 3.0f)
		e = 3.0f;
	/* Em 1/120 (o passo da escala fracionária do Wayland). */
	return roundf(e * 120.0f) / 120.0f;
}

float
telas_escala_auto(int pw)
{
	/* Como antes: 2 nas telas de 3200 pixels de largura ou mais. As outras
	 * escalas (1,25, 1,5...) vêm da configuração. */
	return pw >= 3200 ? 2.0f : 1.0f;
}

static float
escala_de(struct moldura *m, const saida_tela *s, float opcao)
{
	if (opcao > 0)
		return telas_arredondar(opcao);
	/* A última que fala desta tela vale (~/.config acima de /etc). */
	for (int i = m->nescalas - 1; i >= 0; i--)
		if (strcmp(m->escala_nome[i], s->nome) == 0 && m->escala_valor[i] > 0)
			return telas_arredondar(m->escala_valor[i]);
	if (m->escala_config > 0)
		return telas_arredondar(m->escala_config);
	return telas_escala_auto(s->w);
}

/* Uma tela da moldura a partir da saída do lume-motor de mesmo índice. */
static void
preencher(struct moldura *m, int i, const saida_tela *s, float escala_opcao)
{
	struct tela *t = &m->telas[i];
	memset(t, 0, sizeof(*t));
	t->m = m;
	t->indice = i;
	t->id = s->id;
	snprintf(t->nome, sizeof(t->nome), "%s", s->nome);
	snprintf(t->modelo, sizeof(t->modelo), "%s", s->modelo);
	t->pw = s->w;
	t->ph = s->h;
	t->hz = s->hz > 0 ? s->hz : 60.0f;
	t->mm_w = s->mm_w;
	t->mm_h = s->mm_h;
	t->interna = s->interna;
	t->escala = escala_de(m, s, escala_opcao);
	t->lw = (int)lroundf((float)t->pw / t->escala);
	t->lh = (int)lroundf((float)t->ph / t->escala);
}

/* O arranjo: lado a lado, da esquerda para a direita, alinhadas no alto;
 * o espaço lógico e o quadro (os pixels) de todas. */
static void
arranjar(struct moldura *m)
{
	m->w = m->h = m->pw = m->ph = 0;
	m->escala = 1.0f;
	for (int i = 0; i < m->ntelas; i++) {
		struct tela *t = &m->telas[i];
		t->indice = i;
		t->lx = m->w;
		t->ly = 0;
		t->fx = m->pw;
		m->w += t->lw;
		m->pw += t->pw;
		if (t->lh > m->h)
			m->h = t->lh;
		if (t->ph > m->ph)
			m->ph = t->ph;
		if (t->escala > m->escala)
			m->escala = t->escala;
	}
}

void
telas_montar(struct moldura *m, int n, const saida_tela *s, float escala_opcao)
{
	if (n > MAX_TELAS)
		n = MAX_TELAS;
	m->escala_opcao = escala_opcao;
	m->ntelas = n;
	for (int i = 0; i < n; i++)
		preencher(m, i, &s[i], escala_opcao);
	arranjar(m);
}

bool
telas_virtual(const char *x, int *w, int *h, float *e, float *hz)
{
	char *fim;
	*e = 0;
	*hz = 60;
	long a = strtol(x, &fim, 10);
	if (*fim != 'x')
		return false;
	long b = strtol(fim + 1, &fim, 10);
	if (*fim == '@')
		*e = strtof(fim + 1, &fim);
	if (*fim == ':')
		*hz = strtof(fim + 1, &fim);
	if (*fim != '\0' || a < 320 || b < 240 || a > 16384 || b > 16384 ||
	    (*e != 0 && (*e < 1 || *e > 3)) || !(*hz >= 1 && *hz <= 1000))
		return false;
	*w = (int)a;
	*h = (int)b;
	return true;
}

int
telas_em(const struct moldura *m, double x, double y)
{
	int melhor = 0;
	double dist = 1e18;
	for (int i = 0; i < m->ntelas; i++) {
		const struct tela *t = &m->telas[i];
		double dx = x < t->lx ? t->lx - x : x >= t->lx + t->lw ? x - (t->lx + t->lw - 1) : 0;
		double dy = y < t->ly ? t->ly - y : y >= t->ly + t->lh ? y - (t->ly + t->lh - 1) : 0;
		double d = dx * dx + dy * dy;
		if (d < dist) {
			dist = d;
			melhor = i;
		}
	}
	return melhor;
}

int
telas_da_janela(const struct moldura *m, const struct janela *j)
{
	int x = j->x, y = j->y - (j->ssd && !j->cheia ? BARRA : 0);
	int w = janelas_largura(j), h = janelas_altura(j) + (j->ssd && !j->cheia ? BARRA : 0);
	long melhor = 0;
	int qual = -1;
	for (int i = 0; i < m->ntelas; i++) {
		const struct tela *t = &m->telas[i];
		int x0 = x > t->lx ? x : t->lx, x1 = x + w < t->lx + t->lw ? x + w : t->lx + t->lw;
		int y0 = y > t->ly ? y : t->ly, y1 = y + h < t->ly + t->lh ? y + h : t->ly + t->lh;
		long a = x1 > x0 && y1 > y0 ? (long)(x1 - x0) * (y1 - y0) : 0;
		if (a > melhor) {
			melhor = a;
			qual = i;
		}
	}
	return qual >= 0 ? qual : telas_em(m, x + w / 2.0, y + h / 2.0);
}

void
telas_area(const struct moldura *m, int t, bool util, int *x, int *y, int *w, int *h)
{
	if (t < 0 || t >= m->ntelas)
		t = 0;
	/* A útil: sem o painel (na principal) e sem as zonas exclusivas das
	 * camadas. */
	if (util) {
		camadas_area(m, t, x, y, w, h);
		return;
	}
	const struct tela *a = &m->telas[t];
	*x = a->lx;
	*y = a->ly;
	*w = a->lw;
	*h = a->lh;
}

void
telas_prender(const struct moldura *m, double *x, double *y)
{
	const struct tela *t = &m->telas[telas_em(m, *x, *y)];
	if (*x < t->lx)
		*x = t->lx;
	if (*x > t->lx + t->lw - 1)
		*x = t->lx + t->lw - 1;
	if (*y < t->ly)
		*y = t->ly;
	if (*y > t->ly + t->lh - 1)
		*y = t->ly + t->lh - 1;
}

int
telas_painel_w(const struct moldura *m)
{
	return m->ntelas > 0 ? m->telas[0].lw : m->w;
}

int
telas_listar(const struct moldura *m, char *buf, size_t n)
{
	size_t k = 0;
	for (int i = 0; i < m->ntelas && k < n; i++) {
		const struct tela *t = &m->telas[i];
		const saida_tela *st = &m->tela.telas[i];
		/* O último quadro: a área redesenhada (%) e a idade do buffer
		 * (-: a placa não diz). */
		char idade[16], direto[96];
		if (t->ult_idade < 0)
			snprintf(idade, sizeof(idade), "-");
		else
			snprintf(idade, sizeof(idade), "%d", t->ult_idade);
		/* A tela cheia direto: direto:sim(JANELA) ou direto:nao(MOTIVO). */
		direto_listar(m, t, direto, sizeof(direto));
		int r = snprintf(buf + k, n - k, "tela %d nome=%s x=%d y=%d w=%d h=%d pixels=%dx%d "
		    "escala=%g hz=%.0f%s%s%s placa=%s caminho=%s quadros=%u dano=%d idade=%s %s\n", i,
		    t->nome, t->lx, t->ly, t->lw, t->lh, t->pw, t->ph, (double)t->escala, (double)t->hz,
		    i == 0 ? " principal" : "", t->modelo[0] ? " modelo=" : "", t->modelo,
		    st->placa >= 0 ? m->tela.placas[st->placa].nome : "nenhuma",
		    saida_caminho_nome(st->caminho), t->quadros, t->ult_pct, idade, direto);
		if (r < 0)
			break;
		k += (size_t)r;
	}
	return (int)k;
}

int
telas_estado(const struct moldura *m, char *buf, size_t n)
{
	size_t k = 0;
	buf[0] = '\0';
	for (int i = 0; i < m->ntelas && k < n; i++) {
		const struct tela *t = &m->telas[i];
		const saida_tela *st = &m->tela.telas[i];
		int r = snprintf(buf + k, n - k, "%s%s%s%s:%s:%.0f:%u", i ? "," : "", t->nome,
		    st->placa >= 0 ? "@" : "", st->placa >= 0 ? m->tela.placas[st->placa].nome : "",
		    saida_caminho_nome(st->caminho), (double)t->hz, t->quadros);
		if (r < 0)
			break;
		k += (size_t)r;
	}
	return (int)k;
}

static void tirar_mortas(void *dados);

void
telas_falhou(struct moldura *m, int i)
{
	if (i < 0 || i >= m->ntelas || m->telas[i].morta)
		return;
	fprintf(stderr, "lume-moldura: a placa da tela %s falhou: ela sai da moldura\n",
	    m->telas[i].nome);
	m->telas[i].morta = true;
	m->telas[i].agendada = false;
	if (!m->mortas_marcado) {
		wl_event_loop_add_idle(m->laco, tirar_mortas, m);
		m->mortas_marcado = true;
	}
}

/* --- wl_output ------------------------------------------------------------ */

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

static const struct wl_output_interface saida_impl = {
	.release = recurso_destruir,
};

static void
saida_mandar(struct tela *t, struct wl_resource *r)
{
	struct moldura *m = t->m;
	/* O tamanho de verdade; sem ele, o de uma tela de 96 pontos por
	 * polegada lógicos. */
	int mm_w = t->mm_w, mm_h = t->mm_h;
	if (mm_w <= 0 || mm_h <= 0) {
		mm_w = (int)(t->lw * 254 / 960);
		mm_h = (int)(t->lh * 254 / 960);
	}
	wl_output_send_geometry(r, t->lx, t->ly, mm_w, mm_h, WL_OUTPUT_SUBPIXEL_UNKNOWN,
	    "LumeBSD", t->modelo[0] ? t->modelo : (m->drm ? t->nome : "sem tela"),
	    WL_OUTPUT_TRANSFORM_NORMAL);
	wl_output_send_mode(r, WL_OUTPUT_MODE_CURRENT | WL_OUTPUT_MODE_PREFERRED,
	    t->pw, t->ph, (int32_t)(t->hz * 1000));
	if (wl_resource_get_version(r) >= WL_OUTPUT_SCALE_SINCE_VERSION)
		wl_output_send_scale(r, (int32_t)ceilf(t->escala - 0.001f));
	if (wl_resource_get_version(r) >= WL_OUTPUT_NAME_SINCE_VERSION) {
		char d[128];
		snprintf(d, sizeof(d), "%s%s%s", t->nome, t->modelo[0] ? " · " : "", t->modelo);
		wl_output_send_name(r, t->nome);
		wl_output_send_description(r, d);
	}
	if (wl_resource_get_version(r) >= WL_OUTPUT_DONE_SINCE_VERSION)
		wl_output_send_done(r);
}

/* O global de uma tela não guarda o endereço dela (as telas descem um
 * índice quando uma sai): guarda o id, e acha a tela por ele. */
struct tela_chave {
	struct moldura *m;
	uint32_t id;			/* 0: a tela saiu */
};

static struct tela *
tela_do_id(struct moldura *m, uint32_t id)
{
	for (int i = 0; id != 0 && i < m->ntelas; i++)
		if (m->telas[i].id == id)
			return &m->telas[i];
	return NULL;
}

static void
inerte_morreu(struct wl_resource *r)
{
	wl_list_remove(wl_resource_get_link(r));
}

static void
saida_ligar(struct wl_client *c, void *dados, uint32_t versao, uint32_t id)
{
	struct tela_chave *k = dados;
	struct moldura *m = k->m;
	struct tela *t = tela_do_id(m, k->id);
	struct wl_resource *r = wl_resource_create(c, &wl_output_interface, (int)versao, id);
	if (r == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	if (t == NULL) {
		/* A tela saiu antes do bind: um wl_output inerte. */
		wl_list_init(wl_resource_get_link(r));
		wl_resource_set_implementation(r, &saida_impl, NULL, inerte_morreu);
		return;
	}
	wl_resource_set_implementation(r, &saida_impl, t, tirar_da_lista);
	wl_list_insert(&m->saidas, wl_resource_get_link(r));
	saida_mandar(t, r);
	/* As superfícies do cliente que já estão nesta tela. */
	struct sup *s;
	wl_list_for_each(s, &m->sups, link)
		if (s->tela == t->indice && wl_resource_get_client(s->res) == c)
			wl_surface_send_enter(s->res, r);
}

static bool
tela_global(struct moldura *m, struct tela *t)
{
	struct tela_chave *k = calloc(1, sizeof(*k));
	if (k == NULL)
		return false;
	k->m = m;
	k->id = t->id;
	t->global = wl_global_create(m->d, &wl_output_interface, 4, k, saida_ligar);
	if (t->global == NULL) {
		free(k);
		return false;
	}
	return true;
}

/* --- xdg_output ----------------------------------------------------------- */

static const struct zxdg_output_v1_interface xsaida_impl = {
	.destroy = recurso_destruir,
};

static void
xsaida_criar(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *saida)
{
	struct moldura *m = wl_resource_get_user_data(r);
	struct tela *t = wl_resource_get_user_data(saida);
	struct wl_resource *x = wl_resource_create(c, &zxdg_output_v1_interface,
	    wl_resource_get_version(r), id);
	if (x == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	/* Na lista, com a tela: o arranjo pode mudar (uma tela entra ou
	 * sai) e a posição lógica vai de novo. */
	wl_resource_set_implementation(x, &xsaida_impl, t, tirar_da_lista);
	wl_list_insert(&m->xsaidas, wl_resource_get_link(x));
	if (t == NULL)
		return;
	zxdg_output_v1_send_logical_position(x, t->lx, t->ly);
	zxdg_output_v1_send_logical_size(x, t->lw, t->lh);
	if (wl_resource_get_version(x) >= ZXDG_OUTPUT_V1_NAME_SINCE_VERSION) {
		zxdg_output_v1_send_name(x, t->nome);
		zxdg_output_v1_send_description(x, t->modelo[0] ? t->modelo : t->nome);
	}
	/* Na versão 3, o fim das mudanças é o wl_output.done. */
	if (wl_resource_get_version(x) >= 3) {
		if (wl_resource_get_version(saida) >= WL_OUTPUT_DONE_SINCE_VERSION)
			wl_output_send_done(saida);
	} else {
		zxdg_output_v1_send_done(x);
	}
}

static const struct zxdg_output_manager_v1_interface xsaidas_impl = {
	.destroy = recurso_destruir,
	.get_xdg_output = xsaida_criar,
};

static void
xsaidas_ligar(struct wl_client *c, void *dados, uint32_t versao, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(c, &zxdg_output_manager_v1_interface, (int)versao, id);
	if (r == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(r, &xsaidas_impl, dados, NULL);
}

/* --- wp_viewporter -------------------------------------------------------- */

static void
viewport_morreu(struct wl_resource *r)
{
	struct sup *s = wl_resource_get_user_data(r);
	if (s == NULL)
		return;
	/* Sem o viewport, o buffer volta a ser o tamanho (no próximo commit). */
	s->viewport = NULL;
	s->p_vsx = s->p_vsy = s->p_vsw = s->p_vsh = -1;
	s->p_vdw = s->p_vdh = -1;
}

static void
viewport_fonte(struct wl_client *c, struct wl_resource *r, wl_fixed_t x, wl_fixed_t y,
    wl_fixed_t w, wl_fixed_t h)
{
	struct sup *s = wl_resource_get_user_data(r);
	double dx = wl_fixed_to_double(x), dy = wl_fixed_to_double(y);
	double dw = wl_fixed_to_double(w), dh = wl_fixed_to_double(h);
	(void)c;
	if (s == NULL) {
		wl_resource_post_error(r, WP_VIEWPORT_ERROR_NO_SURFACE, "a superfície já foi");
		return;
	}
	if (dx == -1 && dy == -1 && dw == -1 && dh == -1) {
		s->p_vsx = s->p_vsy = s->p_vsw = s->p_vsh = -1;
		return;
	}
	if (dx < 0 || dy < 0 || dw <= 0 || dh <= 0) {
		wl_resource_post_error(r, WP_VIEWPORT_ERROR_BAD_VALUE, "fonte inválida");
		return;
	}
	s->p_vsx = dx;
	s->p_vsy = dy;
	s->p_vsw = dw;
	s->p_vsh = dh;
}

static void
viewport_destino(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h)
{
	struct sup *s = wl_resource_get_user_data(r);
	(void)c;
	if (s == NULL) {
		wl_resource_post_error(r, WP_VIEWPORT_ERROR_NO_SURFACE, "a superfície já foi");
		return;
	}
	if (w == -1 && h == -1) {
		s->p_vdw = s->p_vdh = -1;
		return;
	}
	if (w <= 0 || h <= 0) {
		wl_resource_post_error(r, WP_VIEWPORT_ERROR_BAD_VALUE, "destino inválido");
		return;
	}
	s->p_vdw = w;
	s->p_vdh = h;
}

static const struct wp_viewport_interface viewport_impl = {
	.destroy = recurso_destruir,
	.set_source = viewport_fonte,
	.set_destination = viewport_destino,
};

static void
viewporter_criar(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *sup)
{
	struct sup *s = sup_de(sup);
	if (s->viewport != NULL) {
		wl_resource_post_error(r, WP_VIEWPORTER_ERROR_VIEWPORT_EXISTS, "a superfície já tem viewport");
		return;
	}
	struct wl_resource *v = wl_resource_create(c, &wp_viewport_interface,
	    wl_resource_get_version(r), id);
	if (v == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(v, &viewport_impl, s, viewport_morreu);
	s->viewport = v;
}

static const struct wp_viewporter_interface viewporter_impl = {
	.destroy = recurso_destruir,
	.get_viewport = viewporter_criar,
};

static void
viewporter_ligar(struct wl_client *c, void *dados, uint32_t versao, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(c, &wp_viewporter_interface, (int)versao, id);
	if (r == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(r, &viewporter_impl, dados, NULL);
}

/* --- wp_fractional_scale -------------------------------------------------- */

static void
mandar_escala(struct sup *s)
{
	struct moldura *m = s->m;
	if (s->fracionaria == NULL || m->ntelas == 0)
		return;
	/* Sem tela ainda: a de onde o ponteiro está (onde a janela vai abrir). */
	int t = s->tela >= 0 ? s->tela : telas_em(m, m->px, m->py);
	wp_fractional_scale_v1_send_preferred_scale(s->fracionaria,
	    (uint32_t)lroundf(m->telas[t].escala * 120.0f));
}

static void
fracionaria_morreu(struct wl_resource *r)
{
	struct sup *s = wl_resource_get_user_data(r);
	if (s != NULL)
		s->fracionaria = NULL;
}

static const struct wp_fractional_scale_v1_interface fracionaria_impl = {
	.destroy = recurso_destruir,
};

static void
fracionarias_criar(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *sup)
{
	struct sup *s = sup_de(sup);
	if (s->fracionaria != NULL) {
		wl_resource_post_error(r, WP_FRACTIONAL_SCALE_MANAGER_V1_ERROR_FRACTIONAL_SCALE_EXISTS,
		    "a superfície já tem a escala fracionária");
		return;
	}
	struct wl_resource *f = wl_resource_create(c, &wp_fractional_scale_v1_interface,
	    wl_resource_get_version(r), id);
	if (f == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(f, &fracionaria_impl, s, fracionaria_morreu);
	s->fracionaria = f;
	mandar_escala(s);
}

static const struct wp_fractional_scale_manager_v1_interface fracionarias_impl = {
	.destroy = recurso_destruir,
	.get_fractional_scale = fracionarias_criar,
};

static void
fracionarias_ligar(struct wl_client *c, void *dados, uint32_t versao, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(c, &wp_fractional_scale_manager_v1_interface,
	    (int)versao, id);
	if (r == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(r, &fracionarias_impl, dados, NULL);
}

/* --- em que tela está cada superfície --------------------------------------- */

void
telas_sup(struct moldura *m, struct sup *s, int t)
{
	if (s == NULL || s->res == NULL)
		return;
	if (s->tela != t) {
		struct wl_client *c = wl_resource_get_client(s->res);
		struct wl_resource *r;
		wl_resource_for_each(r, &m->saidas) {
			if (wl_resource_get_client(r) != c)
				continue;
			struct tela *a = wl_resource_get_user_data(r);
			if (a == NULL)
				continue;
			if (a->indice == s->tela)
				wl_surface_send_leave(s->res, r);
			else if (a->indice == t)
				wl_surface_send_enter(s->res, r);
		}
		s->tela = t;
		mandar_escala(s);
	}
	/* As filhas acompanham (e as novas entram aqui). */
	struct sub *f;
	wl_list_for_each(f, &s->subs, link)
		if (f->s != NULL)
			telas_sup(m, f->s, t);
}

static struct janela *
janela_do_popup(struct popup *p)
{
	struct xsup *x = p->pai;
	for (int i = 0; x != NULL && i < 16; i++) {
		if (x->j != NULL)
			return x->j;
		x = x->p ? x->p->pai : NULL;
	}
	return NULL;
}

void
telas_janela(struct moldura *m, struct janela *j)
{
	if (!j->mapeada || m->ntelas == 0)
		return;
	int t = telas_da_janela(m, j);
	telas_sup(m, janela_sup(j), t);
	struct popup *p;
	wl_list_for_each(p, &m->popups, link)
		if (p->mapeado && p->xs != NULL && p->xs->s != NULL && janela_do_popup(p) == j)
			telas_sup(m, p->xs->s, t);
}

void
telas_sup_morreu(struct sup *s)
{
	if (s->viewport != NULL)
		wl_resource_set_user_data(s->viewport, NULL);
	if (s->fracionaria != NULL)
		wl_resource_set_user_data(s->fracionaria, NULL);
	s->viewport = s->fracionaria = NULL;
}

/* --- monitores que chegam e que saem (hotplug) -------------------------------
 * Uma tela nova: a saída no lume-motor, o quadro dela, o wl_output, no fim
 * do arranjo (à direita: as outras não mudam). Uma que sai: as janelas
 * dela vão para a primeira tela, as camadas dela recebem closed, a
 * superfície de bloqueio dela é descartada, as capturas dela param, o
 * wl_output é retirado (os recursos dos clientes ficam inertes), e as
 * telas à direita dela chegam para a esquerda com as janelas delas. */

/* O global de uma tela que saiu: retirado já (o global_remove), destruído
 * depois (um bind no caminho ainda acha a chave). */
struct global_morto {
	struct wl_global *g;
	struct tela_chave *k;
	struct wl_event_source *tempo;
};

static int
global_destruir(void *dados)
{
	struct global_morto *g = dados;
	wl_global_destroy(g->g);
	free(g->k);
	wl_event_source_remove(g->tempo);
	free(g);
	return 0;
}

static void
global_tirar(struct moldura *m, struct tela *t)
{
	if (t->global == NULL)
		return;
	struct global_morto *g = calloc(1, sizeof(*g));
	struct tela_chave *k = wl_global_get_user_data(t->global);
	k->id = 0;
	wl_global_remove(t->global);
	if (g != NULL) {
		g->g = t->global;
		g->k = k;
		g->tempo = wl_event_loop_add_timer(m->laco, global_destruir, g);
		if (g->tempo != NULL)
			wl_event_source_timer_update(g->tempo, 5000);
		else
			free(g);
	}
	t->global = NULL;
}

/* A posição de cada tela de novo para os clientes (wl_output e
 * xdg_output), depois de uma mudança no arranjo. */
static void
anunciar(struct moldura *m)
{
	struct wl_resource *r, *o;
	wl_resource_for_each(r, &m->xsaidas) {
		struct tela *t = wl_resource_get_user_data(r);
		if (t == NULL)
			continue;
		zxdg_output_v1_send_logical_position(r, t->lx, t->ly);
		zxdg_output_v1_send_logical_size(r, t->lw, t->lh);
		if (wl_resource_get_version(r) < 3)
			zxdg_output_v1_send_done(r);
	}
	/* O wl_output inteiro, com o done (que fecha o xdg_output v3). */
	wl_resource_for_each(o, &m->saidas) {
		struct tela *t = wl_resource_get_user_data(o);
		if (t != NULL)
			saida_mandar(t, o);
	}
}

/* Os recursos dos clientes que apontam para a tela "i" (o wl_output e o
 * xdg_output): ficam inertes; os das telas seguintes descem um índice
 * (o endereço muda quando o vetor anda). */
static void
recursos_tirar(struct moldura *m, int i)
{
	struct wl_list *listas[2] = { &m->saidas, &m->xsaidas };
	for (int k = 0; k < 2; k++) {
		struct wl_resource *r;
		wl_resource_for_each(r, listas[k]) {
			struct tela *t = wl_resource_get_user_data(r);
			if (t == NULL)
				continue;
			if (t == &m->telas[i])
				wl_resource_set_user_data(r, NULL);
			else if (t > &m->telas[i] && t < &m->telas[m->ntelas])
				wl_resource_set_user_data(r, t - 1);
		}
	}
}

/* As superfícies da tela que sai: o leave; as das outras descem. */
static void
sups_tirar(struct moldura *m, int i)
{
	struct sup *s;
	wl_list_for_each(s, &m->sups, link) {
		if (s->tela > i) {
			s->tela--;
			continue;
		}
		if (s->tela != i || s->res == NULL)
			continue;
		struct wl_client *c = wl_resource_get_client(s->res);
		struct wl_resource *r;
		wl_resource_for_each(r, &m->saidas)
			if (wl_resource_get_client(r) == c && wl_resource_get_user_data(r) == &m->telas[i])
				wl_surface_send_leave(s->res, r);
		/* -1: o próximo quadro diz onde ela está (o enter na nova). */
		s->tela = -1;
	}
}

static void
telas_mudaram(struct moldura *m)
{
	desenho_pecas_refazer(m);
	if (m->r != NULL)
		ruptura_telas_mudaram(m);
	anunciar(m);
	for (int k = 0; k < m->ntelas; k++) {
		camadas_arranjar(m, k);
		janelas_area_mudou(m, k);
	}
	bloqueio_telas_mudaram(m);
	telas_prender(m, &m->px, &m->py);
	assento_ponteiro_revisar(m);
	cursor_religar(m);
	m->painel_sujo = true;
	desenho_tela_mudou(m);
}

bool
telas_tirar(struct moldura *m, int i)
{
	if (i < 0 || i >= m->ntelas)
		return false;
	if (m->ntelas == 1) {
		fprintf(stderr, "lume-moldura: a tela %s é a última: fica\n", m->telas[i].nome);
		return false;
	}
	struct tela *t = &m->telas[i];
	fprintf(stderr, "lume-moldura: a tela %s saiu\n", t->nome);
	/* As janelas dela, soltas (de tela cheia e maximizadas) e com o lugar
	 * guardado, antes de o arranjo mudar. */
	struct janela_lugar lugar[128];
	int nl = janelas_soltar_da_tela(m, i, lugar, 128);
	/* As das telas à direita andam com a tela delas. */
	int dx[MAX_TELAS] = { 0 }, x = 0;
	for (int k = 0; k < m->ntelas; k++) {
		if (k == i)
			continue;
		dx[k] = x - m->telas[k].lx;
		x += m->telas[k].lw;
	}
	janelas_deslocar(m, i, dx);
	sups_tirar(m, i);
	camadas_tela_saiu(m, i);
	bloqueio_tela_saiu(m, i);
	captura_tela_saiu(m, i);
	apresentacao_tela_saiu(m, i);
	cursor_tela_saiu(m, i);
	global_tirar(m, t);
	recursos_tirar(m, i);
	desenho_tela_saiu(m, t);
	motor_saida_tirar(&m->tela, i);
	/* (O CRTC já desligado: o buffer do programa na tela volta a ele.) */
	direto_tela_saiu(m, t);
	memmove(&m->telas[i], &m->telas[i + 1], sizeof(m->telas[0]) * (size_t)(m->ntelas - i - 1));
	m->ntelas--;
	memset(&m->telas[m->ntelas], 0, sizeof(m->telas[0]));
	arranjar(m);
	janelas_por_na_tela(m, 0, lugar, nl);
	telas_mudaram(m);
	return true;
}

/* Uma tela nova no fim do arranjo, de um modelo (de motor_saida_conectores,
 * ou de mentira, sem tela). */
static bool
telas_por(struct moldura *m, const saida_tela *modelo)
{
	if (m->ntelas >= MAX_TELAS)
		return false;
	int k = motor_saida_por(&m->tela, modelo);
	if (k < 0) {
		fprintf(stderr, "lume-moldura: a tela %s não entrou: %s\n", modelo->nome,
		    motor_saida_erro());
		return false;
	}
	if (k != m->ntelas) {
		/* (O motor e a moldura andam juntos: nunca acontece.) */
		motor_saida_tirar(&m->tela, k);
		return false;
	}
	preencher(m, k, &m->tela.telas[k], m->escala_opcao);
	m->ntelas++;
	arranjar(m);
	struct tela *t = &m->telas[k];
	desenho_tela_nova(m, t);
	tela_global(m, t);
	camadas_tela_nova(m, k);
	fprintf(stderr, "lume-moldura: a tela %s chegou (%dx%d, %.0f Hz, %s)\n", t->nome, t->pw,
	    t->ph, (double)t->hz, saida_caminho_nome(m->tela.telas[k].caminho));
	telas_mudaram(m);
	return true;
}

/* O que se compara entre uma leitura e outra. */
static void
conector_de(const struct moldura *m, const saida_tela *s, struct saida_conector *c)
{
	memset(c, 0, sizeof(*c));
	c->placa = m->drm ? s->placa : -1;
	c->conector = s->conector;
	snprintf(c->nome, sizeof(c->nome), "%s", s->nome);
	c->w = s->w;
	c->h = s->h;
	c->mhz = (int)lroundf(s->hz * 1000);
	snprintf(c->modelo, sizeof(c->modelo), "%s", s->modelo);
}

int
telas_reler(struct moldura *m)
{
	if (!m->drm)
		return 0;	/* sem tela: telas_mais e telas_menos */
	saida_tela lidos[16];
	int nl = motor_saida_conectores(&m->tela, lidos, 16);
	struct saida_conector a[MAX_TELAS], b[16];
	bool sai[MAX_TELAS], entra[16];
	for (int i = 0; i < m->ntelas; i++)
		conector_de(m, &m->tela.telas[i], &a[i]);
	for (int k = 0; k < nl; k++)
		conector_de(m, &lidos[k], &b[k]);
	int n = saida_diferenca(a, m->ntelas, b, nl, sai, entra);
	if (n == 0)
		return 0;
	/* As que saíram primeiro (pelo id: os índices andam quando uma sai):
	 * o CRTC delas fica livre para um monitor novo no mesmo conector (a
	 * placa pode ter um CRTC só). A última tela fica até a nova entrar, e
	 * sai depois. */
	uint32_t ids[MAX_TELAS];
	int nids = 0, mudou = 0;
	for (int i = 0; i < m->ntelas && i < MAX_TELAS; i++)
		if (sai[i])
			ids[nids++] = m->telas[i].id;
	for (int k = 0; k < nids; k++) {
		int i = motor_saida_indice(&m->tela, ids[k]);
		if (i >= 0 && m->ntelas > 1)
			mudou += telas_tirar(m, i);
	}
	for (int k = 0; k < nl; k++)
		if (entra[k])
			mudou += telas_por(m, &lidos[k]);
	for (int k = 0; k < nids; k++) {
		int i = motor_saida_indice(&m->tela, ids[k]);
		if (i >= 0)
			mudou += telas_tirar(m, i);
	}
	return mudou;
}

bool
telas_mais(struct moldura *m, const char *spec)
{
	int w, h;
	float e, hz;
	if (m->drm || !telas_virtual(spec, &w, &h, &e, &hz))
		return false;
	saida_tela modelo;
	memset(&modelo, 0, sizeof(modelo));
	/* O nome: o primeiro Virtual-N livre. */
	for (int n = 1; n < 100; n++) {
		snprintf(modelo.nome, sizeof(modelo.nome), "Virtual-%d", n);
		bool usado = false;
		for (int i = 0; i < m->ntelas; i++)
			usado |= strcmp(m->telas[i].nome, modelo.nome) == 0;
		if (!usado)
			break;
	}
	modelo.w = w;
	modelo.h = h;
	modelo.hz = hz;
	modelo.placa = -1;
	if (e > 0 && m->nescalas < 8) {
		int k = m->nescalas++;
		snprintf(m->escala_nome[k], sizeof(m->escala_nome[0]), "%s", modelo.nome);
		m->escala_valor[k] = telas_arredondar(e);
	}
	return telas_por(m, &modelo);
}

bool
telas_menos(struct moldura *m, const char *nome)
{
	for (int i = 0; i < m->ntelas; i++)
		if (strcmp(m->telas[i].nome, nome) == 0)
			return telas_tirar(m, i);
	return false;
}

/* As telas cuja placa falhou saem fora do desenho (o laço, logo depois). */
static void
tirar_mortas(void *dados)
{
	struct moldura *m = dados;
	m->mortas_marcado = false;
	for (int i = m->ntelas - 1; i >= 0; i--)
		if (m->telas[i].morta && !telas_tirar(m, i))
			m->telas[i].morta = false;	/* a última: tenta de novo */
}

/* --- a escuta: o aviso de que um conector mudou -------------------------------
 * No FreeBSD, o devd (o mesmo socket que o lume-eventos lê: as linhas
 * "!system=DRM ..."); no Linux, os eventos do kernel (o uevent do
 * subsystem drm com HOTPLUG=1) pelo netlink, sem o udev. Um pouco depois
 * do aviso (os conectores ainda acordando), relê. */

static int
reler_tempo(void *dados)
{
	struct moldura *m = dados;
	if (telas_reler(m) > 0)
		fprintf(stderr, "lume-moldura: %d tela%s\n", m->ntelas, m->ntelas == 1 ? "" : "s");
	return 0;
}

static void
avisar(struct moldura *m)
{
	if (m->t_reler == NULL)
		m->t_reler = wl_event_loop_add_timer(m->laco, reler_tempo, m);
	if (m->t_reler != NULL)
		wl_event_source_timer_update(m->t_reler, 300);
}

#if defined(__FreeBSD__)
#include <sys/socket.h>
#include <sys/un.h>
#include <fcntl.h>
#include <unistd.h>

static int escuta_ligar(void *dados);

static int
escuta_ler(int fd, uint32_t mascara, void *dados)
{
	struct moldura *m = dados;
	/* O socket do devd é de fluxo: uma linha pode chegar em duas leituras
	 * (o começo dela fica em "resto" até o fim chegar). */
	static char resto[512];
	static size_t nresto;
	char buf[2048 + sizeof(resto)];
	memcpy(buf, resto, nresto);
	ssize_t n = read(fd, buf + nresto, sizeof(buf) - nresto - 1);
	if (n <= 0 || (mascara & (WL_EVENT_HANGUP | WL_EVENT_ERROR))) {
		nresto = 0;
		/* O devd reiniciou: de novo daqui a pouco. */
		wl_event_source_remove(m->f_escuta);
		m->f_escuta = NULL;
		close(fd);
		struct wl_event_source *t = wl_event_loop_add_timer(m->laco, escuta_ligar, m);
		if (t != NULL)
			wl_event_source_timer_update(t, 5000);
		return 0;
	}
	size_t tam = nresto + (size_t)n;
	buf[tam] = '\0';
	/* O que vem depois da última quebra de linha espera a próxima leitura
	 * (uma linha maior que "resto" é descartada). */
	char *fim = strrchr(buf, '\n');
	size_t usado = fim != NULL ? (size_t)(fim - buf) + 1 : 0;
	nresto = tam - usado < sizeof(resto) ? tam - usado : 0;
	memcpy(resto, buf + usado, nresto);
	buf[usado] = '\0';
	for (char *ctx, *l = strtok_r(buf, "\n", &ctx); l; l = strtok_r(NULL, "\n", &ctx))
		if (l[0] == '!' && strstr(l, "system=DRM") != NULL)
			avisar(m);
	return 0;
}

static int
escuta_ligar(void *dados)
{
	struct moldura *m = dados;
	const char *p = getenv("LUME_MOLDURA_DEVD");
	struct sockaddr_un sun = { .sun_family = AF_UNIX };
	snprintf(sun.sun_path, sizeof(sun.sun_path), "%s", p ? p : "/var/run/devd.pipe");
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return 0;
	if (connect(fd, (struct sockaddr *)&sun, sizeof(sun)) != 0) {
		close(fd);
		return 0;
	}
	fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
	m->f_escuta = wl_event_loop_add_fd(m->laco, fd, WL_EVENT_READABLE, escuta_ler, m);
	return 0;
}

static void
escuta_iniciar(struct moldura *m)
{
	escuta_ligar(m);
}
#elif defined(__linux__)
#include <sys/socket.h>
#include <linux/netlink.h>
#include <unistd.h>

static int
escuta_ler(int fd, uint32_t mascara, void *dados)
{
	struct moldura *m = dados;
	char buf[4096];
	(void)mascara;
	ssize_t n = recv(fd, buf, sizeof(buf) - 1, 0);
	if (n <= 0)
		return 0;
	buf[n] = '\0';
	/* "change@/devices/.../drm/card0", depois NUL e CHAVE=valor. */
	bool drm = false, hotplug = false;
	for (ssize_t k = 0; k < n; k += (ssize_t)strlen(buf + k) + 1) {
		drm |= strcmp(buf + k, "SUBSYSTEM=drm") == 0;
		hotplug |= strcmp(buf + k, "HOTPLUG=1") == 0;
	}
	if (drm && hotplug)
		avisar(m);
	return 0;
}

static void
escuta_iniciar(struct moldura *m)
{
	struct sockaddr_nl nl = { .nl_family = AF_NETLINK, .nl_groups = 1 };
	int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT);
	if (fd < 0)
		return;
	if (bind(fd, (struct sockaddr *)&nl, sizeof(nl)) != 0) {
		close(fd);
		return;
	}
	m->f_escuta = wl_event_loop_add_fd(m->laco, fd, WL_EVENT_READABLE, escuta_ler, m);
}
#else
static void
escuta_iniciar(struct moldura *m)
{
	(void)m;
}
#endif

void
telas_escutar(struct moldura *m)
{
	if (m->drm)
		escuta_iniciar(m);
}

bool
telas_iniciar(struct moldura *m)
{
	wl_list_init(&m->xsaidas);
	for (int i = 0; i < m->ntelas; i++)
		if (!tela_global(m, &m->telas[i]))
			return false;
	return wl_global_create(m->d, &zxdg_output_manager_v1_interface, 3, m, xsaidas_ligar) &&
	    wl_global_create(m->d, &wp_viewporter_interface, 1, m, viewporter_ligar) &&
	    wl_global_create(m->d, &wp_fractional_scale_manager_v1_interface, 1, m, fracionarias_ligar);
}
