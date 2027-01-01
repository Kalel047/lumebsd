/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * A Ruptura: a outra interface do lume-moldura, ao lado da Lume (o papel e
 * a tinta do e-ink). Um desktop de vidro escuro com poucos traços do
 * modernismo brasileiro, desenhado a partir do "Manual de design da
 * Ruptura" (docs/RUPTURA.md): a barra de comando no alto, a doca embaixo, a
 * coluna de widgets à direita, o Início por cima da doca e as janelas com
 * moldura de vidro, os botões à esquerda e o miolo opaco.
 *
 * O servidor é o mesmo (os protocolos, o Xwayland, as telas, o teclado e o
 * mouse); daqui saem só o desenho e as peças da área de trabalho. As ideias
 * de peso vêm do compositor do KNOTEN (knoten-glas): o papel de parede é
 * desfocado uma vez e guardado, as sombras são uma conta e não um
 * desfoque, e só o que muda é redesenhado (a cápsula da hora, os widgets a
 * cada 5 segundos, a barra quando a janela da frente muda). Nenhum código
 * de outro projeto: tudo escrito aqui, a partir das medidas do manual.
 *
 * O desenho:
 *   - as formas (retângulos de cantos redondos, círculos, traços, sombras,
 *     o vidro e o azulejo) são contas de distância num shader só (FS_FORMA);
 *   - as letras vêm do lume-motor, em curvas, como máscara: tinta sobre o
 *     branco, sem fibras; FS_MASCARA vira a cobertura em creme;
 *   - o papel de parede é geométrico, feito na GPU na partida (FS_PAPEL), e a
 *     cópia desfocada (10 px, saturação 160%) é a que aparece no vidro.
 */
#include <ctype.h>
#include <ifaddrs.h>
#include <math.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <net/if.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#ifdef __FreeBSD__
#include <sys/sysctl.h>
#endif
#ifdef __linux__
#include <linux/if_link.h>
#endif

#include <wayland-server-core.h>

#include "moldura.h"
#include "cursor-shape-v1-protocol.h"

/* --- os tokens do manual ----------------------------------------------------- */

#define COR(r, g, b)	{ (r) / 255.0f, (g) / 255.0f, (b) / 255.0f }

static const float FUNDO[3] = COR(0x10, 0x12, 0x18);
static const float TEXTO[3] = COR(0xF0, 0xE6, 0xD2);
static const float LINHA_BARRA[3] = COR(0x28, 0x78, 0xE6);
static const float VERMELHO[3] = COR(0xD6, 0x45, 0x2E);
static const float OCRE[3] = COR(0xD9, 0xA4, 0x41);
static const float VERDE[3] = COR(0x4E, 0x9A, 0x72);
static const float JACARANDA[3] = COR(0x6B, 0x44, 0x30);
/* As cores dos ícones que não são tokens (o manual as lista: laranja,
 * roxo, terracota, grafite). */
static const float LARANJA[3] = COR(0xE0, 0x7B, 0x39);
static const float ROXO[3] = COR(0x7A, 0x4E, 0x8C);
static const float TERRACOTA[3] = COR(0xB5, 0x54, 0x3A);
static const float GRAFITE[3] = COR(0x3A, 0x3F, 0x47);

#define A_VIDRO_BARRA	0.59f
#define A_VIDRO_DOCA	0.55f
#define A_VIDRO_JANELA	0.40f
#define A_VIDRO_TEXTO	0.55f	/* vidro com texto: nunca menos (contraste) */
#define A_TEXTO_APOIO	0.60f

/* --- a grade -------------------------------------------------------------- */

#define R_BARRA		32
#define R_COLUNA	250
#define R_COLUNA_MARGEM	16
#define R_ESPACO_W	12
#define R_DOCA_H	74
#define R_DOCA_BORDA	8
#define R_ICONE		48
#define R_ICONE_FOLGA	14
#define R_TITULO	34
#define R_BORDA		6
#define R_CANTO		7
#define R_INICIO_W	620
#define R_INICIO_COLS	6
#define R_INICIO_ICONE	46
#define R_INICIO_CELULA	82
#define R_MENU_W	220
#define R_MENU_ITEM	30
#define R_AJ_LINHA	44	/* uma linha dos ajustes dos widgets */
#define R_AJ_TOPO	96
#define R_COLUNA_MAX	1000	/* a altura da textura da coluna */
#define R_BOTAO		13	/* os botões de janela */
#define R_BOTAO_PASSO	21	/* 13 px e 8 px de folga */

#define MAX_DOCA	32
#define MAX_EMBAIXO	8

/* --- os shaders ---------------------------------------------------------- */

#define GLSL "#version 300 es\nprecision highp float;\n"

/* Uma forma por desenho: o retângulo de cantos redondos (caixa, raio), com
 * o modo dizendo como pintar. Tudo sai com o alfa pré-multiplicado. */
static const char FS_FORMA[] = GLSL
    "uniform vec4 caixa;\n"
    "uniform float raio;\n"
    "uniform float pixel;\n"
    "uniform int modo;\n"		/* 0 cheio, 1 vidro, 2 sombra, 3 traço, 4 azulejo */
    "uniform vec4 cor;\n"		/* em cima (rgb e alfa) */
    "uniform vec4 cor2;\n"		/* embaixo (o degradê) */
    "uniform float tinta;\n"
    "uniform float tinta2;\n"		/* a tinta acima de "corte" (o título) */
    "uniform float corte;\n"
    "uniform int brilho;\n"		/* 0 nada, 1 vidro, 2 metade de cima, 3 corte de vidro */
    "uniform vec4 borda;\n"
    "uniform vec4 fio;\n"
    "uniform float sombra;\n"
    "uniform vec4 seg;\n"
    "uniform float largura;\n"
    "uniform sampler2D papel;\n"
    "uniform vec4 telaR;\n"
    "uniform int desfoque;\n"		/* 1: o papel desfocado; 0: só translúcido */
    "uniform vec3 fundo;\n"
    "uniform vec4 embaixo[8];\n"
    "uniform int nembaixo;\n"
    "uniform float opac;\n"
    /* sobre outra janela, o vidro com texto não pode ficar ralo: a tinta
     * mínima ali (o painel inteiro, ou só acima do corte) */
    "uniform float sobre_min;\n"
    "uniform float sobre_min_topo;\n"		/* a abertura do painel (o esmaecer) */
    "in vec2 vPos;\n"
    "out vec4 saida;\n"
    "float caixa_d(vec2 p, vec4 c, float r) {\n"
    "    vec2 q = abs(p - c.xy - c.zw * 0.5) - c.zw * 0.5 + r;\n"
    "    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;\n"
    "}\n"
    "vec4 sobre(vec4 de_cima, vec4 base) { return de_cima + base * (1.0 - de_cima.a); }\n"
    "void main() {\n"
    "    vec2 p = vPos;\n"
    "    if (modo == 2) {\n"
    "        float d = caixa_d(p, caixa, raio);\n"
    "        float a = cor.a * (1.0 - smoothstep(-sombra * 0.35, sombra, d));\n"
    /* só por fora: o vidro por cima não escurece */
    "        a *= clamp(caixa_d(p, caixa - vec4(0.0, sombra * 0.16, 0.0, 0.0), raio) / pixel + 0.5, 0.0, 1.0);\n"
    "        saida = vec4(0.0, 0.0, 0.0, a) * opac;\n"
    "        return;\n"
    "    }\n"
    "    if (modo == 3) {\n"
    "        vec2 a = seg.xy, b = seg.zw, pa = p - a, ba = b - a;\n"
    "        float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);\n"
    "        float d = length(pa - ba * h) - largura * 0.5;\n"
    "        float k = clamp(0.5 - d / pixel, 0.0, 1.0) * cor.a;\n"
    "        saida = vec4(cor.rgb * k, k) * opac;\n"
    "        return;\n"
    "    }\n"
    "    float d = caixa_d(p, caixa, raio);\n"
    "    float cob = clamp(0.5 - d / pixel, 0.0, 1.0);\n"
    "    if (cob <= 0.0) discard;\n"
    "    float ty = clamp((p.y - caixa.y) / max(caixa.w, 1.0), 0.0, 1.0);\n"
    "    vec4 c;\n"
    "    if (modo == 1) {\n"
    "        float t = p.y < corte ? tinta2 : tinta;\n"
    "        bool sobre_janela = false;\n"
    "        for (int i = 0; i < 8; i++) {\n"
    "            if (i >= nembaixo) break;\n"
    "            vec4 e = embaixo[i];\n"
    "            if (p.x >= e.x && p.x < e.x + e.z && p.y >= e.y && p.y < e.y + e.w) sobre_janela = true;\n"
    "        }\n"
    "        if (sobre_janela) t = max(t, p.y < corte ? max(sobre_min, sobre_min_topo) : sobre_min);\n"
    "        if (desfoque == 1 && !sobre_janela) {\n"
    "            vec2 uv = vec2((p.x - telaR.x) / telaR.z, 1.0 - (p.y - telaR.y) / telaR.w);\n"
    "            vec3 f = texture(papel, uv).rgb;\n"
    "            c = vec4(mix(f, fundo, t), 1.0);\n"
    "        } else {\n"
    "            c = vec4(fundo * t, t);\n"
    "        }\n"
    "    } else if (modo == 4) {\n"
    /* o azulejo: módulos quadrados com um quarto de círculo, a altura da
     * faixa; a orientação gira a cada módulo, um em cada cinco em ocre */
    "        float m = caixa.w;\n"
    "        vec2 q = (p - caixa.xy) / m;\n"
    "        float i = floor(q.x);\n"
    "        vec2 f = fract(q);\n"
    "        int o = int(mod(i, 4.0));\n"
    "        vec2 canto = o == 0 ? vec2(0.0, 1.0) : o == 1 ? vec2(1.0, 1.0) : o == 2 ? vec2(1.0, 0.0) : vec2(0.0, 0.0);\n"
    "        float r = length(f - canto);\n"
    "        float dentro = clamp((1.0 - r) * m / pixel + 0.5, 0.0, 1.0);\n"
    "        vec3 tom = mod(i, 5.0) == 2.0 ? cor2.rgb : cor.rgb;\n"
    "        vec4 base = vec4(fundo * 0.55, 0.55);\n"
    "        c = sobre(vec4(tom * cor.a * dentro, cor.a * dentro), base);\n"
    "    } else {\n"
    "        vec4 a = vec4(cor.rgb * cor.a, cor.a), b = vec4(cor2.rgb * cor2.a, cor2.a);\n"
    "        c = mix(a, b, ty);\n"
    "    }\n"
    "    if (brilho == 1) {\n"
    "        float y = p.y - caixa.y;\n"
    "        float g = y < 30.0 ? mix(0.20, 0.06, y / 30.0) * (1.0 - smoothstep(26.0, 30.0, y)) : 0.0;\n"
    "        float dg = (p.x - caixa.x) / max(caixa.z, 1.0) + ty * 1.4;\n"
    "        g += 0.07 * (1.0 - smoothstep(0.0, 0.16, abs(dg - 0.55)));\n"
    "        c = sobre(vec4(vec3(g), g), c);\n"
    "    } else if (brilho == 2 && ty < 0.5) {\n"
    "        float g = mix(0.65, 0.06, ty * 2.0) * 0.6;\n"
    "        c = sobre(vec4(vec3(g), g), c);\n"
    "    } else if (brilho == 3) {\n"
    "        float g = ty < 0.5 ? 0.10 : -0.06;\n"
    "        c = g > 0.0 ? sobre(vec4(vec3(g), g), c) : vec4(c.rgb * (1.0 + g), c.a);\n"
    "    }\n"
    "    if (borda.a > 0.0) {\n"
    "        float anel = clamp(0.5 - d / pixel, 0.0, 1.0) - clamp(0.5 - (d + 1.0) / pixel, 0.0, 1.0);\n"
    "        float k = borda.a * anel;\n"
    "        c = sobre(vec4(borda.rgb * k, k), c);\n"
    "    }\n"
    "    if (fio.a > 0.0) {\n"
    "        float y = p.y - caixa.y;\n"
    "        float k = fio.a * (step(1.0, y) - step(2.0, y)) * clamp(-d - 1.0, 0.0, 1.0);\n"
    "        c = sobre(vec4(fio.rgb * k, k), c);\n"
    "    }\n"
    "    saida = c * cob * opac;\n"
    "}\n";

/* As letras do motor (tinta sobre o branco) viram a cobertura de uma cor. */
static const char FS_MASCARA[] = GLSL
    "uniform sampler2D tex;\n"
    "uniform vec4 cor;\n"
    "in vec2 vUv;\n"
    "out vec4 saida;\n"
    "void main() {\n"
    "    float a = clamp((1.0 - texture(tex, vUv).r) / (1.0 - 28.0 / 255.0), 0.0, 1.0) * cor.a;\n"
    "    saida = vec4(cor.rgb * a, a);\n"
    "}\n";

/* O papel de parede da Ruptura: escuro, com geometria concreta (um quarto
 * de círculo grande, o quadrado vermelho, uma faixa de azulejo, um traço
 * verde). Nenhuma obra copiada: só o vocabulário (círculo, quadrado, linha). */
static const char FS_PAPEL[] = GLSL
    "uniform vec2 tam;\n"
    "uniform vec3 fundo, vermelho, ocre, verde, jacaranda, creme;\n"
    "in vec2 vUv;\n"
    "out vec4 saida;\n"
    "float quadro(vec2 p, vec2 c, vec2 h) { vec2 q = abs(p - c) - h; return max(q.x, q.y); }\n"
    "void main() {\n"
    "    vec2 p = vUv * tam;\n"
    "    float u = tam.y;\n"
    /* o fundo, um pouco mais claro embaixo à esquerda */
    "    vec3 c = fundo * (1.0 + 0.22 * (1.0 - clamp(length((p - vec2(0.0, u)) / u), 0.0, 1.0)));\n"
    /* o quarto de círculo em jacarandá, no canto de baixo */
    "    float r = length(p - vec2(0.0, u));\n"
    "    c = mix(c, jacaranda, 0.38 * clamp((u * 0.46 - r) * 0.8, 0.0, 1.0));\n"
    /* o arco ocre, fino, dentro dele */
    "    c = mix(c, ocre, 0.80 * clamp(1.0 - abs(r - u * 0.34) / (u * 0.012), 0.0, 1.0));\n"
    /* o círculo em linha creme e o quadrado vermelho que o toca */
    "    vec2 o = vec2(tam.x * 0.40, u * 0.40);\n"
    "    float rc = length(p - o);\n"
    "    c = mix(c, creme, 0.20 * clamp(1.4 - abs(rc - u * 0.15), 0.0, 1.0));\n"
    "    float q = quadro(p, o + vec2(u * 0.106, -u * 0.106), vec2(u * 0.032));\n"
    "    c = mix(c, vermelho, clamp(0.5 - q, 0.0, 1.0));\n"
    /* o traço verde */
    "    float t = quadro(p, vec2(tam.x * 0.40, u * 0.74), vec2(u * 0.12, u * 0.004));\n"
    "    c = mix(c, verde, 0.85 * clamp(0.5 - t, 0.0, 1.0));\n"
    /* a faixa de azulejo: módulos quadrados com um quarto de círculo */
    "    float m = u * 0.026;\n"
    "    vec2 a = vec2(tam.x * 0.07, u * 0.16);\n"
    "    if (p.y > a.y && p.y < a.y + m && p.x > a.x && p.x < a.x + m * 12.0) {\n"
    "        vec2 f = (p - a) / m;\n"
    "        float i = floor(f.x);\n"
    "        vec2 g = fract(f);\n"
    "        float k = mod(i, 4.0);\n"
    "        vec2 canto = k == 0.0 ? vec2(0.0, 1.0) : k == 1.0 ? vec2(1.0, 1.0) : k == 2.0 ? vec2(1.0, 0.0) : vec2(0.0);\n"
    "        float dentro = clamp((1.0 - length(g - canto)) * m + 0.5, 0.0, 1.0);\n"
    "        c = mix(c, creme, 0.05);\n"
    "        c = mix(c, mod(i, 5.0) == 2.0 ? ocre : creme, 0.24 * dentro);\n"
    "    }\n"
    "    saida = vec4(c, 1.0);\n"
    "}\n";

/* O desfoque guardado: gaussiano separável, numa cópia pequena; a última
 * passada leva a saturação a 160%. */
static const char FS_DESFOQUE[] = GLSL
    "uniform sampler2D tex;\n"
    "uniform vec2 passo;\n"
    "uniform float saturacao;\n"
    "in vec2 vUv;\n"
    "out vec4 saida;\n"
    "void main() {\n"
    "    const float w[5] = float[5](0.2270, 0.1945, 0.1216, 0.0540, 0.0162);\n"
    "    vec3 c = texture(tex, vUv).rgb * w[0];\n"
    "    for (int i = 1; i < 5; i++) {\n"
    "        c += texture(tex, vUv + passo * float(i)).rgb * w[i];\n"
    "        c += texture(tex, vUv - passo * float(i)).rgb * w[i];\n"
    "    }\n"
    "    float l = dot(c, vec3(0.2126, 0.7152, 0.0722));\n"
    "    saida = vec4(mix(vec3(l), c, saturacao), 1.0);\n"
    "}\n";

/* --- o estado ------------------------------------------------------------- */

/* Uma textura de letras (máscara), com o motor do tamanho dela. */
struct rtex {
	GLuint tex;
	motor *mot;
	int w, h;		/* lógicos */
	char chave[1024];	/* o que está desenhado (para não redesenhar) */
};

enum peca_doca {
	D_INICIO,
	D_DIVISOR,
	D_PROGRAMA,
	D_LIXEIRA,
};

struct item_doca {
	enum peca_doca tipo;
	int prog;		/* em m->progs, ou -1 (aberto sem .desktop) */
	struct janela *j;	/* uma janela dele (a de cima), se está aberto */
	char app[128];
	int x;			/* relativo à doca */
};

/* Os widgets que a coluna pode mostrar, na ordem do catálogo. */
enum widget {
	W_RELOGIO,
	W_DESEMPENHO,
	W_REDE,
	W_BATERIA,
	W_CALENDARIO,
	W_VIDRO,
	W_N
};

static const struct {
	const char *id, *nome, *sobre;
} WIDGETS[W_N] = {
	[W_RELOGIO] = { "relogio", "Relógio", "A hora e a data" },
	[W_DESEMPENHO] = { "desempenho", "Desempenho", "Processador, memória e disco" },
	[W_REDE] = { "rede", "Rede", "A conexão e o tráfego agora" },
	[W_BATERIA] = { "bateria", "Bateria", "A carga e quanto tempo ainda dura" },
	[W_CALENDARIO] = { "calendario", "Calendário", "O mês, com o dia de hoje marcado" },
	[W_VIDRO] = { "vidro", "Vidro", "Como o vidro está sendo composto" },
};

