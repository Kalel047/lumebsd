/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * O cursor por hardware do lume-moldura.
 *
 * Com a tela (DRM/KMS), o cursor vai no plano do cursor de cada CRTC: mover
 * o mouse vira uma chamada de posição ao driver (drmModeMoveCursor), sem
 * desenhar o quadro. A imagem (a seta da moldura, a do programa ou uma do
 * tema dos cursores, quadro a quadro na animação) só vai de novo quando
 * muda: num buffer GBM do tamanho que a placa aceita (DRM_CAP_CURSOR_WIDTH
 * e HEIGHT, ou 64 x 64), com a imagem no canto e o resto transparente;
 * dois por tela, alternados, para não escrever no que está na tela.
 *
 * Com vários monitores, cada um tem o seu plano: o cursor aparece em cada
 * tela que a imagem cruza (perto da divisa, nas duas), na escala dela.
 *
 * Volta a ser pintado no quadro (desenho.c, o passo 5):
 *   - sem tela, ou com "cursor = software" (ou LUME_MOLDURA_CURSOR=software);
 *   - quando a placa recusa a imagem ou a posição: até o fim da sessão;
 *   - enquanto a imagem do programa não serve para o plano (um dmabuf, um
 *     formato que não é ARGB8888 nem XRGB8888, ou grande demais na escala
 *     de uma tela). Com outra imagem, tenta de novo.
 * Nunca os dois ao mesmo tempo: ao voltar para o plano, ele só aparece
 * depois de um quadro sem o cursor pintado.
 *
 * As contas (copiar, a seta, a escala, onde fica em cada tela) estão em
 * cursor-contas.h, sem DRM, para o teste de unidade.
 */
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <gbm.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include <wayland-server-core.h>
#include <wayland-server-protocol.h>

#include "moldura.h"
#include "cursor-contas.h"
#include "xcursor-contas.h"

/* A imagem que vale agora (formas.c: nenhuma, a seta, a do programa ou
 * uma do tema). */
#define IMG_NENHUMA	CI_NENHUMA
#define IMG_SETA	CI_SETA
#define IMG_CLIENTE	CI_CLIENTE
#define IMG_TEMA	CI_TEMA

/* O maior cursor de programa que guardamos (o resto não cabe em placa
 * nenhuma). */
#define MAX_GUARDADO	512

/* O mesmo critério do passo 5 do desenho (desenho_cursor_imagem). */
static int
imagem_de(struct moldura *m)
{
	return (int)formas_revisar(m);
}

bool
cursor_em_hardware(const struct moldura *m)
{
	return m->cur_modo == CURSOR_HARDWARE && !m->cur_imagem_queda;
}

const char *
cursor_modo_nome(const struct moldura *m)
{
	if (m->cur_modo == CURSOR_SOFTWARE)
		return "software";
	return cursor_em_hardware(m) ? "hardware" : "queda";
}

/* O erro de uma chamada do libdrm (umas devolvem -errno, outras -1). */
static int
erro_de(int r)
{
	return r == -1 ? errno : -r;
}

/* --- a imagem numa tela ----------------------------------------------------- */

