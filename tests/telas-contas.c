/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * As contas das saídas do lume-motor (saida-contas.h), sem placa de vídeo:
 * a escolha da placa principal, o PCI do FreeBSD, o caminho de cada tela
 * (a própria placa, importar, copiar), o ritmo de cada tela e a diferença
 * entre duas leituras dos conectores (o hotplug). No CI, no passo do
 * compositor:
 *
 *   cc -std=c11 -O2 -Wall -Wextra -Werror -Iapp/lume-motor \
 *       -o telas-contas tests/telas-contas.c && ./telas-contas
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "saida-contas.h"

static int falhas, casos;

static void
conferir(bool ok, const char *o_que)
{
	casos++;
	if (ok) {
		printf("ok: %s\n", o_que);
	} else {
		printf("FALHOU: %s\n", o_que);
		falhas++;
	}
}

static void
principal(void)
{
	/* O notebook com a NVIDIA: card0 a Intel (boot, com a tela interna),
	 * card1 a NVIDIA (com o HDMI). */
	struct saida_placa_info p[3] = {
		{ "card0", true, true, 1 },
		{ "card1", true, false, 1 },
		{ "card2", false, false, 0 },
	};
	conferir(saida_placa_principal(p, 3, NULL) == 0, "a placa de boot desenha");
	conferir(saida_placa_principal(p, 3, "") == 0, "a chave vazia não muda nada");
	conferir(saida_placa_principal(p, 3, "card1") == 1, "placa = card1 escolhe a outra");
	conferir(saida_placa_principal(p, 3, "/dev/dri/card1") == 1, "placa = /dev/dri/card1 também");
	conferir(saida_placa_principal(p, 3, "card2") == 0, "uma placa que não abriu não vale (a de boot)");
	conferir(saida_placa_principal(p, 3, "card7") == 0, "uma que não existe também não");
	/* Sem a de boot: a primeira com monitor; sem monitor nenhum, a
	 * primeira que abriu. */
	struct saida_placa_info q[3] = {
		{ "card0", true, false, 0 },
		{ "card1", true, false, 2 },
		{ "card2", true, false, 1 },
	};
	conferir(saida_placa_principal(q, 3, NULL) == 1, "sem a de boot, a primeira com monitor");
	q[1].ligados = q[2].ligados = 0;
	conferir(saida_placa_principal(q, 3, NULL) == 0, "sem monitor nenhum, a primeira que abriu");
	q[0].aberta = q[1].aberta = q[2].aberta = false;
	conferir(saida_placa_principal(q, 3, NULL) == -1, "nenhuma abriu: -1");
	conferir(saida_placa_principal(q, 0, NULL) == -1, "nenhuma placa: -1");
	/* Uma de boot que não abriu fica de fora. */
	struct saida_placa_info r[2] = {
		{ "card0", false, true, 1 },
		{ "card1", true, false, 1 },
	};
	conferir(saida_placa_principal(r, 2, NULL) == 1, "a de boot que não abriu fica de fora");
}

static void
dbsf(void)
{
	conferir(saida_dbsf_casar("slot=0 function=0 dbsf=pci0:1:0:0 handle=\\_SB_.PCI0.PEG0",
	    0, 1, 0, 0), "o dbsf do vgapci casa com o PCI da placa");
	conferir(!saida_dbsf_casar("slot=2 function=0 dbsf=pci0:0:2:0", 0, 1, 0, 0),
	    "outro barramento não casa");
	conferir(saida_dbsf_casar("slot=2 function=0 dbsf=pci0:0:2:0", 0, 0, 2, 0),
	    "a integrada (0:2:0) casa com ela");
	conferir(!saida_dbsf_casar("slot=2 function=0", 0, 0, 2, 0), "sem o dbsf, não casa");
	conferir(!saida_dbsf_casar(NULL, 0, 0, 2, 0), "sem nada, não casa");
	conferir(saida_dbsf_casar("dbsf=pci1:65:0:1", 1, 65, 0, 1), "o domínio e a função contam");
}