enum menu_barra {
	MB_NENHUM,
	MB_JANELA,
	MB_AJUDA,
};

struct ruptura {
	GLuint p_forma, p_mascara, p_papel, p_desfoque;
	GLuint tex_papel, tex_desfocado;
	int papel_w, papel_h;		/* o papel é da tela principal */
	motor_fonte *f_texto, *f_semi, *f_largo;
	struct rtex barra, hora, widgets, inicio, menut, ajt;

	/* a doca */
	struct item_doca doca[MAX_DOCA];
	int ndoca, doca_w;
	bool doca_suja;

	/* o Início e os menus da barra */
	double inicio_t0, menu_t0;
	bool inicio_era;
	enum menu_barra menu;
	struct janela *menu_janela;
	bool confirmar;		/* "Desligar o computador?" */
	int x_janela, x_ajuda, w_janela, w_ajuda;	/* os rótulos da barra */
	int x_som, x_rede, x_hora, w_hora;

	/* os widgets */
	struct wl_event_source *t_widgets;
	long cp[5];
	bool tem_cp;
	float cpu, mem, disco, temp;
	double mem_usada, mem_total;
	char rede_nome[IF_NAMESIZE], rede_ip[64];
	unsigned long long rx, tx;
	double rx_taxa, tx_taxa, t_rede;
	bool tem_temp, tem_rede;
	bool tem_bat, bat_carregando, bat_tomada;
	int bat_pct, bat_min;		/* bat_min < 0: o sistema não diz */

	/* a coluna: a ordem de todos e quais aparecem (ruptura-widgets) */
	int w_ordem[W_N];
	bool w_ligado[W_N];
	bool ajustes;			/* a tela de ajustes dos widgets */
	int aj_sel;
	double aj_t0;
	char usuario[128];
};

static void pecas_ajustes(struct moldura *m);
static bool dentro(double x, double y, float a, float b, float c, float d);
static void ajustes_abrir(struct moldura *m);

/* --- utilidades ----------------------------------------------------------- */

static bool
existe(const char *prog)
{
	const char *caminho = getenv("PATH");
	char c[1024], p[PATH_MAX];
	if (prog[0] == '/')
		return access(prog, X_OK) == 0;
	snprintf(c, sizeof(c), "%s", caminho ? caminho : "/usr/bin:/bin:/usr/local/bin");
	for (char *ctx, *d = strtok_r(c, ":", &ctx); d; d = strtok_r(NULL, ":", &ctx)) {
		snprintf(p, sizeof(p), "%s/%s", d, prog);
		if (access(p, X_OK) == 0)
			return true;
	}
	return false;
}

static motor_fonte *
fonte(const char *const *nomes)
{
	static const char *pastas[] = {
		"/usr/share/lume/moldura/fontes", "/usr/local/share/fonts/archivo",
		"/usr/local/share/fonts/Archivo", "/usr/local/share/fonts/TTF",
		"/usr/local/share/fonts/plex-ttf", "/usr/local/share/fonts/IBMPlex",
		"/usr/share/fonts/truetype/ibm-plex", "/usr/local/share/fonts/dejavu",
		"/usr/share/fonts/truetype/dejavu", NULL
	};
	for (int i = 0; nomes[i]; i++)
		for (int k = 0; pastas[k]; k++) {
			char c[PATH_MAX];
			snprintf(c, sizeof(c), "%s/%s", pastas[k], nomes[i]);
			if (access(c, R_OK) != 0)
				continue;
			motor_fonte *f = motor_fonte_abrir(c);
			if (f != NULL)
				return f;
		}
	return NULL;
}

static bool
rtex_criar(struct moldura *m, struct rtex *t, int w, int h)
{
	GLuint fb;
	t->w = w;
	t->h = h;
	t->mot = desenho_criar_motor(m, desenho_px(m, w), desenho_px(m, h), true);
	if (t->mot == NULL)
		return false;
	desenho_alvo(&fb, &t->tex, desenho_px(m, w), desenho_px(m, h));
	glDeleteFramebuffers(1, &fb);
	t->chave[0] = '\0';
	return true;
}

static float
tempo_ms(void)
{
	return (float)motor_saida_agora_ms();
}

/* A curva do manual, cubic-bezier(0.2, 0.8, 0.2, 1): o x pelo t (Newton) e
 * o y. */
static float
curva(float x)
{
	if (x <= 0)
		return 0;
	if (x >= 1)
		return 1;
	float t = x;
	for (int i = 0; i < 6; i++) {
		float u = 1 - t;
		float bx = 3 * u * u * t * 0.2f + 3 * u * t * t * 0.2f + t * t * t;
		float dx = 3 * u * u * 0.2f + 6 * u * t * (0.2f - 0.2f) + 3 * t * t * (1 - 0.2f);
		if (fabsf(dx) < 1e-5f)
			break;
		t -= (bx - x) / dx;
		t = t < 0 ? 0 : t > 1 ? 1 : t;
	}
	float u = 1 - t;
	return 3 * u * u * t * 0.8f + 3 * u * t * t * 1.0f + t * t * t;
}

/* A abertura de um painel (0 a 1) e quanto ele sobe (8 px no começo). */
static float
abertura(struct moldura *m, double t0)
{
	if (m->menos_movimento)
		return 1;
	float k = (tempo_ms() - (float)t0) / 600.0f;
	return curva(k);
}

/* --- as formas ---------------------------------------------------------- */

struct forma {
	float x, y, w, h, raio;
	int modo;
	float cor[4], cor2[4];
	float tinta, tinta2, corte;
	int brilho;
	float borda[4], fio[4];
	float sombra;
	float seg[4], largura;
	int desfoque;
	float sobre_min, sobre_min_topo;
	const float *embaixo;
	int nembaixo;
};

static const struct tela *tela_atual;
static float opacidade = 1;

static void
forma(struct moldura *m, const struct forma *f)
{
	struct ruptura *r = m->r;
	GLuint p = r->p_forma;
	desenho_usar(m, p);
	glUniform4f(glGetUniformLocation(p, "caixa"), f->x, f->y, f->w, f->h);
	glUniform1f(glGetUniformLocation(p, "raio"), f->raio);
	glUniform1f(glGetUniformLocation(p, "opac"), opacidade);
	glUniform1f(glGetUniformLocation(p, "pixel"), tela_atual ?
	    (float)tela_atual->lw / (float)tela_atual->pw : 1.0f);
	glUniform1i(glGetUniformLocation(p, "modo"), f->modo);
	glUniform4fv(glGetUniformLocation(p, "cor"), 1, f->cor);
	glUniform4fv(glGetUniformLocation(p, "cor2"), 1,
	    f->cor2[3] > 0 || f->modo == 4 ? f->cor2 : f->cor);
	glUniform1f(glGetUniformLocation(p, "tinta"), f->tinta);
	glUniform1f(glGetUniformLocation(p, "tinta2"), f->corte > 0 ? f->tinta2 : f->tinta);
	glUniform1f(glGetUniformLocation(p, "corte"), f->corte);
	glUniform1i(glGetUniformLocation(p, "brilho"), m->menos_transparencia &&
	    f->modo == 1 ? 0 : f->brilho);
	float borda[4] = { f->borda[0], f->borda[1], f->borda[2], f->borda[3] };
	if (m->mais_contraste && borda[3] > 0)
		borda[3] = 0.70f;
	glUniform4fv(glGetUniformLocation(p, "borda"), 1, borda);
	glUniform4fv(glGetUniformLocation(p, "fio"), 1, f->fio);
	glUniform1f(glGetUniformLocation(p, "sombra"), f->sombra);
	glUniform4fv(glGetUniformLocation(p, "seg"), 1, f->seg);
	glUniform1f(glGetUniformLocation(p, "largura"), f->largura);
	glUniform3fv(glGetUniformLocation(p, "fundo"), 1, FUNDO);
	glUniform1i(glGetUniformLocation(p, "desfoque"), f->desfoque && !m->menos_transparencia);
	glUniform1i(glGetUniformLocation(p, "nembaixo"), f->nembaixo);
	glUniform1f(glGetUniformLocation(p, "sobre_min"), f->sobre_min);
	glUniform1f(glGetUniformLocation(p, "sobre_min_topo"), f->sobre_min_topo);
	if (f->nembaixo > 0)
		glUniform4fv(glGetUniformLocation(p, "embaixo"), f->nembaixo, f->embaixo);
	if (tela_atual != NULL)
		glUniform4f(glGetUniformLocation(p, "telaR"), (float)tela_atual->lx,
		    (float)tela_atual->ly, (float)tela_atual->lw, (float)tela_atual->lh);
	glUniform1i(glGetUniformLocation(p, "papel"), 0);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, r->tex_desfocado);
	float mg = f->modo == 2 ? f->sombra * 1.5f : 1.0f;
	if (f->modo == 3) {
		float x0 = fminf(f->seg[0], f->seg[2]) - f->largura, y0 = fminf(f->seg[1], f->seg[3]) - f->largura;
		float x1 = fmaxf(f->seg[0], f->seg[2]) + f->largura, y1 = fmaxf(f->seg[1], f->seg[3]) + f->largura;
		desenho_quad(m, x0, y0, x1 - x0, y1 - y0, 0, 0, 0, 0);
	} else {
		desenho_quad(m, f->x - mg, f->y - mg, f->w + 2 * mg, f->h + 2 * mg, 0, 0, 0, 0);
	}
}

static void
cheio(struct moldura *m, float x, float y, float w, float h, float raio, const float c[3], float a)
{
	struct forma f = { .x = x, .y = y, .w = w, .h = h, .raio = raio,
		.cor = { c[0], c[1], c[2], a } };
	forma(m, &f);
}

static void
traco(struct moldura *m, float x0, float y0, float x1, float y1, float largura,
    const float c[3], float a)
{
	struct forma f = { .modo = 3, .seg = { x0, y0, x1, y1 }, .largura = largura,
		.cor = { c[0], c[1], c[2], a } };
	forma(m, &f);
}

/* O vidro de um painel: o papel desfocado (ou só a tinta, sobre janelas),
 * o brilho, a borda de 1 px e o fio interno no alto. */
static void
vidro(struct moldura *m, float x, float y, float w, float h, float raio, float tinta,
    const float *embaixo, int nembaixo)
{
	struct forma f = { .x = x, .y = y, .w = w, .h = h, .raio = raio, .modo = 1,
		.tinta = m->menos_transparencia ? 0.92f : tinta, .brilho = 1,
		.borda = { 1, 1, 1, 0.42f }, .fio = { 1, 1, 1, 0.65f * 0.5f },
		.desfoque = 1, .embaixo = embaixo, .nembaixo = nembaixo,
		.sobre_min = tinta >= A_VIDRO_TEXTO ? 0.90f : 0 };
	forma(m, &f);
}

static void
sombra(struct moldura *m, float x, float y, float w, float h, float raio, float a)
{
	struct forma f = { .x = x, .y = y + 4, .w = w, .h = h, .raio = raio, .modo = 2,
		.cor = { 0, 0, 0, a }, .sombra = 24 };
	forma(m, &f);
}

static void
azulejo(struct moldura *m, float x, float y, float w, float h)
{
	struct forma f = { .x = x, .y = y, .w = w, .h = h, .raio = 0, .modo = 4,
		.cor = { TEXTO[0], TEXTO[1], TEXTO[2], 0.32f },
		.cor2 = { OCRE[0], OCRE[1], OCRE[2], 1 } };
	forma(m, &f);
}

/* Uma textura de letras em creme (alfa a), com a sombra de 1 px a 85% de
 * preto por baixo quando está sobre o vidro. */
static void
letras(struct moldura *m, const struct rtex *t, float x, float y, float u1, float v1,
    float a, bool sombra_texto)
{
	struct ruptura *r = m->r;
	float w = (float)t->w * u1, h = (float)t->h * v1;
	a *= opacidade;
	desenho_usar(m, r->p_mascara);
	glUniform1i(glGetUniformLocation(r->p_mascara, "tex"), 0);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, t->tex);
	if (sombra_texto) {
		glUniform4f(glGetUniformLocation(r->p_mascara, "cor"), 0, 0, 0, 0.85f * a);
		desenho_quad(m, x, y + 1, w, h, 0, 1, u1, 1 - v1);
	}
	glUniform4f(glGetUniformLocation(r->p_mascara, "cor"), TEXTO[0], TEXTO[1], TEXTO[2], a);
	desenho_quad(m, x, y, w, h, 0, 1, u1, 1 - v1);
}

static float
apoio(const struct moldura *m)
{
	return m->mais_contraste ? 1.0f : A_TEXTO_APOIO;
}

/* --- os ícones ------------------------------------------------------------ */

/* O desenho de nós e linhas de cada tipo de programa, numa grade de 24 por
 * 24: "M x y" leva a pena, "L x y" traça até lá, "N x y" põe um nó. */
enum tipo_icone {
	I_PADRAO,
	I_TERMINAL,
	I_ARQUIVOS,
	I_NAVEGADOR,
	I_TEXTO,
	I_PLANILHA,
	I_APRESENTACAO,
	I_LOJA,
	I_AJUSTES,
	I_SOM,
	I_LIXEIRA,
	I_REDE,
	I_MIDIA,
	I_DINHEIRO,
	I_MENSAGEM,
	I_INICIO,
};

static const struct {
	const char *chaves;		/* pedaços do id, do nome ou do comando */
	const float *cor;
	const char *desenho;
} ICONES[] = {
	[I_TERMINAL] = { "terminal konsole xterm foot alacritty qterminal kitty", GRAFITE,
	    "M 5 7 L 11 12 L 5 17 M 13 17 L 19 17 N 19 17 N 11 12" },
	[I_ARQUIVOS] = { "dolphin arquivos files nautilus thunar pcmanfm caja nemo", OCRE,
	    "M 4 7 L 10 7 L 12 9 L 20 9 L 20 18 L 4 18 L 4 7 N 4 7 N 20 9 N 20 18 N 4 18" },
	[I_NAVEGADOR] = { "firefox chrom navegador browser falkon epiphany librewolf web", TERRACOTA,
	    "M 12 12 L 12 4 M 12 12 L 19 16 M 12 12 L 5 16 M 12 4 L 19 16 L 5 16 L 12 4 "
	    "N 12 12 N 12 4 N 19 16 N 5 16" },
	[I_TEXTO] = { "paginas writer texto kate kwrite gedit editor", TEXTO,
	    "M 6 6 L 18 6 M 6 10 L 18 10 M 6 14 L 18 14 M 6 18 L 13 18 N 6 6 N 6 10 N 6 14 N 6 18" },
	[I_PLANILHA] = { "numeros calc planilha sheet", VERDE,
	    "M 4 18 L 9 13 L 13 15 L 20 7 M 4 20 L 20 20 N 4 18 N 9 13 N 13 15 N 20 7" },
	[I_APRESENTACAO] = { "palco impress apresenta slides", LARANJA,
	    "M 5 5 L 19 5 L 19 14 L 5 14 L 5 5 M 12 14 L 12 19 M 8 20 L 12 19 L 16 20 N 12 14 N 12 19" },
	[I_LOJA] = { "programas loja discover store pacotes", ROXO,
	    "M 5 9 L 19 9 L 18 19 L 6 19 L 5 9 M 9 9 L 9 6 L 15 6 L 15 9 N 9 6 N 15 6 N 6 19 N 18 19" },
	[I_AJUSTES] = { "systemsettings ajustes configura settings atualiza", GRAFITE,
	    "M 12 12 L 12 4 M 12 12 L 19 8 M 12 12 L 19 16 M 12 12 L 12 20 M 12 12 L 5 16 "
	    "M 12 12 L 5 8 N 12 12 N 12 4 N 19 8 N 19 16 N 12 20 N 5 16 N 5 8" },
	[I_SOM] = { "som audio musica mixer pulse", JACARANDA,
	    "M 5 10 L 9 10 L 14 6 L 14 18 L 9 14 L 5 14 L 5 10 M 17 9 L 19 12 L 17 15 N 14 6 N 14 18" },
	[I_LIXEIRA] = { "lixeira trash", GRAFITE,
	    "M 5 7 L 19 7 M 7 7 L 8 19 L 16 19 L 17 7 M 10 7 L 10 5 L 14 5 L 14 7 M 10 10 L 10 16 "
	    "M 14 10 L 14 16 N 8 19 N 16 19" },
	[I_REDE] = { "rede network wifi", VERDE,
	    "M 12 12 L 6 6 M 12 12 L 18 6 M 12 12 L 12 19 M 6 6 L 18 6 N 12 12 N 6 6 N 18 6 N 12 19" },
	[I_MIDIA] = { "midia video vlc mpv player tocador", ROXO,
	    "M 8 6 L 18 12 L 8 18 L 8 6 N 8 6 N 18 12 N 8 18" },
	[I_DINHEIRO] = { "financas mercados dinheiro bolsa", OCRE,
	    "M 4 19 L 20 19 M 6 19 L 6 13 M 10 19 L 10 9 M 14 19 L 14 11 M 18 19 L 18 5 "
	    "N 6 13 N 10 9 N 14 11 N 18 5" },
	[I_MENSAGEM] = { "recado mensag chat correio mail thunderbird", TERRACOTA,
	    "M 4 7 L 20 7 L 20 17 L 4 17 L 4 7 M 4 7 L 12 13 L 20 7 N 12 13 N 4 7 N 20 7" },
};

static const float *PALETA[] = { OCRE, VERDE, JACARANDA, LARANJA, ROXO, TERRACOTA, GRAFITE };

static unsigned
hash(const char *t)
{
	unsigned h = 2166136261u;
	for (; *t; t++)
		h = (h ^ (unsigned char)tolower((unsigned char)*t)) * 16777619u;
	return h;
}

static bool
tem_chave(const char *texto, const char *chaves)
{
	char c[256], t[512];
	size_t n = 0;
	for (const char *p = texto; *p && n + 1 < sizeof(t); p++)
		t[n++] = (char)tolower((unsigned char)*p);
	t[n] = '\0';
	snprintf(c, sizeof(c), "%s", chaves);
	for (char *ctx, *k = strtok_r(c, " ", &ctx); k; k = strtok_r(NULL, " ", &ctx))
		if (strstr(t, k) != NULL)
			return true;
	return false;
}

