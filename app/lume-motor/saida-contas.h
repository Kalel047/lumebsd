/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * As contas das saídas do lume-motor (saida.c) e das telas do lume-moldura
 * que não precisam de placa de vídeo: sem DRM, sem GBM, sem EGL, para o
 * teste de unidade (tests/telas-contas.c) compilar em qualquer lugar.
 *
 *   saida_placa_principal   qual placa desenha (a da configuração, a de
 *                           boot, a primeira com monitor, a primeira)
 *   saida_dbsf_casar        o "dbsf=pciD:B:S:F" do FreeBSD é este PCI?
 *   saida_caminho_escolher  como uma tela de outra placa recebe o quadro
 *   saida_caminho_nome      o nome do caminho (o --estado)
 *   saida_ritmo_falta       quanto falta para o próximo quadro de uma tela
 *   saida_quadros_em        quantos quadros uma tela faz num intervalo
 *   saida_diferenca         os monitores que saíram e os que chegaram
 *   saida_caixa_dos         a caixa do dano de um quadro (os retângulos que
 *                           a moldura manda), presa à tela
 *   saida_caixa_unir        a caixa que cobre duas (o que falta num buffer
 *                           de outra placa: o dano desde que ele foi escrito)
 *   saida_dano_egl          os retângulos para o EGL (contados de baixo)
 */
#ifndef LUME_SAIDA_CONTAS_H
#define LUME_SAIDA_CONTAS_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Como uma tela recebe o quadro. */
enum saida_caminho {
	SAIDA_SEM_TELA,		/* um framebuffer comum, sem DRM (os testes) */
	SAIDA_PROPRIA,		/* a placa da tela desenha (a principal) */
	SAIDA_IMPORTAR,		/* PRIME: os buffers da placa da tela, importados */
	SAIDA_COPIAR,		/* buffers burros na placa da tela, glReadPixels */
};

static inline const char *
saida_caminho_nome(enum saida_caminho c)
{
	switch (c) {
	case SAIDA_SEM_TELA:
		return "sem-tela";
	case SAIDA_PROPRIA:
		return "propria";
	case SAIDA_IMPORTAR:
		return "importar";
	case SAIDA_COPIAR:
		return "copiar";
	}
	return "?";
}

/* O que se sabe de uma placa na hora de escolher a principal. */
struct saida_placa_info {
	const char *nome;	/* card0, card1... */
	bool aberta;		/* abriu e é KMS (tem EGL pelo GBM) */
	bool boot;		/* a placa de boot (boot_vga, default_vgapci_unit) */
	int ligados;		/* os conectores com monitor */
};

/*
 * A placa que desenha: a que a configuração escolhe ("placa = card1"), se
 * abriu; senão a de boot, se abriu; senão a primeira que abriu com um
 * monitor ligado; senão a primeira que abriu. -1 se nenhuma abriu.
 */
static inline int
saida_placa_principal(const struct saida_placa_info *p, int n, const char *escolha)
{
	if (escolha != NULL && escolha[0] != '\0') {
		/* "card1" ou "/dev/dri/card1" */
		const char *e = strrchr(escolha, '/');
		e = e != NULL ? e + 1 : escolha;
		for (int i = 0; i < n; i++)
			if (p[i].aberta && p[i].nome != NULL && strcmp(p[i].nome, e) == 0)
				return i;
	}
	for (int i = 0; i < n; i++)
		if (p[i].aberta && p[i].boot)
			return i;
	for (int i = 0; i < n; i++)
		if (p[i].aberta && p[i].ligados > 0)
			return i;
	for (int i = 0; i < n; i++)
		if (p[i].aberta)
			return i;
	return -1;
}

/*
 * O FreeBSD diz onde está cada vgapci em dev.vgapci.N.%location, como
 * "slot=0 function=0 dbsf=pci0:1:0:0 handle=...": casa com o PCI da placa
 * DRM (domínio, barramento, slot, função).
 */
static inline bool
saida_dbsf_casar(const char *local, int dominio, int bus, int dev, int func)
{
	const char *p = local != NULL ? strstr(local, "dbsf=pci") : NULL;
	int d, b, s, f;
	if (p == NULL || sscanf(p + 8, "%d:%d:%d:%d", &d, &b, &s, &f) != 4)
		return false;
	return d == dominio && b == bus && s == dev && f == func;
}

/*
 * Como uma tela recebe o quadro, nesta ordem: na placa principal, ela
 * mesma; numa outra placa que pudesse usar o mesmo contexto (raro: um
 * EGLContext não passa de um EGLDisplay a outro; o lume-motor não tenta),
 * também; senão importar, se o teste de importação passou; senão copiar,
 * que sempre funciona.
 */
static inline enum saida_caminho
saida_caminho_escolher(bool mesma_placa, bool mesmo_contexto, bool importa)
{
	if (mesma_placa || mesmo_contexto)
		return SAIDA_PROPRIA;
	if (importa)
		return SAIDA_IMPORTAR;
	return SAIDA_COPIAR;
}

/*
 * Sem a troca de página (sem tela), o ritmo de uma tela é o relógio: o
 * próximo quadro sai 1/hz depois do último. Devolve quantos ms faltam (0:
 * já pode).
 */
