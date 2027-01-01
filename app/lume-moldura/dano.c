/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * O dano do lume-moldura: o que mudou em cada tela desde o quadro anterior,
 * para o desenho (desenho.c) redesenhar só aquilo, com o resultado na tela
 * igual ao de redesenhar tudo.
 *
 * Cada tela guarda o dano da cena que espera o próximo quadro dela, em
 * retângulos lógicos (o espaço das janelas), ou "ela inteira". Quem soma:
 *   - o conteúdo das superfícies: cada commit leva o damage e o
 *     damage_buffer do cliente (no espaço da superfície) para o dano dela,
 *     que vai para as telas quando o desenho sabe onde ela está
 *     (dano_sup_na_tela);
 *   - o que a moldura desenha (as janelas que aparecem, somem, andam ou
 *     mudam de ordem, a barra, o fio, o painel, o menu, as camadas, os
 *     menus dos programas): o desenho compara o que cada quadro desenha com
 *     o que o anterior desenhou (o retrato, desenho.c);
 *   - tudo inteiro (dano_tudo_telas): a tela bloqueada, a volta do
 *     terminal, a tela que acende, as telas que mudam, a foto do Print; e
 *     o papel, a tinta, o tema e a escala, que o retrato confere.
 *
 * Com LUME_MOLDURA_SEM_DANO=1, todo quadro é inteiro (para comparar, ou
 * para contornar uma placa que se perde com o dano).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "moldura.h"

void
dano_iniciar(struct moldura *m)
{
	const char *e = getenv("LUME_MOLDURA_SEM_DANO");
	m->sem_dano = e != NULL && e[0] != '\0' && strcmp(e, "0") != 0;
}

void
dano_tela_somar(struct tela *t, double x, double y, double w, double h)
{
	if (t->dano_tudo || w <= 0 || h <= 0)
		return;
	/* Arredondado para fora no lógico, preso à tela. */
	double x0 = floor(x), y0 = floor(y), x1 = ceil(x + w), y1 = ceil(y + h);
	if (x0 < t->lx)
		x0 = t->lx;
	if (y0 < t->ly)
		y0 = t->ly;
	if (x1 > t->lx + t->lw)
		x1 = t->lx + t->lw;
	if (y1 > t->ly + t->lh)
		y1 = t->ly + t->lh;
	if (x1 <= x0 || y1 <= y0)
		return;
	dano_somar(&t->dano, (int)x0, (int)y0, (int)(x1 - x0), (int)(y1 - y0));
}

void
dano_somar_logico(struct moldura *m, double x, double y, double w, double h)
{
	for (int i = 0; i < m->ntelas; i++)
		dano_tela_somar(&m->telas[i], x, y, w, h);
}

void
dano_tela_tudo(struct moldura *m, int i)
{
	if (i < 0 || i >= m->ntelas)
		return;
	m->telas[i].dano_tudo = true;
	dano_limpar(&m->telas[i].dano);
}

void
dano_tudo_telas(struct moldura *m)
{
	for (int i = 0; i < m->ntelas; i++)
		dano_tela_tudo(m, i);
}

void
dano_tela_zerar(struct tela *t)
{
	dano_limpar(&t->dano);
	t->dano_tudo = true;
	dano_mistura_limpar(&t->mistura);
	dano_anel_limpar(&t->anel);
	t->nretrato = 0;
	t->assinatura = 0;
	t->cur_pintado = false;
	dano_limpar(&t->ult_cena);
	dano_limpar(&t->ult_mistura);
	dano_limpar(&t->ult_saida);
	dano_limpar(&t->ult_redesenho);
	t->ult_idade = 0;
	t->ult_pct = 100;
}

/* --- o conteúdo das superfícies ------------------------------------------ */