/* O tamanho e o ponto quente da imagem de agora na escala de uma tela. */
static void
tamanho_em(const struct moldura *m, const struct tela *t, int *w, int *h, int *hx, int *hy)
{
	/* (Do tema, sem o quadro: a revisão seguinte troca; até lá, a seta.) */
	const struct xcursor_quadro *q = m->cur_tipo == IMG_TEMA ? formas_quadro(m) : NULL;
	if (m->cur_tipo == IMG_SETA || (m->cur_tipo == IMG_TEMA && q == NULL)) {
		cursor_seta_tamanho(t->escala, w, h, hx, hy);
		return;
	}
	if (m->cur_tipo == IMG_TEMA) {
		/* A imagem do tema tem ct_escala pixels por lógico. */
		cursor_escalar(q->w, q->h, q->hx, q->hy, t->escala / m->ct_escala, w, h, hx, hy);
		return;
	}
	const struct sup *s = m->cursor;
	int eb = s->escala > 0 ? s->escala : 1;
	if (s->vdw > 0 || s->vsw > 0) {
		/* Com o viewporter, o tamanho lógico manda (o desenho estica a
		 * textura inteira nele). */
		*w = (int)ceilf((float)s->w * t->escala - 0.001f);
		*h = (int)ceilf((float)s->h * t->escala - 0.001f);
		*hx = (int)lroundf((float)s->cursor_hx * t->escala);
		*hy = (int)lroundf((float)s->cursor_hy * t->escala);
		return;
	}
	/* O ponto quente do set_cursor é em coordenadas da superfície: nos
	 * pixels do buffer, vezes a escala dele. */
	cursor_escalar(s->cur_w, s->cur_h, s->cursor_hx * eb, s->cursor_hy * eb,
	    t->escala / (float)eb, w, h, hx, hy);
}

/* A imagem de agora vai no plano? (NULL: vai; senão, por que não.) */
static const char *
imagem_falta(const struct moldura *m)
{
	if (m->cur_tipo == IMG_NENHUMA)
		return NULL;
	if (m->cur_tipo == IMG_CLIENTE && m->cursor->cur_px == NULL)
		return m->cursor->cur_falta ? m->cursor->cur_falta : "sem pixels";
	for (int i = 0; i < m->ntelas; i++) {
		int w, h, hx, hy;
		tamanho_em(m, &m->telas[i], &w, &h, &hx, &hy);
		if (!cursor_cabe(w, h, m->cur_lim_w, m->cur_lim_h))
			return "maior que o plano";
	}
	return NULL;
}

/* Os pixels do plano de uma tela (lim_w x lim_h, a imagem no canto). */
static bool
preparar(const struct moldura *m, const struct tela *t, uint8_t *plano, int *hx, int *hy)
{
	int w, h;
	tamanho_em(m, t, &w, &h, hx, hy);
	if (!cursor_cabe(w, h, m->cur_lim_w, m->cur_lim_h))
		return false;
	uint8_t *img = malloc((size_t)w * (size_t)h * 4);
	if (img == NULL)
		return false;
	const struct xcursor_quadro *q = m->cur_tipo == IMG_TEMA ? formas_quadro(m) : NULL;
	if (m->cur_tipo == IMG_SETA || (m->cur_tipo == IMG_TEMA && q == NULL)) {
		cursor_seta(img, w, h, t->escala, m->papel, m->cor_tinta, true);
	} else if (m->cur_tipo == IMG_TEMA) {
		/* Os pixels do tema já estão em B, G, R, A pré-multiplicado. */
		if (w == q->w && h == q->h)
			memcpy(img, q->px, (size_t)w * (size_t)h * 4);
		else
			cursor_redimensionar(q->px, q->w, q->h, img, w, h);
	} else {
		const struct sup *s = m->cursor;
		if (w == s->cur_w && h == s->cur_h)
			memcpy(img, s->cur_px, (size_t)w * (size_t)h * 4);
		else
			cursor_redimensionar(s->cur_px, s->cur_w, s->cur_h, img, w, h);
	}
	cursor_colocar(plano, m->cur_lim_w, m->cur_lim_h, img, w, h);
	free(img);
	return true;
}

/* --- as chamadas ao driver -------------------------------------------------- */

static void esconder_todas(struct moldura *m);

/* A placa da tela "i": o cursor de uma tela vai no plano da placa dela. */
static int
fd_da_tela(const struct moldura *m, int i)
{
	int p = m->tela.telas[i].placa;
	return p >= 0 ? m->tela.placas[p].fd : -1;
}

static struct gbm_device *
gbm_da_tela(const struct moldura *m, int i)
{
	int p = m->tela.telas[i].placa;
	return p >= 0 ? m->tela.placas[p].gbm : NULL;
}