static inline double
saida_ritmo_falta(float hz, double agora_ms, double ultimo_ms)
{
	double periodo = 1000.0 / (hz > 0 ? hz : 60.0f);
	double f = periodo - (agora_ms - ultimo_ms);
	return f > 0 ? f : 0;
}

/* Quantos quadros uma tela de hz faz em "ms" desenhando sem parar. */
static inline int
saida_quadros_em(float hz, double ms)
{
	if (ms <= 0)
		return 0;
	return (int)(ms * (hz > 0 ? hz : 60.0f) / 1000.0 + 1e-9);
}

/* Um monitor, para comparar duas leituras dos conectores. */
struct saida_conector {
	int placa;		/* o índice da placa (-1: sem tela, pelo nome) */
	uint32_t conector;
	char nome[32];
	int w, h;
	int mhz;		/* a taxa em mHz */
	char modelo[64];
};

static inline bool
saida_conector_igual(const struct saida_conector *a, const struct saida_conector *b)
{
	if (a->placa != b->placa)
		return false;
	if (a->placa >= 0 && a->conector != b->conector)
		return false;
	if (a->placa < 0 && strcmp(a->nome, b->nome) != 0)
		return false;
	/* Outro monitor no mesmo conector (outro modo, outro modelo) é outra
	 * tela. */
	return a->w == b->w && a->h == b->h && a->mhz == b->mhz &&
	    strcmp(a->modelo, b->modelo) == 0;
}

/*
 * A diferença entre as telas de agora (na) e os monitores lidos agora
 * (nb): sai[i] para cada tela que não está mais; entra[k] para cada
 * monitor que ainda não é tela. Devolve quantas mudanças.
 */
static inline int
saida_diferenca(const struct saida_conector *atuais, int na, const struct saida_conector *lidos,
    int nb, bool *sai, bool *entra)
{
	int n = 0;
	for (int i = 0; i < na; i++) {
		sai[i] = true;
		for (int k = 0; k < nb; k++)
			if (saida_conector_igual(&atuais[i], &lidos[k]))
				sai[i] = false;
		n += sai[i];
	}
	for (int k = 0; k < nb; k++) {
		entra[k] = true;
		for (int i = 0; i < na; i++)
			if (saida_conector_igual(&atuais[i], &lidos[k]))
				entra[k] = false;
		n += entra[k];
	}
	return n;
}

/* --- o dano de um quadro (o que mudou desde o anterior) ------------------ */

/* Uma caixa em pixels da tela, contados de cima: [x0, x1) x [y0, y1);
 * vazia se x1 <= x0 ou y1 <= y0. */
struct saida_caixa {
	int x0, y0, x1, y1;
};

static inline bool
saida_caixa_vazia(struct saida_caixa c)
{
	return c.x1 <= c.x0 || c.y1 <= c.y0;
}

static inline struct saida_caixa
saida_caixa_unir(struct saida_caixa a, struct saida_caixa b)
{
	if (saida_caixa_vazia(a))
		return b;
	if (saida_caixa_vazia(b))
		return a;
	return (struct saida_caixa){ a.x0 < b.x0 ? a.x0 : b.x0, a.y0 < b.y0 ? a.y0 : b.y0,
	    a.x1 > b.x1 ? a.x1 : b.x1, a.y1 > b.y1 ? a.y1 : b.y1 };
}

/* A caixa dos "n" retângulos (x, y, w, h, de cima para baixo) de uma tela
 * w x h, presa a ela; sem retângulos (ret NULL ou n <= 0), a tela
 * inteira. */
static inline struct saida_caixa
saida_caixa_dos(const int *ret, int n, int w, int h)
{
	if (ret == NULL || n <= 0)
		return (struct saida_caixa){ 0, 0, w, h };
	struct saida_caixa c = { 0, 0, 0, 0 };
	for (int i = 0; i < n; i++) {
		const int *r = ret + 4 * i;
		struct saida_caixa e = { r[0], r[1], r[0] + r[2], r[1] + r[3] };
		if (e.x0 < 0)
			e.x0 = 0;
		if (e.y0 < 0)
			e.y0 = 0;
		if (e.x1 > w)
			e.x1 = w;
		if (e.y1 > h)
			e.y1 = h;
		c = saida_caixa_unir(c, e);
	}
	return saida_caixa_vazia(c) ? (struct saida_caixa){ 0, 0, 0, 0 } : c;
}

/* Os retângulos para eglSwapBuffersWithDamage: x, y, w, h com a origem
 * embaixo (o y invertido), presos à tela; devolve quantos ficaram. */
static inline int
saida_dano_egl(const int *ret, int n, int w, int h, int *egl)
{
	int k = 0;
	for (int i = 0; i < n; i++) {
		const int *r = ret + 4 * i;
		struct saida_caixa c = saida_caixa_dos(r, 1, w, h);
		if (saida_caixa_vazia(c))
			continue;
		egl[4 * k] = c.x0;
		egl[4 * k + 1] = h - c.y1;
		egl[4 * k + 2] = c.x1 - c.x0;
		egl[4 * k + 3] = c.y1 - c.y0;
		k++;
	}
	return k;
}

#endif
