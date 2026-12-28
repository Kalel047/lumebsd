/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * As contas da tela cheia direto na placa (o scanout direto), sem DRM, sem
 * GL e sem Wayland, para o teste de unidade (tests/direto-contas.c)
 * compilar sem placa de vídeo:
 *
 *   direto_decidir       as condições de uma tela (uma estrutura simples)
 *                        e o motivo da primeira que falhou (DIR_SIM: vai
 *                        direto)
 *   direto_motivo_nome   o motivo curto do controle (tinta, formato...)
 *   direto_pares_*       as listas de formato + modificador: a do plano
 *                        primário de uma tela, a dos recusados dela, a
 *                        tabela do feedback
 *   direto_aceito        o par vai no plano primário? (a IN_FORMATS, ou os
 *                        formatos do plano com o linear e o implícito)
 *   direto_in_formats    lê o blob da propriedade IN_FORMATS do plano
 *   direto_tabela        a tabela do feedback do linux-dmabuf (16 bytes
 *                        por par) e direto_tranche_scanout, os índices da
 *                        tranche de scanout nela
 *   direto_bufs_*        o buffer do cliente na tela e o da troca no ar:
 *                        quais saem da tela (e voltam ao programa, o
 *                        wl_buffer.release) quando cada troca termina
 */
#ifndef LUME_DIRETO_CONTAS_H
#define LUME_DIRETO_CONTAS_H

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Os do drm_fourcc.h, aqui para as contas não dependerem dele. */
#define DIRETO_MOD_LINEAR	0ull
#define DIRETO_MOD_INVALIDO	0x00ffffffffffffffull	/* o implícito */
#define DIRETO_XRGB8888		0x34325258u	/* 'XR24' */
#define DIRETO_XBGR8888		0x34324258u	/* 'XB24' */
#define DIRETO_ARGB8888		0x34325241u	/* 'AR24' */
#define DIRETO_ABGR8888		0x34324241u	/* 'AB24' */

#define DIRETO_MAX_PLANO	128	/* os pares do plano primário guardados */
#define DIRETO_MAX_RECUSADOS	16	/* os recusados de uma tela */
#define DIRETO_PAR_BYTES	16	/* um par na tabela do feedback */

/* Por que uma tela não vai direto: a primeira condição que falhou, na
 * ordem da especificação (docs/ARQUITETURA.md). */
enum direto_motivo {
	DIR_SIM,		/* vai direto */
	DIR_OUTRA_PLACA,	/* 1: a tela é de outra placa (importar, copiar) */
	DIR_SEM_CHEIA,		/* 2: a janela de cima não está em tela cheia */
	DIR_JANELA,		/* 2: outra janela por cima, entrando na tela */
	DIR_SEM_DMABUF,		/* 2: o buffer é wl_shm (ou nenhum) */
	DIR_SUBSUPERFICIE,	/* 3 */
	DIR_POPUP,		/* 3: um menu aberto (xdg_popup) */
	DIR_X11,		/* 3: uma janela solta do X11 por cima */
	DIR_CAMADA,		/* 3: uma camada top ou overlay na tela */
	DIR_MENU,		/* 3: o menu de programas (ou um painel da Ruptura) */
	DIR_ARRASTO,		/* 3: o ícone de um arrasto */
	DIR_TINTA,		/* 4: a tinta do e-ink na janela */
	DIR_ASSENTANDO,		/* 5: a viscosidade ainda assenta */
	DIR_TAMANHO,		/* 6: o buffer não tem o tamanho do modo */
	DIR_ESCALA,		/* 6: a escala do buffer não é a da tela */
	DIR_TRANSFORMACAO,	/* 6: girado, espelhado ou de cabeça para baixo */
	DIR_VIEWPORT,		/* 6: o viewporter corta ou estica */
	DIR_POSICAO,		/* 6: a superfície não está no canto da tela */
	DIR_ALFA,		/* 6: um formato com alfa, sem região opaca */
	DIR_CURSOR,		/* 7: o cursor pintado nesta tela */
	DIR_BLOQUEADA,		/* 8 */
	DIR_ANIMANDO,		/* 8: a Ruptura anima */
	DIR_FOTO,		/* 8: uma foto pedida */
	DIR_CAPTURA,		/* 8: uma captura desta tela ou da janela */
	DIR_FORMATO,		/* 9: o plano primário não aceita o par */
	DIR_RECUSADO,		/* 9: o par já foi recusado nesta tela */
	DIR_DESLIGADO,		/* 10: LUME_MOLDURA_SEM_DIRETO */
	DIR_SEM_DRM,		/* 1: sem tela (só quando todo o resto vale) */
	DIR_MODESET,		/* o modo da tela ainda vai ser ligado (um quadro composto) */
};