/* O plano espera, em todas as telas, um quadro sem o cursor pintado. */
static void
nao_pronto(struct moldura *m)
{
	for (int i = 0; i < m->ntelas; i++)
		m->telas[i].cur_pronto = false;
}

/* A placa recusou: o cursor pintado até o fim da sessão. */
static void
cair(struct moldura *m, const char *o_que, int e)
{
	fprintf(stderr, "lume-moldura: o cursor por hardware falhou (%s: %s); "
	    "o cursor volta a ser pintado no quadro\n", o_que, strerror(e));
	esconder_todas(m);
	m->cur_modo = CURSOR_QUEDA;
	desenho_agendar(m);
}

/* Uma chamada falhou: false se é para parar (caiu, ou perdeu a tela). */
static bool
conferir(struct moldura *m, int r, const char *o_que)
{
	if (r == 0) {
		m->cur_funcionou = true;
		return true;
	}
	int e = erro_de(r);
	/* Sem o "master" (a troca de terminal no meio): a volta reenvia. */
	if (m->cur_funcionou && (e == EACCES || e == EPERM || e == EINTR || e == EAGAIN)) {
		nao_pronto(m);
		return false;
	}
	cair(m, o_que, e);
	return false;
}

static void
esconder(struct moldura *m, struct tela *t)
{
	if (!t->cur_visivel)
		return;
	drmModeSetCursor(fd_da_tela(m, t->indice), m->tela.telas[t->indice].crtc, 0, 0, 0);
	t->cur_visivel = false;
	t->cur_serie = 0;
}

static void
esconder_todas(struct moldura *m)
{
	if (!m->vt_ativa)
		return;
	for (int i = 0; i < m->ntelas; i++)
		esconder(m, &m->telas[i]);
}

/* A imagem de agora no plano de uma tela. */
static bool
mandar_imagem(struct moldura *m, struct tela *t)
{
	size_t tam = (size_t)m->cur_lim_w * (size_t)m->cur_lim_h * 4;
	uint8_t *plano = malloc(tam);
	int hx, hy;
	if (plano == NULL)
		return false;
	if (!preparar(m, t, plano, &hx, &hy)) {
		free(plano);
		return false;
	}
	int prox = 1 - t->cur_bo_atual;
	if (gbm_da_tela(m, t->indice) == NULL) {
		/* Uma placa sem GBM (só mostra, pelos buffers burros): sem o
		 * buffer do plano, o cursor é pintado. */
		free(plano);
		cair(m, "gbm da placa", ENODEV);
		return false;
	}
	if (t->cur_bo[prox] == NULL)
		t->cur_bo[prox] = gbm_bo_create(gbm_da_tela(m, t->indice), (uint32_t)m->cur_lim_w,
		    (uint32_t)m->cur_lim_h, GBM_FORMAT_ARGB8888, GBM_BO_USE_CURSOR | GBM_BO_USE_WRITE);
	if (t->cur_bo[prox] == NULL) {
		free(plano);
		if (!m->cur_funcionou)
			cair(m, "gbm_bo_create", errno ? errno : ENOMEM);
		return false;
	}
	/* O passo das linhas do buffer pode ser maior que a largura. */
	uint32_t passo = gbm_bo_get_stride(t->cur_bo[prox]);
	size_t linha = (size_t)m->cur_lim_w * 4;
	if (passo > linha) {
		uint8_t *largo = calloc((size_t)m->cur_lim_h, passo);
		if (largo == NULL) {
			free(plano);
			return false;
		}
		for (int y = 0; y < m->cur_lim_h; y++)
			memcpy(largo + (size_t)y * passo, plano + (size_t)y * linha, linha);
		free(plano);
		plano = largo;
		tam = (size_t)m->cur_lim_h * passo;
	}
	int r = gbm_bo_write(t->cur_bo[prox], plano, tam);
	free(plano);
	if (r != 0) {
		cair(m, "gbm_bo_write", errno ? errno : EIO);
		return false;
	}
	uint32_t crtc = m->tela.telas[t->indice].crtc;
	uint32_t alca = gbm_bo_get_handle(t->cur_bo[prox]).u32;
	r = drmModeSetCursor2(fd_da_tela(m, t->indice), crtc, alca, (uint32_t)m->cur_lim_w,
	    (uint32_t)m->cur_lim_h, hx > 0 ? hx : 0, hy > 0 ? hy : 0);
	if (r != 0 && (erro_de(r) == ENOSYS || erro_de(r) == EINVAL))
		r = drmModeSetCursor(fd_da_tela(m, t->indice), crtc, alca, (uint32_t)m->cur_lim_w,
		    (uint32_t)m->cur_lim_h);
	if (!conferir(m, r, "drmModeSetCursor"))
		return false;
	t->cur_bo_atual = prox;
	t->cur_serie = m->cur_serie;
	t->cur_escala = t->escala;
	t->cur_visivel = true;
	t->cur_x = t->cur_y = INT_MIN;	/* a posição vai em seguida */
	return true;
}