static void
caminho(void)
{
	conferir(saida_caminho_escolher(true, false, false) == SAIDA_PROPRIA,
	    "na placa principal: ela mesma");
	conferir(saida_caminho_escolher(true, false, true) == SAIDA_PROPRIA,
	    "na principal, mesmo que importe: ela mesma");
	conferir(saida_caminho_escolher(false, true, false) == SAIDA_PROPRIA,
	    "outra placa com o mesmo contexto: ela mesma");
	conferir(saida_caminho_escolher(false, false, true) == SAIDA_IMPORTAR,
	    "outra placa, o teste de importar passou: importar");
	conferir(saida_caminho_escolher(false, false, false) == SAIDA_COPIAR,
	    "outra placa, não importa: copiar");
	conferir(strcmp(saida_caminho_nome(SAIDA_IMPORTAR), "importar") == 0 &&
	    strcmp(saida_caminho_nome(SAIDA_COPIAR), "copiar") == 0 &&
	    strcmp(saida_caminho_nome(SAIDA_PROPRIA), "propria") == 0 &&
	    strcmp(saida_caminho_nome(SAIDA_SEM_TELA), "sem-tela") == 0, "os nomes do --estado");
}

static bool
perto(double a, double b)
{
	return a > b - 1e-6 && a < b + 1e-6;
}

static void
ritmo(void)
{
	/* 60 Hz: um quadro a cada 16,67 ms; 20 Hz: a cada 50 ms. */
	conferir(perto(saida_ritmo_falta(60, 1000, 1000), 1000.0 / 60), "60 Hz, logo depois: 16,67 ms");
	conferir(perto(saida_ritmo_falta(20, 1010, 1000), 40), "20 Hz, 10 ms depois: faltam 40");
	conferir(saida_ritmo_falta(20, 1060, 1000) == 0, "20 Hz, 60 ms depois: já pode");
	conferir(perto(saida_ritmo_falta(0, 1000, 1000), 1000.0 / 60), "sem hz: 60");
	conferir(saida_quadros_em(60, 1000) == 60 && saida_quadros_em(20, 1000) == 20 &&
	    saida_quadros_em(144, 500) == 72, "quadros num intervalo (60, 20, 144 Hz)");
	conferir(saida_quadros_em(30, 0) == 0 && saida_quadros_em(30, -5) == 0, "intervalo vazio");
	/* Duas telas desenhando sem parar, cada uma no relógio dela: num
	 * segundo de 1 ms em 1 ms, a de 60 Hz faz o triplo da de 20 Hz. */
	double u60 = -1e9, u20 = -1e9;
	int q60 = 0, q20 = 0;
	for (double t = 0; t < 1000; t += 1) {
		if (saida_ritmo_falta(60, t, u60) <= 0.5) {
			q60++;
			u60 = t;
		}
		if (saida_ritmo_falta(20, t, u20) <= 0.5) {
			q20++;
			u20 = t;
		}
	}
	char o[128];
	snprintf(o, sizeof(o), "duas telas no relógio: 60 Hz fez %d, 20 Hz fez %d", q60, q20);
	conferir(q60 >= 57 && q60 <= 61 && q20 >= 19 && q20 <= 21, o);
}

static struct saida_conector
con(int placa, uint32_t id, const char *nome, int w, int h, int mhz, const char *modelo)
{
	struct saida_conector c;
	memset(&c, 0, sizeof(c));
	c.placa = placa;
	c.conector = id;
	snprintf(c.nome, sizeof(c.nome), "%s", nome);
	c.w = w;
	c.h = h;
	c.mhz = mhz;
	snprintf(c.modelo, sizeof(c.modelo), "%s", modelo);
	return c;
}