static enum tipo_icone
tipo_de(const char *id, const char *nome, const char *exec)
{
	char t[1024];
	snprintf(t, sizeof(t), "%s %s %s", id ? id : "", nome ? nome : "", exec ? exec : "");
	for (int i = I_TERMINAL; i < I_INICIO; i++)
		if (ICONES[i].chaves != NULL && tem_chave(t, ICONES[i].chaves))
			return (enum tipo_icone)i;
	return I_PADRAO;
}

/* O círculo do ícone: degradê de três tons da cor (claro, a cor, escuro),
 * borda preta a 50% e o brilho na metade de cima. */
static void
circulo(struct moldura *m, float cx, float cy, float d, const float c[3])
{
	float claro[3], escuro[3];
	for (int i = 0; i < 3; i++) {
		claro[i] = fminf(c[i] * 1.22f + 0.04f, 1);
		escuro[i] = c[i] * 0.74f;
	}
	struct forma f = { .x = cx - d / 2, .y = cy - d / 2, .w = d, .h = d, .raio = d / 2,
		.cor = { claro[0], claro[1], claro[2], 1 }, .cor2 = { escuro[0], escuro[1], escuro[2], 1 },
		.borda = { 0, 0, 0, 0.5f }, .brilho = 2 };
	forma(m, &f);
	/* o tom do meio, num círculo um pouco menor e suave */
	struct forma g = { .x = cx - d * 0.42f, .y = cy - d * 0.30f, .w = d * 0.84f, .h = d * 0.62f,
		.raio = d * 0.31f, .cor = { c[0], c[1], c[2], 0.35f } };
	forma(m, &g);
}

static void
desenho_icone(struct moldura *m, const char *desenho, float cx, float cy, float d,
    const float tinta[3], float a)
{
	float s = d * 0.56f / 24.0f, x0 = cx - 12 * s, y0 = cy - 12 * s;
	float px = 0, py = 0, lw = fmaxf(1.8f * s, 0.9f);
	const char *p = desenho;
	while (*p) {
		char op;
		float x, y;
		int n;
		if (sscanf(p, " %c %f %f%n", &op, &x, &y, &n) != 3)
			break;
		p += n;
		x = x0 + x * s;
		y = y0 + y * s;
		if (op == 'L')
			traco(m, px, py, x, y, lw, tinta, a);
		else if (op == 'N')
			cheio(m, x - 2 * s, y - 2 * s, 4 * s, 4 * s, 2 * s, tinta, a);
		px = x;
		py = y;
	}
}

/* A marca da Ruptura: um círculo em linha creme e o quadrado vermelho. */
static void
marca(struct moldura *m, float cx, float cy, float d)
{
	cheio(m, cx - d * 0.36f, cy - d * 0.30f, d * 0.56f, d * 0.56f, d * 0.28f, TEXTO, 1);
	cheio(m, cx - d * 0.36f + d * 0.08f, cy - d * 0.30f + d * 0.08f, d * 0.40f, d * 0.40f,
	    d * 0.20f, FUNDO, 1);
	cheio(m, cx + d * 0.02f, cy - d * 0.06f, d * 0.30f, d * 0.30f, 0, VERMELHO, 1);
}

static void
icone(struct moldura *m, float cx, float cy, float d, enum tipo_icone t, const char *nome)
{
	if (t == I_INICIO) {
		circulo(m, cx, cy, d, FUNDO);
		marca(m, cx, cy, d * 0.62f);
		return;
	}
	const float *cor = t == I_PADRAO ? PALETA[hash(nome) % 7] : ICONES[t].cor;
	circulo(m, cx, cy, d, cor);
	const float *tinta = cor == TEXTO ? FUNDO : TEXTO;
	if (t != I_PADRAO) {
		desenho_icone(m, ICONES[t].desenho, cx, cy, d, tinta, 0.95f);
		return;
	}
	/* Um programa sem desenho próprio: quatro nós da grade, escolhidos pelo
	 * nome, ligados em ordem. */
	static const int pts[9][2] = { { 6, 6 }, { 12, 5 }, { 18, 7 }, { 5, 12 }, { 12, 12 },
		{ 19, 12 }, { 6, 18 }, { 12, 19 }, { 18, 17 } };
	unsigned h = hash(nome);
	int usados = 0, ordem[4];
	char d2[256] = "";
	for (int i = 0; i < 4; i++) {
		int k = (int)(h % 9);
		while (usados & (1 << k))
			k = (k + 1) % 9;
		usados |= 1 << k;
		ordem[i] = k;
		h = h / 9 + 7919u * (unsigned)i;
	}
	size_t n = 0;
	for (int i = 0; i < 4; i++)
		n += (size_t)snprintf(d2 + n, sizeof(d2) - n, "%c %d %d ", i ? 'L' : 'M',
		    pts[ordem[i]][0], pts[ordem[i]][1]);
	for (int i = 0; i < 4; i++)
		n += (size_t)snprintf(d2 + n, sizeof(d2) - n, "N %d %d ", pts[ordem[i]][0],
		    pts[ordem[i]][1]);
	desenho_icone(m, d2, cx, cy, d, tinta, 0.95f);
}

/* --- os programas e a doca ------------------------------------------------ */

static const char *
base_exec(const char *exec, char *buf, size_t n)
{
	snprintf(buf, n, "%s", exec);
	buf[strcspn(buf, " ")] = '\0';
	const char *b = strrchr(buf, '/');
	return b ? b + 1 : buf;
}

/* O programa (.desktop) de um app_id: o nome do arquivo, o StartupWMClass ou
 * o comando. */
static int
programa_de(struct moldura *m, const char *app)
{
	char b[512];
	if (app == NULL || !app[0])
		return -1;
	for (int i = 0; i < m->nprogs; i++) {
		struct programa *p = &m->progs[i];
		size_t ni = strlen(p->id), na = strlen(app);
		if (strcasecmp(p->id, app) == 0 || (p->classe[0] && strcasecmp(p->classe, app) == 0) ||
		    strcasecmp(base_exec(p->exec, b, sizeof(b)), app) == 0 ||
		    (ni > na && p->id[ni - na - 1] == '.' && strcasecmp(p->id + ni - na, app) == 0))
			return i;
	}
	return -1;
}

static int
programa_por_id(struct moldura *m, const char *id)
{
	for (int i = 0; i < m->nprogs; i++)
		if (strcmp(m->progs[i].id, id) == 0)
			return i;
	return -1;
}

static const char *FIXOS_PADRAO = "org.kde.dolphin org.kde.konsole firefox lume-paginas "
    "lume-numeros lume-palco lume-programas systemsettings";

static enum tipo_icone
tipo_item(struct moldura *m, const struct item_doca *it)
{
	if (it->tipo == D_INICIO)
		return I_INICIO;
	if (it->tipo == D_LIXEIRA)
		return I_LIXEIRA;
	if (it->prog >= 0)
		return tipo_de(m->progs[it->prog].id, m->progs[it->prog].nome, m->progs[it->prog].exec);
	return tipo_de(it->app, NULL, NULL);
}

static void
doca_montar(struct moldura *m)
{
	struct ruptura *r = m->r;
	struct item_doca *d = r->doca;
	int n = 0;
	char fixos[512];

	d[n++] = (struct item_doca){ .tipo = D_INICIO, .prog = -1 };
	d[n++] = (struct item_doca){ .tipo = D_DIVISOR, .prog = -1 };
	snprintf(fixos, sizeof(fixos), "%s", m->fixos[0] ? m->fixos : FIXOS_PADRAO);
	for (char *ctx, *id = strtok_r(fixos, " ,", &ctx); id && n < MAX_DOCA - 3;
	    id = strtok_r(NULL, " ,", &ctx)) {
		int p = programa_por_id(m, id);
		if (p < 0)
			continue;
		d[n] = (struct item_doca){ .tipo = D_PROGRAMA, .prog = p };
		snprintf(d[n].app, sizeof(d[n].app), "%s", id);
		n++;
	}
	/* As janelas abertas: um ícone por programa (a de cima fica no
	 * ícone), mesmo aberto pelo Início. */
	struct janela *j;
	wl_list_for_each(j, &m->janelas, link) {
		if (!j->mapeada || j->pai != NULL)
			continue;
		int p = programa_de(m, j->app);
		int k;
		for (k = 2; k < n; k++)
			if ((p >= 0 && d[k].prog == p) || (p < 0 && d[k].prog < 0 &&
			    strcmp(d[k].app, j->app) == 0))
				break;
		if (k == n) {
			if (n >= MAX_DOCA - 2)
				continue;
			d[n] = (struct item_doca){ .tipo = D_PROGRAMA, .prog = p };
			snprintf(d[n].app, sizeof(d[n].app), "%s", j->app);
			n++;
		}
		/* a de cima: a lista vai de baixo para cima, a minimizada perde */
		if (d[k].j == NULL || !j->minimizada || d[k].j->minimizada)
			d[k].j = j;
	}
	d[n++] = (struct item_doca){ .tipo = D_DIVISOR, .prog = -1 };
	d[n++] = (struct item_doca){ .tipo = D_LIXEIRA, .prog = -1 };
	int x = 13;
	for (int i = 0; i < n; i++) {
		d[i].x = x;
		x += d[i].tipo == D_DIVISOR ? 1 + R_ICONE_FOLGA : R_ICONE + R_ICONE_FOLGA;
	}
	r->ndoca = n;
	r->doca_w = x - R_ICONE_FOLGA + 13;
	r->doca_suja = false;
}

static void
doca_caixa(struct moldura *m, float *x, float *y, float *w, float *h)
{
	const struct tela *t = &m->telas[0];
	*w = (float)m->r->doca_w;
	*h = R_DOCA_H;
	*x = (float)t->lx + ((float)t->lw - *w) / 2;
	*y = (float)(t->ly + t->lh - R_DOCA_BORDA - R_DOCA_H);
}

/* --- os dados dos widgets ------------------------------------------------- */

static bool
ler_cp(long cp[5])
{
#ifdef __FreeBSD__
	size_t n = sizeof(long) * 5;
	return sysctlbyname("kern.cp_time", cp, &n, NULL, 0) == 0;
#else
	FILE *f = fopen("/proc/stat", "r");
	long u, ni, sy, id, io, irq, sirq;
	if (f == NULL)
		return false;
	int k = fscanf(f, "cpu %ld %ld %ld %ld %ld %ld %ld", &u, &ni, &sy, &id, &io, &irq, &sirq);
	fclose(f);
	if (k < 4)
		return false;
	cp[0] = u;
	cp[1] = ni;
	cp[2] = sy;
	cp[3] = (k >= 7 ? irq + sirq : 0);
	cp[4] = id + (k >= 5 ? io : 0);
	return true;
#endif
}

static void
ler_memoria(struct ruptura *r)
{
	r->mem_total = r->mem_usada = 0;
#ifdef __FreeBSD__
	unsigned long fisica = 0;
	unsigned int livres = 0, inativas = 0, pagina = 4096;
	size_t n = sizeof(fisica);
	sysctlbyname("hw.physmem", &fisica, &n, NULL, 0);
	n = sizeof(livres);
	sysctlbyname("vm.stats.vm.v_free_count", &livres, &n, NULL, 0);
	n = sizeof(inativas);
	sysctlbyname("vm.stats.vm.v_inactive_count", &inativas, &n, NULL, 0);
	n = sizeof(pagina);
	sysctlbyname("vm.stats.vm.v_page_size", &pagina, &n, NULL, 0);
	r->mem_total = (double)fisica;
	r->mem_usada = (double)fisica - ((double)livres + inativas) * pagina;
#else
	FILE *f = fopen("/proc/meminfo", "r");
	char l[256];
	double total = 0, livre = 0;
	if (f == NULL)
		return;
	while (fgets(l, sizeof(l), f) != NULL) {
		sscanf(l, "MemTotal: %lf", &total);
		sscanf(l, "MemAvailable: %lf", &livre);
	}
	fclose(f);
	r->mem_total = total * 1024;
	r->mem_usada = (total - livre) * 1024;
#endif
	r->mem = r->mem_total > 0 ? (float)(r->mem_usada / r->mem_total) : 0;
}

static void
ler_temperatura(struct ruptura *r)
{
	r->tem_temp = false;
#ifdef __FreeBSD__
	int dk = 0;
	size_t n = sizeof(dk);
	if (sysctlbyname("dev.cpu.0.temperature", &dk, &n, NULL, 0) == 0 && dk > 0) {
		r->temp = (float)(dk - 2731) / 10.0f;
		r->tem_temp = true;
	}
#else
	FILE *f = fopen("/sys/class/thermal/thermal_zone0/temp", "r");
	int mc;
	if (f != NULL) {
		if (fscanf(f, "%d", &mc) == 1 && mc > 0) {
			r->temp = (float)mc / 1000.0f;
			r->tem_temp = true;
		}
		fclose(f);
	}
#endif
}

static void
ler_rede(struct ruptura *r)
{
	struct ifaddrs *lista, *a;
	char nome[IF_NAMESIZE] = "", ip[64] = "";
	unsigned long long rx = 0, tx = 0;
	bool achou_bytes = false;

	r->tem_rede = false;
	if (getifaddrs(&lista) != 0)
		return;
	for (a = lista; a; a = a->ifa_next)
		if (a->ifa_addr && a->ifa_addr->sa_family == AF_INET && (a->ifa_flags & IFF_UP) &&
		    !(a->ifa_flags & IFF_LOOPBACK)) {
			snprintf(nome, sizeof(nome), "%s", a->ifa_name);
			inet_ntop(AF_INET, &((struct sockaddr_in *)a->ifa_addr)->sin_addr, ip, sizeof(ip));
			break;
		}
	for (a = lista; nome[0] && a; a = a->ifa_next) {
		if (a->ifa_addr == NULL || strcmp(a->ifa_name, nome) != 0 || a->ifa_data == NULL)
			continue;
#ifdef __FreeBSD__
		if (a->ifa_addr->sa_family == AF_LINK) {
			const struct if_data *d = a->ifa_data;
			rx = d->ifi_ibytes;
			tx = d->ifi_obytes;
			achou_bytes = true;
		}
#elif defined(__linux__)
		if (a->ifa_addr->sa_family == AF_PACKET) {
			const struct rtnl_link_stats *d = a->ifa_data;
			rx = d->rx_bytes;
			tx = d->tx_bytes;
			achou_bytes = true;
		}
#endif
	}
	freeifaddrs(lista);
	if (!nome[0])
		return;
	double agora = motor_saida_agora_ms() / 1000.0;
	if (achou_bytes && strcmp(nome, r->rede_nome) == 0 && r->t_rede > 0 && agora > r->t_rede) {
		r->rx_taxa = (double)(rx - r->rx) / (agora - r->t_rede);
		r->tx_taxa = (double)(tx - r->tx) / (agora - r->t_rede);
	} else {
		r->rx_taxa = r->tx_taxa = -1;
	}
	snprintf(r->rede_nome, sizeof(r->rede_nome), "%s", nome);
	snprintf(r->rede_ip, sizeof(r->rede_ip), "%s", ip);
	r->rx = rx;
	r->tx = tx;
	r->t_rede = achou_bytes ? agora : 0;
	r->tem_rede = true;
}

/* Um número do sysctl. Com LUME_MOLDURA_SYSCTL, o arquivo nome=valor dos
 * testes no lugar do sistema (como o LUME_EVENTOS_SYSCTL do lume-eventos). */
static bool
ler_sysctl_int(const char *nome, int *v)
{
	const char *falso = getenv("LUME_MOLDURA_SYSCTL");
	if (falso != NULL && falso[0]) {
		FILE *f = fopen(falso, "r");
		char l[256];
		size_t n = strlen(nome);
		bool achou = false;
		if (f == NULL)
			return false;
		while (!achou && fgets(l, sizeof(l), f) != NULL)
			if (strncmp(l, nome, n) == 0 && l[n] == '=') {
				*v = atoi(l + n + 1);
				achou = true;
			}
		fclose(f);
		return achou;
	}
#ifdef __FreeBSD__
	size_t n = sizeof(*v);
	return sysctlbyname(nome, v, &n, NULL, 0) == 0;
#else
	(void)v;
	return false;
#endif
}

#ifdef __linux__
static bool
ler_arquivo(const char *pasta, const char *nome, char *buf, size_t n)
{
	char c[PATH_MAX];
	snprintf(c, sizeof(c), "%s/%s", pasta, nome);
	FILE *f = fopen(c, "r");
	if (f == NULL)
		return false;
	bool ok = fgets(buf, (int)n, f) != NULL;
	fclose(f);
	buf[strcspn(buf, "\n")] = '\0';
	return ok;
}
#endif

/* A bateria: a carga, se está carregando ou na tomada e quanto resta. No
 * FreeBSD, pelo acpi_battery(4); no Linux (os testes), pelo power_supply. */
static void
ler_bateria(struct ruptura *r)
{
	int vida = -1, estado = 0, tomada = -1, tempo = -1, unidades = 1;
	r->tem_bat = false;
	r->bat_min = -1;
	bool falso = getenv("LUME_MOLDURA_SYSCTL") != NULL && getenv("LUME_MOLDURA_SYSCTL")[0];
#ifdef __linux__
	if (!falso) {
		char b[64], pasta[64];
		for (int i = 0; i < 4 && !r->tem_bat; i++) {
			snprintf(pasta, sizeof(pasta), "/sys/class/power_supply/BAT%d", i);
			if (!ler_arquivo(pasta, "capacity", b, sizeof(b)))
				continue;
			r->bat_pct = atoi(b);
			r->tem_bat = r->bat_pct >= 0 && r->bat_pct <= 100;
			char st[64] = "";
			ler_arquivo(pasta, "status", st, sizeof(st));
			r->bat_carregando = strcmp(st, "Charging") == 0;
			r->bat_tomada = r->bat_carregando || strcmp(st, "Full") == 0 ||
			    strcmp(st, "Not charging") == 0;
			char e[64], w[64];
			if (strcmp(st, "Discharging") == 0 && ler_arquivo(pasta, "energy_now", e, sizeof(e)) &&
			    ler_arquivo(pasta, "power_now", w, sizeof(w)) && atof(w) > 0)
				r->bat_min = (int)(atof(e) / atof(w) * 60);
		}
		return;
	}
#endif
	if (!ler_sysctl_int("hw.acpi.battery.life", &vida) || vida < 0 || vida > 100)
		return;
	ler_sysctl_int("hw.acpi.battery.units", &unidades);
	if (unidades <= 0)
		return;
	ler_sysctl_int("hw.acpi.battery.state", &estado);
	ler_sysctl_int("hw.acpi.acline", &tomada);
	ler_sysctl_int("hw.acpi.battery.time", &tempo);
	(void)falso;
	r->tem_bat = true;
	r->bat_pct = vida;
	r->bat_carregando = (estado & 0x2) != 0;		/* ACPI_BATT_STAT_CHARGING */
	r->bat_tomada = tomada == 1 || r->bat_carregando;
	r->bat_min = !r->bat_tomada && tempo > 0 ? tempo : -1;
}