/* O plano de cada tela como deve estar agora: a imagem só se mudou, a
 * posição só se andou. */
static void
aplicar(struct moldura *m)
{
	/* Apagada (a ociosidade), o plano fica escondido até acender. */
	if (m->cur_modo != CURSOR_HARDWARE || !m->vt_ativa || m->apagada)
		return;
	if (m->cur_imagem_queda) {
		esconder_todas(m);
		return;
	}
	for (int i = 0; i < m->ntelas && m->cur_modo == CURSOR_HARDWARE; i++) {
		struct tela *t = &m->telas[i];
		int w, h, hx, hy, x, y;
		/* O modo desta tela ainda não ligou, ou um quadro sem o cursor
		 * pintado ainda não chegou a ela. */
		if (!m->tela.telas[i].modo_ligado || !t->cur_pronto)
			continue;
		if (m->cur_tipo == IMG_NENHUMA) {
			esconder(m, t);
			continue;
		}
		tamanho_em(m, t, &w, &h, &hx, &hy);
		if (!cursor_na_tela(m->px, m->py, t->lx, t->ly, t->pw, t->ph, t->escala,
		    w, h, hx, hy, &x, &y)) {
			esconder(m, t);
			continue;
		}
		if (!t->cur_visivel || t->cur_serie != m->cur_serie || t->cur_escala != t->escala)
			if (!mandar_imagem(m, t))
				return;
		if (x != t->cur_x || y != t->cur_y) {
			int r = drmModeMoveCursor(fd_da_tela(m, i), m->tela.telas[i].crtc, x, y);
			if (!conferir(m, r, "drmModeMoveCursor"))
				return;
			t->cur_x = x;
			t->cur_y = y;
		}
	}
}

/* --- a vida do cursor ------------------------------------------------------- */

void
cursor_iniciar(struct moldura *m)
{
	const char *e = getenv("LUME_MOLDURA_CURSOR");
	bool software = m->cur_software;
	uint64_t v;

	/* A variável vence o arquivo (~/.config/lume/moldura). */
	if (e != NULL && *e)
		software = strcmp(e, "software") == 0;
	m->cur_lim_w = m->cur_lim_h = 64;
	m->cur_tipo = -1;
	if (!m->drm || software || m->tela.gbm == NULL) {
		m->cur_modo = CURSOR_SOFTWARE;
		return;
	}
	/* O plano de cada placa: o menor serve em todas. */
	for (int p = 0; p < m->tela.nplacas; p++) {
		int w = 64, h = 64, fd = m->tela.placas[p].fd;
		if (drmGetCap(fd, DRM_CAP_CURSOR_WIDTH, &v) == 0 && v > 0 && v <= 1024)
			w = (int)v;
		if (drmGetCap(fd, DRM_CAP_CURSOR_HEIGHT, &v) == 0 && v > 0 && v <= 1024)
			h = (int)v;
		if (p == 0 || w < m->cur_lim_w)
			m->cur_lim_w = w;
		if (p == 0 || h < m->cur_lim_h)
			m->cur_lim_h = h;
	}
	m->cur_modo = CURSOR_HARDWARE;
	/* O plano só depois do primeiro quadro (o modeset). */
	nao_pronto(m);
	cursor_atualizar(m);
}