static inline const char *
direto_motivo_nome(enum direto_motivo m)
{
	static const char *const NOMES[] = {
		"sim", "outra-placa", "sem-cheia", "janela", "sem-dmabuf", "subsuperficie",
		"popup", "x11", "camada", "menu", "arrasto", "tinta", "assentando", "tamanho",
		"escala", "transformacao", "viewport", "posicao", "alfa", "cursor", "bloqueada",
		"animando", "foto", "captura", "formato", "recusado", "desligado", "sem-drm",
		"modeset",
	};
	if ((unsigned)m >= sizeof(NOMES) / sizeof(NOMES[0]))
		return "?";
	return NOMES[m];
}

/* O formato é a razão (o feedback de uma superfície manda a tranche de
 * scanout para o programa alocar certo). */
static inline bool
direto_so_formato(enum direto_motivo m)
{
	return m == DIR_FORMATO || m == DIR_RECUSADO;
}

/* --- os pares de formato + modificador -------------------------------- */

struct direto_par {
	uint32_t formato;
	uint64_t mod;
};

static inline bool
direto_pares_tem(const struct direto_par *p, int n, uint32_t formato, uint64_t mod)
{
	for (int i = 0; i < n; i++)
		if (p[i].formato == formato && p[i].mod == mod)
			return true;
	return false;
}

/* Um par a mais (sem repetir); false se a lista está cheia. */
static inline bool
direto_pares_por(struct direto_par *p, int *n, int max, uint32_t formato, uint64_t mod)
{
	if (direto_pares_tem(p, *n, formato, mod))
		return true;
	if (*n >= max)
		return false;
	p[*n].formato = formato;
	p[*n].mod = mod;
	(*n)++;
	return true;
}

/* O par vai no plano primário? Com a IN_FORMATS, a lista tem os pares que
 * o plano aceita; um buffer sem modificador explícito (o implícito) vai se
 * o formato está nela. Sem a propriedade, a lista tem cada formato do plano
 * com o linear e o implícito. */
static inline bool
direto_aceito(const struct direto_par *plano, int n, uint32_t formato, uint64_t mod)
{
	if (direto_pares_tem(plano, n, formato, mod))
		return true;
	if (mod != DIRETO_MOD_INVALIDO)
		return false;
	for (int i = 0; i < n; i++)
		if (plano[i].formato == formato)
			return true;
	return false;
}

/* Lê o blob da IN_FORMATS (o struct drm_format_modifier_blob do
 * drm_mode.h): version, flags, count_formats, formats_offset,
 * count_modifiers e modifiers_offset (u32 cada, desde o começo do blob);
 * os formatos (u32 cada) e os modificadores (struct drm_format_modifier:
 * formats u64, offset u32, pad u32, modifier u64; o bit k de formats é o
 * formato offset + k). Só os formatos de "quero" (nquero > 0; senão todos)
 * entram em "out". Devolve quantos pares, ou -1 se o blob está errado. */