static void
dados_atualizar(struct moldura *m)
{
	struct ruptura *r = m->r;
	long cp[5];
	if (ler_cp(cp)) {
		if (r->tem_cp) {
			long total = 0, ocioso = cp[4] - r->cp[4];
			for (int i = 0; i < 5; i++)
				total += cp[i] - r->cp[i];
			r->cpu = total > 0 ? 1.0f - (float)ocioso / (float)total : 0;
		}
		memcpy(r->cp, cp, sizeof(cp));
		r->tem_cp = true;
	}
	ler_memoria(r);
	struct statvfs v;
	const char *casa = getenv("HOME");
	if (statvfs(casa ? casa : "/", &v) == 0 && v.f_blocks > 0)
		r->disco = 1.0f - (float)v.f_bavail / (float)v.f_blocks;
	ler_temperatura(r);
	ler_rede(r);
	ler_bateria(r);
}

/* No máximo a cada 5 segundos; parado com um jogo ou vídeo em tela cheia. */
static int
widgets_tempo(void *dados)
{
	struct moldura *m = dados;
	if (!ruptura_tela_cheia(m, 0)) {
		dados_atualizar(m);
		desenho_mudou(m);
	}
	wl_event_source_timer_update(m->r->t_widgets, 5000);
	return 0;
}

/* --- as letras ------------------------------------------------------------ */

static const char *DIAS_CURTOS[] = { "Dom", "Seg", "Ter", "Qua", "Qui", "Sex", "Sáb" };
static const char *DIAS[] = { "domingo", "segunda-feira", "terça-feira", "quarta-feira",
	"quinta-feira", "sexta-feira", "sábado" };
static const char *MESES[] = { "janeiro", "fevereiro", "março", "abril", "maio", "junho",
	"julho", "agosto", "setembro", "outubro", "novembro", "dezembro" };

static void
texto(motor_cena *c, motor_fonte *f, const char *s, float x, float y, float tam, float a)
{
	motor_cena_texto(c, f, s, x, y, tam, 0, 0, 0, 0, 0, a);
}

/* Números que mudam: cada algarismo numa casa da largura do zero, para
 * não pular. Devolve a largura. */
static float
texto_num(motor_cena *c, motor_fonte *f, const char *s, float x, float y, float tam, float a,
    bool medir)
{
	float casa = motor_fonte_largura(f, "0", tam), x0 = x;
	char u[8];
	for (const char *p = s; *p; ) {
		int n = 1;
		while (((unsigned char)p[n] & 0xc0) == 0x80)
			n++;
		snprintf(u, sizeof(u), "%.*s", n, p);
		float w = isdigit((unsigned char)*p) ? casa : motor_fonte_largura(f, u, tam);
		if (!medir) {
			float dx = isdigit((unsigned char)*p) ? (casa - motor_fonte_largura(f, u, tam)) / 2 : 0;
			texto(c, f, u, x + dx, y, tam, a);
		}
		x += w;
		p += n;
	}
	return x - x0;
}

static void
decimal(char *buf, size_t n, double v, int casas)
{
	snprintf(buf, n, "%.*f", casas, v);
	char *p = strchr(buf, '.');
	if (p != NULL)
		*p = ',';
}

static void
taxa(char *buf, size_t n, double b)
{
	char v[32];
	if (b < 0)
		snprintf(buf, n, "–");
	else if (b < 1000)
		snprintf(buf, n, "%.0f B/s", b);
	else if (b < 1e6) {
		decimal(v, sizeof(v), b / 1e3, b < 1e4 ? 1 : 0);
		snprintf(buf, n, "%s kB/s", v);
	} else {
		decimal(v, sizeof(v), b / 1e6, 1);
		snprintf(buf, n, "%s MB/s", v);
	}
}

/* O nome do programa da frente, para a barra. */
static void
nome_da_frente(struct moldura *m, char *buf, size_t n)
{
	struct janela *j = m->ativa;
	if (j == NULL || !janelas_visivel(j)) {
		snprintf(buf, n, "Área de trabalho");
		return;
	}
	int p = programa_de(m, j->app);
	if (p >= 0) {
		snprintf(buf, n, "%s", m->progs[p].nome);
		return;
	}
	const char *a = j->app[0] ? j->app : j->titulo;
	const char *ponto = strrchr(a, '.');
	snprintf(buf, n, "%s", ponto && ponto[1] ? ponto + 1 : a);
	if (buf[0])
		buf[0] = (char)toupper((unsigned char)buf[0]);
}

static void
hora_texto(char *buf, size_t n)
{
	time_t agora = time(NULL);
	struct tm t;
	localtime_r(&agora, &t);
	snprintf(buf, n, "%s, %02d/%02d %02d:%02d", DIAS_CURTOS[t.tm_wday], t.tm_mday, t.tm_mon + 1,
	    t.tm_hour, t.tm_min);
}

/* A barra de comando: o nome do programa da frente, em negrito, e os menus. */
static void
pecas_barra(struct moldura *m)
{
	struct ruptura *r = m->r;
	char nome[160], chave[1024];
	nome_da_frente(m, nome, sizeof(nome));
	snprintf(chave, sizeof(chave), "%s|%d|%d|%d", nome, r->menu, m->menu_aberto,
	    m->ativa != NULL);
	if (strcmp(chave, r->barra.chave) == 0)
		return;
	snprintf(r->barra.chave, sizeof(r->barra.chave), "%s", chave);
	motor_cena c;
	motor_cena_iniciar(&c);
	char t[160];
	desenho_caber(r->f_largo, nome, 13, 260, t, sizeof(t));
	texto(&c, r->f_largo, t, 44, 21, 13, 1);
	float x = 44 + motor_fonte_largura(r->f_largo, t, 13) + 22;
	r->x_janela = (int)x - 8;
	r->w_janela = (int)motor_fonte_largura(r->f_texto, "Janela", 13) + 16;
	texto(&c, r->f_texto, "Janela", x, 21, 13, m->ativa != NULL ? 1 : apoio(m));
	x += r->w_janela + 4;
	r->x_ajuda = (int)x - 8;
	r->w_ajuda = (int)motor_fonte_largura(r->f_texto, "Ajuda", 13) + 16;
	texto(&c, r->f_texto, "Ajuda", x, 21, 13, 1);
	desenho_renderizar(m, r->barra.mot, &c, r->barra.tex);
	motor_cena_liberar(&c);
}

/* A cápsula da hora: a única parte da barra que muda a cada minuto. */
static void
pecas_hora(struct moldura *m)
{
	struct ruptura *r = m->r;
	char h[64];
	hora_texto(h, sizeof(h));
	if (strcmp(h, r->hora.chave) == 0)
		return;
	snprintf(r->hora.chave, sizeof(r->hora.chave), "%s", h);
	motor_cena c;
	motor_cena_iniciar(&c);
	float w = texto_num(&c, r->f_texto, h, 10, 20, 13, 1, false);
	r->w_hora = (int)ceilf(w) + 20;
	desenho_renderizar(m, r->hora.mot, &c, r->hora.tex);
	motor_cena_liberar(&c);
}

/* --- a coluna de widgets: quais, em que ordem, e o arquivo -------------- */

/* O padrão: relógio, desempenho e rede; no quarto lugar, a bateria num
 * computador que tem uma (o caso dos notebooks) e o calendário nos outros,
 * para nenhum cartão abrir vazio. O vidro fica guardado nos ajustes. */
static void
widgets_padrao(struct ruptura *r)
{
	static const int ordem[W_N] = { W_RELOGIO, W_DESEMPENHO, W_REDE, W_BATERIA, W_CALENDARIO,
		W_VIDRO };
	memcpy(r->w_ordem, ordem, sizeof(ordem));
	memset(r->w_ligado, 0, sizeof(r->w_ligado));
	r->w_ligado[W_RELOGIO] = r->w_ligado[W_DESEMPENHO] = r->w_ligado[W_REDE] = true;
	r->w_ligado[r->tem_bat ? W_BATERIA : W_CALENDARIO] = true;
}

static bool
widgets_caminho(char *c, size_t n, bool pasta)
{
	const char *x = getenv("XDG_CONFIG_HOME"), *casa = getenv("HOME");
	if (x != NULL && x[0])
		snprintf(c, n, "%s/lume%s", x, pasta ? "" : "/ruptura-widgets");
	else if (casa != NULL && casa[0])
		snprintf(c, n, "%s/.config/lume%s", casa, pasta ? "" : "/ruptura-widgets");
	else
		return false;
	return true;
}

static int
widget_de(const char *id)
{
	for (int i = 0; i < W_N; i++)
		if (strcmp(id, WIDGETS[i].id) == 0)
			return i;
	return -1;
}

/* ~/.config/lume/ruptura-widgets: um widget por linha, na ordem da coluna,
 * "ligado" ou "desligado". O que faltar no arquivo entra no fim, desligado. */
static void
widgets_ler(struct moldura *m)
{
	struct ruptura *r = m->r;
	char c[PATH_MAX], l[256];
	widgets_padrao(r);
	if (!widgets_caminho(c, sizeof(c), false))
		return;
	FILE *f = fopen(c, "r");
	if (f == NULL)
		return;
	int ordem[W_N], n = 0;
	bool visto[W_N] = { false }, ligado[W_N] = { false };
	while (fgets(l, sizeof(l), f) != NULL && n < W_N) {
		char id[64] = "", est[64] = "";
		if (l[0] == '#' || sscanf(l, "%63s %63s", id, est) < 1)
			continue;
		int w = widget_de(id);
		if (w < 0 || visto[w])
			continue;
		visto[w] = true;
		ligado[w] = strcmp(est, "desligado") != 0;
		ordem[n++] = w;
	}
	fclose(f);
	if (n == 0)
		return;
	for (int w = 0; w < W_N; w++)
		if (!visto[w])
			ordem[n++] = w;
	memcpy(r->w_ordem, ordem, sizeof(ordem));
	memcpy(r->w_ligado, ligado, sizeof(ligado));
}

static void
widgets_gravar(struct moldura *m)
{
	struct ruptura *r = m->r;
	char c[PATH_MAX], t[PATH_MAX + 8];
	if (!widgets_caminho(c, sizeof(c), true))
		return;
	char *casa = strstr(c, "/.config/lume");
	if (casa != NULL) {
		*casa = '\0';
		snprintf(t, sizeof(t), "%s/.config", c);
		mkdir(t, 0755);
		*casa = '/';
	}
	mkdir(c, 0755);
	widgets_caminho(c, sizeof(c), false);
	snprintf(t, sizeof(t), "%s.novo", c);
	FILE *f = fopen(t, "w");
	if (f == NULL) {
		fprintf(stderr, "lume-moldura: não deu para guardar os widgets em %s\n", c);
		return;
	}
	fprintf(f, "# A coluna de widgets da Ruptura, de cima para baixo.\n"
	    "# Mude pela tela de ajustes (botão direito na coluna).\n");
	for (int i = 0; i < W_N; i++)
		fprintf(f, "%s %s\n", WIDGETS[r->w_ordem[i]].id,
		    r->w_ligado[r->w_ordem[i]] ? "ligado" : "desligado");
	if (fclose(f) != 0 || rename(t, c) != 0)
		fprintf(stderr, "lume-moldura: não deu para guardar os widgets em %s\n", c);
}