void
dano_sup_commit(struct sup *s, bool inteira)
{
	struct dano este;
	bool todo = inteira;
	dano_limpar(&este);
	if (!s->tem_buffer || s->w <= 0 || s->h <= 0) {
		/* Sem buffer: some (o retrato do desenho cuida do lugar). */
		todo = true;
	} else if (s->transformacao != DANO_T_NORMAL || s->invertida) {
		/* O desenho não gira o buffer nem desvira um dmabuf no dano: a
		 * superfície inteira, que vale com qualquer transformação. */
		todo = true;
	} else if (!todo) {
		/* O damage no espaço da superfície; o damage_buffer, pela escala
		 * e pelo viewporter de agora (os do commit). */
		dano_unir(&este, &s->p_dano);
		for (int i = 0; i < s->p_dano_buf.n; i++) {
			const struct dano_ret *r = &s->p_dano_buf.r[i];
			struct dano_ret d;
			if (dano_buffer_sup(r->x, r->y, r->w, r->h, s->tw, s->th, s->escala,
			    s->transformacao, s->vsx, s->vsy, s->vsw, s->vsh, s->vdw, s->vdh, &d))
				dano_somar(&este, d.x, d.y, d.w, d.h);
		}
		/* O filtro linear de um buffer esticado mistura os vizinhos: um
		 * pixel do buffer a mais de cada lado; e preso à superfície. */
		dano_ampliar(&este, dano_folga_texel(s->tw, s->th, s->escala, s->transformacao,
		    s->vsw, s->vsh, s->vdw, s->vdh));
		dano_cortar(&este, 0, 0, s->w, s->h);
	}
	dano_limpar(&s->p_dano);
	dano_limpar(&s->p_dano_buf);
	s->dano_commit = este;
	s->dano_commit_inteiro = todo;
	if (todo) {
		s->dano_inteiro = true;
		dano_limpar(&s->dano);
	} else if (!s->dano_inteiro) {
		dano_unir(&s->dano, &este);
	}
}

void
dano_sup_na_tela(struct moldura *m, struct sup *s, float x, float y)
{
	if (s->dano_inteiro) {
		dano_somar_logico(m, x, y, s->w, s->h);
	} else {
		for (int i = 0; i < s->dano.n; i++) {
			const struct dano_ret *r = &s->dano.r[i];
			dano_somar_logico(m, x + r->x, y + r->y, r->w, r->h);
		}
	}
	s->dano_inteiro = false;
	dano_limpar(&s->dano);
}

void
dano_sup_esquecer(struct moldura *m)
{
	struct sup *s;
	wl_list_for_each(s, &m->sups, link) {
		s->dano_inteiro = false;
		dano_limpar(&s->dano);
	}
}

/* --- o controle --------------------------------------------------------- */

static size_t
listar_dano(char *buf, size_t n, const char *nome, const struct dano *d)
{
	size_t k = 0;
	int r = snprintf(buf, n, " %s=", nome);
	if (r < 0 || (size_t)r >= n)
		return n;
	k += (size_t)r;
	if (d->n == 0) {
		r = snprintf(buf + k, n - k, "-");
		return r < 0 ? n : k + (size_t)r;
	}
	for (int i = 0; i < d->n && k < n; i++) {
		r = snprintf(buf + k, n - k, "%s%d,%d,%dx%d", i ? ";" : "", d->r[i].x, d->r[i].y,
		    d->r[i].w, d->r[i].h);
		if (r < 0)
			return n;
		k += (size_t)r;
	}
	return k;
}

int
dano_listar(const struct moldura *m, char *buf, size_t n)
{
	size_t k = 0;
	if (n == 0)
		return 0;
	buf[0] = '\0';
	for (int i = 0; i < m->ntelas && k < n; i++) {
		const struct tela *t = &m->telas[i];
		int r = snprintf(buf + k, n - k, "tela %d nome=%s", i, t->nome);
		if (r < 0)
			break;
		k += (size_t)r;
		if (k < n)
			k += listar_dano(buf + k, n - k, "cena", &t->ult_cena);
		if (k < n)
			k += listar_dano(buf + k, n - k, "mistura", &t->ult_mistura);
		if (k < n)
			k += listar_dano(buf + k, n - k, "saida", &t->ult_saida);
		if (k < n)
			k += listar_dano(buf + k, n - k, "redesenho", &t->ult_redesenho);
		if (k < n) {
			char idade[16];
			if (t->ult_idade < 0)
				snprintf(idade, sizeof(idade), "-");
			else
				snprintf(idade, sizeof(idade), "%d", t->ult_idade);
			r = snprintf(buf + k, n - k, " idade=%s dano=%d\n", idade, t->ult_pct);
			if (r < 0)
				break;
			k += (size_t)r;
		}
	}
	if (k >= n) {
		k = n - 1;
		buf[k] = '\0';
	}
	return (int)k;
}
