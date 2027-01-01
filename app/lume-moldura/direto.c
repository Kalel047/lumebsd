/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * A tela cheia direto na placa (o scanout direto) do lume-moldura.
 *
 * Um vídeo ou um jogo em tela cheia passa por três cópias por quadro: a
 * cena, a mistura da viscosidade e a saída. Quando a janela cobre a tela,
 * não leva tinta e nada fica por cima, o buffer do próprio programa (um
 * dmabuf) vai direto para o plano primário da placa: um page flip com o
 * framebuffer dele (motor_saida_trocar_fb), sem desenhar nada.
 *
 * A cada quadro de cada tela, direto_avaliar junta o que se sabe dela
 * (direto_cond) e as contas de direto-contas.h decidem: vai, ou o motivo
 * curto da primeira condição que falhou (o --telas mostra). Só as telas da
 * placa que desenha (SAIDA_PROPRIA); o plano primário do CRTC dela diz os
 * pares de formato + modificador que aceita (a propriedade IN_FORMATS; sem
 * ela, os formatos do plano, lineares ou implícitos). O buffer ganha o
 * framebuffer na primeira vez (dmabuf_fb); se a placa não aceita (o
 * framebuffer ou a troca), o par vai para os recusados da tela e o mesmo
 * quadro é composto.
 *
 * O buffer do programa fica na tela até a troca seguinte terminar: só
 * então o wl_buffer.release dele vai (direto_bufs_* e dmabuf_segurar).
 * Voltando a compor, desenho.c redesenha a tela inteira e o histórico da
 * viscosidade do zero (o quadro dela e o histórico estão velhos).
 *
 * LUME_MOLDURA_SEM_DIRETO desliga: toda tela compõe.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <xf86drm.h>
#include <xf86drmMode.h>

#include "moldura.h"

/* Os formatos que a moldura importa (os do dmabuf.c). */
static const uint32_t FORMATOS[] = {
	DIRETO_ARGB8888, DIRETO_XRGB8888, DIRETO_ABGR8888, DIRETO_XBGR8888,
};
#define NFORMATOS ((int)(sizeof(FORMATOS) / sizeof(FORMATOS[0])))