/* As semanas do mês de hoje, de domingo a sábado (4 a 6). */
static int
calendario_semanas(int *primeiro, int *dias, int *hoje)
{
	time_t agora = time(NULL);
	struct tm t, p;
	localtime_r(&agora, &t);
	p = t;
	p.tm_mday = 1;
	p.tm_hour = 12;
	mktime(&p);
	static const int mes[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	int ano = t.tm_year + 1900;
	int d = mes[t.tm_mon] + (t.tm_mon == 1 && ((ano % 4 == 0 && ano % 100 != 0) || ano % 400 == 0));
	if (primeiro)
		*primeiro = p.tm_wday;
	if (dias)
		*dias = d;
	if (hoje)
		*hoje = t.tm_mday;
	return (p.tm_wday + d + 6) / 7;
}

static int
widget_altura(struct moldura *m, int w)
{
	struct ruptura *r = m->r;
	switch (w) {
	case W_RELOGIO:
		return 10 + 12 + 58 + 22 + 12;
	case W_DESEMPENHO:
		return 10 + 12 + 22 + 3 * 34 + (r->tem_temp ? 24 : 0) + 8;
	case W_BATERIA:
		return r->tem_bat ? 10 + 12 + 22 + 34 + 22 + 12 : 10 + 12 + 22 + 24 + 22 + 12;
	case W_CALENDARIO:
		return 10 + 12 + 22 + 20 + calendario_semanas(NULL, NULL, NULL) * 22 + 8;
	default:
		return 10 + 12 + 22 + 24 + 22 + 12;
	}
}

/* Os cartões ligados, na ordem, que cabem entre a barra e o pé da tela. */
static int
widgets_layout(struct moldura *m, int ids[W_N], int ys[W_N], int hs[W_N])
{
	struct ruptura *r = m->r;
	const struct tela *t = &m->telas[0];
	int limite = t->lh - R_BARRA - 2 * R_COLUNA_MARGEM;
	if (limite > R_COLUNA_MAX)
		limite = R_COLUNA_MAX;
	int n = 0, y = 0;
	for (int i = 0; i < W_N; i++) {
		int w = r->w_ordem[i];
		if (!r->w_ligado[w])
			continue;
		int h = widget_altura(m, w);
		if (y + h > limite)
			break;
		ids[n] = w;
		ys[n] = y;
		hs[n] = h;
		n++;
		y += h + R_ESPACO_W;
	}
	return n;
}

static void
linha_valor(motor_cena *c, struct ruptura *r, const char *nome, const char *valor, float x,
    float d, float y)
{
	texto(c, r->f_texto, nome, x, y + 14, 13, 1);
	float w = texto_num(c, r->f_semi, valor, 0, 0, 14, 1, true);
	texto_num(c, r->f_semi, valor, d - w, y + 14, 14, 1, false);
}

static void
duracao(char *buf, size_t n, int min)
{
	if (min >= 60)
		snprintf(buf, n, "%d h %02d min", min / 60, min % 60);
	else
		snprintf(buf, n, "%d min", min);
}

static void
bateria_textos(struct ruptura *r, char *pct, size_t npct, char *est, size_t nest)
{
	char d[32];
	snprintf(pct, npct, "%d%%", r->bat_pct);
	if (r->bat_carregando)
		snprintf(est, nest, "Carregando na tomada");
	else if (r->bat_tomada)
		snprintf(est, nest, r->bat_pct >= 95 ? "Carregada, na tomada" : "Na tomada, sem carregar");
	else if (r->bat_min > 0) {
		duracao(d, sizeof(d), r->bat_min);
		snprintf(est, nest, "Na bateria · restam %s", d);
	} else
		snprintf(est, nest, "Na bateria");
}

static void
pecas_widgets(struct moldura *m)
{
	struct ruptura *r = m->r;
	char chave[1024], hora[16], data[96], cpu[16], mem[48], disco[16], temp[16], rede[96],
	    taxas[96], rx[32], tx[32], vidro1[64], vidro2[64], a[32], b[32], bpct[16], best[96],
	    mesano[64];
	int ids[W_N], ys[W_N], hs[W_N];
	int nw = widgets_layout(m, ids, ys, hs);
	time_t agora = time(NULL);
	struct tm t;
	localtime_r(&agora, &t);
	snprintf(hora, sizeof(hora), "%02d:%02d", t.tm_hour, t.tm_min);
	snprintf(data, sizeof(data), "%s, %d de %s", DIAS[t.tm_wday], t.tm_mday, MESES[t.tm_mon]);
	snprintf(mesano, sizeof(mesano), "%s de %d", MESES[t.tm_mon], t.tm_year + 1900);
	snprintf(cpu, sizeof(cpu), "%.0f%%", (double)r->cpu * 100);
	decimal(a, sizeof(a), r->mem_usada / 1073741824.0, 1);
	decimal(b, sizeof(b), r->mem_total / 1073741824.0, 0);
	snprintf(mem, sizeof(mem), "%s de %s GB", a, b);
	snprintf(disco, sizeof(disco), "%.0f%%", (double)r->disco * 100);
	snprintf(temp, sizeof(temp), "%.0f °C", (double)r->temp);
	if (r->tem_rede)
		snprintf(rede, sizeof(rede), "%s · %s", r->rede_nome, r->rede_ip);
	else
		snprintf(rede, sizeof(rede), "Sem rede");
	taxa(rx, sizeof(rx), r->rx_taxa);
	taxa(tx, sizeof(tx), r->tx_taxa);
	if (r->tem_rede)
		snprintf(taxas, sizeof(taxas), "↓ %s   ↑ %s", rx, tx);
	else
		taxas[0] = '\0';
	snprintf(vidro1, sizeof(vidro1), "%s", m->menos_transparencia ? "Transparência reduzida" :
	    "Desfoque guardado");
	snprintf(vidro2, sizeof(vidro2), "%s", ruptura_tela_cheia(m, 0) ?
	    "Tela cheia: fora da composição" : "Composição normal");
	if (r->tem_bat)
		bateria_textos(r, bpct, sizeof(bpct), best, sizeof(best));
	else
		bpct[0] = best[0] = '\0';
	size_t nc = (size_t)snprintf(chave, sizeof(chave), "%s|%s|%s|%s|%s|%s|%d|%s|%s|%s|%s|%d|%d|%s|%s|",
	    hora, data, cpu, mem, disco, temp, r->tem_temp, rede, taxas, vidro1, vidro2, m->mais_contraste,
	    r->tem_bat, bpct, best);
	for (int k = 0; k < nw && nc < sizeof(chave) - 4; k++)
		nc += (size_t)snprintf(chave + nc, sizeof(chave) - nc, "%d,", ids[k]);
	if (strcmp(chave, r->widgets.chave) == 0)
		return;
	snprintf(r->widgets.chave, sizeof(r->widgets.chave), "%s", chave);

	motor_cena c;
	motor_cena_iniciar(&c);
	const float x = 14, d = R_COLUNA - 14;
	char tt[128];
	for (int k = 0; k < nw; k++) {
		float y0 = (float)ys[k], y = y0 + 10 + 12;
		if (ids[k] != W_RELOGIO)
			texto(&c, r->f_largo, WIDGETS[ids[k]].nome, x, y + 12, 12, 1);
		y += 22;
		switch (ids[k]) {
		case W_RELOGIO:
			/* 6 px abaixo do brilho do vidro, para o alto dos algarismos
			 * não encostar nele */
			texto_num(&c, r->f_largo, hora, x - 2, y0 + 10 + 12 + 50, 50, 1, false);
			texto(&c, r->f_texto, data, x, y0 + 10 + 12 + 74, 12.5f, apoio(m));
			break;
		case W_DESEMPENHO: {
			const char *nomes[] = { "Processador", "Memória", "Disco" };
			const char *valores[] = { cpu, mem, disco };
			for (int i = 0; i < 3; i++, y += 34)
				linha_valor(&c, r, nomes[i], valores[i], x, d, y);
			if (r->tem_temp)
				linha_valor(&c, r, "Temperatura", temp, x, d, y);
			break;
		}
		case W_REDE:
			desenho_caber(r->f_texto, rede, 13, d - x, tt, sizeof(tt));
			texto(&c, r->f_texto, tt, x, y + 14, 13, 1);
			texto_num(&c, r->f_texto, taxas, x, y + 38, 12.5f, apoio(m), false);
			break;
		case W_BATERIA:
			if (r->tem_bat) {
				linha_valor(&c, r, "Carga", bpct, x, d, y);
				desenho_caber(r->f_texto, best, 12.5f, d - x, tt, sizeof(tt));
				texto_num(&c, r->f_texto, tt, x, y + 34 + 14, 12.5f, apoio(m), false);
			} else {
				/* sem bateria, dizer isso: nada de número inventado */
				texto(&c, r->f_texto, "Nenhuma bateria encontrada", x, y + 14, 13, 1);
				texto(&c, r->f_texto, "Este computador não informa carga.", x, y + 38, 12.5f,
				    apoio(m));
			}
			break;
		case W_CALENDARIO: {
			float w = motor_fonte_largura(r->f_texto, mesano, 12.5f);
			texto(&c, r->f_texto, mesano, d - w, y0 + 10 + 12 + 12, 12.5f, apoio(m));
			static const char *letras_dia[] = { "D", "S", "T", "Q", "Q", "S", "S" };
			float col = (d - x) / 7;
			for (int i = 0; i < 7; i++) {
				float lw = motor_fonte_largura(r->f_texto, letras_dia[i], 11.5f);
				texto(&c, r->f_texto, letras_dia[i], x + col * (float)i + (col - lw) / 2, y + 12,
				    11.5f, apoio(m));
			}
			int primeiro, dias, hoje;
			calendario_semanas(&primeiro, &dias, &hoje);
			for (int dia = 1; dia <= dias; dia++) {
				int p = primeiro + dia - 1;
				char n[4];
				snprintf(n, sizeof(n), "%d", dia);
				motor_fonte *f = dia == hoje ? r->f_semi : r->f_texto;
				float nw2 = motor_fonte_largura(f, n, 12.5f);
				texto(&c, f, n, x + col * (float)(p % 7) + (col - nw2) / 2,
				    y + 20 + (float)(p / 7) * 22 + 15, 12.5f, 1);
			}
			break;
		}
		case W_VIDRO:
			texto(&c, r->f_texto, vidro1, x, y + 14, 13, 1);
			texto(&c, r->f_texto, vidro2, x, y + 38, 12.5f, apoio(m));
			break;
		}
	}
	desenho_renderizar(m, r->widgets.mot, &c, r->widgets.tex);
	motor_cena_liberar(&c);
}

/* O Início: o título, a busca, a grade de programas e a pessoa. */
static int
inicio_linhas(struct moldura *m)
{
	if (m->r->confirmar)
		return 2;
	int n = (m->nvistos + R_INICIO_COLS - 1) / R_INICIO_COLS;
	return n < 1 ? 1 : n;
}

static int
inicio_grade_fim(struct moldura *m)
{
	return 116 + inicio_linhas(m) * R_INICIO_CELULA;
}

static int
inicio_altura(struct moldura *m)
{
	/* a pergunta de desligar: só o texto e os botões, sem sobra embaixo */
	if (m->r->confirmar)
		return 116 + 92 + 28 + 20;
	return inicio_grade_fim(m) + 25 + 28 + 20;
}

static void
inicio_caixa(struct moldura *m, float *x, float *y, float *w, float *h)
{
	const struct tela *t = &m->telas[0];
	float dx, dy, dw, dh;
	doca_caixa(m, &dx, &dy, &dw, &dh);
	*w = R_INICIO_W;
	*h = (float)inicio_altura(m);
	*x = (float)t->lx + ((float)t->lw - *w) / 2;
	*y = dy - 12 - *h;
	if (*y < t->ly + R_BARRA + 8)
		*y = (float)(t->ly + R_BARRA + 8);
}

#define CELULA_W	((R_INICIO_W - 40) / (float)R_INICIO_COLS)

/* Os botões de baixo (relativos ao painel): Bloquear e Desligar; ou, no
 * "Desligar o computador?", Cancelar, Sair da sessão, Reiniciar e Desligar. */
static int
inicio_botoes(struct moldura *m, float bx[4], float *by, float *bw, const char *rot[4])
{
	*by = m->r->confirmar ? 116 + 92 : (float)inicio_grade_fim(m) + 25;
	if (m->r->confirmar) {
		static const char *c[] = { "Cancelar", "Sair da sessão", "Reiniciar", "Desligar" };
		*bw = 120;
		for (int i = 0; i < 4; i++) {
			bx[i] = R_INICIO_W - 20 - 4 * 120 - 3 * 12 + i * 132;
			rot[i] = c[i];
		}
		return 4;
	}
	*bw = 96;
	bx[1] = R_INICIO_W - 20 - 96;
	bx[0] = bx[1] - 12 - 96;
	rot[0] = "Bloquear";
	rot[1] = "Desligar";
	return 2;
}

static void
pecas_inicio(struct moldura *m)
{
	struct ruptura *r = m->r;
	char chave[1024];
	size_t n = (size_t)snprintf(chave, sizeof(chave), "%s|%d|%d|%d|%d|", m->filtro, m->sel,
	    m->nvistos, r->confirmar, m->bloquear[0] != 0);
	for (int i = 0; i < m->nvistos && n < sizeof(chave) - 8; i++)
		n += (size_t)snprintf(chave + n, sizeof(chave) - n, "%d,", m->vistos[i]);
	if (strcmp(chave, r->inicio.chave) == 0)
		return;
	snprintf(r->inicio.chave, sizeof(r->inicio.chave), "%s", chave);
	motor_cena c;
	motor_cena_iniciar(&c);
	texto(&c, r->f_largo, "Início", 20, 50, 18, 1);
	if (m->filtro[0]) {
		texto(&c, r->f_texto, m->filtro, 32, 87, 13, 1);
		float w = motor_fonte_largura(r->f_texto, m->filtro, 13);
		motor_cena_retangulo(&c, 33 + w, 73, 1.2f, 18);
		motor_cena_pintar(&c, 0, 0, 0, 1);
	} else {
		motor_cena_retangulo(&c, 32, 73, 1.2f, 18);
		motor_cena_pintar(&c, 0, 0, 0, 1);
		texto(&c, r->f_texto, "Procurar programas e arquivos", 38, 87, 13, apoio(m));
	}
	if (r->confirmar) {
		texto(&c, r->f_semi, "Desligar o computador?", 20, 116 + 30, 14, 1);
		texto(&c, r->f_texto, "Os programas abertos vão fechar.", 20, 116 + 54, 12.5f, apoio(m));
	} else if (m->nvistos == 0) {
		texto(&c, r->f_texto, "Nenhum programa com esse nome.", 20, 116 + 40, 13, apoio(m));
	}
	for (int i = 0; !r->confirmar && i < m->nvistos; i++) {
		int col = i % R_INICIO_COLS, lin = i / R_INICIO_COLS;
		float cx = 20 + col * CELULA_W + CELULA_W / 2, y = 116 + (float)lin * R_INICIO_CELULA;
		char t[128];
		desenho_caber(r->f_texto, m->progs[m->vistos[i]].nome, 12.5f, CELULA_W - 8, t, sizeof(t));
		float w = motor_fonte_largura(r->f_texto, t, 12.5f);
		texto(&c, r->f_texto, t, cx - w / 2, y + 8 + R_INICIO_ICONE + 18, 12.5f, 1);
	}
	float bx[4], by, bw;
	const char *rot[4];
	int nb = inicio_botoes(m, bx, &by, &bw, rot);
	for (int i = 0; i < nb; i++) {
		float w = motor_fonte_largura(i == 3 ? r->f_semi : r->f_texto, rot[i], 13);
		bool fraco = !r->confirmar && i == 0 && !m->bloquear[0];
		texto(&c, i == 3 ? r->f_semi : r->f_texto, rot[i], bx[i] + (bw - w) / 2, by + 19, 13,
		    fraco ? 0.4f : 1);
	}
	if (!r->confirmar)
		texto(&c, r->f_texto, r->usuario, 58, by + 19, 13, 1);
	desenho_renderizar(m, r->inicio.mot, &c, r->inicio.tex);
	motor_cena_liberar(&c);
}

/* Os menus da barra que funcionam com qualquer programa. */
static int
menu_itens(struct moldura *m, const char *itens[4])
{
	struct ruptura *r = m->r;
	if (r->menu == MB_JANELA) {
		struct janela *j = r->menu_janela;
		itens[0] = "Minimizar";
		itens[1] = j && j->max ? "Restaurar" : "Maximizar";
		itens[2] = j && j->cheia ? "Sair da tela cheia" : "Tela cheia";
		itens[3] = "Fechar";
		return 4;
	}
	itens[0] = "Ajuda do LumeBSD";
	itens[1] = "Manual da Ruptura";
	return 2;
}

static void
menu_caixa(struct moldura *m, float *x, float *y, float *w, float *h)
{
	struct ruptura *r = m->r;
	const char *it[4];
	*x = (float)m->telas[0].lx + (float)(r->menu == MB_JANELA ? r->x_janela : r->x_ajuda);
	*y = (float)m->telas[0].ly + R_BARRA + 4;
	*w = R_MENU_W;
	*h = (float)(8 + menu_itens(m, it) * R_MENU_ITEM + 8);
}

static void
pecas_menu(struct moldura *m)
{
	struct ruptura *r = m->r;
	const char *it[4];
	int n = menu_itens(m, it);
	char chave[256];
	snprintf(chave, sizeof(chave), "%d|%s|%s", r->menu, it[1], n > 2 ? it[2] : "");
	if (strcmp(chave, r->menut.chave) == 0)
		return;
	snprintf(r->menut.chave, sizeof(r->menut.chave), "%s", chave);
	motor_cena c;
	motor_cena_iniciar(&c);
	for (int i = 0; i < n; i++)
		texto(&c, r->f_texto, it[i], 16, 8 + (float)i * R_MENU_ITEM + 20, 13, 1);
	desenho_renderizar(m, r->menut.mot, &c, r->menut.tex);
	motor_cena_liberar(&c);
}

/* O título de uma janela (ou as abas da pilha), em máscara. */
static void
pecas_titulo(struct moldura *m, struct janela *j)
{
	struct ruptura *r = m->r;
	int w = janelas_largura(j);
	if (w > m->w)
		w = m->w;
	if (!j->barra_tex) {
		GLuint fb;
		desenho_alvo(&fb, &j->barra_tex, desenho_px(m, m->w), desenho_px(m, BARRA));
		glDeleteFramebuffers(1, &fb);
	}
	motor_cena c;
	motor_cena_iniciar(&c);
	char t[300];
	int x0 = ruptura_abas_x0(m);
	if (j->pilha != NULL && j->pilha->n > 1) {
		int la, n = janelas_abas(j, &la);
		for (int i = 0; i < n; i++) {
			struct janela *a = j->pilha->j[i];
			desenho_caber(r->f_semi, a->titulo[0] ? a->titulo : a->app, 13.5f, (float)la - 20,
			    t, sizeof(t));
			texto(&c, r->f_semi, t, (float)(x0 + i * la + 10), 22, 13.5f, a == j ? 1 : 0.6f);
		}
	} else {
		desenho_caber(r->f_semi, j->titulo[0] ? j->titulo : (j->app[0] ? j->app : "sem título"),
		    13.5f, (float)(w - 2 * x0 - 24), t, sizeof(t));
		float lt = motor_fonte_largura(r->f_semi, t, 13.5f);
		/* centralizado; o ícone de 18 px fica à esquerda */
		texto(&c, r->f_semi, t, (w - lt) / 2 + 12, 22, 13.5f, 1);
	}
	desenho_renderizar(m, m->mot_barra, &c, j->barra_tex);
	motor_cena_liberar(&c);
	j->barra_w = w;
	j->barra_suja = false;
}

bool
ruptura_tela_cheia(struct moldura *m, int t)
{
	struct janela *j;
	wl_list_for_each_reverse(j, &m->janelas, link)
		if (janelas_visivel(j))
			return j->cheia && telas_da_janela(m, j) == t;
	return false;
}

void
ruptura_pecas(struct moldura *m)
{
	struct ruptura *r = m->r;
	struct janela *j;
	if (m->menu_aberto && !r->inicio_era)
		r->inicio_t0 = tempo_ms();
	if (!m->menu_aberto)
		r->confirmar = false;
	r->inicio_era = m->menu_aberto;
	if (r->menu != MB_NENHUM && (r->menu_janela == NULL || r->menu == MB_AJUDA)) {
		/* a janela do menu Janela pode ter fechado */
		bool viva = r->menu == MB_AJUDA;
		wl_list_for_each(j, &m->janelas, link)
			viva |= j == r->menu_janela;
		if (!viva)
			r->menu = MB_NENHUM;
	}
	if (m->painel_sujo || r->doca_suja) {
		doca_montar(m);
		m->painel_sujo = false;
	}
	pecas_barra(m);
	pecas_hora(m);
	pecas_widgets(m);
	if (m->menu_aberto)
		pecas_inicio(m);
	if (r->menu != MB_NENHUM)
		pecas_menu(m);
	if (r->ajustes)
		pecas_ajustes(m);
	wl_list_for_each(j, &m->janelas, link)
		if (janelas_visivel(j) && j->ssd && (j->barra_suja ||
		    j->barra_w != (janelas_largura(j) < m->w ? janelas_largura(j) : m->w)))
			pecas_titulo(m, j);
}

bool
ruptura_animando(struct moldura *m)
{
	struct ruptura *r = m->r;
	if (m->menos_movimento)
		return false;
	float agora = tempo_ms();
	return (m->menu_aberto && agora - r->inicio_t0 < 620) ||
	    (r->menu != MB_NENHUM && agora - r->menu_t0 < 620) ||
	    (r->ajustes && agora - r->aj_t0 < 620);
}

/* --- a cena --------------------------------------------------------------- */

static void
janela_moldura(const struct janela *j, float *x, float *y, float *w, float *h, float *b)
{
	bool barra = j->ssd && !j->cheia;
	float bb = barra && !j->max ? R_BORDA : 0;
	float topo = barra ? (float)BARRA : 0;
	*b = bb;
	*x = (float)j->x - bb;
	*y = (float)j->y - topo;
	*w = (float)janelas_largura(j) + 2 * bb;
	*h = (float)janelas_altura(j) + topo + bb;
}

/* O centro do botão k (0 fechar, 1 minimizar, 2 maximizar) de uma janela. */
static void
botao_centro(const struct janela *j, int k, float *cx, float *cy)
{
	float x, y, w, h, b;
	janela_moldura(j, &x, &y, &w, &h, &b);
	*cx = x + 8 + R_BOTAO / 2.0f + (float)(k * R_BOTAO_PASSO);
	*cy = (float)j->y - BARRA / 2.0f;
}

static bool
nos_botoes(struct moldura *m, const struct janela *j)
{
	float cx, cy;
	botao_centro(j, 0, &cx, &cy);
	return m->px >= cx - 10 && m->px < cx + 2 * R_BOTAO_PASSO + 10 && m->py >= cy - 10 &&
	    m->py < cy + 10;
}

static void
anel(struct moldura *m, float x, float y, float w, float h, float raio)
{
	for (int i = 2; i <= 3; i++) {
		struct forma f = { .x = x - (float)i, .y = y - (float)i, .w = w + 2.0f * i,
			.h = h + 2.0f * i, .raio = raio + (float)i, .borda = { TEXTO[0], TEXTO[1], TEXTO[2], 1 } };
		forma(m, &f);
	}
}

static void
botoes_janela(struct moldura *m, const struct janela *j)
{
	static const float *cores[] = { VERMELHO, OCRE, VERDE };
	bool simbolos = nos_botoes(m, j);
	for (int k = 0; k < 3; k++) {
		float cx, cy;
		botao_centro(j, k, &cx, &cy);
		const float *c = cores[k];
		struct forma f = { .x = cx - R_BOTAO / 2.0f, .y = cy - R_BOTAO / 2.0f, .w = R_BOTAO,
			.h = R_BOTAO, .raio = R_BOTAO / 2.0f,
			.cor = { fminf(c[0] * 1.15f, 1), fminf(c[1] * 1.15f, 1), fminf(c[2] * 1.15f, 1), 1 },
			.cor2 = { c[0] * 0.85f, c[1] * 0.85f, c[2] * 0.85f, 1 },
			.borda = { 0, 0, 0, 0.30f }, .brilho = 2 };
		forma(m, &f);
		if (!simbolos)
			continue;
		/* o símbolo de cada um: a cor não carrega o sentido sozinha */
		float s = 3.0f;
		if (k == 0) {
			traco(m, cx - s, cy - s, cx + s, cy + s, 1.4f, FUNDO, 0.75f);
			traco(m, cx - s, cy + s, cx + s, cy - s, 1.4f, FUNDO, 0.75f);
		} else {
			traco(m, cx - s - 0.5f, cy, cx + s + 0.5f, cy, 1.4f, FUNDO, 0.75f);
			if (k == 2)
				traco(m, cx, cy - s - 0.5f, cx, cy + s + 0.5f, 1.4f, FUNDO, 0.75f);
		}
	}
}

static void
desenhar_janela(struct moldura *m, struct janela *j, const float *embaixo, int nembaixo)
{
	struct ruptura *r = m->r;
	float x, y, w, h, b;
	janela_moldura(j, &x, &y, &w, &h, &b);
	bool ativa = m->ativa != NULL && (m->ativa == j ||
	    (j->pilha != NULL && m->ativa->pilha == j->pilha));
	bool canto = !j->max && !j->cheia;
	if (!j->cheia)
		sombra(m, x, y, w, h, canto ? R_CANTO : 0, ativa ? 0.45f : 0.225f);
	if (j->ssd && !j->cheia) {
		struct forma f = { .x = x, .y = y, .w = w, .h = h, .raio = canto ? R_CANTO : 0,
			.modo = 1, .tinta = m->menos_transparencia ? 0.92f : A_VIDRO_JANELA,
			.tinta2 = m->menos_transparencia ? 0.92f : A_VIDRO_TEXTO, .corte = (float)j->y,
			.brilho = 1, .borda = { 1, 1, 1, 0.42f }, .fio = { 1, 1, 1, 0.65f * 0.5f },
			.desfoque = 1, .embaixo = embaixo, .nembaixo = nembaixo,
			/* maximizada, a barra cobre o título das de trás: quase opaca */
			.sobre_min_topo = j->max ? 0.97f : 0.88f };
		forma(m, &f);
		struct rtex t = { .tex = j->barra_tex, .w = m->w, .h = BARRA };
		if (j->barra_tex)
			letras(m, &t, (float)j->x, (float)(j->y - BARRA), (float)j->barra_w / (float)m->w, 1,
			    ativa ? 1 : apoio(m), true);
		/* o ícone do programa, 18 px, à esquerda do título */
		if (j->pilha == NULL || j->pilha->n < 2) {
			char tt[300];
			int x0 = ruptura_abas_x0(m), lw = j->barra_w;
			desenho_caber(r->f_semi, j->titulo[0] ? j->titulo : (j->app[0] ? j->app : "sem título"),
			    13.5f, (float)(lw - 2 * x0 - 24), tt, sizeof(tt));
			float lt = motor_fonte_largura(r->f_semi, tt, 13.5f);
			float ix = (float)j->x + (lw - lt) / 2 + 12 - 6 - 9;
			int p = programa_de(m, j->app);
			icone(m, ix, (float)j->y - BARRA / 2.0f, 18,
			    p >= 0 ? tipo_de(m->progs[p].id, m->progs[p].nome, m->progs[p].exec) :
			    tipo_de(j->app, j->titulo, NULL), j->app);
		}
		botoes_janela(m, j);
	}
	float sx = (float)(j->x - janela_gx(j)), sy = (float)(j->y - janela_gy(j));
	desenho_conteudo(m, janela_sup(j), sx, sy, 0, (float)j->x, (float)j->y,
	    (float)janelas_largura(j), (float)janelas_altura(j), j->ssd && canto ? 5.0f : 0);
}

static void
simbolo_som(struct moldura *m, float cx, float cy)
{
	static const float p[][2] = { { -6, -2.5f }, { -3, -2.5f }, { 1, -6 }, { 1, 6 },
		{ -3, 2.5f }, { -6, 2.5f }, { -6, -2.5f } };
	for (int i = 0; i + 1 < 7; i++)
		traco(m, cx + p[i][0], cy + p[i][1], cx + p[i + 1][0], cy + p[i + 1][1], 1.5f, TEXTO, 1);
	traco(m, cx + 4, cy - 3, cx + 5.5f, cy, 1.5f, TEXTO, 1);
	traco(m, cx + 5.5f, cy, cx + 4, cy + 3, 1.5f, TEXTO, 1);
}

static void
simbolo_rede(struct moldura *m, float cx, float cy)
{
	float a[2] = { cx, cy - 5 }, b[2] = { cx - 6, cy + 4 }, c[2] = { cx + 6, cy + 4 };
	traco(m, a[0], a[1], b[0], b[1], 1.5f, TEXTO, 1);
	traco(m, a[0], a[1], c[0], c[1], 1.5f, TEXTO, 1);
	traco(m, b[0], b[1], c[0], c[1], 1.5f, TEXTO, m->r->tem_rede ? 1 : 0.35f);
	cheio(m, a[0] - 2, a[1] - 2, 4, 4, 2, TEXTO, 1);
	cheio(m, b[0] - 2, b[1] - 2, 4, 4, 2, TEXTO, 1);
	cheio(m, c[0] - 2, c[1] - 2, 4, 4, 2, TEXTO, 1);
}

static void
desenhar_barra(struct moldura *m, const struct tela *t)
{
	struct ruptura *r = m->r;
	float bx = (float)t->lx, by = (float)t->ly, bw = (float)t->lw;
	struct forma f = { .x = bx, .y = by, .w = bw, .h = R_BARRA, .modo = 1,
		.tinta = m->menos_transparencia ? 0.92f : A_VIDRO_BARRA, .brilho = 1, .desfoque = 1 };
	forma(m, &f);
	/* a linha de 1 px: o único azul do sistema */
	cheio(m, bx, by + R_BARRA - 1, bw, 1, 0, LINHA_BARRA, 1);
	if (m->menu_aberto)
		cheio(m, bx + 6, by + 4, 26, 24, 6, TEXTO, 0.12f);
	marca(m, bx + 19, by + 16, 16);
	if (r->menu != MB_NENHUM)
		cheio(m, bx + (float)(r->menu == MB_JANELA ? r->x_janela : r->x_ajuda), by + 5,
		    (float)(r->menu == MB_JANELA ? r->w_janela : r->w_ajuda), 22, 6, TEXTO, 0.12f);
	letras(m, &r->barra, bx, by, 1, 1, 1, true);
	r->x_hora = (int)(bw - 12) - r->w_hora;
	cheio(m, bx + (float)r->x_hora, by + 5, (float)r->w_hora, 22, 11, TEXTO, 0.10f);
	letras(m, &r->hora, bx + (float)r->x_hora, by, 1, 1, 1, true);
	r->x_rede = r->x_hora - 30;
	r->x_som = r->x_rede - 30;
	simbolo_rede(m, bx + (float)r->x_rede + 11, by + 16);
	simbolo_som(m, bx + (float)r->x_som + 11, by + 16);
}

static void
desenhar_doca(struct moldura *m, const float *embaixo, int nembaixo)
{
	struct ruptura *r = m->r;
	float dx, dy, dw, dh;
	doca_caixa(m, &dx, &dy, &dw, &dh);
	sombra(m, dx, dy, dw, dh, R_CANTO, 0.45f);
	vidro(m, dx, dy, dw, dh, R_CANTO, A_VIDRO_DOCA, embaixo, nembaixo);
	for (int i = 0; i < r->ndoca; i++) {
		struct item_doca *it = &r->doca[i];
		float x = dx + (float)it->x;
		if (it->tipo == D_DIVISOR) {
			cheio(m, x, dy + 14, 1, 46, 0, TEXTO, 0.22f);
			continue;
		}
		float cx = x + R_ICONE / 2.0f, cy = dy + 9 + R_ICONE / 2.0f;
		if (it->tipo == D_INICIO && m->menu_aberto)
			cheio(m, cx - 28, cy - 28, 56, 56, 28, TEXTO, 0.10f);
		icone(m, cx, cy, R_ICONE, tipo_item(m, it), it->prog >= 0 ? m->progs[it->prog].id : it->app);
		if (it->j != NULL)
			cheio(m, cx - 2.5f, dy + 9 + R_ICONE + 5, 5, 5, 2.5f, TEXTO, 1);
	}
}

static void
widgets_caixa(struct moldura *m, float *x, float *y)
{
	const struct tela *t = &m->telas[0];
	*x = (float)(t->lx + t->lw - R_COLUNA_MARGEM - R_COLUNA);
	*y = (float)(t->ly + R_BARRA + R_COLUNA_MARGEM);
}

static void
barra_medida(struct moldura *m, float x, float y, float valor, const float cor[3], float a)
{
	float w = R_COLUNA - 28;
	cheio(m, x, y, w, 7, 3.5f, FUNDO, 0);
	struct forma trilho = { .x = x, .y = y, .w = w, .h = 7, .raio = 3.5f, .cor = { 0, 0, 0, 0.5f } };
	forma(m, &trilho);
	valor = valor < 0 ? 0 : valor > 1 ? 1 : valor;
	if (valor <= 0)
		return;
	struct forma f = { .x = x, .y = y, .w = fmaxf(w * valor, 7), .h = 7, .raio = 3.5f,
		.cor = { cor[0], cor[1], cor[2], a }, .brilho = 2 };
	forma(m, &f);
}

static void
desenhar_widgets(struct moldura *m)
{
	struct ruptura *r = m->r;
	int ids[W_N], ys[W_N], hs[W_N];
	float wx, wy;
	int nw = widgets_layout(m, ids, ys, hs);
	widgets_caixa(m, &wx, &wy);
	if (nw == 0)
		return;
	for (int k = 0; k < nw; k++) {
		float y = wy + (float)ys[k];
		vidro(m, wx, y, R_COLUNA, (float)hs[k], R_CANTO, A_VIDRO_TEXTO, NULL, 0);
		azulejo(m, wx + R_CANTO, y + 1, R_COLUNA - 2 * R_CANTO, 10);
		if (ids[k] == W_CALENDARIO) {
			/* hoje: um bloco creme claro e um ponto vermelho embaixo */
			int primeiro, hoje;
			calendario_semanas(&primeiro, NULL, &hoje);
			int p = primeiro + hoje - 1;
			float col = (R_COLUNA - 28) / 7.0f;
			float cx = wx + 14 + col * (float)(p % 7), cy = y + 10 + 12 + 22 + 20 + (float)(p / 7) * 22;
			cheio(m, cx + 2, cy, col - 4, 21, 5, TEXTO, 0.14f);
			cheio(m, cx + col / 2 - 2, cy + 17, 4, 2.5f, 1.25f, VERMELHO, 1);
		}
	}
	float total = (float)(ys[nw - 1] + hs[nw - 1]);
	letras(m, &r->widgets, wx, wy, 1, total / (float)r->widgets.h, 1, true);
	for (int k = 0; k < nw; k++) {
		float y = wy + (float)ys[k] + 10 + 12 + 22 + 22;
		if (ids[k] == W_DESEMPENHO) {
			barra_medida(m, wx + 14, y, r->cpu, VERDE, 1);
			barra_medida(m, wx + 14, y + 34, r->mem, OCRE, 1);
			if (r->disco >= 0.9f)
				barra_medida(m, wx + 14, y + 68, r->disco, VERMELHO, 1);
			else
				barra_medida(m, wx + 14, y + 68, r->disco, TEXTO, 0.55f);
		} else if (ids[k] == W_BATERIA && r->tem_bat) {
			/* verde, ocre com até um quarto, vermelho com até um décimo */
			const float *cor = r->bat_pct <= 10 ? VERMELHO : r->bat_pct <= 25 ? OCRE : VERDE;
			barra_medida(m, wx + 14, y, (float)r->bat_pct / 100.0f, cor, 1);
		}
	}
}

static void
botao(struct moldura *m, float x, float y, float w, bool principal)
{
	if (principal) {
		struct forma f = { .x = x, .y = y, .w = w, .h = 28, .raio = R_CANTO,
			.cor = { TEXTO[0], TEXTO[1], TEXTO[2], 1 }, .brilho = 3 };
		forma(m, &f);
		return;
	}
	struct forma f = { .x = x, .y = y, .w = w, .h = 28, .raio = R_CANTO,
		.cor = { 1, 1, 1, 0.14f }, .cor2 = { 1, 1, 1, 0.04f }, .borda = { 1, 1, 1, 0.20f },
		.brilho = 3 };
	forma(m, &f);
}

/* Um pedaço de uma textura de letras, numa cor (o texto do botão principal,
 * em fundo sobre o creme). */
static void
letras_pedaco(struct moldura *m, const struct rtex *t, float sx, float sy, float sw, float sh,
    float x, float y, const float cor[3])
{
	struct ruptura *r = m->r;
	desenho_usar(m, r->p_mascara);
	glUniform1i(glGetUniformLocation(r->p_mascara, "tex"), 0);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, t->tex);
	glUniform4f(glGetUniformLocation(r->p_mascara, "cor"), cor[0], cor[1], cor[2], opacidade);
	desenho_quad(m, x, y, sw, sh, sx / (float)t->w, 1 - sy / (float)t->h, (sx + sw) / (float)t->w,
	    1 - (sy + sh) / (float)t->h);
}