void
cursor_atualizar(struct moldura *m)
{
	if (m->cur_modo != CURSOR_HARDWARE) {
		/* Pintado: só a revisão do tema (a animação liga ou para). */
		formas_revisar(m);
		return;
	}
	int tipo = imagem_de(m);
	const struct sup *s = tipo == IMG_CLIENTE ? m->cursor : NULL;
	/* A série: a do commit da superfície, ou a do tema (outra imagem ou
	 * outro quadro da animação). */
	unsigned ss = s ? s->cur_serie : tipo == IMG_TEMA ? m->ct_serie : 0;
	int hx = s ? s->cursor_hx : 0, hy = s ? s->cursor_hy : 0;
	if (tipo != m->cur_tipo || s != m->cur_sup || ss != m->cur_sup_serie ||
	    hx != m->cur_hx || hy != m->cur_hy) {
		/* Uma imagem nova. */
		bool antes = cursor_em_hardware(m);
		m->cur_tipo = tipo;
		m->cur_sup = s;
		m->cur_sup_serie = ss;
		m->cur_hx = hx;
		m->cur_hy = hy;
		if (++m->cur_serie == 0)
			m->cur_serie = 1;
		const char *falta = imagem_falta(m);
		m->cur_imagem_queda = falta != NULL;
		if (falta != NULL && !m->cur_avisou_imagem) {
			fprintf(stderr, "lume-moldura: um cursor não vai no plano da placa (%s): "
			    "pintado no quadro enquanto ele durar\n", falta);
			m->cur_avisou_imagem = true;
		}
		if (antes != cursor_em_hardware(m)) {
			/* Do plano para o pintado: esconde já. Do pintado para o
			 * plano: o plano só depois de um quadro sem o pintado. */
			if (m->cur_imagem_queda)
				esconder_todas(m);
			else
				nao_pronto(m);
			desenho_agendar(m);
		}
	}
	aplicar(m);
}

void
cursor_quadro_enviado(struct moldura *m, int tela, bool na_tela)
{
	if (m->cur_modo != CURSOR_HARDWARE || tela < 0 || tela >= m->ntelas)
		return;
	/* Este quadro saiu sem o cursor pintado? (Só um quadro de cada tela
	 * fica no ar por vez: a troca seguinte dela espera esta terminar.) */
	m->telas[tela].cur_limpo = cursor_em_hardware(m);
	if (na_tela)
		cursor_quadro_saiu(m, tela);
}

void
cursor_quadro_saiu(struct moldura *m, int tela)
{
	if (m->cur_modo != CURSOR_HARDWARE || tela < 0 || tela >= m->ntelas)
		return;
	struct tela *t = &m->telas[tela];
	if (t->cur_pronto || m->cur_imagem_queda || !t->cur_limpo)
		return;
	t->cur_pronto = true;
	aplicar(m);
}

void
cursor_religar(struct moldura *m)
{
	/* A animação do tema volta (ela para com a tela apagada). */
	formas_revisar(m);
	if (m->cur_modo != CURSOR_HARDWARE)
		return;
	/* O modeset da volta pode apagar o plano: tudo de novo, depois do
	 * primeiro quadro (cursor_quadro_saiu). */
	for (int i = 0; i < m->ntelas; i++) {
		struct tela *t = &m->telas[i];
		t->cur_serie = 0;
		t->cur_visivel = true;	/* não sabe: esconder manda de novo */
		t->cur_x = t->cur_y = INT_MIN;
		t->cur_pronto = false;
		t->cur_limpo = false;
	}
}