static void
diferenca(void)
{
	struct saida_conector a[2] = {
		con(0, 77, "eDP-1", 2560, 1600, 165000, "painel"),
		con(1, 90, "HDMI-A-1", 1920, 1080, 60000, "Dell"),
	};
	struct saida_conector b[3];
	bool sai[2], entra[3];

	/* Nada mudou. */
	b[0] = a[1];
	b[1] = a[0];
	conferir(saida_diferenca(a, 2, b, 2, sai, entra) == 0 && !sai[0] && !sai[1] &&
	    !entra[0] && !entra[1], "a mesma leitura (noutra ordem): nada muda");
	/* O HDMI foi tirado. */
	b[0] = a[0];
	conferir(saida_diferenca(a, 2, b, 1, sai, entra) == 1 && !sai[0] && sai[1] && !entra[0],
	    "o HDMI tirado: a tela dele sai");
	/* Um DP ligado na NVIDIA. */
	b[0] = a[0];
	b[1] = a[1];
	b[2] = con(1, 91, "DP-1", 2560, 1440, 144000, "LG");
	conferir(saida_diferenca(a, 2, b, 3, sai, entra) == 1 && !sai[0] && !sai[1] && entra[2] &&
	    !entra[0] && !entra[1], "um DP ligado: uma tela entra");
	/* Outro monitor no mesmo conector: sai um, entra outro. */
	b[0] = a[0];
	b[1] = con(1, 90, "HDMI-A-1", 3840, 2160, 60000, "Samsung");
	conferir(saida_diferenca(a, 2, b, 2, sai, entra) == 2 && sai[1] && entra[1],
	    "outro monitor no mesmo HDMI: sai e entra");
	/* O mesmo conector noutra placa não é o mesmo. */
	b[0] = a[0];
	b[1] = con(0, 90, "HDMI-A-1", 1920, 1080, 60000, "Dell");
	conferir(saida_diferenca(a, 2, b, 2, sai, entra) == 2, "o mesmo número noutra placa é outro");
	/* Sem tela (placa -1): pelo nome. */
	struct saida_conector v[1] = { con(-1, 0, "Virtual-2", 1280, 800, 30000, "") };
	struct saida_conector w[1] = { con(-1, 5, "Virtual-2", 1280, 800, 30000, "") };
	conferir(saida_diferenca(v, 1, w, 1, sai, entra) == 0, "sem tela, o nome é que conta");
	/* Tudo saiu. */
	conferir(saida_diferenca(a, 2, b, 0, sai, entra) == 2 && sai[0] && sai[1],
	    "nenhum monitor: as duas saem");
}

static void
caixas(void)
{
	struct saida_caixa c = saida_caixa_dos(NULL, 0, 640, 480);
	conferir(c.x0 == 0 && c.y0 == 0 && c.x1 == 640 && c.y1 == 480, "sem retângulos: a tela inteira");
	int r[] = { 10, 20, 30, 40, 600, 470, 100, 100 };
	c = saida_caixa_dos(r, 2, 640, 480);
	conferir(c.x0 == 10 && c.y0 == 20 && c.x1 == 640 && c.y1 == 480,
	    "dois retângulos: a caixa de todos, presa à tela");
	int fora[] = { 700, 500, 10, 10 };
	conferir(saida_caixa_vazia(saida_caixa_dos(fora, 1, 640, 480)), "um retângulo fora: nada");
	struct saida_caixa a = { 0, 0, 10, 10 }, b = { 50, 60, 70, 80 }, v = { 0, 0, 0, 0 };
	c = saida_caixa_unir(a, b);
	conferir(c.x0 == 0 && c.y1 == 80 && saida_caixa_unir(v, b).x0 == 50 &&
	    saida_caixa_unir(a, v).x1 == 10, "a união de duas caixas (e com a vazia)");
	int egl[8];
	int n = saida_dano_egl(r, 2, 640, 480, egl);
	conferir(n == 2 && egl[0] == 10 && egl[1] == 420 && egl[2] == 30 && egl[3] == 40 &&
	    egl[5] == 0 && egl[6] == 40 && egl[7] == 10, "para o EGL: contados de baixo, presos à tela");
	conferir(saida_dano_egl(fora, 1, 640, 480, egl) == 0, "para o EGL: o de fora sai");
}

int
main(void)
{
	principal();
	dbsf();
	caminho();
	ritmo();
	diferenca();
	caixas();
	printf("%d casos, %d falha(s)\n", casos, falhas);
	return falhas == 0 ? 0 : 1;
}