static void
desenhar_inicio(struct moldura *m, const float *embaixo, int nembaixo)
{
	struct ruptura *r = m->r;
	float ix, iy, iw, ih;
	inicio_caixa(m, &ix, &iy, &iw, &ih);
	float k = abertura(m, r->inicio_t0);
	opacidade = k;
	iy += (1 - k) * 8;
	sombra(m, ix, iy, iw, ih, R_CANTO, 0.45f);
	vidro(m, ix, iy, iw, ih, R_CANTO, A_VIDRO_TEXTO, embaixo, nembaixo);
	azulejo(m, ix + R_CANTO, iy + 1, iw - 2 * R_CANTO, 14);
	struct forma campo = { .x = ix + 20, .y = iy + 64, .w = iw - 40, .h = 36, .raio = R_CANTO,
		.cor = { 0, 0, 0, 0.38f }, .borda = { 1, 1, 1, 0.14f } };
	forma(m, &campo);
	if (!r->confirmar)
		for (int i = 0; i < m->nvistos; i++) {
			int col = i % R_INICIO_COLS, lin = i / R_INICIO_COLS;
			float cx = ix + 20 + col * CELULA_W + CELULA_W / 2;
			float y = iy + 116 + (float)lin * R_INICIO_CELULA;
			if (i == m->sel) {
				cheio(m, cx - CELULA_W / 2 + 4, y + 2, CELULA_W - 8, R_INICIO_CELULA - 4, R_CANTO,
				    TEXTO, 0.07f);
				anel(m, cx - CELULA_W / 2 + 4, y + 2, CELULA_W - 8, R_INICIO_CELULA - 4, R_CANTO);
			}
			struct programa *p = &m->progs[m->vistos[i]];
			icone(m, cx, y + 8 + R_INICIO_ICONE / 2.0f, R_INICIO_ICONE, tipo_de(p->id, p->nome,
			    p->exec), p->id);
		}
	float bx[4], by, bw;
	const char *rot[4];
	int nb = inicio_botoes(m, bx, &by, &bw, rot);
	if (!r->confirmar) {
		cheio(m, ix + 20, iy + (float)inicio_grade_fim(m) + 12, iw - 40, 1, 0, TEXTO, 0.12f);
		circulo(m, ix + 20 + 14, iy + by + 14, 28, JACARANDA);
	}
	for (int i = 0; i < nb; i++)
		botao(m, ix + bx[i], iy + by, bw, r->confirmar && i == 3);
	float v1 = (float)inicio_altura(m) / (float)r->inicio.h;
	letras(m, &r->inicio, ix, iy, 1, v1 > 1 ? 1 : v1, 1, true);
	if (r->confirmar)
		letras_pedaco(m, &r->inicio, bx[3] + 2, by + 2, bw - 4, 24, ix + bx[3] + 2, iy + by + 2,
		    FUNDO);
	opacidade = 1;
}

static void
desenhar_menu(struct moldura *m, const float *embaixo, int nembaixo)
{
	struct ruptura *r = m->r;
	float x, y, w, h;
	menu_caixa(m, &x, &y, &w, &h);
	float k = abertura(m, r->menu_t0);
	opacidade = k;
	y += (1 - k) * 8;
	sombra(m, x, y, w, h, R_CANTO, 0.45f);
	vidro(m, x, y, w, h, R_CANTO, A_VIDRO_TEXTO, embaixo, nembaixo);
	const char *it[4];
	int n = menu_itens(m, it);
	for (int i = 0; i < n; i++) {
		float ry = y + 8 + (float)i * R_MENU_ITEM;
		if (m->px >= x && m->px < x + w && m->py >= ry && m->py < ry + R_MENU_ITEM)
			cheio(m, x + 4, ry, w - 8, R_MENU_ITEM, 5, TEXTO, 0.07f);
	}
	letras(m, &r->menut, x, y, 1, h / (float)r->menut.h, 1, true);
	opacidade = 1;
}

/* --- os ajustes dos widgets ---------------------------------------------- */

/* Um painel de vidro como o Início, no meio da tela: cada widget numa linha,
 * com as setas de subir e descer e o interruptor; embaixo, Restaurar padrão
 * e Pronto. Abre com o botão direito na coluna; o que muda fica guardado. */
static int
ajustes_pe(void)
{
	return R_AJ_TOPO + W_N * R_AJ_LINHA + 16;
}

static void
ajustes_caixa(struct moldura *m, float *x, float *y, float *w, float *h)
{
	const struct tela *t = &m->telas[0];
	*w = R_INICIO_W;
	*h = (float)(ajustes_pe() + 28 + 20);
	*x = (float)t->lx + ((float)t->lw - *w) / 2;
	float livre = (float)(t->lh - R_BARRA - R_DOCA_H - R_DOCA_BORDA) - *h;
	*y = (float)(t->ly + R_BARRA) + (livre > 48 ? livre / 2 : 24);
}

/* As peças de uma linha, relativas ao painel. */
static void
ajustes_linha(int i, float *ry, float *sobe, float *desce, float *chave)
{
	*ry = (float)(R_AJ_TOPO + i * R_AJ_LINHA);
	*chave = R_INICIO_W - 20 - 40;
	*desce = *chave - 16 - 28;
	*sobe = *desce - 6 - 28;
}

static void
ajustes_botoes(float *restaurar, float *pronto)
{
	*pronto = R_INICIO_W - 20 - 96;
	*restaurar = *pronto - 12 - 150;
}

static void
pecas_ajustes(struct moldura *m)
{
	struct ruptura *r = m->r;
	char chave[256];
	size_t n = (size_t)snprintf(chave, sizeof(chave), "%d|%d|%d|", r->aj_sel, r->tem_bat,
	    m->mais_contraste);
	for (int i = 0; i < W_N; i++)
		n += (size_t)snprintf(chave + n, sizeof(chave) - n, "%d%c", r->w_ordem[i],
		    r->w_ligado[r->w_ordem[i]] ? '+' : '-');
	if (strcmp(chave, r->ajt.chave) == 0)
		return;
	snprintf(r->ajt.chave, sizeof(r->ajt.chave), "%s", chave);
	motor_cena c;
	motor_cena_iniciar(&c);
	texto(&c, r->f_largo, "Widgets", 20, 50, 18, 1);
	texto(&c, r->f_texto, "O que aparece na coluna à direita, e em que ordem.", 20, 74, 12.5f,
	    apoio(m));
	for (int i = 0; i < W_N; i++) {
		int w = r->w_ordem[i];
		float ry, a, b, k;
		ajustes_linha(i, &ry, &a, &b, &k);
		texto(&c, r->f_texto, WIDGETS[w].nome, 20, ry + 19, 13, r->w_ligado[w] ? 1 : apoio(m));
		const char *sobre = WIDGETS[w].sobre;
		if (w == W_BATERIA && !r->tem_bat)
			sobre = "Este computador não informa bateria";
		texto(&c, r->f_texto, sobre, 20, ry + 36, 12.5f, apoio(m));
	}
	float pe = (float)ajustes_pe(), rb, pb;
	ajustes_botoes(&rb, &pb);
	texto(&c, r->f_texto, "Fica guardado para as próximas sessões.", 20, pe + 19, 12.5f, apoio(m));
	float w = motor_fonte_largura(r->f_texto, "Restaurar padrão", 13);
	texto(&c, r->f_texto, "Restaurar padrão", rb + (150 - w) / 2, pe + 19, 13, 1);
	w = motor_fonte_largura(r->f_semi, "Pronto", 13);
	texto(&c, r->f_semi, "Pronto", pb + (96 - w) / 2, pe + 19, 13, 1);
	desenho_renderizar(m, r->ajt.mot, &c, r->ajt.tex);
	motor_cena_liberar(&c);
}