void
cursor_apagar(struct moldura *m)
{
	if (m->cur_modo != CURSOR_HARDWARE)
		return;
	/* Os monitores desligam: o cursor some deles junto (alguns drivers
	 * mantêm o plano aceso com o DPMS). Acender passa por
	 * cursor_religar. */
	esconder_todas(m);
}

void
cursor_fechar(struct moldura *m)
{
	if (!m->drm || m->cur_modo == CURSOR_SOFTWARE)
		return;
	/* Antes de devolver a tela: nenhum CRTC com o nosso cursor. */
	if (m->vt_ativa)
		for (int i = 0; i < m->ntelas; i++)
			drmModeSetCursor(fd_da_tela(m, i), m->tela.telas[i].crtc, 0, 0, 0);
	for (int i = 0; i < m->ntelas; i++) {
		struct tela *t = &m->telas[i];
		t->cur_visivel = false;
		for (int k = 0; k < 2; k++)
			if (t->cur_bo[k] != NULL) {
				gbm_bo_destroy(t->cur_bo[k]);
				t->cur_bo[k] = NULL;
			}
	}
	m->cur_modo = CURSOR_SOFTWARE;
}

void
cursor_tela_saiu(struct moldura *m, int i)
{
	/* O plano dela vazio e os buffers dele soltos (o CRTC é desligado
	 * pelo lume-motor logo depois). */
	struct tela *t = &m->telas[i];
	if (m->drm && m->vt_ativa && t->cur_visivel)
		drmModeSetCursor(fd_da_tela(m, i), m->tela.telas[i].crtc, 0, 0, 0);
	for (int k = 0; k < 2; k++)
		if (t->cur_bo[k] != NULL) {
			gbm_bo_destroy(t->cur_bo[k]);
			t->cur_bo[k] = NULL;
		}
	t->cur_visivel = false;
}

/* --- os pixels do programa -------------------------------------------------- */

void
cursor_guardar(struct sup *s, struct wl_resource *buf)
{
	struct moldura *m = s->m;
	if (m->cur_modo != CURSOR_HARDWARE)
		return;
	/* Uma superfície de cursor, ou uma sem papel ainda (um programa pode
	 * desenhar o cursor antes do set_cursor). */
	if (s->papel != P_CURSOR && s->papel != P_NENHUM)
		return;
	free(s->cur_px);
	s->cur_px = NULL;
	s->cur_w = s->cur_h = 0;
	s->cur_falta = NULL;
	if (++m->cur_contador == 0)
		m->cur_contador = 1;
	s->cur_serie = m->cur_contador;
	struct wl_shm_buffer *shm = buf != NULL ? wl_shm_buffer_get(buf) : NULL;
	if (shm == NULL) {
		s->cur_falta = "dmabuf, sem pixels na CPU";
		return;
	}
	int w = wl_shm_buffer_get_width(shm), h = wl_shm_buffer_get_height(shm);
	int passo = wl_shm_buffer_get_stride(shm);
	uint32_t formato = wl_shm_buffer_get_format(shm);
	if (!cursor_formato_serve(formato)) {
		s->cur_falta = "formato do wl_shm";
		return;
	}
	if (w <= 0 || h <= 0 || w > MAX_GUARDADO || h > MAX_GUARDADO || passo < w * 4) {
		s->cur_falta = "maior que o plano";
		return;
	}
	s->cur_px = malloc((size_t)w * (size_t)h * 4);
	if (s->cur_px == NULL) {
		s->cur_falta = "sem memória";
		return;
	}
	/* Agora: o buffer volta ao programa logo depois do commit. */
	wl_shm_buffer_begin_access(shm);
	cursor_copiar(s->cur_px, wl_shm_buffer_get_data(shm), w, h, passo, formato);
	wl_shm_buffer_end_access(shm);
	s->cur_w = w;
	s->cur_h = h;
}

void
cursor_sup_morreu(struct sup *s)
{
	free(s->cur_px);
	s->cur_px = NULL;
}