void
direto_iniciar(struct moldura *m)
{
	const char *e = getenv("LUME_MOLDURA_SEM_DIRETO");
	m->sem_direto = e != NULL && *e && strcmp(e, "0") != 0;
	/* O plano primário de cada CRTC só aparece na lista dos planos com os
	 * planos universais. */
	for (int p = 0; m->drm && p < m->tela.nplacas; p++)
		drmSetClientCap(m->tela.placas[p].fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
}

/* --- o plano primário da tela ----------------------------------------------- */

/* Uma propriedade de um plano pelo nome (o valor; false se não tem). */
static bool
propriedade(int fd, uint32_t plano, const char *nome, uint64_t *valor)
{
	drmModeObjectProperties *ps = drmModeObjectGetProperties(fd, plano, DRM_MODE_OBJECT_PLANE);
	bool achou = false;
	for (uint32_t k = 0; ps != NULL && k < ps->count_props && !achou; k++) {
		drmModePropertyRes *p = drmModeGetProperty(fd, ps->props[k]);
		if (p != NULL && strcmp(p->name, nome) == 0) {
			*valor = ps->prop_values[k];
			achou = true;
		}
		drmModeFreeProperty(p);
	}
	drmModeFreeObjectProperties(ps);
	return achou;
}

/* Os pares que o plano primário do CRTC da tela aceita: da IN_FORMATS, ou
 * os formatos do plano com o linear e o implícito. Sem achar o plano, o
 * formato da superfície GBM da própria moldura (que o CRTC já mostra). */
static void
ler_plano(struct moldura *m, struct tela *t)
{
	const saida_tela *st = &m->tela.telas[t->indice];
	t->dir_plano_lido = true;
	t->dir_in_formats = false;
	t->dir_nplano = 0;
	t->dir_versao++;
	if (st->placa < 0)
		return;
	int fd = m->tela.placas[st->placa].fd;
	int ic = -1;
	drmModeRes *res = drmModeGetResources(fd);
	for (int k = 0; res != NULL && k < res->count_crtcs; k++)
		if (res->crtcs[k] == st->crtc)
			ic = k;
	drmModeFreeResources(res);
	drmModePlaneRes *pr = ic >= 0 ? drmModeGetPlaneResources(fd) : NULL;
	uint32_t achado = 0;
	for (uint32_t k = 0; pr != NULL && k < pr->count_planes; k++) {
		drmModePlane *p = drmModeGetPlane(fd, pr->planes[k]);
		uint64_t tipo = 0;
		if (p != NULL && (p->possible_crtcs & (1u << ic)) &&
		    propriedade(fd, p->plane_id, "type", &tipo) && tipo == DRM_PLANE_TYPE_PRIMARY &&
		    (achado == 0 || p->crtc_id == st->crtc))
			achado = p->plane_id;
		drmModeFreePlane(p);
	}
	drmModeFreePlaneResources(pr);
	uint64_t blob = 0;
	if (achado != 0 && propriedade(fd, achado, "IN_FORMATS", &blob) && blob != 0) {
		drmModePropertyBlobRes *b = drmModeGetPropertyBlob(fd, (uint32_t)blob);
		int n = b != NULL ? direto_in_formats(b->data, b->length, FORMATOS, NFORMATOS,
		    t->dir_plano, DIRETO_MAX_PLANO) : -1;
		drmModeFreePropertyBlob(b);
		if (n >= 0) {
			t->dir_nplano = n;
			t->dir_in_formats = true;
			return;
		}
	}
	drmModePlane *p = achado != 0 ? drmModeGetPlane(fd, achado) : NULL;
	for (uint32_t k = 0; p != NULL && k < p->count_formats; k++)
		for (int f = 0; f < NFORMATOS; f++)
			if (p->formats[k] == FORMATOS[f]) {
				direto_pares_por(t->dir_plano, &t->dir_nplano, DIRETO_MAX_PLANO, FORMATOS[f],
				    DIRETO_MOD_LINEAR);
				direto_pares_por(t->dir_plano, &t->dir_nplano, DIRETO_MAX_PLANO, FORMATOS[f],
				    DIRETO_MOD_INVALIDO);
			}
	drmModeFreePlane(p);
	if (achado == 0) {
		direto_pares_por(t->dir_plano, &t->dir_nplano, DIRETO_MAX_PLANO, DIRETO_XRGB8888,
		    DIRETO_MOD_LINEAR);
		direto_pares_por(t->dir_plano, &t->dir_nplano, DIRETO_MAX_PLANO, DIRETO_XRGB8888,
		    DIRETO_MOD_INVALIDO);
	}
}

/* --- as condições ------------------------------------------------------------ */

static bool
cruza(const struct tela *t, double x, double y, double w, double h)
{
	return w > 0 && h > 0 && x < t->lx + t->lw && x + w > t->lx && y < t->ly + t->lh &&
	    y + h > t->ly;
}

/* A janela de cima entre as que são da tela (a de janelas_cheia_na_tela). */
static struct janela *
janela_de_cima(struct moldura *m, int t)
{
	struct janela *j;
	wl_list_for_each_reverse(j, &m->janelas, link)
		if (janelas_visivel(j) && telas_da_janela(m, j) == t)
			return j;
	return NULL;
}

/* Uma janela acima dela (de outra tela) que entra nesta. */
static bool
por_cima(struct moldura *m, const struct tela *t, struct janela *de)
{
	struct janela *j;
	wl_list_for_each_reverse(j, &m->janelas, link) {
		if (j == de)
			return false;
		if (!janelas_visivel(j))
			continue;
		int b = j->ssd && !j->cheia ? BARRA : 0;
		if (cruza(t, j->x - 1, j->y - b - 1, janelas_largura(j) + 2, janelas_altura(j) + b + 2))
			return true;
	}
	return false;
}

/* Uma subsuperfície visível, com buffer, em qualquer nível. */
static bool
sub_com_buffer(const struct sup *s, int nivel)
{
	const struct sub *f;
	if (nivel > 16)
		return false;
	wl_list_for_each(f, &s->subs, link)
		if (f->s != NULL && ((f->s->tem_buffer && f->s->w > 0 && f->s->h > 0) ||
		    sub_com_buffer(f->s, nivel + 1)))
			return true;
	return false;
}

/* Um menu aberto (de qualquer janela ou camada) que aparece na tela. */
static bool
popup_na_tela(struct moldura *m, const struct tela *t)
{
	struct popup *p;
	wl_list_for_each(p, &m->popups, link) {
		if (!p->mapeado || p->xs == NULL || p->xs->s == NULL || camadas_popup(p) < 0)
			continue;
		int gx, gy;
		xsup_origem(p->xs, &gx, &gy);
		const struct sup *s = p->xs->s;
		if (cruza(t, gx - p->xs->gx, gy - p->xs->gy, s->w, s->h))
			return true;
	}
	return false;
}

static bool
x11_na_tela(struct moldura *m, const struct tela *t)
{
	struct xjan *xj;
	wl_list_for_each(xj, &m->xjans, link)
		if (xj->solta && xj->mapeada_x && xj->s != NULL && xj->s->tem_buffer &&
		    cruza(t, xj->x, xj->y, xj->s->w, xj->s->h))
			return true;
	return false;
}

static bool
camada_por_cima(struct moldura *m, const struct tela *t)
{
	struct camada *c;
	wl_list_for_each(c, &m->camadas, link)
		if (c->tela == t->indice && (c->e.nivel == C_TOPO || c->e.nivel == C_CIMA) &&
		    camada_visivel(c))
			return true;
	return false;
}

static bool
arrasto_na_tela(struct moldura *m, const struct tela *t)
{
	const struct sup *ic = m->arrasto != NULL ? m->arrasto->icone : NULL;
	return ic != NULL && ic->tem_buffer &&
	    cruza(t, m->px - ic->cursor_hx, m->py - ic->cursor_hy, ic->w, ic->h);
}

enum direto_motivo
direto_avaliar(struct moldura *m, struct tela *t, struct sup **sup)
{
	struct direto_cond c;
	int i = t->indice;
	const saida_tela *st = &m->tela.telas[i];
	memset(&c, 0, sizeof(c));
	c.drm = m->drm;
	c.propria = st->caminho == SAIDA_PROPRIA;
	c.modo_ligado = st->modo_ligado;
	c.desligado = m->sem_direto;
	struct janela *j = janela_de_cima(m, i);
	struct sup *s = j != NULL ? janela_sup(j) : NULL;
	struct dmabuf *b = s != NULL && s->tem_buffer && s->gpu ? dmabuf_de(s->buf_gpu) : NULL;
	c.cheia = j != NULL && j->cheia && s != NULL;
	if (c.cheia) {
		c.janela_por_cima = por_cima(m, t, j);
		c.dmabuf = b != NULL;
		c.sub = sub_com_buffer(s, 0);
		c.popup = popup_na_tela(m, t);
		c.x11 = x11_na_tela(m, t);
		c.camada = camada_por_cima(m, t);
		c.menu = i == 0 && (m->r != NULL ? ruptura_paineis_abertos(m) : m->menu_aberto);
		c.arrasto = arrasto_na_tela(m, t);
		/* A Ruptura não pinta a tinta nas janelas. */
		c.intensidade = m->r == NULL && m->tinta_ligada ? m->tinta * j->tinta : 0.0f;
		c.assentada = m->viscosidade <= 0 || dano_vazio(&t->mistura.assentando);
		c.buf_w = s->tw;
		c.buf_h = s->th;
		c.modo_w = t->pw;
		c.modo_h = t->ph;
		c.buf_escala = s->escala > 0 ? s->escala : 1;
		c.tela_escala = t->escala;
		c.transformacao = s->transformacao;
		c.invertida = s->invertida;
		c.vsx = s->vsx;
		c.vsy = s->vsy;
		c.vsw = s->vsw;
		c.vsh = s->vsh;
		c.vdw = s->vdw;
		c.vdh = s->vdh;
		c.dx = j->x - janela_gx(j) - t->lx;
		c.dy = j->y - janela_gy(j) - t->ly;
		c.opaca = sup_opaca_inteira(s);
		c.cursor_pintado = desenho_cursor_pintado_em(m, i);
		c.bloqueada = m->bloqueada;
		c.animando = m->r != NULL && ruptura_animando(m);
		c.foto = m->foto[0] != '\0';
		c.captura = captura_quer_quadro(m, i);
		if (b != NULL) {
			int w, h;
			dmabuf_dados(b, &c.formato, &c.mod, &w, &h);
		}
		if (m->drm && c.propria && !t->dir_plano_lido)
			ler_plano(m, t);
		c.plano = t->dir_plano;
		c.nplano = t->dir_nplano;
		c.recusados = t->dir_recusados;
		c.nrecusados = t->dir_nrecusados;
	}
	enum direto_motivo r = direto_decidir(&c);
	/* Só o formato impede? (O feedback da superfície manda a tranche de
	 * scanout, para o programa alocar no que o plano aceita.) */
	t->dir_so_formato = false;
	if (direto_so_formato(r)) {
		c.ignorar_formato = true;
		enum direto_motivo sem = direto_decidir(&c);
		t->dir_so_formato = sem == DIR_SIM || sem == DIR_MODESET;
	}
	t->dir_motivo = (int)r;
	t->dir_janela = j != NULL ? j->id : 0;
	t->dir_sup_serie = s != NULL ? s->serie : 0;
	*sup = s;
	return r;
}

/* --- a troca ----------------------------------------------------------------- */

static void
recusar(struct tela *t, uint32_t formato, uint64_t mod, const char *por)
{
	if (!direto_pares_tem(t->dir_recusados, t->dir_nrecusados, formato, mod)) {
		fprintf(stderr, "lume-moldura: %s: a placa recusou o buffer direto %.4s:0x%llx (%s): "
		    "compondo\n", t->nome, (const char *)&formato, (unsigned long long)mod, por);
		direto_pares_por(t->dir_recusados, &t->dir_nrecusados, DIRETO_MAX_RECUSADOS, formato,
		    mod);
		t->dir_versao++;
	}
	t->dir_motivo = DIR_RECUSADO;
	t->dir_so_formato = true;
}

static void
largar(const void *solta[2], int n)
{
	for (int k = 0; k < n; k++)
		dmabuf_largar((struct dmabuf *)(uintptr_t)solta[k]);
}

int
direto_trocar(struct moldura *m, struct tela *t, struct sup *s)
{
	int i = t->indice;
	struct dmabuf *b = s != NULL ? dmabuf_de(s->buf_gpu) : NULL;
	if (b == NULL || !motor_saida_pode_trocar_fb(&m->tela, i))
		return 0;
	uint32_t formato;
	uint64_t mod;
	int w, h;
	dmabuf_dados(b, &formato, &mod, &w, &h);
	uint32_t fb = dmabuf_fb(m, b, m->tela.telas[i].placa);
	if (fb == 0) {
		recusar(t, formato, mod, "o framebuffer");
		return 0;
	}
	if (motor_saida_trocar_fb(&m->tela, i, fb) > 0) {
		dmabuf_segurar(b);
		direto_bufs_direta(&t->dir_bufs, b);
		t->dir_fb_voo = fb;
		t->dir_ativo = true;
		t->diretos++;
		return 1;
	}
	int e = m->tela.telas[i].erro;
	if (e == EACCES || e == EPERM || e == EINTR || e == EAGAIN || e == EBUSY) {
		fprintf(stderr, "lume-moldura: %s\n", motor_saida_erro());
		return -1;
	}
	recusar(t, formato, mod, strerror(e));
	return 0;
}

void
direto_composta(struct moldura *m, struct tela *t, int r)
{
	const void *solta[2];
	if (!m->drm || r < 0)
		return;
	largar(solta, direto_bufs_composta(&t->dir_bufs, r == 0, solta));
	if (r == 0)
		t->dir_fb = t->dir_fb_voo = 0;
}

void
direto_virou(struct moldura *m, struct tela *t)
{
	const void *solta[2];
	if (!m->drm)
		return;
	const saida_tela *st = &m->tela.telas[t->indice];
	largar(solta, direto_bufs_virou(&t->dir_bufs, solta));
	t->dir_fb = st->fora_na_tela ? t->dir_fb_voo : 0;
}

void
direto_tela_saiu(struct moldura *m, struct tela *t)
{
	const void *solta[2];
	(void)m;
	largar(solta, direto_bufs_tudo(&t->dir_bufs, solta));
	t->dir_fb = t->dir_fb_voo = 0;
	t->dir_ativo = false;
}

void
direto_fechar(struct moldura *m)
{
	for (int i = 0; i < m->ntelas; i++)
		direto_tela_saiu(m, &m->telas[i]);
}

/* --- o feedback e o controle ------------------------------------------------- */

int
direto_scanout_da_sup(struct moldura *m, const struct sup *s, uint32_t *chave)
{
	*chave = 0;
	if (s == NULL || s->serie == 0 || !m->drm)
		return -1;
	for (int i = 0; i < m->ntelas; i++) {
		const struct tela *t = &m->telas[i];
		if (t->dir_sup_serie != s->serie || !t->dir_in_formats ||
		    m->tela.telas[i].caminho != SAIDA_PROPRIA)
			continue;
		/* Indo direto, ou só pelo formato: a tranche fica (tirá-la de
		 * quem já aloca certo faria o programa voltar ao de antes). */
		if (t->dir_motivo != DIR_SIM && t->dir_motivo != DIR_MODESET && !t->dir_so_formato)
			continue;
		*chave = (t->id << 16) ^ t->dir_versao;
		return i;
	}
	return -1;
}

int
direto_contar(const struct moldura *m)
{
	int n = 0;
	for (int i = 0; i < m->ntelas; i++)
		n += m->telas[i].dir_ativo;
	return n;
}

int
direto_listar(const struct moldura *m, const struct tela *t, char *buf, size_t n)
{
	(void)m;
	if (t->dir_ativo || t->dir_motivo == DIR_SIM)
		return snprintf(buf, n, "direto:sim(%d) diretos=%u fb_direto=%u", t->dir_janela,
		    t->diretos, t->dir_fb);
	return snprintf(buf, n, "direto:nao(%s) diretos=%u fb_direto=%u",
	    direto_motivo_nome((enum direto_motivo)t->dir_motivo), t->diretos, t->dir_fb);
}
