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

void
telas_montar(struct moldura *m, int n, const saida_tela *s, float escala_opcao)
{
	if (n > MAX_TELAS)
		n = MAX_TELAS;
	m->ntelas = n;
	m->w = m->h = 0;
	m->escala = 1.0f;
	for (int i = 0; i < n; i++) {
		struct tela *t = &m->telas[i];
		memset(t, 0, sizeof(*t));
		t->m = m;
		t->indice = i;
		t->id = s[i].id;
		snprintf(t->nome, sizeof(t->nome), "%s", s[i].nome);
		snprintf(t->modelo, sizeof(t->modelo), "%s", s[i].modelo);
		t->fx = s[i].x;
		t->pw = s[i].w;
		t->ph = s[i].h;
		t->hz = s[i].hz > 0 ? s[i].hz : 60.0f;
		t->mm_w = s[i].mm_w;
		t->mm_h = s[i].mm_h;
		t->interna = s[i].interna;
		t->escala = escala_de(m, &s[i], escala_opcao);
		t->lw = (int)lroundf((float)t->pw / t->escala);
		t->lh = (int)lroundf((float)t->ph / t->escala);
		t->lx = m->w;
		t->ly = 0;
		m->w += t->lw;
		if (t->lh > m->h)
			m->h = t->lh;
		if (t->escala > m->escala)
			m->escala = t->escala;
	}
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
		int r = snprintf(buf + k, n - k, "tela %d nome=%s x=%d y=%d w=%d h=%d pixels=%dx%d "
		    "escala=%g hz=%.0f%s%s%s placa=%s caminho=%s quadros=%u\n", i, t->nome, t->lx, t->ly,
		    t->lw, t->lh, t->pw, t->ph, (double)t->escala, (double)t->hz,
		    i == 0 ? " principal" : "", t->modelo[0] ? " modelo=" : "", t->modelo,
		    st->placa >= 0 ? m->tela.placas[st->placa].nome : "nenhuma",
		    saida_caminho_nome(st->caminho), t->quadros);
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

void
telas_falhou(struct moldura *m, int i)
{
	if (i < 0 || i >= m->ntelas || m->telas[i].morta)
		return;
	fprintf(stderr, "lume-moldura: a placa da tela %s falhou: ela sai da moldura\n",
	    m->telas[i].nome);
	m->telas[i].morta = true;
	m->telas[i].agendada = false;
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

static void
saida_ligar(struct wl_client *c, void *dados, uint32_t versao, uint32_t id)
{
	struct tela *t = dados;
	struct moldura *m = t->m;
	struct wl_resource *r = wl_resource_create(c, &wl_output_interface, (int)versao, id);
	if (r == NULL) {
		wl_client_post_no_memory(c);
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

/* --- xdg_output ----------------------------------------------------------- */

static const struct zxdg_output_v1_interface xsaida_impl = {
	.destroy = recurso_destruir,
};

static void
xsaida_criar(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *saida)
{
	struct tela *t = wl_resource_get_user_data(saida);
	struct wl_resource *x = wl_resource_create(c, &zxdg_output_v1_interface,
	    wl_resource_get_version(r), id);
	if (x == NULL) {
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(x, &xsaida_impl, NULL, NULL);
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

bool
telas_iniciar(struct moldura *m)
{
	for (int i = 0; i < m->ntelas; i++) {
		m->telas[i].global = wl_global_create(m->d, &wl_output_interface, 4, &m->telas[i], saida_ligar);
		if (m->telas[i].global == NULL)
			return false;
	}
	return wl_global_create(m->d, &zxdg_output_manager_v1_interface, 3, m, xsaidas_ligar) &&
	    wl_global_create(m->d, &wp_viewporter_interface, 1, m, viewporter_ligar) &&
	    wl_global_create(m->d, &wp_fractional_scale_manager_v1_interface, 1, m, fracionarias_ligar);
}