/* O interruptor: 40 x 22, verde ligado, preto a 40% desligado, bolinha
 * branca de 16 px. */
static void
interruptor(struct moldura *m, float x, float y, bool ligado)
{
	if (ligado) {
		struct forma f = { .x = x, .y = y, .w = 40, .h = 22, .raio = 11,
			.cor = { VERDE[0], VERDE[1], VERDE[2], 1 }, .brilho = 2 };
		forma(m, &f);
	} else {
		struct forma f = { .x = x, .y = y, .w = 40, .h = 22, .raio = 11,
			.cor = { 0, 0, 0, 0.40f }, .borda = { 1, 1, 1, 0.14f } };
		forma(m, &f);
	}
	float bx = ligado ? x + 40 - 3 - 16 : x + 3;
	struct forma b = { .x = bx, .y = y + 3, .w = 16, .h = 16, .raio = 8,
		.cor = { 1, 1, 1, 1 }, .borda = { 0, 0, 0, 0.25f }, .brilho = 2 };
	forma(m, &b);
}

static void
seta(struct moldura *m, float x, float y, bool sobe, bool vale)
{
	float cx = x + 14, cy = y + 14, d = sobe ? -1 : 1, a = vale ? 0.95f : 0.28f;
	traco(m, cx - 5, cy - 2.5f * d, cx, cy + 2.5f * d, 1.6f, TEXTO, a);
	traco(m, cx, cy + 2.5f * d, cx + 5, cy - 2.5f * d, 1.6f, TEXTO, a);
}

static void
desenhar_ajustes(struct moldura *m, const float *embaixo, int nembaixo)
{
	struct ruptura *r = m->r;
	float x, y, w, h;
	ajustes_caixa(m, &x, &y, &w, &h);
	float k = abertura(m, r->aj_t0);
	opacidade = k;
	y += (1 - k) * 8;
	sombra(m, x, y, w, h, R_CANTO, 0.45f);
	vidro(m, x, y, w, h, R_CANTO, A_VIDRO_TEXTO, embaixo, nembaixo);
	azulejo(m, x + R_CANTO, y + 1, w - 2 * R_CANTO, 14);
	for (int i = 0; i < W_N; i++) {
		float ry, sobe, desce, chave;
		ajustes_linha(i, &ry, &sobe, &desce, &chave);
		if (i == r->aj_sel) {
			cheio(m, x + 10, y + ry + 2, w - 20, R_AJ_LINHA - 4, 5, TEXTO, 0.07f);
			anel(m, x + 10, y + ry + 2, w - 20, R_AJ_LINHA - 4, 5);
		} else if (i > 0 && i - 1 != r->aj_sel) {
			cheio(m, x + 20, y + ry, w - 40, 1, 0, TEXTO, 0.08f);
		}
		botao(m, x + sobe, y + ry + 8, 28, false);
		botao(m, x + desce, y + ry + 8, 28, false);
		seta(m, x + sobe, y + ry + 8, true, i > 0);
		seta(m, x + desce, y + ry + 8, false, i < W_N - 1);
		interruptor(m, x + chave, y + ry + 11, r->w_ligado[r->w_ordem[i]]);
	}
	float pe = (float)ajustes_pe(), rb, pb;
	ajustes_botoes(&rb, &pb);
	cheio(m, x + 20, y + pe - 8, w - 40, 1, 0, TEXTO, 0.12f);
	botao(m, x + rb, y + pe, 150, false);
	botao(m, x + pb, y + pe, 96, true);
	letras(m, &r->ajt, x, y, 1, h / (float)r->ajt.h, 1, true);
	letras_pedaco(m, &r->ajt, pb + 2, pe + 2, 92, 24, x + pb + 2, y + pe + 2, FUNDO);
	opacidade = 1;
}

static void
ajustes_abrir(struct moldura *m)
{
	struct ruptura *r = m->r;
	if (m->menu_aberto)
		janelas_menu(m, false);
	r->menu = MB_NENHUM;
	if (!r->ajustes) {
		r->ajustes = true;
		r->aj_sel = 0;
		r->aj_t0 = tempo_ms();
	}
	r->ajt.chave[0] = '\0';
	desenho_mudou(m);
}

static void
ajustes_fechar(struct moldura *m)
{
	m->r->ajustes = false;
	desenho_mudou(m);
}

static void
ajustes_mudou(struct moldura *m)
{
	widgets_gravar(m);
	m->r->widgets.chave[0] = '\0';
	desenho_mudou(m);
}

static void
ajustes_alternar(struct moldura *m, int i)
{
	struct ruptura *r = m->r;
	int w = r->w_ordem[i];
	r->w_ligado[w] = !r->w_ligado[w];
	ajustes_mudou(m);
}

static void
ajustes_mover(struct moldura *m, int i, int d)
{
	struct ruptura *r = m->r;
	int j = i + d;
	if (j < 0 || j >= W_N)
		return;
	int t = r->w_ordem[i];
	r->w_ordem[i] = r->w_ordem[j];
	r->w_ordem[j] = t;
	r->aj_sel = j;
	ajustes_mudou(m);
}

static void
ajustes_clique(struct moldura *m, double px, double py)
{
	struct ruptura *r = m->r;
	float pe = (float)ajustes_pe(), rb, pb;
	ajustes_botoes(&rb, &pb);
	if (dentro(px, py, pb, pe, 96, 28)) {
		ajustes_fechar(m);
		return;
	}
	if (dentro(px, py, rb, pe, 150, 28)) {
		widgets_padrao(r);
		r->aj_sel = 0;
		ajustes_mudou(m);
		return;
	}
	if (py < R_AJ_TOPO || py >= R_AJ_TOPO + W_N * R_AJ_LINHA)
		return;
	int i = (int)((py - R_AJ_TOPO) / R_AJ_LINHA);
	float ry, sobe, desce, chave;
	ajustes_linha(i, &ry, &sobe, &desce, &chave);
	r->aj_sel = i;
	if (dentro(px, py, chave - 4, ry + 6, 48, 32))
		ajustes_alternar(m, i);
	else if (dentro(px, py, sobe, ry + 8, 28, 28))
		ajustes_mover(m, i, -1);
	else if (dentro(px, py, desce, ry + 8, 28, 28))
		ajustes_mover(m, i, 1);
	desenho_mudou(m);
}

/* O teclado nos ajustes: setas escolhem, Ctrl com setas muda a ordem,
 * Espaço liga e desliga, Esc e Enter fecham. */
static bool
ajustes_tecla(struct moldura *m, xkb_keysym_t sym)
{
	struct ruptura *r = m->r;
	bool ctrl = m->est != NULL &&
	    xkb_state_mod_name_is_active(m->est, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0;
	switch (sym) {
	case XKB_KEY_Escape:
	case XKB_KEY_Return:
	case XKB_KEY_KP_Enter:
		ajustes_fechar(m);
		break;
	case XKB_KEY_Up:
		if (ctrl)
			ajustes_mover(m, r->aj_sel, -1);
		else if (r->aj_sel > 0)
			r->aj_sel--;
		break;
	case XKB_KEY_Down:
		if (ctrl)
			ajustes_mover(m, r->aj_sel, 1);
		else if (r->aj_sel < W_N - 1)
			r->aj_sel++;
		break;
	case XKB_KEY_space:
		ajustes_alternar(m, r->aj_sel);
		break;
	default:
		return true;	/* o painel fica na frente: nada vai à janela */
	}
	desenho_mudou(m);
	return true;
}

void
ruptura_cena(struct moldura *m, const struct tela *t)
{
	struct ruptura *r = m->r;
	float quadros[64][4];
	int nq = 0;

	tela_atual = t;
	opacidade = 1;
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_BLEND);
	desenho_textura(m, r->tex_papel, (float)t->lx, (float)t->ly, (float)t->lw, (float)t->lh,
	    0, 1, 1, 0, false);
	glEnable(GL_BLEND);
	glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

	/* As camadas de outros programas (o fundo e as de baixo), os widgets,
	 * as janelas, a barra e a doca, as camadas top, os menus, o Início e
	 * as overlays: a mesma ordem da Lume. */
	desenho_camadas(m, t, C_FUNDO);
	desenho_camadas(m, t, C_BAIXO);
	bool principal = t->indice == 0, cheia = ruptura_tela_cheia(m, t->indice);
	if (principal && !cheia)
		desenhar_widgets(m);

	struct janela *j;
	wl_list_for_each(j, &m->janelas, link) {
		if (!janelas_visivel(j))
			continue;
		int ini = nq > MAX_EMBAIXO ? nq - MAX_EMBAIXO : 0;
		desenhar_janela(m, j, nq > 0 ? quadros[ini] : NULL, nq - ini);
		if (nq < 64) {
			float b;
			janela_moldura(j, &quadros[nq][0], &quadros[nq][1], &quadros[nq][2], &quadros[nq][3], &b);
			nq++;
		}
	}
	int ini = nq > MAX_EMBAIXO ? nq - MAX_EMBAIXO : 0;
	const float *em = nq > 0 ? quadros[ini] : NULL;
	if (principal && !cheia) {
		desenhar_barra(m, t);
		desenhar_doca(m, em, nq - ini);
	}
	desenho_camadas(m, t, C_TOPO);
	desenho_menus(m, false);
	struct xjan *xj;
	wl_list_for_each(xj, &m->xjans, link)
		if (xj->solta && xj->mapeada_x && xj->s != NULL && xj->s->tem_buffer)
			desenho_conteudo(m, xj->s, (float)xj->x, (float)xj->y, 0, 0, 0, 0, 0, 0);
	if (principal && m->menu_aberto)
		desenhar_inicio(m, em, nq - ini);
	if (principal && r->menu != MB_NENHUM)
		desenhar_menu(m, em, nq - ini);
	if (principal && r->ajustes)
		desenhar_ajustes(m, em, nq - ini);
	desenho_camadas(m, t, C_CIMA);
	desenho_menus(m, true);
	if (m->arrasto != NULL && m->arrasto->icone != NULL && m->arrasto->icone->tem_buffer)
		desenho_conteudo(m, m->arrasto->icone, (float)(m->px - m->arrasto->icone->cursor_hx),
		    (float)(m->py - m->arrasto->icone->cursor_hy), 0, 0, 0, 0, 0, 0);
	tela_atual = NULL;
}

/* --- a área, os cliques e o teclado --------------------------------------- */

void
ruptura_area(const struct moldura *m, int t, int *x, int *y, int *w, int *h)
{
	if (t != 0)
		return;
	*y += R_BARRA;
	*h -= R_BARRA + R_DOCA_H + R_DOCA_BORDA + 8;
	*w -= R_COLUNA + 2 * R_COLUNA_MARGEM;
}

int
ruptura_abas_x0(const struct moldura *m)
{
	return m != NULL && m->r != NULL ? 8 + 3 * R_BOTAO_PASSO + 5 : 0;
}