static inline int
direto_in_formats(const void *blob, size_t n, const uint32_t *quero, int nquero,
    struct direto_par *out, int max)
{
	const uint8_t *b = blob;
	uint32_t cab[6];
	if (blob == NULL || n < sizeof(cab))
		return -1;
	memcpy(cab, b, sizeof(cab));
	uint32_t nf = cab[2], of = cab[3], nm = cab[4], om = cab[5];
	if (cab[0] != 1 || (uint64_t)of + (uint64_t)nf * 4 > n || (uint64_t)om + (uint64_t)nm * 24 > n)
		return -1;
	int k = 0;
	for (uint32_t i = 0; i < nm; i++) {
		uint64_t bits, mod;
		uint32_t desde;
		memcpy(&bits, b + om + (size_t)i * 24, 8);
		memcpy(&desde, b + om + (size_t)i * 24 + 8, 4);
		memcpy(&mod, b + om + (size_t)i * 24 + 16, 8);
		for (int bit = 0; bit < 64; bit++) {
			if (!(bits & (1ull << bit)) || (uint64_t)desde + (uint64_t)bit >= nf)
				continue;
			uint32_t f;
			memcpy(&f, b + of + ((size_t)desde + (size_t)bit) * 4, 4);
			bool serve = nquero <= 0;
			for (int q = 0; q < nquero && !serve; q++)
				serve = quero[q] == f;
			if (serve)
				direto_pares_por(out, &k, max, f, mod);
		}
	}
	return k;
}

/* --- a tabela do feedback (zwp_linux_dmabuf_feedback_v1) --------------- */

/* Os pares em "out", 16 bytes cada: o formato (u32), 4 bytes zerados e o
 * modificador (u64), na ordem nativa. Devolve os bytes escritos. */
static inline size_t
direto_tabela(const struct direto_par *p, int n, uint8_t *out, size_t cap)
{
	size_t k = 0;
	for (int i = 0; i < n && k + DIRETO_PAR_BYTES <= cap; i++) {
		memcpy(out + k, &p[i].formato, 4);
		memset(out + k + 4, 0, 4);
		memcpy(out + k + 8, &p[i].mod, 8);
		k += DIRETO_PAR_BYTES;
	}
	return k;
}

/* A tranche de scanout: os índices (na tabela) dos pares com modificador
 * explícito que o plano aceita e a tela não recusou. Devolve quantos. */
static inline int
direto_tranche_scanout(const struct direto_par *tabela, int nt, const struct direto_par *plano,
    int np, const struct direto_par *recusados, int nr, uint16_t *idx, int max)
{
	int k = 0;
	for (int i = 0; i < nt && i <= 0xffff && k < max; i++) {
		const struct direto_par *p = &tabela[i];
		if (p->mod == DIRETO_MOD_INVALIDO || !direto_pares_tem(plano, np, p->formato, p->mod) ||
		    direto_pares_tem(recusados, nr, p->formato, p->mod))
			continue;
		idx[k++] = (uint16_t)i;
	}
	return k;
}

/* --- a decisão ------------------------------------------------------------ */