static bool
dentro(double x, double y, float rx, float ry, float rw, float rh)
{
	return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

static bool
coberto_por_janela(struct moldura *m, double x, double y)
{
	struct janela *j;
	wl_list_for_each(j, &m->janelas, link) {
		float fx, fy, fw, fh, b;
		if (!janelas_visivel(j))
			continue;
		janela_moldura(j, &fx, &fy, &fw, &fh, &b);
		if (dentro(x, y, fx, fy, fw, fh))
			return true;
	}
	return false;
}

/* O widget debaixo do ponto (-1: nenhum; -2: a coluna, entre os cartões). */
static int
widget_em(struct moldura *m, double x, double y)
{
	int ids[W_N], ys[W_N], hs[W_N];
	float wx, wy;
	int nw = widgets_layout(m, ids, ys, hs);
	widgets_caixa(m, &wx, &wy);
	for (int k = 0; k < nw; k++)
		if (dentro(x, y, wx, wy + (float)ys[k], R_COLUNA, (float)hs[k]))
			return coberto_por_janela(m, x, y) ? -1 : ids[k];
	return -1;
}

static int
doca_em(struct moldura *m, double x, double y)
{
	struct ruptura *r = m->r;
	float dx, dy, dw, dh;
	doca_caixa(m, &dx, &dy, &dw, &dh);
	if (!dentro(x, y, dx, dy, dw, dh))
		return -2;
	for (int i = 0; i < r->ndoca; i++)
		if (r->doca[i].tipo != D_DIVISOR &&
		    dentro(x, y, dx + (float)r->doca[i].x - 7, dy, R_ICONE + R_ICONE_FOLGA, dh))
			return i;
	return -1;
}

void
ruptura_fechar_menus(struct moldura *m)
{
	m->r->menu = MB_NENHUM;
	m->r->confirmar = false;
	m->r->ajustes = false;
}

bool
ruptura_paineis_abertos(struct moldura *m)
{
	return m->menu_aberto || m->r->menu != MB_NENHUM || m->r->ajustes;
}

bool
ruptura_paineis_em(struct moldura *m, double x, double y)
{
	float a, b, c, d;
	if (m->r->menu != MB_NENHUM) {
		menu_caixa(m, &a, &b, &c, &d);
		if (dentro(x, y, a, b, c, d))
			return true;
	}
	if (m->menu_aberto) {
		inicio_caixa(m, &a, &b, &c, &d);
		if (dentro(x, y, a, b, c, d))
			return true;
	}
	if (m->r->ajustes) {
		ajustes_caixa(m, &a, &b, &c, &d);
		if (dentro(x, y, a, b, c, d))
			return true;
	}
	return false;
}

bool
ruptura_em(struct moldura *m, double x, double y)
{
	if (ruptura_paineis_em(m, x, y))
		return true;
	const struct tela *t = &m->telas[0];
	if (!dentro(x, y, (float)t->lx, (float)t->ly, (float)t->lw, (float)t->lh) ||
	    ruptura_tela_cheia(m, 0))
		return false;
	return y < t->ly + R_BARRA || doca_em(m, x, y) > -2 || widget_em(m, x, y) >= 0;
}

static void
lancar_terminal(struct moldura *m, const char *comando)
{
	char c[512];
	if (!m->terminal[0])
		return;
	snprintf(c, sizeof(c), "%s -e %s", m->terminal, comando);
	lancar(m, c);
}

static void
menu_executar(struct moldura *m, int i)
{
	struct ruptura *r = m->r;
	struct janela *j = r->menu_janela;
	if (r->menu == MB_JANELA && j != NULL) {
		switch (i) {
		case 0:
			janelas_minimizar(m, j);
			break;
		case 1:
			janelas_maximizar(m, j, !j->max);
			break;
		case 2:
			janelas_tela_cheia(m, j, !j->cheia);
			break;
		case 3:
			janelas_fechar(j);
			break;
		}
	} else if (r->menu == MB_AJUDA) {
		if (i == 0)
			lancar(m, "lume-ajuda");
		else if (i == 1)
			lancar_terminal(m, "man lume-moldura");
	}
}

static void
bloquear(struct moldura *m)
{
	if (m->bloquear[0]) {
		janelas_menu(m, false);
		lancar(m, m->bloquear);
	}
}

static void
inicio_clique(struct moldura *m, double x, double y)
{
	struct ruptura *r = m->r;
	float ix, iy, iw, ih;
	inicio_caixa(m, &ix, &iy, &iw, &ih);
	double px = x - ix, py = y - iy;
	float bx[4], by, bw;
	const char *rot[4];
	int nb = inicio_botoes(m, bx, &by, &bw, rot);
	for (int i = 0; i < nb; i++)
		if (dentro(px, py, bx[i], by, bw, 28)) {
			if (!r->confirmar) {
				if (i == 0)
					bloquear(m);
				else
					r->confirmar = true;
			} else if (i == 0) {
				r->confirmar = false;
			} else if (i == 1) {
				moldura_sair(m);
			} else {
				lancar(m, i == 2 ? "shutdown -r now" : "shutdown -p now");
			}
			r->inicio.chave[0] = '\0';
			desenho_mudou(m);
			return;
		}
	if (r->confirmar || py < 116 || px < 20)
		return;
	int col = (int)((px - 20) / CELULA_W), lin = (int)((py - 116) / R_INICIO_CELULA);
	int i = lin * R_INICIO_COLS + col;
	if (col < R_INICIO_COLS && i < m->nvistos) {
		lancar(m, m->progs[m->vistos[i]].exec);
		janelas_menu(m, false);
	}
}

static void
doca_clique(struct moldura *m, int i)
{
	struct ruptura *r = m->r;
	struct item_doca *it = &r->doca[i];
	switch (it->tipo) {
	case D_INICIO:
		janelas_menu(m, !m->menu_aberto);
		break;
	case D_LIXEIRA:
		lancar(m, existe("dolphin") ? "dolphin trash:/" : "xdg-open trash:/");
		break;
	case D_PROGRAMA:
		if (it->j != NULL) {
			/* O da frente: minimiza; os outros: vêm para a frente. */
			struct janela *a = m->ativa;
			bool frente = a != NULL && !a->minimizada && janelas_visivel(a) &&
			    (a == it->j || (it->prog >= 0 && programa_de(m, a->app) == it->prog) ||
			    (it->prog < 0 && strcmp(a->app, it->app) == 0));
			if (frente)
				janelas_minimizar(m, a);
			else
				janelas_ativar(m, it->j);
		} else if (it->prog >= 0) {
			lancar(m, m->progs[it->prog].exec);
		}
		break;
	default:
		break;
	}
}

bool
ruptura_clique(struct moldura *m, uint32_t botao, bool apertou)
{
	struct ruptura *r = m->r;
	double x = m->px, y = m->py;
	float a, b, c, d;

	if (!apertou)
		return ruptura_em(m, x, y);
	if (r->ajustes) {
		ajustes_caixa(m, &a, &b, &c, &d);
		if (dentro(x, y, a, b, c, d)) {
			if (botao == BTN_ESQ)
				ajustes_clique(m, x - a, y - b);
			return true;
		}
		ajustes_fechar(m);
	}
	enum menu_barra antes = r->menu;
	if (r->menu != MB_NENHUM) {
		menu_caixa(m, &a, &b, &c, &d);
		r->menu = MB_NENHUM;
		desenho_mudou(m);
		if (dentro(x, y, a, b, c, d)) {
			int i = (int)((y - b - 8) / R_MENU_ITEM);
			const char *it[4];
			r->menu = antes;
			int n = menu_itens(m, it);
			r->menu = MB_NENHUM;
			if (y >= b + 8 && i >= 0 && i < n) {
				r->menu = antes;
				menu_executar(m, i);
				r->menu = MB_NENHUM;
			}
			return true;
		}
	}
	const struct tela *t = &m->telas[0];
	bool na_marca = y < t->ly + R_BARRA && x < t->lx + 36;
	int na_doca = doca_em(m, x, y);
	if (m->menu_aberto) {
		inicio_caixa(m, &a, &b, &c, &d);
		if (dentro(x, y, a, b, c, d)) {
			if (botao == BTN_ESQ)
				inicio_clique(m, x, y);
			return true;
		}
		janelas_menu(m, false);
		if (na_marca || (na_doca >= 0 && r->doca[na_doca].tipo == D_INICIO))
			return true;
	}
	if (!dentro(x, y, (float)t->lx, (float)t->ly, (float)t->lw, (float)t->lh) ||
	    ruptura_tela_cheia(m, 0))
		return false;
	if (y < t->ly + R_BARRA) {
		double bx = x - t->lx;
		if (botao != BTN_ESQ)
			return true;
		if (na_marca) {
			janelas_menu(m, true);
		} else if (bx >= r->x_janela && bx < r->x_janela + r->w_janela) {
			if (antes != MB_JANELA && m->ativa != NULL) {
				r->menu = MB_JANELA;
				r->menu_janela = m->ativa;
				r->menu_t0 = tempo_ms();
			}
		} else if (bx >= r->x_ajuda && bx < r->x_ajuda + r->w_ajuda) {
			if (antes != MB_AJUDA) {
				r->menu = MB_AJUDA;
				r->menu_t0 = tempo_ms();
			}
		} else if (bx >= r->x_som && bx < r->x_som + 24) {
			lancar(m, "lume-som");
		} else if (bx >= r->x_rede && bx < r->x_rede + 24) {
			lancar(m, "lume-rede");
		}
		desenho_mudou(m);
		return true;
	}
	if (na_doca > -2) {
		if (na_doca >= 0 && botao == BTN_ESQ)
			doca_clique(m, na_doca);
		return true;
	}
	int w = widget_em(m, x, y);
	if (w >= 0) {
		/* os widgets só mostram: um clique abre o programa certo, e o botão
		 * direito, os ajustes da coluna */
		if (botao == BTN_DIR)
			ajustes_abrir(m);
		else if (botao == BTN_ESQ && w == W_DESEMPENHO)
			lancar_terminal(m, "top");
		else if (botao == BTN_ESQ && w == W_REDE)
			lancar(m, "lume-rede");
		return true;
	}
	return false;
}

bool
ruptura_clique_titulo(struct moldura *m, struct janela *j, uint32_t botao)
{
	if (botao != BTN_ESQ || !j->ssd || j->cheia)
		return false;
	for (int k = 0; k < 3; k++) {
		float cx, cy;
		botao_centro(j, k, &cx, &cy);
		if (fabs(m->px - cx) <= 10 && fabs(m->py - cy) <= 10) {
			if (k == 0)
				janelas_fechar(j);
			else if (k == 1)
				janelas_minimizar(m, j);
			else
				janelas_maximizar(m, j, !j->max);
			return true;
		}
	}
	return false;
}

/* --- as formas do cursor --------------------------------------------------- */

/* O ponteiro está num dos três botões da barra de título (os mesmos
 * quadrados de ruptura_clique_titulo)? */
bool
ruptura_no_botao(struct moldura *m, const struct janela *j)
{
	if (j == NULL || !j->ssd || j->cheia)
		return false;
	for (int k = 0; k < 3; k++) {
		float cx, cy;
		botao_centro(j, k, &cx, &cy);
		if (fabs(m->px - cx) <= 10 && fabs(m->py - cy) <= 10)
			return true;
	}
	return false;
}

/* A forma do cursor sobre as peças da Ruptura, para o tema (janelas_forma
 * pergunta quando ruptura_em diz que o ponto é dela). A mão no que um
 * clique faz alguma coisa, nas mesmas caixas e na mesma ordem de
 * ruptura_clique: os ajustes da coluna, o menu da barra, o Início, a barra
 * (a marca, Janela, Ajuda, o som e a rede), os ícones da doca e os widgets
 * que abrem um programa. No resto (o vidro, os divisores, um widget que só
 * mostra), a seta comum. */
int
ruptura_forma(struct moldura *m)
{
	struct ruptura *r = m->r;
	const int seta = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
	const int mao = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER;
	double x = m->px, y = m->py;
	float a, b, c, d;

	if (r->ajustes) {
		ajustes_caixa(m, &a, &b, &c, &d);
		if (dentro(x, y, a, b, c, d)) {
			double px = x - a, py = y - b;
			float pe = (float)ajustes_pe(), rb, pb;
			ajustes_botoes(&rb, &pb);
			if (dentro(px, py, pb, pe, 96, 28) || dentro(px, py, rb, pe, 150, 28))
				return mao;
			if (py < R_AJ_TOPO || py >= R_AJ_TOPO + W_N * R_AJ_LINHA)
				return seta;
			float ry, sobe, desce, chave;
			ajustes_linha((int)((py - R_AJ_TOPO) / R_AJ_LINHA), &ry, &sobe, &desce, &chave);
			return dentro(px, py, chave - 4, ry + 6, 48, 32) || dentro(px, py, sobe, ry + 8, 28, 28) ||
			    dentro(px, py, desce, ry + 8, 28, 28) ? mao : seta;
		}
	}
	if (r->menu != MB_NENHUM) {
		menu_caixa(m, &a, &b, &c, &d);
		if (dentro(x, y, a, b, c, d)) {
			const char *it[4];
			int i = (int)((y - b - 8) / R_MENU_ITEM);
			return y >= b + 8 && i >= 0 && i < menu_itens(m, it) ? mao : seta;
		}
	}
	if (m->menu_aberto) {
		inicio_caixa(m, &a, &b, &c, &d);
		if (dentro(x, y, a, b, c, d)) {
			double px = x - a, py = y - b;
			float bx[4], by, bw;
			const char *rot[4];
			int nb = inicio_botoes(m, bx, &by, &bw, rot);
			for (int i = 0; i < nb; i++)
				if (dentro(px, py, bx[i], by, bw, 28))
					return mao;
			if (r->confirmar || py < 116 || px < 20)
				return seta;
			int col = (int)((px - 20) / CELULA_W), lin = (int)((py - 116) / R_INICIO_CELULA);
			return col < R_INICIO_COLS && lin * R_INICIO_COLS + col < m->nvistos ? mao : seta;
		}
	}
	const struct tela *t = &m->telas[0];
	if (!dentro(x, y, (float)t->lx, (float)t->ly, (float)t->lw, (float)t->lh) ||
	    ruptura_tela_cheia(m, 0))
		return seta;
	if (y < t->ly + R_BARRA) {
		double bx = x - t->lx;
		bool na_marca = x < t->lx + 36;
		bool no_janela = m->ativa != NULL && bx >= r->x_janela && bx < r->x_janela + r->w_janela;
		bool no_resto = (bx >= r->x_ajuda && bx < r->x_ajuda + r->w_ajuda) ||
		    (bx >= r->x_som && bx < r->x_som + 24) || (bx >= r->x_rede && bx < r->x_rede + 24);
		return na_marca || no_janela || no_resto ? mao : seta;
	}
	int na_doca = doca_em(m, x, y);
	if (na_doca > -2)
		return na_doca >= 0 ? mao : seta;
	int w = widget_em(m, x, y);
	return w == W_DESEMPENHO || w == W_REDE ? mao : seta;
}

bool
ruptura_tecla(struct moldura *m, xkb_keysym_t sym, const char *utf8)
{
	struct ruptura *r = m->r;
	if (r->ajustes)
		return ajustes_tecla(m, sym);
	/* Um menu da barra aberto, sem o Início: o Esc o fecha; o resto vai
	 * à janela ativa. */
	if (!m->menu_aberto) {
		if (sym != XKB_KEY_Escape || r->menu == MB_NENHUM)
			return false;
		r->menu = MB_NENHUM;
		desenho_mudou(m);
		return true;
	}
	switch (sym) {
	case XKB_KEY_Escape:
		if (r->confirmar)
			r->confirmar = false;
		else
			janelas_menu(m, false);
		break;
	case XKB_KEY_Return:
	case XKB_KEY_KP_Enter:
		if (!r->confirmar && m->nvistos > 0 && m->sel < m->nvistos) {
			lancar(m, m->progs[m->vistos[m->sel]].exec);
			janelas_menu(m, false);
		}
		break;
	case XKB_KEY_Left:
		if (m->sel > 0)
			m->sel--;
		break;
	case XKB_KEY_Right:
		if (m->sel < m->nvistos - 1)
			m->sel++;
		break;
	case XKB_KEY_Up:
		if (m->sel >= R_INICIO_COLS)
			m->sel -= R_INICIO_COLS;
		break;
	case XKB_KEY_Down:
		if (m->sel + R_INICIO_COLS < m->nvistos)
			m->sel += R_INICIO_COLS;
		break;
	default:
		return janelas_menu_tecla(m, sym, utf8);
	}
	desenho_mudou(m);
	return true;
}

/* --- a partida ------------------------------------------------------------ */

static void
fazer_papel(struct moldura *m)
{
	struct ruptura *r = m->r;
	const struct tela *t = &m->telas[0];
	int w = t->pw, h = t->ph, pw = w / 4 > 1 ? w / 4 : 1, ph = h / 4 > 1 ? h / 4 : 1;
	GLuint fb, fb_tmp, tmp, fb_d;

	r->papel_w = w;
	r->papel_h = h;
	glDisable(GL_BLEND);
	desenho_alvo(&fb, &r->tex_papel, w, h);
	desenho_vista_textura(w, h);
	desenho_usar(m, r->p_papel);
	glUniform2f(glGetUniformLocation(r->p_papel, "tam"), (float)t->lw, (float)t->lh);
	glUniform3fv(glGetUniformLocation(r->p_papel, "fundo"), 1, FUNDO);
	glUniform3fv(glGetUniformLocation(r->p_papel, "vermelho"), 1, VERMELHO);
	glUniform3fv(glGetUniformLocation(r->p_papel, "ocre"), 1, OCRE);
	glUniform3fv(glGetUniformLocation(r->p_papel, "verde"), 1, VERDE);
	glUniform3fv(glGetUniformLocation(r->p_papel, "jacaranda"), 1, JACARANDA);
	glUniform3fv(glGetUniformLocation(r->p_papel, "creme"), 1, TEXTO);
	desenho_quad(m, 0, 0, 1, 1, 0, 0, 1, 1);

	/* O desfoque guardado: 10 px lógicos, numa cópia de 1/4. */
	float sigma = 10.0f * t->escala / 4.0f;
	desenho_alvo(&fb_tmp, &tmp, pw, ph);
	desenho_alvo(&fb_d, &r->tex_desfocado, pw, ph);
	desenho_vista_textura(pw, ph);
	desenho_usar(m, r->p_desfoque);
	glUniform1i(glGetUniformLocation(r->p_desfoque, "tex"), 0);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, r->tex_papel);
	glUniform2f(glGetUniformLocation(r->p_desfoque, "passo"), sigma / 2.0f / (float)pw, 0);
	glUniform1f(glGetUniformLocation(r->p_desfoque, "saturacao"), 1);
	glBindFramebuffer(GL_FRAMEBUFFER, fb_tmp);
	desenho_quad(m, 0, 0, 1, 1, 0, 1, 1, 0);
	glBindFramebuffer(GL_FRAMEBUFFER, fb_d);
	glBindTexture(GL_TEXTURE_2D, tmp);
	glUniform2f(glGetUniformLocation(r->p_desfoque, "passo"), 0, sigma / 2.0f / (float)ph);
	glUniform1f(glGetUniformLocation(r->p_desfoque, "saturacao"), 1.6f);
	desenho_quad(m, 0, 0, 1, 1, 0, 1, 1, 0);
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glDeleteFramebuffers(1, &fb);
	glDeleteFramebuffers(1, &fb_tmp);
	glDeleteFramebuffers(1, &fb_d);
	glDeleteTextures(1, &tmp);
}

bool
ruptura_iniciar(struct moldura *m)
{
	static const char *regular[] = { "Archivo-Regular.ttf", "IBMPlexSans-Regular.ttf",
		"DejaVuSans.ttf", NULL };
	static const char *semi[] = { "Archivo-SemiBold.ttf", "IBMPlexSans-SemiBold.ttf",
		"IBMPlexSans-Medium.ttf", "DejaVuSans-Bold.ttf", NULL };
	static const char *largo[] = { "Archivo_Expanded-Bold.ttf", "ArchivoExpanded-Bold.ttf",
		"Archivo-Bold.ttf", "IBMPlexSans-Bold.ttf", "DejaVuSans-Bold.ttf", NULL };
	struct ruptura *r = calloc(1, sizeof(*r));
	if (r == NULL)
		return false;
	m->r = r;
	if (!(r->p_forma = desenho_programa(FS_FORMA)) ||
	    !(r->p_mascara = desenho_programa(FS_MASCARA)) ||
	    !(r->p_papel = desenho_programa(FS_PAPEL)) ||
	    !(r->p_desfoque = desenho_programa(FS_DESFOQUE)))
		return false;
	r->f_texto = fonte(regular);
	if (r->f_texto == NULL)
		r->f_texto = m->fonte;
	r->f_semi = fonte(semi);
	if (r->f_semi == NULL)
		r->f_semi = r->f_texto;
	r->f_largo = fonte(largo);
	if (r->f_largo == NULL)
		r->f_largo = r->f_semi;
	if (!rtex_criar(m, &r->barra, m->telas[0].lw, R_BARRA) || !rtex_criar(m, &r->hora, 200, R_BARRA) ||
	    !rtex_criar(m, &r->widgets, R_COLUNA, R_COLUNA_MAX) ||
	    !rtex_criar(m, &r->ajt, R_INICIO_W, R_AJ_TOPO + W_N * R_AJ_LINHA + 72) || !rtex_criar(m, &r->inicio, R_INICIO_W, 540) ||
	    !rtex_criar(m, &r->menut, R_MENU_W, 4 * R_MENU_ITEM + 16))
		return false;
	fazer_papel(m);

	struct passwd *pw = getpwuid(getuid());
	if (pw != NULL && pw->pw_gecos != NULL && pw->pw_gecos[0] && pw->pw_gecos[0] != ',')
		snprintf(r->usuario, sizeof(r->usuario), "%.*s", (int)strcspn(pw->pw_gecos, ","),
		    pw->pw_gecos);
	else
		snprintf(r->usuario, sizeof(r->usuario), "%s", pw ? pw->pw_name : "você");
	if (!m->bloquear[0] && existe("swaylock"))
		snprintf(m->bloquear, sizeof(m->bloquear), "swaylock -f -c 101218");
	janelas_programas(m);
	r->doca_suja = true;
	r->rx_taxa = r->tx_taxa = -1;
	dados_atualizar(m);
	widgets_ler(m);
	r->t_widgets = wl_event_loop_add_timer(m->laco, widgets_tempo, m);
	wl_event_source_timer_update(r->t_widgets, 1000);
	return true;
}

void
ruptura_telas_mudaram(struct moldura *m)
{
	struct ruptura *r = m->r;
	const struct tela *t = &m->telas[0];
	if (r == NULL)
		return;
	/* A barra e o papel são da tela principal (que pode ser outra). */
	if (r->barra.w != t->lw) {
		motor_destruir(r->barra.mot);
		glDeleteTextures(1, &r->barra.tex);
		if (!rtex_criar(m, &r->barra, t->lw, R_BARRA))
			fprintf(stderr, "lume-moldura: a barra da Ruptura não refez\n");
	}
	if (r->papel_w != t->pw || r->papel_h != t->ph) {
		glDeleteTextures(1, &r->tex_papel);
		glDeleteTextures(1, &r->tex_desfocado);
		fazer_papel(m);
	}
	r->barra.chave[0] = '\0';
	r->doca_suja = true;
}

/* As peças, para os testes (lume-moldura --estado). */
int
ruptura_estado(struct moldura *m, char *buf, size_t n)
{
	struct ruptura *r = m->r;
	float dx, dy, dw, dh, ix, iy, iw, ih;
	doca_caixa(m, &dx, &dy, &dw, &dh);
	inicio_caixa(m, &ix, &iy, &iw, &ih);
	char lista[160] = "", aj[64] = "fechado";
	int ids[W_N], ys[W_N], hs[W_N];
	int nw = widgets_layout(m, ids, ys, hs);
	size_t k = 0;
	for (int i = 0; i < nw && k < sizeof(lista) - 16; i++)
		k += (size_t)snprintf(lista + k, sizeof(lista) - k, "%s%s", i ? "," : "",
		    WIDGETS[ids[i]].id);
	if (r->ajustes) {
		float ax, ay, aw, ah;
		ajustes_caixa(m, &ax, &ay, &aw, &ah);
		snprintf(aj, sizeof(aj), "%.0f,%.0f,%.0f,%.0f", (double)ax, (double)ay, (double)aw,
		    (double)ah);
	}
	return snprintf(buf, n, " janela=%d,%d ajuda=%d,%d doca=%.0f,%.0f,%.0f,%.0f "
	    "inicio=%.0f,%.0f,%.0f,%.0f menu_barra=%s widgets=%s bateria=%s ajustes=%s",
	    r->x_janela, r->w_janela, r->x_ajuda,
	    r->w_ajuda, (double)dx, (double)dy, (double)dw, (double)dh, (double)ix, (double)iy,
	    (double)iw, (double)ih, r->menu == MB_JANELA ? "janela" : r->menu == MB_AJUDA ? "ajuda" :
	    "nenhum", nw ? lista : "nenhum", r->tem_bat ? "sim" : "nao", aj);
}