/* O que se sabe de uma tela num quadro (direto.c preenche). */
struct direto_cond {
	bool drm;			/* a moldura está no DRM (não sem tela) */
	bool propria;			/* a tela é da placa que desenha (SAIDA_PROPRIA) */
	bool modo_ligado;		/* o modo dela já está ligado */
	/* 2: a janela de cima e o buffer dela */
	bool cheia;
	bool janela_por_cima;		/* outra janela visível entra na tela por cima */
	bool dmabuf;
	/* 3: o que ficaria por cima */
	bool sub, popup, x11, camada, menu, arrasto;
	/* 4 e 5 */
	float intensidade;		/* a tinta da janela */
	bool assentada;			/* viscosidade 0, ou nada assentando */
	/* 6: o buffer na tela */
	int buf_w, buf_h;		/* o buffer, em pixels */
	int modo_w, modo_h;		/* o modo da tela */
	int buf_escala;			/* wl_surface.set_buffer_scale */
	float tela_escala;
	int transformacao;		/* wl_surface.set_buffer_transform (0: normal) */
	bool invertida;			/* o dmabuf com y_invert */
	double vsx, vsy, vsw, vsh;	/* o viewporter: a fonte (vsw <= 0: nenhuma) */
	int vdw, vdh;			/* o destino (vdw <= 0: nenhum) */
	int dx, dy;			/* o canto da superfície menos o da tela (lógico) */
	bool opaca;			/* sem alfa, ou a região opaca cobre tudo */
	/* 7 e 8 */
	bool cursor_pintado;		/* o cursor é pintado nesta tela */
	bool bloqueada, animando, foto, captura;
	/* 9: o par do buffer, o plano primário e os recusados */
	uint32_t formato;
	uint64_t mod;
	const struct direto_par *plano;
	int nplano;
	const struct direto_par *recusados;
	int nrecusados;
	bool ignorar_formato;		/* (o feedback: as outras condições valem?) */
	/* 10 */
	bool desligado;			/* LUME_MOLDURA_SEM_DIRETO */
};

static inline bool
direto_perto(double a, double b)
{
	return fabs(a - b) < 0.01;
}

/* O buffer cobre a tela pixel a pixel? (A condição 6, por partes.) Com o
 * destino do viewporter, o tamanho lógico dele na escala da tela tem de
 * dar o modo (a escala fracionária: o buffer do tamanho do modo, com a
 * escala 1 e o destino no tamanho lógico); sem ele, a escala do buffer é a
 * da tela. */
static inline enum direto_motivo
direto_cobre(const struct direto_cond *c)
{
	if (c->buf_w != c->modo_w || c->buf_h != c->modo_h)
		return DIR_TAMANHO;
	if (c->vdw <= 0 && !direto_perto((double)c->buf_escala, (double)c->tela_escala))
		return DIR_ESCALA;
	if (c->transformacao != 0 || c->invertida)
		return DIR_TRANSFORMACAO;
	int e = c->buf_escala > 0 ? c->buf_escala : 1;
	if (c->vsw > 0 && (!direto_perto(c->vsx, 0) || !direto_perto(c->vsy, 0) ||
	    !direto_perto(c->vsw * e, c->buf_w) || !direto_perto(c->vsh * e, c->buf_h)))
		return DIR_VIEWPORT;
	if (c->vdw > 0 && (!direto_perto(c->vdw * (double)c->tela_escala, c->modo_w) ||
	    !direto_perto(c->vdh * (double)c->tela_escala, c->modo_h)))
		return DIR_VIEWPORT;
	if (c->dx != 0 || c->dy != 0)
		return DIR_POSICAO;
	if (!c->opaca)
		return DIR_ALFA;
	return DIR_SIM;
}

/* A primeira condição que falhou, na ordem; DIR_SIM se todas valem. Sem
 * tela (drm falso), o plano não é conferido e o motivo, se todo o resto
 * vale, é DIR_SEM_DRM. Com tudo valendo e o modo ainda desligado (o
 * primeiro quadro, a volta de outro terminal), DIR_MODESET: um quadro
 * composto liga o modo, e o seguinte pode ir direto. */
static inline enum direto_motivo
direto_decidir(const struct direto_cond *c)
{
	if (c->drm && !c->propria)
		return DIR_OUTRA_PLACA;
	if (!c->cheia)
		return DIR_SEM_CHEIA;
	if (c->janela_por_cima)
		return DIR_JANELA;
	if (!c->dmabuf)
		return DIR_SEM_DMABUF;
	if (c->sub)
		return DIR_SUBSUPERFICIE;
	if (c->popup)
		return DIR_POPUP;
	if (c->x11)
		return DIR_X11;
	if (c->camada)
		return DIR_CAMADA;
	if (c->menu)
		return DIR_MENU;
	if (c->arrasto)
		return DIR_ARRASTO;
	if (c->intensidade > 0.0f)
		return DIR_TINTA;
	if (!c->assentada)
		return DIR_ASSENTANDO;
	enum direto_motivo cobre = direto_cobre(c);
	if (cobre != DIR_SIM)
		return cobre;
	if (c->cursor_pintado)
		return DIR_CURSOR;
	if (c->bloqueada)
		return DIR_BLOQUEADA;
	if (c->animando)
		return DIR_ANIMANDO;
	if (c->foto)
		return DIR_FOTO;
	if (c->captura)
		return DIR_CAPTURA;
	if (c->drm && !c->ignorar_formato) {
		if (!direto_aceito(c->plano, c->nplano, c->formato, c->mod))
			return DIR_FORMATO;
		if (direto_pares_tem(c->recusados, c->nrecusados, c->formato, c->mod))
			return DIR_RECUSADO;
	}
	if (c->desligado)
		return DIR_DESLIGADO;
	if (!c->drm)
		return DIR_SEM_DRM;
	if (!c->modo_ligado)
		return DIR_MODESET;
	return DIR_SIM;
}

/* --- o buffer do cliente na tela ------------------------------------------- */

/*
 * Cada troca direta segura o buffer dela (uma referência), e cada
 * referência sai quando o buffer deixa a tela: quando a troca seguinte (de
 * outro buffer, do mesmo ou de um quadro composto) termina. O mesmo buffer
 * duas vezes seguidas são duas referências, e a primeira sai quando a
 * segunda troca termina. Os "solta" que as funções devolvem (até 2) são as
 * referências a largar.
 */
struct direto_bufs {
	const void *tela;		/* o buffer do cliente na tela (NULL: um composto) */
	const void *voo;		/* o da troca direta no ar */
	bool voo_direto;		/* a troca no ar é direta (com "voo") */
	bool voo_composta;		/* a troca no ar é de um quadro composto */
};

/* Uma troca direta com "b" ficou no ar (quem chama já segurou b). */
static inline void
direto_bufs_direta(struct direto_bufs *e, const void *b)
{
	e->voo = b;
	e->voo_direto = true;
	e->voo_composta = false;
}

/* Um quadro composto foi para a tela: no ar ou, com "na_tela" (o modeset,
 * que espera qualquer troca esquecida), já mostrado. */
static inline int
direto_bufs_composta(struct direto_bufs *e, bool na_tela, const void *solta[2])
{
	int n = 0;
	if (na_tela) {
		if (e->tela != NULL)
			solta[n++] = e->tela;
		if (e->voo != NULL)
			solta[n++] = e->voo;
		e->tela = e->voo = NULL;
		e->voo_direto = e->voo_composta = false;
		return n;
	}
	/* (Uma troca direta esquecida, se havia, não terminou: o modeset já
	 * a esperou.) */
	if (e->voo != NULL)
		solta[n++] = e->voo;
	e->voo = NULL;
	e->voo_direto = false;
	e->voo_composta = true;
	return n;
}

/* A troca no ar terminou: o que saiu da tela. */
static inline int
direto_bufs_virou(struct direto_bufs *e, const void *solta[2])
{
	int n = 0;
	if (e->voo_direto) {
		if (e->tela != NULL)
			solta[n++] = e->tela;
		e->tela = e->voo;
		e->voo = NULL;
		e->voo_direto = false;
	} else if (e->voo_composta) {
		if (e->tela != NULL)
			solta[n++] = e->tela;
		e->tela = NULL;
		e->voo_composta = false;
	}
	return n;
}

/* A tela saiu (ou a moldura fecha): tudo. */
static inline int
direto_bufs_tudo(struct direto_bufs *e, const void *solta[2])
{
	return direto_bufs_composta(e, true, solta);
}

#endif
