/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * O desenho do lume-moldura, em OpenGL ES 3.
 *
 * Por quadro:
 *   1. o fundo: o papel com as fibras, e as camadas background e bottom
 *      dos outros programas (camadas.c);
 *   2. para cada janela de baixo para cima, a barra (as abas, desenhadas
 *      pelo lume-motor: letras em curvas, sobre o papel), o fio da moldura
 *      e o conteúdo do cliente, com a tinta do e-ink (as mesmas contas do
 *      filtro do KWin, papel.glsl; as fotos e os vídeos ficam com cor);
 *      depois o painel e as camadas top;
 *   3. os menus dos programas, as janelas soltas do X11, o menu de
 *      programas, as camadas overlay (e os menus delas) e o ícone de
 *      arrastar; as camadas e os menus delas levam a tinta como as janelas;
 *   4. a viscosidade: o quadro novo assenta sobre o anterior;
 *   5. o cursor por cima, já na tela (sem assentar: ele segue a mão); com
 *      o cursor por hardware (cursor.c), ele vai no plano da placa e não
 *      é pintado aqui.
 *
 * Com a tela bloqueada, o passo 2 e o 3 são só as superfícies de bloqueio
 * (uma por tela, sem a tinta: o desenho é do programa de bloqueio), ou,
 * sem o programa, o aviso de como destravar, no meio do papel.
 *
 * Com vários monitores, os passos 1 a 3 e o 5 vão uma vez por tela, cada
 * uma na sua parte do quadro e na sua escala (o espaço é lógico; o
 * viewport de cada passo leva a parte lógica da tela aos pixels dela).
 *
 * Cada passo só trabalha onde a tela mudou (o dano, dano.c): os passos 1 a
 * 3 desenham a cena inteira com o glScissor em cada retângulo do dano da
 * cena (o quadro da tela guarda o anterior; o fundo opaco vem primeiro e
 * cobre o resto do quadro anterior no recorte); a viscosidade mistura só
 * na região que assenta (com a do quadro anterior: o histórico é
 * pingue-pongue); a saída recebe a mistura e o cursor pintado, o antigo e
 * o novo, unidos aos danos dos quadros que o buffer de trás ainda não viu
 * (a idade dele). O que a moldura desenha (as janelas, as barras, o fio, o
 * painel, os menus, as camadas) entra no dano pelo retrato: a lista do que
 * cada quadro de uma tela desenha, comparada com a do quadro anterior; o
 * conteúdo dos programas, pelo dano dos commits. A Ruptura redesenha a
 * tela inteira a cada quadro.
 */
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <wayland-server-core.h>

#include "moldura.h"
#include "cursor-contas.h"
#include "xcursor-contas.h"
#include "papel.h"
#include "papel_glsl.inc"

#define GLSL "#version 300 es\nprecision highp float;\n"

static const char VS[] = GLSL
    "in vec2 pos;\n"
    "in vec2 uv;\n"
    "uniform vec4 tela;\n"
    "uniform float escala;\n"
    "out vec2 vUv;\n"
    "out vec2 vPos;\n"
    "void main() {\n"
    "    vUv = uv;\n"
    "    vPos = pos;\n"
    /* os cantos no pixel de verdade mais perto: numa escala fracionária,
     * um buffer na escala da tela cai pixel a pixel (nítido) */
    "    vec2 p = floor((pos - tela.xy) * escala + 0.5) / escala;\n"
    "    gl_Position = vec4(p.x / tela.z * 2.0 - 1.0, 1.0 - p.y / tela.w * 2.0, 0.0, 1.0);\n"
    "}\n";

/* O conteúdo de uma janela (o buffer do cliente: BGRA, com o alfa
 * pré-multiplicado) e a tinta do e-ink por cima. */
static const char FS_JANELA[] = GLSL
    "uniform sampler2D tex;\n"
    "uniform float opaca;\n"
    "uniform float troca;\n"
    "uniform float intensidade;\n"
    "uniform float grao;\n"
    "uniform vec3 papel;\n"
    "uniform vec3 tinta;\n"
    /* o recorte de cantos redondos (a Ruptura): x, y, w, h e o raio */
    "uniform vec4 recorte;\n"
    "uniform float raio;\n"
    "uniform float pixel;\n"
    "in vec2 vUv;\n"
    "in vec2 vPos;\n"
    "out vec4 cor;\n"
    LUME_PAPEL_GLSL
    "void main() {\n"
    "    vec4 t = texture(tex, vUv);\n"
    "    if (troca > 0.5) t = t.bgra;\n"
    "    if (opaca > 0.5) t.a = 1.0;\n"
    "    if (raio > 0.0) {\n"
    "        vec2 c = recorte.xy + recorte.zw * 0.5;\n"
    "        vec2 q = abs(vPos - c) - recorte.zw * 0.5 + raio;\n"
    "        float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - raio;\n"
    "        t *= clamp(0.5 - d / pixel, 0.0, 1.0);\n"
    "    }\n"
    "    vec3 c = t.a > 0.0 ? t.rgb / t.a : vec3(0.0);\n"
    "    if (intensidade > 0.0) {\n"
    "        float l = dot(c, vec3(0.2126, 0.7152, 0.0722));\n"
    "        l = smoothstep(0.03, 0.97, l);\n"
    "        l = mix(l, l * l * (3.0 - 2.0 * l), 0.35);\n"
    "        float n = lume_fibras(gl_FragCoord.xy) - 0.5;\n"
    "        l = lume_grao(l, n, grao);\n"
    "        vec3 e = mix(tinta, lume_folha(papel, n, grao), l);\n"
    "        c = mix(c, e, intensidade);\n"
    "    }\n"
    "    cor = vec4(c * t.a, t.a);\n"
    "}\n";

static const char FS_TEXTURA[] = GLSL
    "uniform sampler2D tex;\n"
    "uniform float bgra;\n"
    "in vec2 vUv;\n"
    "out vec4 cor;\n"
    "void main() {\n"
    "    vec4 t = texture(tex, vUv);\n"
    "    cor = bgra > 0.5 ? t.bgra : t;\n"
    "}\n";

static const char FS_COR[] = GLSL
    "uniform vec4 c;\n"
    "out vec4 cor;\n"
    "void main() { cor = c; }\n";

static const char FS_FUNDO[] = GLSL
    "uniform vec3 papel;\n"
    "uniform float grao;\n"
    "out vec4 cor;\n"
    LUME_PAPEL_GLSL
    "void main() {\n"
    "    float n = lume_fibras(gl_FragCoord.xy) - 0.5;\n"
    "    cor = vec4(lume_folha(papel, n, grao), 1.0);\n"
    "}\n";

static const char FS_MISTURA[] = GLSL
    "uniform sampler2D novo;\n"
    "uniform sampler2D antes;\n"
    "uniform float f;\n"
    "out vec4 cor;\n"
    "void main() {\n"
    "    ivec2 p = ivec2(gl_FragCoord.xy);\n"
    "    cor = mix(texelFetch(antes, p, 0), texelFetch(novo, p, 0), f);\n"
    "}\n";

static GLuint
compilar(GLenum tipo, const char *fonte)
{
	GLuint s = glCreateShader(tipo);
	GLint ok;
	glShaderSource(s, 1, &fonte, NULL);
	glCompileShader(s);
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[2048];
		glGetShaderInfoLog(s, sizeof(log), NULL, log);
		fprintf(stderr, "lume-moldura: shader: %s\n", log);
		return 0;
	}
	return s;
}

static GLuint
programa(const char *fs)
{
	GLuint v = compilar(GL_VERTEX_SHADER, VS), f = compilar(GL_FRAGMENT_SHADER, fs);
	GLint ok;
	if (!v || !f)
		return 0;
	GLuint p = glCreateProgram();
	glAttachShader(p, v);
	glAttachShader(p, f);
	glBindAttribLocation(p, 0, "pos");
	glBindAttribLocation(p, 1, "uv");
	glLinkProgram(p);
	glGetProgramiv(p, GL_LINK_STATUS, &ok);
	glDeleteShader(v);
	glDeleteShader(f);
	if (!ok) {
		char log[2048];
		glGetProgramInfoLog(p, sizeof(log), NULL, log);
		fprintf(stderr, "lume-moldura: programa: %s\n", log);
		return 0;
	}
	return p;
}

static void
alvo(GLuint *fb, GLuint *tex, int w, int h)
{
	glGenTextures(1, tex);
	glBindTexture(GL_TEXTURE_2D, *tex);
	glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glGenFramebuffers(1, fb);
	glBindFramebuffer(GL_FRAMEBUFFER, *fb);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, *tex, 0);
}

/* O cursor da moldura: uma seta de tinta com borda de papel (as contas em
 * cursor-contas.h, as mesmas do plano do cursor). O tamanho da textura, em
 * pixels: os lógicos na escala. */
static int seta_w = CURSOR_SETA_W, seta_h = CURSOR_SETA_H;

static void
fazer_seta(struct moldura *m)
{
	/* Desenhada no tamanho da escala (nítida numa tela 2x). */
	const int e = (int)ceilf(m->escala - 0.001f), W = CURSOR_SETA_W * e, H = CURSOR_SETA_H * e;
	seta_w = W;
	seta_h = H;
	unsigned char *px = malloc((size_t)(W * H * 4));
	if (px == NULL)
		return;
	cursor_seta(px, W, H, (float)e, m->papel, m->cor_tinta, false);
	glGenTextures(1, &m->tex_seta);
	glBindTexture(GL_TEXTURE_2D, m->tex_seta);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
	free(px);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
}

static motor_fonte *
abrir_fonte(void)
{
	static const char *fontes[] = {
		"/usr/local/share/fonts/plex-ttf/IBMPlexSans-Regular.ttf",
		"/usr/local/share/fonts/IBMPlex/IBMPlexSans-Regular.ttf",
		"/usr/share/fonts/truetype/ibm-plex/IBMPlexSans-Regular.ttf",
		"/usr/local/share/fonts/noto/NotoSans-Regular.ttf",
		"/usr/local/share/fonts/dejavu/DejaVuSans.ttf",
		"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
		"/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
		NULL
	};
	const char *e = getenv("LUME_MOLDURA_FONTE");
	if (e != NULL) {
		motor_fonte *f = motor_fonte_abrir(e);
		if (f != NULL)
			return f;
	}
	for (int i = 0; fontes[i]; i++) {
		motor_fonte *f = motor_fonte_abrir(fontes[i]);
		if (f != NULL)
			return f;
	}
	return NULL;
}

/* Um tamanho lógico em pixels das peças do motor. */
static int
px_motor(const struct moldura *m, int logico)
{
	return (int)ceilf((float)logico * m->escala - 0.01f);
}

/* Um motor para as peças: no papel, ou (mascara) uma máscara para a
 * Ruptura: tinta sobre o branco, sem fibras, que vira a cobertura. */
motor *
desenho_criar_motor(struct moldura *m, int w, int h, bool mascara)
{
	motor_opcoes o = {
		.papel = { mascara ? 1 : m->papel[0], mascara ? 1 : m->papel[1],
		    mascara ? 1 : m->papel[2] },
		.grao = mascara ? 0 : m->grao,
		.viscosidade_ms = 0,
		.colorido = false,
	};
	motor *r = motor_criar(w, h, &o);
	if (r == NULL)
		fprintf(stderr, "lume-moldura: motor: %s\n", motor_erro());
	return r;
}

static motor *
criar_motor(struct moldura *m, int w, int h)
{
	return desenho_criar_motor(m, w, h, false);
}

void
desenho_tela_nova(struct moldura *m, struct tela *t)
{
	(void)m;
	alvo(&t->fb_quadro, &t->tex_quadro, t->pw, t->ph);
	alvo(&t->fb_hist[0], &t->tex_hist[0], t->pw, t->ph);
	alvo(&t->fb_hist[1], &t->tex_hist[1], t->pw, t->ph);
	t->lido = 0;
	t->hist_limpo = true;
	/* O primeiro quadro dela é inteiro. */
	dano_tela_zerar(t);
	t->dir_motivo = DIR_SEM_CHEIA;
}

void
desenho_tela_saiu(struct moldura *m, struct tela *t)
{
	(void)m;
	GLuint fbs[3] = { t->fb_quadro, t->fb_hist[0], t->fb_hist[1] };
	GLuint texs[3] = { t->tex_quadro, t->tex_hist[0], t->tex_hist[1] };
	glDeleteFramebuffers(3, fbs);
	glDeleteTextures(3, texs);
	t->fb_quadro = t->fb_hist[0] = t->fb_hist[1] = 0;
	t->tex_quadro = t->tex_hist[0] = t->tex_hist[1] = 0;
	free(t->retrato);
	t->retrato = NULL;
	t->nretrato = t->cap_retrato = 0;
}

/* As peças do motor do tamanho do arranjo: as barras de título (em todas
 * as interfaces), o painel e o menu (na Lume). */
static bool
pecas_criar(struct moldura *m)
{
	int lm = px_motor(m, m->w), mw = px_motor(m, MENU_W);
	int mh = px_motor(m, MENU_ITEM + 8 + (MENU_ITENS + 1) * MENU_ITEM + 8);
	/* Na Ruptura, as barras de título são máscaras (o vidro vem por
	 * baixo), e o painel e o menu são dela (ruptura.c). */
	bool r = m->interface == IF_RUPTURA;
	m->mot_barra = desenho_criar_motor(m, lm, px_motor(m, BARRA), r);
	if (m->mot_barra == NULL)
		return false;
	m->pecas_w = m->w;
	m->pecas_escala = m->escala;
	if (r)
		return true;
	m->mot_painel = criar_motor(m, lm, px_motor(m, PAINEL));
	m->mot_menu = criar_motor(m, mw, mh);
	if (!m->mot_painel || !m->mot_menu)
		return false;
	GLuint fb;
	alvo(&fb, &m->painel_tex, lm, px_motor(m, PAINEL));
	glDeleteFramebuffers(1, &fb);
	alvo(&fb, &m->menu_tex, mw, mh);
	glDeleteFramebuffers(1, &fb);
	m->painel_sujo = m->menu_sujo = true;
	return true;
}

void
desenho_pecas_refazer(struct moldura *m)
{
	if (m->w == m->pecas_w && m->escala == m->pecas_escala)
		return;
	/* As texturas das barras são do tamanho do arranjo (o uv conta com
	 * m->w): todas de novo, no próximo quadro. */
	struct janela *j;
	wl_list_for_each(j, &m->janelas, link) {
		if (j->barra_tex)
			glDeleteTextures(1, &j->barra_tex);
		j->barra_tex = 0;
		j->barra_w = 0;
		j->barra_suja = true;
	}
	motor_destruir(m->mot_barra);
	motor_destruir(m->mot_painel);
	motor_destruir(m->mot_menu);
	m->mot_barra = m->mot_painel = m->mot_menu = NULL;
	GLuint texs[2] = { m->painel_tex, m->menu_tex };
	glDeleteTextures(2, texs);
	m->painel_tex = m->menu_tex = 0;
	if (!pecas_criar(m))
		fprintf(stderr, "lume-moldura: as peças do motor não refizeram\n");
}

bool
desenho_iniciar(struct moldura *m)
{
	if (!(m->p_janela = programa(FS_JANELA)) || !(m->p_textura = programa(FS_TEXTURA)) ||
	    !(m->p_cor = programa(FS_COR)) || !(m->p_fundo = programa(FS_FUNDO)) ||
	    !(m->p_mistura = programa(FS_MISTURA)))
		return false;
	glGenVertexArrays(1, &m->vao);
	glGenBuffers(1, &m->vbo);
	glBindVertexArray(m->vao);
	glBindBuffer(GL_ARRAY_BUFFER, m->vbo);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)0);
	glEnableVertexAttribArray(1);
	glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)(2 * sizeof(float)));
	glBindVertexArray(0);

	/* As texturas de cada tela são em pixels de verdade (o tamanho dela);
	 * o resto do desenho é em pixels lógicos (m->w x m->h), que a escala
	 * de cada tela multiplica. As peças do motor (as barras, o painel, o
	 * menu) vão na maior das escalas. */
	for (int i = 0; i < m->ntelas; i++)
		desenho_tela_nova(m, &m->telas[i]);
	fazer_seta(m);

	m->fonte = abrir_fonte();
	if (m->fonte == NULL) {
		fprintf(stderr, "lume-moldura: nenhuma fonte (LUME_MOLDURA_FONTE)\n");
		return false;
	}
	return pecas_criar(m);
}

/* --- as peças desenhadas pelo motor ---------------------------------------- */

/* O texto que cabe em "largura" (corta com reticências). */
static void
caber(motor_fonte *f, const char *texto, float tam, float largura, char *saida, size_t n)
{
	snprintf(saida, n, "%s", texto);
	if (motor_fonte_largura(f, saida, tam) <= largura)
		return;
	size_t l = strlen(saida);
	while (l > 0) {
		/* volta um caractere UTF-8 */
		do
			l--;
		while (l > 0 && ((unsigned char)saida[l] & 0xc0) == 0x80);
		saida[l] = '\0';
		char t[512];
		snprintf(t, sizeof(t), "%s…", saida);
		if (motor_fonte_largura(f, t, tam) <= largura) {
			snprintf(saida, n, "%s", t);
			return;
		}
	}
}

static void
renderizar(struct moldura *m, motor *mot, const motor_cena *c, GLuint tex)
{
	GLuint fb;
	glGenFramebuffers(1, &fb);
	glBindFramebuffer(GL_FRAMEBUFFER, fb);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
	motor_cena_enviar(mot, c);
	motor_reiniciar_historico(mot);
	motor_quadro(mot, m->escala, 0, 0, 16);
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glDeleteFramebuffers(1, &fb);
}

static void
cruz(motor_cena *c, float x, float y, float r, float d)
{
	motor_cena_traco(c, x - r, y - r, x + r, y + r, 1.4f);
	motor_cena_pintar(c, 0, 0, 0, d);
	motor_cena_traco(c, x - r, y + r, x + r, y - r, 1.4f);
	motor_cena_pintar(c, 0, 0, 0, d);
}

static void
contorno(motor_cena *c, float x, float y, float w, float h, float l, float d)
{
	motor_cena_retangulo(c, x, y, w, l);
	motor_cena_pintar(c, 0, 0, 0, d);
	motor_cena_retangulo(c, x, y + h - l, w, l);
	motor_cena_pintar(c, 0, 0, 0, d);
	motor_cena_retangulo(c, x, y, l, h);
	motor_cena_pintar(c, 0, 0, 0, d);
	motor_cena_retangulo(c, x + w - l, y, l, h);
	motor_cena_pintar(c, 0, 0, 0, d);
}

static void
desenhar_barra(struct moldura *m, struct janela *j)
{
	motor_cena c;
	int w = janelas_largura(j);
	bool ativa = m->ativa != NULL && (m->ativa == j ||
	    (j->pilha != NULL && m->ativa->pilha == j->pilha));
	float d = ativa ? 1.0f : 0.5f;

	if (w > m->w)
		w = m->w;
	if (!j->barra_tex) {
		GLuint fb;
		alvo(&fb, &j->barra_tex, px_motor(m, m->w), px_motor(m, BARRA));
		glDeleteFramebuffers(1, &fb);
	}
	motor_cena_iniciar(&c);
	int la, n = janelas_abas(j, &la);
	for (int i = 0; i < n; i++) {
		struct janela *a = j->pilha ? j->pilha->j[i] : j;
		bool atual = a == j;
		float x = (float)(i * la);
		if (j->pilha != NULL) {
			/* A aba da janela que aparece é a "de cima"; as outras ficam
			 * com o fio separando. */
			if (atual) {
				motor_cena_retangulo(&c, x, 0, (float)la, BARRA);
				motor_cena_pintar(&c, 0, 0, 0, ativa ? 0.10f : 0.05f);
			}
			motor_cena_retangulo(&c, x + la - 1, 6, 1, BARRA - 12);
			motor_cena_pintar(&c, 0, 0, 0, 0.35f);
		}
		char t[300];
		caber(m->fonte, a->titulo[0] ? a->titulo : (a->app[0] ? a->app : "sem título"),
		    14, (float)la - 20, t, sizeof(t));
		motor_cena_texto(&c, m->fonte, t, x + 10, 20, 14, 0, 0, 0, 0, 0,
		    atual ? d : d * 0.6f);
	}
	/* Os botões: minimizar, maximizar e fechar. */
	float cy = BARRA / 2.0f;
	float xf = w - BARRA / 2.0f, xm = w - 1.5f * BARRA, xn = w - 2.5f * BARRA;
	cruz(&c, xf, cy, 4.5f, d);
	contorno(&c, xm - 5, cy - 5, 10, 10, 1.4f, d);
	if (j->max)
		contorno(&c, xm - 2.5f, cy - 7.5f, 10, 10, 1.4f, d * 0.6f);
	motor_cena_retangulo(&c, xn - 5, cy + 3, 10, 1.4f);
	motor_cena_pintar(&c, 0, 0, 0, d);
	/* O fio de baixo. */
	motor_cena_retangulo(&c, 0, BARRA - 1, (float)w, 1);
	motor_cena_pintar(&c, 0, 0, 0, 0.30f);
	renderizar(m, m->mot_barra, &c, j->barra_tex);
	motor_cena_liberar(&c);
	j->barra_w = w;
	j->barra_suja = false;
	j->barra_versao++;
}

static void
desenhar_painel(struct moldura *m)
{
	motor_cena c;
	char t[128];
	time_t agora = time(NULL);

	motor_cena_iniciar(&c);
	/* O farol: um círculo com a luz. */
	motor_cena_elipse(&c, 18, PAINEL / 2.0f, 7, 7);
	motor_cena_pintar(&c, 0, 0, 0, 1);
	motor_cena_elipse(&c, 18, PAINEL / 2.0f, 3, 3);
	motor_cena_pintar(&c, 0, 0, 0, 0);
	motor_cena_texto(&c, m->fonte, "Programas", 32, 20, 14, 0, 0, 0, 0, 0,
	    m->menu_aberto ? 1.0f : 0.85f);
	if (m->menu_aberto) {
		motor_cena_retangulo(&c, 6, PAINEL - 3, 126, 2);
		motor_cena_pintar(&c, 0, 0, 0, 1);
	}
	struct item_painel itens[64];
	int n = janelas_painel(m, itens, 64);
	for (int i = 0; i < n; i++) {
		struct janela *j = itens[i].j;
		bool ativa = j == m->ativa;
		if (ativa) {
			motor_cena_retangulo(&c, (float)itens[i].x, 4, (float)itens[i].w, PAINEL - 8);
			motor_cena_pintar(&c, 0, 0, 0, 0.10f);
		}
		motor_cena_retangulo(&c, (float)itens[i].x, PAINEL - 5, (float)itens[i].w, 1);
		motor_cena_pintar(&c, 0, 0, 0, j->minimizada ? 0.15f : 0.40f);
		caber(m->fonte, j->titulo[0] ? j->titulo : j->app, 13, (float)itens[i].w - 14, t, sizeof(t));
		motor_cena_texto(&c, m->fonte, t, (float)itens[i].x + 7, 19.5f, 13, 0, 0, 0, 0, 0,
		    j->minimizada ? 0.45f : (ativa ? 1.0f : 0.75f));
	}
	strftime(t, sizeof(t), "%a %d %b  %H:%M", localtime(&agora));
	float lt = motor_fonte_largura(m->fonte, t, 14);
	float pw = (float)telas_painel_w(m);
	motor_cena_texto(&c, m->fonte, t, pw - lt - 14, 20, 14, 0, 0, 0, 0, 0, 0.9f);
	motor_cena_retangulo(&c, 0, PAINEL - 1, pw, 1);
	motor_cena_pintar(&c, 0, 0, 0, 0.30f);
	renderizar(m, m->mot_painel, &c, m->painel_tex);
	motor_cena_liberar(&c);
	m->painel_sujo = false;
	m->painel_versao++;
}

static void
desenhar_menu(struct moldura *m)
{
	motor_cena c;
	char t[300];
	int alt = janelas_menu_altura(m);

	motor_cena_iniciar(&c);
	snprintf(t, sizeof(t), "%s", m->filtro[0] ? m->filtro : "Procurar um programa…");
	motor_cena_texto(&c, m->fonte, t, 16, 26, 15, 0, 0, 0, 0, 0, m->filtro[0] ? 1.0f : 0.45f);
	if (m->filtro[0]) {
		float lt = motor_fonte_largura(m->fonte, m->filtro, 15);
		motor_cena_retangulo(&c, 17 + lt, 10, 1.2f, 20);
		motor_cena_pintar(&c, 0, 0, 0, 0.9f);
	}
	motor_cena_retangulo(&c, 10, MENU_ITEM + 6, MENU_W - 20, 1);
	motor_cena_pintar(&c, 0, 0, 0, 0.35f);
	for (int i = 0; i <= m->nvistos; i++) {
		float y = MENU_ITEM + 8 + (float)(i * MENU_ITEM);
		if (i == m->sel && i < m->nvistos) {
			motor_cena_retangulo(&c, 6, y + 1, MENU_W - 12, MENU_ITEM - 2);
			motor_cena_pintar(&c, 0, 0, 0, 0.10f);
		}
		if (i < m->nvistos) {
			caber(m->fonte, m->progs[m->vistos[i]].nome, 14, MENU_W - 40, t, sizeof(t));
			motor_cena_texto(&c, m->fonte, t, 18, y + 19, 14, 0, 0, 0, 0, 0, 1.0f);
		} else {
			motor_cena_retangulo(&c, 10, y + 2, MENU_W - 20, 1);
			motor_cena_pintar(&c, 0, 0, 0, 0.2f);
			motor_cena_texto(&c, m->fonte, "Sair da sessão", 18, y + 20, 14, 0, 0, 0, 0, 0, 0.6f);
		}
	}
	contorno(&c, 0, 0, MENU_W, (float)alt, 1.2f, 0.6f);
	renderizar(m, m->mot_menu, &c, m->menu_tex);
	motor_cena_liberar(&c);
	m->menu_sujo = false;
	m->menu_versao++;
}

/* O aviso da tela bloqueada sem o programa de bloqueio: as linhas no meio
 * de uma faixa da largura da tela maior (cabem na menor). */
#define AVISO_H		200
#define AVISO_LETRA	20.0f
#define AVISO_LINHA	30.0f

static const char AVISO[] =
    "A tela está bloqueada, mas o programa de bloqueio parou.\n"
    "Para destravar, troque de terminal (Ctrl+Alt+F2), entre com a sua senha "
    "e rode lume-moldura --destravar.";

static void
desenhar_aviso(struct moldura *m)
{
	int maior = 0, menor = INT_MAX;
	for (int i = 0; i < m->ntelas; i++) {
		if (m->telas[i].lw > maior)
			maior = m->telas[i].lw;
		if (m->telas[i].lw < menor)
			menor = m->telas[i].lw;
	}
	if (maior <= 0)
		return;
	if (m->mot_aviso == NULL) {
		GLuint fb;
		m->mot_aviso = criar_motor(m, px_motor(m, maior), px_motor(m, AVISO_H));
		if (m->mot_aviso == NULL)
			return;
		alvo(&fb, &m->aviso_tex, px_motor(m, maior), px_motor(m, AVISO_H));
		glDeleteFramebuffers(1, &fb);
		m->aviso_w = maior;
		m->aviso_h = AVISO_H;
	}
	/* As linhas: cada frase começa numa; as palavras que cabem na tela
	 * menor, com folga. */
	char linhas[6][256];
	int n = 0;
	float limite = (float)(menor - 80 > 200 ? menor - 80 : 200);
	char copia[sizeof(AVISO)];
	snprintf(copia, sizeof(copia), "%s", AVISO);
	char *ctxf, *frase = strtok_r(copia, "\n", &ctxf);
	for (; frase != NULL && n < 6; frase = strtok_r(NULL, "\n", &ctxf)) {
		linhas[n][0] = '\0';
		for (char *ctx, *p = strtok_r(frase, " ", &ctx); p != NULL; p = strtok_r(NULL, " ", &ctx)) {
			char t[512];
			snprintf(t, sizeof(t), "%s%s%s", linhas[n], linhas[n][0] ? " " : "", p);
			if (linhas[n][0] && motor_fonte_largura(m->fonte, t, AVISO_LETRA) > limite) {
				if (n + 1 == 6)
					break;
				snprintf(linhas[++n], sizeof(linhas[0]), "%s", p);
			} else {
				snprintf(linhas[n], sizeof(linhas[0]), "%s", t);
			}
		}
		n++;
	}
	motor_cena c;
	motor_cena_iniciar(&c);
	float y = (AVISO_H - n * AVISO_LINHA) / 2.0f + AVISO_LETRA;
	for (int i = 0; i < n; i++, y += AVISO_LINHA) {
		float w = motor_fonte_largura(m->fonte, linhas[i], AVISO_LETRA);
		motor_cena_texto(&c, m->fonte, linhas[i], (m->aviso_w - w) / 2.0f, y, AVISO_LETRA,
		    0, 0, 0, 0, 0, 1.0f);
	}
	renderizar(m, m->mot_aviso, &c, m->aviso_tex);
	motor_cena_liberar(&c);
	m->aviso_sujo = false;
	m->aviso_versao++;
}

/* --- o quadro ------------------------------------------------------------- */

static void
quad(struct moldura *m, float x, float y, float w, float h, float u0, float v0, float u1, float v1)
{
	float v[] = {
		x, y, u0, v0, x + w, y, u1, v0, x + w, y + h, u1, v1,
		x, y, u0, v0, x + w, y + h, u1, v1, x, y + h, u0, v1,
	};
	glBindBuffer(GL_ARRAY_BUFFER, m->vbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(v), v, GL_STREAM_DRAW);
	glDrawArrays(GL_TRIANGLES, 0, 6);
}

/* A parte lógica que o passo de agora desenha (a de uma tela). */
static float vista[4] = { 0, 0, 1, 1 }, vista_escala = 1;
/* Desenhando para uma captura (fora da tela): não conta como visto. */
static bool fora_da_tela;

static void
usar(struct moldura *m, GLuint p)
{
	glUseProgram(p);
	glUniform4f(glGetUniformLocation(p, "tela"), vista[0], vista[1], vista[2], vista[3]);
	glUniform1f(glGetUniformLocation(p, "escala"), vista_escala);
	glBindVertexArray(m->vao);
}

/* O passo de uma tela: o viewport no quadro dela (cada tela tem o seu, do
 * tamanho dela) e a parte lógica dela. */
static void
vista_tela(struct moldura *m, const struct tela *t)
{
	(void)m;
	glViewport(0, 0, t->pw, t->ph);
	vista[0] = (float)t->lx;
	vista[1] = (float)t->ly;
	vista[2] = (float)t->lw;
	vista[3] = (float)t->lh;
	vista_escala = (float)t->pw / (float)t->lw;
}

/* O quadro inteiro de uma tela: o quad de 0 a 1 cobre tudo. */
static void
vista_inteira(const struct tela *t)
{
	glViewport(0, 0, t->pw, t->ph);
	vista[0] = vista[1] = 0;
	vista[2] = vista[3] = 1;
	vista_escala = 1;
}

static void
textura(struct moldura *m, GLuint tex, float x, float y, float w, float h,
    float u0, float v0, float u1, float v1, bool bgra)
{
	usar(m, m->p_textura);
	glUniform1f(glGetUniformLocation(m->p_textura, "bgra"), bgra ? 1.0f : 0.0f);
	glUniform1i(glGetUniformLocation(m->p_textura, "tex"), 0);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, tex);
	quad(m, x, y, w, h, u0, v0, u1, v1);
}

static void
retangulo(struct moldura *m, float x, float y, float w, float h, float a)
{
	usar(m, m->p_cor);
	/* a tinta pré-multiplicada */
	glUniform4f(glGetUniformLocation(m->p_cor, "c"), m->cor_tinta[0] * a,
	    m->cor_tinta[1] * a, m->cor_tinta[2] * a, a);
	quad(m, x, y, w, h, 0, 0, 0, 0);
}

/* Uma superfície só (sem as filhas), com o programa da janela já em uso. */
static void
uma_sup(struct moldura *m, struct sup *s, float x, float y, float intensidade)
{
	if (s->tem_buffer && s->tex) {
		if (!fora_da_tela)
			apresentacao_visto(m, s, x, y);
		glActiveTexture(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D, s->tex);
		glUniform1f(glGetUniformLocation(m->p_janela, "opaca"), s->opaca ? 1.0f : 0.0f);
		glUniform1f(glGetUniformLocation(m->p_janela, "troca"), s->gpu ? 0.0f : 1.0f);
		glUniform1f(glGetUniformLocation(m->p_janela, "intensidade"), intensidade);
		/* A parte do buffer (o viewporter), em coordenadas da superfície. */
		float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
		if (s->vsw > 0 && s->tw > 0 && s->th > 0) {
			float e = (float)(s->escala > 0 ? s->escala : 1);
			u0 = (float)s->vsx * e / s->tw;
			v0 = (float)s->vsy * e / s->th;
			u1 = (float)(s->vsx + s->vsw) * e / s->tw;
			v1 = (float)(s->vsy + s->vsh) * e / s->th;
		}
		if (s->invertida)
			quad(m, x, y, (float)s->w, (float)s->h, u0, 1 - v0, u1, 1 - v1);
		else
			quad(m, x, y, (float)s->w, (float)s->h, u0, v0, u1, v1);
	}
}

static void
arvore(struct moldura *m, struct sup *s, float x, float y, float intensidade)
{
	uma_sup(m, s, x, y, intensidade);
	struct sub *f;
	wl_list_for_each(f, &s->subs, link)
		if (f->s != NULL)
			arvore(m, f->s, x + f->x, y + f->y, intensidade);
}

static void
usar_janela(struct moldura *m, float rx, float ry, float rw, float rh, float raio)
{
	usar(m, m->p_janela);
	glUniform1i(glGetUniformLocation(m->p_janela, "tex"), 0);
	glUniform4f(glGetUniformLocation(m->p_janela, "recorte"), rx, ry, rw, rh);
	glUniform1f(glGetUniformLocation(m->p_janela, "raio"), raio);
	glUniform1f(glGetUniformLocation(m->p_janela, "pixel"), 1.0f / vista_escala);
	glUniform1f(glGetUniformLocation(m->p_janela, "grao"), m->grao);
	glUniform3fv(glGetUniformLocation(m->p_janela, "papel"), 1, m->papel);
	glUniform3fv(glGetUniformLocation(m->p_janela, "tinta"), 1, m->cor_tinta);
}

void
desenho_conteudo(struct moldura *m, struct sup *s, float x, float y, float intensidade,
    float rx, float ry, float rw, float rh, float raio)
{
	usar_janela(m, rx, ry, rw, rh, raio);
	arvore(m, s, x, y, intensidade);
}

static void
conteudo(struct moldura *m, struct sup *s, float x, float y, float intensidade)
{
	desenho_conteudo(m, s, x, y, intensidade, 0, 0, 0, 0, 0);
}

static float
intensidade_de(struct moldura *m, const struct janela *j)
{
	return m->tinta_ligada && j != NULL ? m->tinta * j->tinta : 0.0f;
}

/* A textura do cursor do tema, com o quadro de agora (só quando muda). */
static void
textura_tema(struct moldura *m, const struct xcursor_quadro *q)
{
	if (m->ct_tex && m->ct_tex_serie == m->ct_serie)
		return;
	if (!m->ct_tex) {
		glGenTextures(1, &m->ct_tex);
		glBindTexture(GL_TEXTURE_2D, m->ct_tex);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	} else {
		glBindTexture(GL_TEXTURE_2D, m->ct_tex);
	}
	/* B, G, R, A na memória, como um wl_shm: o shader troca (bgra). */
	glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, q->w, q->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, q->px);
	m->ct_tex_serie = m->ct_serie;
}

bool
desenho_cursor_imagem(struct moldura *m, struct imagem_cursor *ic)
{
	memset(ic, 0, sizeof(*ic));
	const struct xcursor_quadro *q;
	switch (formas_revisar(m)) {
	case CI_CLIENTE: {
		struct sup *c = m->cursor;
		ic->sup = c;
		ic->tex = c->tex;
		ic->tw = c->tw;
		ic->th = c->th;
		ic->w = (float)c->w;
		ic->h = (float)c->h;
		ic->hx = (float)c->cursor_hx;
		ic->hy = (float)c->cursor_hy;
		ic->bgra = !c->gpu;
		return ic->w > 0 && ic->h > 0;
	}
	case CI_TEMA:
		/* Do tema: ct_escala pixels por lógico. */
		if ((q = formas_quadro(m)) == NULL)
			break;
		textura_tema(m, q);
		ic->tex = m->ct_tex;
		ic->tw = q->w;
		ic->th = q->h;
		ic->w = (float)q->w / m->ct_escala;
		ic->h = (float)q->h / m->ct_escala;
		ic->hx = (float)q->hx / m->ct_escala;
		ic->hy = (float)q->hy / m->ct_escala;
		ic->bgra = true;
		return true;
	case CI_SETA:
		break;
	case CI_NENHUMA:
		return false;
	}
	/* A seta: a ponta em (1, 1). */
	ic->tex = m->tex_seta;
	ic->tw = seta_w;
	ic->th = seta_h;
	ic->w = CURSOR_SETA_W;
	ic->h = CURSOR_SETA_H;
	ic->hx = ic->hy = CURSOR_SETA_PONTA;
	return true;
}

/* O cursor deste quadro: a imagem e se é pintado (falso: nenhum, ou no
 * plano da placa). No plano ele também está na tela (o horário dos quadros
 * conta), mas não é pintado (nunca os dois). */
static bool
cursor_deste_quadro(struct moldura *m, struct imagem_cursor *ic)
{
	if (!desenho_cursor_imagem(m, ic))
		return false;
	if (ic->sup != NULL)
		apresentacao_visto(m, ic->sup, (float)m->px - ic->hx, (float)m->py - ic->hy);
	return !cursor_em_hardware(m);
}

bool
desenho_cursor_pintado_em(struct moldura *m, int tela)
{
	struct imagem_cursor ic;
	if (tela < 0 || tela >= m->ntelas || cursor_em_hardware(m) || !desenho_cursor_imagem(m, &ic))
		return false;
	const struct tela *t = &m->telas[tela];
	float x = (float)m->px - ic.hx, y = (float)m->py - ic.hy;
	return ic.w > 0 && ic.h > 0 && x < t->lx + t->lw && x + ic.w > t->lx && y < t->ly + t->lh &&
	    y + ic.h > t->ly;
}

static void
cursor(struct moldura *m, const struct imagem_cursor *ic)
{
	textura(m, ic->tex, (float)m->px - ic->hx, (float)m->py - ic->hy, ic->w, ic->h, 0, 0, 1, 1,
	    ic->bgra);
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

static float
intensidade_camada(struct moldura *m)
{
	return m->tinta_ligada ? m->tinta : 0.0f;
}

/* As superfícies de uma camada nesta tela, de baixo para cima. */
void
desenho_camadas(struct moldura *m, const struct tela *t, enum nivel n)
{
	struct camada *c;
	wl_list_for_each(c, &m->camadas, link)
		if (c->e.nivel == n && c->tela == t->indice && camada_visivel(c))
			conteudo(m, c->s, (float)c->x, (float)c->y, intensidade_camada(m));
}

/* Os menus (os das overlays, ou os outros). */
void
desenho_menus(struct moldura *m, bool cima)
{
	struct popup *p;
	wl_list_for_each(p, &m->popups, link) {
		if (!p->mapeado || p->xs == NULL || p->xs->s == NULL)
			continue;
		int qual = camadas_popup(p);
		if (qual < 0 || (qual == 1) != cima)
			continue;
		int gx, gy;
		xsup_origem(p->xs, &gx, &gy);
		conteudo(m, p->xs->s, (float)(gx - p->xs->gx), (float)(gy - p->xs->gy),
		    popup_raiz(p)->camada != NULL ? intensidade_camada(m) :
		    intensidade_de(m, janela_do_popup(p)));
	}
}

/* --- o retrato: o que um quadro de uma tela desenha ---------------------
 * A cena de uma tela é uma lista de peças, de baixo para cima: o fundo,
 * cada superfície (a de uma janela, de uma subsuperfície, de um menu, de
 * uma camada, de bloqueio, o ícone do arrasto, uma janela solta do X11), a
 * barra e os quatro lados do fio de cada janela, o painel, o menu de
 * programas, o aviso da tela bloqueada. O desenho da Lume desenha a lista;
 * o dano compara a lista de agora com a do quadro anterior da tela: a peça
 * que aparece, some, anda, muda de tamanho, de aparência (a tinta, o tom
 * do fio, a versão da textura) ou de ordem soma o retângulo antigo e o
 * novo. */

enum { PC_FUNDO, PC_TEXTURA, PC_RET, PC_SUP };
/* De quem é cada peça (na chave, com o id da janela ou a série da
 * superfície). */
enum { K_FUNDO = 1, K_AVISO, K_BARRA, K_FIO, K_PAINEL = K_FIO + 4, K_MENU, K_SUP };

struct peca {
	int tipo;
	uint64_t chave, assin;
	float x, y, w, h;		/* o retângulo lógico */
	struct sup *s;			/* PC_SUP */
	float a;			/* PC_SUP: a intensidade da tinta; PC_RET: o alfa */
	GLuint tex;			/* PC_TEXTURA */
	float u0, v0, u1, v1;
};

struct pecas {
	struct peca *p;
	int n, cap;
	bool faltou;			/* sem memória: a tela inteira */
};

static uint64_t
juntar(uint64_t h, const void *d, size_t n)
{
	const unsigned char *b = d;
	for (size_t i = 0; i < n; i++) {
		h ^= b[i];
		h *= 1099511628211ull;
	}
	return h;
}

static uint64_t
chave(int tipo, uint32_t id)
{
	return (uint64_t)tipo << 32 | id;
}

/* A peça entra na lista, com a assinatura da aparência dela ("extra": o
 * que não está nos campos, como a versão de uma textura). */
static void
por(struct pecas *l, struct peca pc, uint64_t extra)
{
	if (l->n == l->cap) {
		int cap = l->cap ? l->cap * 2 : 64;
		struct peca *p = realloc(l->p, sizeof(*p) * (size_t)cap);
		if (p == NULL) {
			l->faltou = true;
			return;
		}
		l->p = p;
		l->cap = cap;
	}
	uint64_t h = 14695981039346656037ull;
	h = juntar(h, &pc.tipo, sizeof(pc.tipo));
	h = juntar(h, &pc.x, sizeof(float) * 4);
	h = juntar(h, &pc.a, sizeof(pc.a));
	h = juntar(h, &pc.tex, sizeof(pc.tex));
	h = juntar(h, &pc.u0, sizeof(float) * 4);
	pc.assin = juntar(h, &extra, sizeof(extra));
	l->p[l->n++] = pc;
}

/* Uma superfície e as filhas, como arvore() as desenha. */
static void
por_arvore(struct moldura *m, struct pecas *l, struct sup *s, float x, float y, float intensidade)
{
	if (s->tem_buffer && s->tex) {
		struct peca pc = { .tipo = PC_SUP, .chave = chave(K_SUP, s->serie), .x = x, .y = y,
			.w = (float)s->w, .h = (float)s->h, .s = s, .a = intensidade };
		/* O que muda a aparência sem mudar o lugar (o conteúdo vem pelo
		 * dano dos commits). */
		struct {
			GLuint tex;
			int tw, th, escala;
			bool opaca, gpu, invertida;
			double v[4];
		} q = { s->tex, s->tw, s->th, s->escala, s->opaca, s->gpu, s->invertida,
			{ s->vsx, s->vsy, s->vsw, s->vsh } };
		por(l, pc, juntar(0, &q, sizeof(q)));
		/* O horário dos quadros: ela está nesta tela (também quando o
		 * dano não passa por ela). */
		apresentacao_visto(m, s, x, y);
	}
	struct sub *f;
	wl_list_for_each(f, &s->subs, link)
		if (f->s != NULL)
			por_arvore(m, l, f->s, x + f->x, y + f->y, intensidade);
}

static void
por_textura(struct pecas *l, uint64_t k, GLuint tex, float x, float y, float w, float h,
    float u0, float v0, float u1, float v1, unsigned versao)
{
	struct peca pc = { .tipo = PC_TEXTURA, .chave = k, .x = x, .y = y, .w = w, .h = h,
		.tex = tex, .u0 = u0, .v0 = v0, .u1 = u1, .v1 = v1 };
	por(l, pc, versao);
}

static void
por_ret(struct pecas *l, uint64_t k, float x, float y, float w, float h, float a)
{
	struct peca pc = { .tipo = PC_RET, .chave = k, .x = x, .y = y, .w = w, .h = h, .a = a };
	por(l, pc, 0);
}

/* As camadas de um nível nesta tela (como desenho_camadas). */
static void
por_camadas(struct moldura *m, struct pecas *l, const struct tela *t, enum nivel n)
{
	struct camada *c;
	wl_list_for_each(c, &m->camadas, link)
		if (c->e.nivel == n && c->tela == t->indice && camada_visivel(c))
			por_arvore(m, l, c->s, (float)c->x, (float)c->y, intensidade_camada(m));
}

/* Os menus (como desenho_menus). */
static void
por_menus(struct moldura *m, struct pecas *l, bool cima)
{
	struct popup *p;
	wl_list_for_each(p, &m->popups, link) {
		if (!p->mapeado || p->xs == NULL || p->xs->s == NULL)
			continue;
		int qual = camadas_popup(p);
		if (qual < 0 || (qual == 1) != cima)
			continue;
		int gx, gy;
		xsup_origem(p->xs, &gx, &gy);
		por_arvore(m, l, p->xs->s, (float)(gx - p->xs->gx), (float)(gy - p->xs->gy),
		    popup_raiz(p)->camada != NULL ? intensidade_camada(m) :
		    intensidade_de(m, janela_do_popup(p)));
	}
}

/* O que vai numa tela: o fundo, as camadas, as janelas, o painel, os
 * menus; com a tela bloqueada, a superfície de bloqueio dela (sem a
 * tinta) ou, se o programa parou, o aviso. */
static void
retrato(struct moldura *m, const struct tela *t, struct pecas *l)
{
	l->n = 0;
	l->faltou = false;
	struct peca fundo = { .tipo = PC_FUNDO, .chave = chave(K_FUNDO, 0), .x = (float)t->lx,
		.y = (float)t->ly, .w = (float)t->lw, .h = (float)t->lh };
	por(l, fundo, 0);
	if (m->bloqueada) {
		if (m->bloqueio == NULL) {
			if (m->aviso_tex)
				por_textura(l, chave(K_AVISO, 0), m->aviso_tex,
				    t->lx + (t->lw - m->aviso_w) / 2.0f, t->ly + (t->lh - m->aviso_h) / 2.0f,
				    (float)m->aviso_w, (float)m->aviso_h, 0, 1, 1, 0, m->aviso_versao);
			return;
		}
		struct sup *s = bloqueio_sup_da_tela(m, t->indice);
		if (s != NULL)
			por_arvore(m, l, s, (float)t->lx, (float)t->ly, 0);
		return;
	}

	struct janela *j;
	por_camadas(m, l, t, C_FUNDO);
	por_camadas(m, l, t, C_BAIXO);
	wl_list_for_each(j, &m->janelas, link) {
		if (!janelas_visivel(j))
			continue;
		int w = janelas_largura(j), h = janelas_altura(j);
		float sx = (float)(j->x - janela_gx(j)), sy = (float)(j->y - janela_gy(j));
		if (j->ssd && !j->cheia) {
			float bw = (float)j->barra_w, x = (float)j->x, y = (float)(j->y - BARRA);
			float fw = (float)w, fh = (float)(h + BARRA), a = m->ativa == j ? 0.55f : 0.3f;
			por_textura(l, chave(K_BARRA, (uint32_t)j->id), j->barra_tex, x, y, bw, BARRA,
			    0, 1, bw / m->w, 0, j->barra_versao);
			/* O fio: os quatro lados, 1 pixel lógico para fora. */
			por_ret(l, chave(K_FIO, (uint32_t)j->id), x - 1, y - 1, fw + 2, 1, a);
			por_ret(l, chave(K_FIO + 1, (uint32_t)j->id), x - 1, y + fh, fw + 2, 1, a);
			por_ret(l, chave(K_FIO + 2, (uint32_t)j->id), x - 1, y, 1, fh, a);
			por_ret(l, chave(K_FIO + 3, (uint32_t)j->id), x + fw, y, 1, fh, a);
		}
		struct sup *s = janela_sup(j);
		if (s != NULL)
			por_arvore(m, l, s, sx, sy, intensidade_de(m, j));
	}
	/* O painel, na tela principal (some com uma janela em tela cheia
	 * nela), junto com as camadas top, antes delas. */
	if (t->indice == 0 && !janelas_cheia_na_tela(m, 0))
		por_textura(l, chave(K_PAINEL, 0), m->painel_tex, 0, 0, (float)t->lw, PAINEL, 0, 1,
		    (float)t->lw / m->w, 0, m->painel_versao);
	por_camadas(m, l, t, C_TOPO);
	por_menus(m, l, false);
	/* As janelas soltas do X11 (menus e dicas), no lugar que o app disse. */
	struct xjan *xj;
	wl_list_for_each(xj, &m->xjans, link)
		if (xj->solta && xj->mapeada_x && xj->s != NULL && xj->s->tem_buffer)
			por_arvore(m, l, xj->s, (float)xj->x, (float)xj->y, intensidade_de(m, m->ativa));
	if (m->menu_aberto && t->indice == 0) {
		int alt = janelas_menu_altura(m);
		int total = MENU_ITEM + 8 + (MENU_ITENS + 1) * MENU_ITEM + 8;
		por_textura(l, chave(K_MENU, 0), m->menu_tex, MENU_X, PAINEL, MENU_W, (float)alt, 0, 1, 1,
		    1.0f - (float)alt / total, m->menu_versao);
	}
	por_camadas(m, l, t, C_CIMA);
	por_menus(m, l, true);
	/* O ícone do arrasto, debaixo do ponteiro. */
	if (m->arrasto != NULL && m->arrasto->icone != NULL && m->arrasto->icone->tem_buffer)
		por_arvore(m, l, m->arrasto->icone, (float)(m->px - m->arrasto->icone->cursor_hx),
		    (float)(m->py - m->arrasto->icone->cursor_hy), 0);
}

/* Desenha as peças, de baixo para cima. */
static void
pintar(struct moldura *m, const struct pecas *l)
{
	bool janela = false;
	glDisable(GL_DEPTH_TEST);
	for (int i = 0; i < l->n; i++) {
		const struct peca *pc = &l->p[i];
		switch (pc->tipo) {
		case PC_FUNDO:
			/* O papel, opaco (sem mistura): cobre o que havia. */
			glDisable(GL_BLEND);
			usar(m, m->p_fundo);
			glUniform3fv(glGetUniformLocation(m->p_fundo, "papel"), 1, m->papel);
			glUniform1f(glGetUniformLocation(m->p_fundo, "grao"), m->grao);
			quad(m, 0, 0, (float)m->w, (float)m->h, 0, 0, 0, 0);
			glEnable(GL_BLEND);
			glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
			janela = false;
			break;
		case PC_TEXTURA:
			textura(m, pc->tex, pc->x, pc->y, pc->w, pc->h, pc->u0, pc->v0, pc->u1, pc->v1, false);
			janela = false;
			break;
		case PC_RET:
			retangulo(m, pc->x, pc->y, pc->w, pc->h, pc->a);
			janela = false;
			break;
		case PC_SUP:
			if (!janela)
				usar_janela(m, 0, 0, 0, 0, 0);
			janela = true;
			uma_sup(m, pc->s, pc->x, pc->y, pc->a);
			break;
		}
	}
}

/* Tudo o que muda a tela inteira: o papel, a tinta, o tema, a tela
 * bloqueada, a interface, o tamanho e a escala dela e do arranjo. */
static uint64_t
assinatura(const struct moldura *m, const struct tela *t)
{
	struct {
		float papel[3], cor_tinta[3], grao, tinta, escala, pecas;
		bool ligada, bloqueada, programa, noite;
		int interface, w, h, lx, ly, lw, lh, pw, ph;
	} a;
	memset(&a, 0, sizeof(a));
	memcpy(a.papel, m->papel, sizeof(a.papel));
	memcpy(a.cor_tinta, m->cor_tinta, sizeof(a.cor_tinta));
	a.grao = m->grao;
	a.tinta = m->tinta;
	a.escala = t->escala;
	a.pecas = m->pecas_escala;
	a.ligada = m->tinta_ligada;
	a.bloqueada = m->bloqueada;
	a.programa = m->bloqueio != NULL;
	a.noite = m->noite;
	a.interface = (int)m->interface;
	a.w = m->w;
	a.h = m->h;
	a.lx = t->lx;
	a.ly = t->ly;
	a.lw = t->lw;
	a.lh = t->lh;
	a.pw = t->pw;
	a.ph = t->ph;
	return juntar(14695981039346656037ull, &a, sizeof(a)) | 1;
}

/* Compara o retrato de agora com o do quadro anterior da tela: o que
 * mudou vai para o dano dela. As peças ficam na ordem; uma que passou à
 * frente de outra (subiu) soma o retângulo dela. */
static void
comparar(struct tela *t, const struct pecas *l)
{
	static bool *usada;
	static int cap_usada;
	if (cap_usada < t->nretrato) {
		bool *u = realloc(usada, sizeof(*u) * (size_t)t->nretrato);
		if (u == NULL) {
			t->dano_tudo = true;
			return;
		}
		usada = u;
		cap_usada = t->nretrato;
	}
	if (t->nretrato > 0)
		memset(usada, 0, sizeof(*usada) * (size_t)t->nretrato);
	int maior = -1, dica = 0;
	for (int i = 0; i < l->n; i++) {
		const struct peca *p = &l->p[i];
		int k = -1;
		for (int n = 0; n < t->nretrato; n++) {
			int c = (dica + n) % t->nretrato;
			if (!usada[c] && t->retrato[c].chave == p->chave) {
				k = c;
				break;
			}
		}
		if (k < 0) {
			dano_tela_somar(t, p->x, p->y, p->w, p->h);
			continue;
		}
		usada[k] = true;
		dica = k + 1;
		const struct peca *a = &t->retrato[k];
		bool mudou = a->assin != p->assin || k < maior;
		if (k > maior)
			maior = k;
		if (mudou) {
			dano_tela_somar(t, a->x, a->y, a->w, a->h);
			dano_tela_somar(t, p->x, p->y, p->w, p->h);
		}
	}
	for (int k = 0; k < t->nretrato; k++)
		if (!usada[k])
			dano_tela_somar(t, t->retrato[k].x, t->retrato[k].y, t->retrato[k].w,
			    t->retrato[k].h);
}

/* O retrato de agora fica para o próximo quadro da tela. */
static void
guardar_retrato(struct tela *t, const struct pecas *l)
{
	if (l->faltou)
		goto sem;
	if (t->cap_retrato < l->n) {
		struct peca *p = realloc(t->retrato, sizeof(*p) * (size_t)l->n);
		if (p == NULL)
			goto sem;
		t->retrato = p;
		t->cap_retrato = l->n;
	}
	if (l->n > 0)
		memcpy(t->retrato, l->p, sizeof(*l->p) * (size_t)l->n);
	t->nretrato = l->n;
	return;
sem:
	/* Sem o retrato, o próximo quadro é inteiro. */
	t->nretrato = 0;
	t->assinatura = 0;
}

/* O dano do conteúdo das superfícies (os commits) vai para as telas onde
 * elas estão desenhadas agora. */
static void
conteudo_para_telas(struct moldura *m)
{
	static struct pecas l;
	if (m->r == NULL) {
		int antes = m->tela_desenho;
		m->tela_desenho = -1;
		for (int i = 0; i < m->ntelas; i++) {
			retrato(m, &m->telas[i], &l);
			for (int k = 0; k < l.n; k++) {
				struct sup *s = l.p[k].s;
				if (l.p[k].tipo == PC_SUP && (s->dano_inteiro || !dano_vazio(&s->dano)))
					dano_sup_na_tela(m, s, l.p[k].x, l.p[k].y);
			}
		}
		m->tela_desenho = antes;
	}
	/* O das que não aparecem em tela nenhuma (e o da Ruptura, que
	 * redesenha tudo): esquecido. */
	dano_sup_esquecer(m);
}

/* A foto (o controle, Print): cada tela põe o seu quadro no lugar dela no
 * arranjo (lado a lado, alinhadas no alto; o que fica fora das telas,
 * preto); quando todas puseram, o PNG sai. */
static void
foto_tela(struct moldura *m, struct tela *t)
{
	if (!m->foto[0])
		return;
	if (m->foto_px == NULL) {
		/* Uma foto nova: todas as telas faltam. */
		m->foto_px = calloc(1, (size_t)m->pw * (size_t)m->ph * 4);
		if (m->foto_px == NULL)
			return;
		for (int i = 0; i < m->ntelas; i++)
			m->telas[i].foto_feita = false;
	}
	if (t->foto_feita)
		return;
	uint8_t *px = malloc((size_t)t->pw * (size_t)t->ph * 4);
	if (px != NULL && motor_saida_ler(&m->tela, t->indice, px)) {
		/* De baixo para cima, como o GL: a tela fica no alto. */
		int y0 = m->ph - t->ph;
		for (int y = 0; y < t->ph && y0 + y >= 0; y++)
			if (t->fx + t->pw <= m->pw)
				memcpy(m->foto_px + ((size_t)(y0 + y) * (size_t)m->pw + (size_t)t->fx) * 4,
				    px + (size_t)y * (size_t)t->pw * 4, (size_t)t->pw * 4);
	}
	free(px);
	t->foto_feita = true;
	for (int i = 0; i < m->ntelas; i++)
		if (!m->telas[i].foto_feita)
			return;
	if (!motor_png_gravar(m->foto, m->pw, m->ph, m->foto_px))
		fprintf(stderr, "lume-moldura: não gravou %s\n", m->foto);
	free(m->foto_px);
	m->foto_px = NULL;
	m->foto[0] = '\0';
	controle_foto_pronta(m);
}

/* Os pixels lógicos por pixel de uma tela, nos dois eixos. */
static void
escalas(const struct tela *t, double *ex, double *ey)
{
	*ex = (double)t->pw / t->lw;
	*ey = (double)t->ph / t->lh;
}

/* Desenha "f" (a cena, a mistura, o cursor) em cada retângulo de "d" (em
 * pixels da tela, de cima para baixo), com o glScissor; uma vez só, sem
 * recorte, se ele cobre a tela. */
#define RECORTADO(m, t, d, corpo) do {						\
	if (dano_e_tudo((d), (t)->pw, (t)->ph)) {				\
		corpo;								\
	} else {								\
		glEnable(GL_SCISSOR_TEST);					\
		for (int r_ = 0; r_ < (d)->n; r_++) {				\
			struct dano_ret g_ = dano_px_gl((d)->r[r_], (t)->ph);	\
			glScissor(g_.x, g_.y, g_.w, g_.h);			\
			corpo;							\
		}								\
		glDisable(GL_SCISSOR_TEST);					\
	}									\
} while (0)

/* O quadro de uma tela: a cena no quadro dela, a viscosidade (a mistura
 * "f" com o histórico dela), a saída dela com o cursor por cima, a foto e
 * as capturas, cada passo só no dano. A troca de página fica para quem
 * chama (com t->ult_saida, o dano da saída deste quadro). */
static void
quadro_tela(struct moldura *m, struct tela *t, float f)
{
	static struct pecas agora;
	m->tela_desenho = t->indice;
	double ex, ey;
	escalas(t, &ex, &ey);

	/* O dano da cena: o que somaram desde o último quadro, e o que o
	 * retrato de agora tem de diferente do anterior. A Ruptura (e
	 * LUME_MOLDURA_SEM_DANO) redesenha a tela inteira. */
	bool lume = m->r == NULL || m->bloqueada;
	if (lume)
		retrato(m, t, &agora);
	uint64_t a = assinatura(m, t);
	if (m->sem_dano || m->r != NULL || a != t->assinatura || (lume && agora.faltou))
		t->dano_tudo = true;
	t->assinatura = a;
	if (lume && !t->dano_tudo)
		comparar(t, &agora);
	if (lume)
		guardar_retrato(t, &agora);
	else
		t->nretrato = 0;
	struct dano cena;
	bool tudo = t->dano_tudo;
	dano_limpar(&cena);
	if (tudo) {
		dano_tudo(&cena, t->pw, t->ph);
	} else {
		for (int i = 0; i < t->dano.n; i++) {
			struct dano_ret r = t->dano.r[i], px;
			if (dano_logico_px(r.x, r.y, r.w, r.h, t->lx, t->ly, ex, ey, t->pw, t->ph, &px))
				dano_somar(&cena, px.x, px.y, px.w, px.h);
		}
	}
	dano_limpar(&t->dano);
	t->dano_tudo = false;

	/* 1 a 3: a cena, só no dano (o quadro dela guarda o anterior). */
	glBindFramebuffer(GL_FRAMEBUFFER, t->fb_quadro);
	vista_tela(m, t);
	if (!dano_vazio(&cena)) {
		/* A tela bloqueada é a mesma nas duas interfaces (só o bloqueio). */
		if (!lume)
			RECORTADO(m, t, &cena, ruptura_cena(m, t));
		else
			RECORTADO(m, t, &cena, pintar(m, &agora));
	}

	/* 4. A viscosidade: o quadro novo assenta sobre o anterior desta
	 * tela, na região que assenta (dano-contas.h). */
	if (t->hist_limpo)
		f = 1.0f;
	struct dano mist;
	dano_mistura_passo(&t->mistura, &cena, tudo || t->hist_limpo, f >= 1.0f, t->pw, t->ph, &mist);
	glDisable(GL_BLEND);
	if (!dano_vazio(&mist)) {
		int escrito = 1 - t->lido;
		glBindFramebuffer(GL_FRAMEBUFFER, t->fb_hist[escrito]);
		vista_inteira(t);
		usar(m, m->p_mistura);
		glActiveTexture(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D, t->tex_quadro);
		glActiveTexture(GL_TEXTURE1);
		glBindTexture(GL_TEXTURE_2D, t->tex_hist[t->lido]);
		glUniform1i(glGetUniformLocation(m->p_mistura, "novo"), 0);
		glUniform1i(glGetUniformLocation(m->p_mistura, "antes"), 1);
		glUniform1f(glGetUniformLocation(m->p_mistura, "f"), f);
		RECORTADO(m, t, &mist, quad(m, 0, 0, 1, 1, 0, 0, 0, 0));
		glActiveTexture(GL_TEXTURE0);
		t->lido = escrito;
	}
	t->hist_limpo = false;

	/* 5. Para a saída da tela, e o cursor por cima: a mistura e o cursor
	 * pintado (o antigo e o novo, com 1 pixel de folga), unidos aos danos
	 * que o buffer de trás ainda não viu (a idade dele). */
	GLuint saida = motor_saida_alvo(&m->tela, t->indice);
	int idade = motor_saida_idade(&m->tela, t->indice);
	struct imagem_cursor ic;
	bool pinta = cursor_deste_quadro(m, &ic);
	struct dano dsaida = mist, redesenho;
	if (t->cur_pintado)
		dano_somar(&dsaida, t->cur_ret.x, t->cur_ret.y, t->cur_ret.w, t->cur_ret.h);
	struct dano_ret cr;
	t->cur_pintado = pinta && dano_logico_px((float)m->px - ic.hx, (float)m->py - ic.hy, ic.w,
	    ic.h, t->lx, t->ly, ex, ey, t->pw, t->ph, &cr);
	if (t->cur_pintado) {
		cr = dano_ret_cortar((struct dano_ret){ cr.x - 1, cr.y - 1, cr.w + 2, cr.h + 2 },
		    (struct dano_ret){ 0, 0, t->pw, t->ph });
		t->cur_ret = cr;
		dano_somar(&dsaida, cr.x, cr.y, cr.w, cr.h);
	}
	if (tudo)
		dano_tudo(&dsaida, t->pw, t->ph);
	dano_anel_por(&t->anel, &dsaida);
	/* Depois da tela cheia direto, o buffer de trás não tem o que a idade
	 * diz da tela: inteiro. */
	if (m->sem_dano || t->dir_inteira || !dano_anel_idade(&t->anel, idade, &redesenho))
		dano_tudo(&redesenho, t->pw, t->ph);
	t->dir_inteira = false;
	glBindFramebuffer(GL_READ_FRAMEBUFFER, t->fb_hist[t->lido]);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, saida);
	for (int i = 0; i < redesenho.n; i++) {
		struct dano_ret g = dano_px_gl(redesenho.r[i], t->ph);
		glBlitFramebuffer(g.x, g.y, g.x + g.w, g.y + g.h, g.x, g.y, g.x + g.w, g.y + g.h,
		    GL_COLOR_BUFFER_BIT, GL_NEAREST);
	}
	glBindFramebuffer(GL_FRAMEBUFFER, saida);
	if (t->cur_pintado) {
		/* O cursor vai uma vez, recortado no retângulo dele, que está
		 * inteiro no redesenho (o blit acabou de pôr o fundo ali). Não
		 * retângulo a retângulo do dano: dois retângulos que se cruzam
		 * pintariam o cursor duas vezes na parte comum, com a mistura
		 * em dobro na borda dele. */
		struct dano so_cursor;
		dano_limpar(&so_cursor);
		dano_somar(&so_cursor, t->cur_ret.x, t->cur_ret.y, t->cur_ret.w, t->cur_ret.h);
		glEnable(GL_BLEND);
		glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
		vista_tela(m, t);
		RECORTADO(m, t, &so_cursor, cursor(m, &ic));
		glDisable(GL_BLEND);
	}
	/* Para o controle e para a troca. */
	t->ult_cena = cena;
	t->ult_mistura = mist;
	t->ult_saida = dsaida;
	t->ult_redesenho = redesenho;
	t->ult_idade = idade;
	long long total = (long long)t->pw * t->ph;
	t->ult_pct = total > 0 ? (int)((dano_area(&redesenho) * 100 + total / 2) / total) : 0;
	foto_tela(m, t);
	/* As capturas que esperavam um quadro desta tela (só se alguém
	 * captura). */
	captura_quadro(m, t->indice);
	m->tela_desenho = -1;
}

/* O que é do quadro de qualquer tela: em que tela está cada janela e as
 * peças do motor que mudaram (uma vez, no primeiro quadro depois da
 * mudança, seja de que tela for). */
static void
preparar(struct moldura *m)
{
	struct janela *j;
	/* Um inibidor de ociosidade numa janela que apareceu ou sumiu. */
	ocioso_revisar(m);
	if (++m->quadro_n == 0)
		m->quadro_n = 1;
	/* Em que tela está cada janela (o enter, o leave e a escala). */
	if (m->sujo) {
		m->sujo = false;
		wl_list_for_each(j, &m->janelas, link)
			if (janelas_visivel(j))
				telas_janela(m, j);
		camadas_telas(m);
	}
	if (m->r != NULL)
		ruptura_pecas(m);
	else if (m->painel_sujo)
		desenhar_painel(m);
	if (m->r == NULL && m->menu_aberto && m->menu_sujo)
		desenhar_menu(m);
	wl_list_for_each(j, &m->janelas, link)
		if (m->r == NULL && janelas_visivel(j) && j->ssd &&
		    (j->barra_suja || j->barra_w != (janelas_largura(j) < m->w ? janelas_largura(j) : m->w)))
			desenhar_barra(m, j);
	if (m->bloqueada && m->bloqueio == NULL && (m->aviso_sujo || !m->aviso_tex))
		desenhar_aviso(m);
	/* O dano dos commits, no lugar de agora de cada superfície. */
	conteudo_para_telas(m);
}

static void agendar_tela(struct moldura *m, struct tela *t);
static void ritmo(struct moldura *m);

/* Um quadro que foi direto (o buffer do programa no plano, nada
 * desenhado): o que ele mostra, para o horário dos quadros (a janela e o
 * cursor do programa, no plano). */
static void
quadro_direto(struct moldura *m, struct tela *t, struct sup *s)
{
	struct imagem_cursor ic;
	m->tela_desenho = t->indice;
	apresentacao_visto(m, s, (float)t->lx, (float)t->ly);
	if (desenho_cursor_imagem(m, &ic) && ic.sup != NULL)
		apresentacao_visto(m, ic.sup, (float)m->px - ic.hx, (float)m->py - ic.hy);
	m->tela_desenho = -1;
	/* Nada pintado: nem o cursor, nem o dano (para o controle). */
	t->cur_pintado = false;
	dano_limpar(&t->dano);
	dano_limpar(&t->ult_cena);
	dano_limpar(&t->ult_mistura);
	dano_limpar(&t->ult_saida);
	dano_limpar(&t->ult_redesenho);
	t->ult_pct = 0;
}

/* Um quadro da tela "i", no ritmo dela: desenha (ou vai direto), troca, e
 * o que espera a troca dela (o horário, o locked, o plano do cursor, os
 * retornos de quadro). */
static void
desenho_tela(struct moldura *m, int i)
{
	struct tela *t = &m->telas[i];
	double agora = motor_saida_agora_ms();
	/* O tempo desta tela: o dt entre os quadros dela. */
	double dt = t->ultimo > 0 ? agora - t->ultimo : 1000.0 / (t->hz > 0 ? t->hz : 60);

	t->agendada = false;
	/* Outro terminal, ou a tela apagada por ociosidade: nada a desenhar. */
	if (!m->vt_ativa || m->apagada || t->morta)
		return;
	t->ultimo = agora;
	preparar(m);

	/* A viscosidade desta tela. */
	if (t->mudou) {
		t->mudou = false;
		t->desde_mudanca = 0;
	} else {
		t->desde_mudanca += dt;
	}

	/* A tela cheia direto: o buffer da janela no plano primário, sem
	 * compor; se a placa recusar o buffer, este mesmo quadro compõe. */
	struct sup *ds = NULL;
	enum direto_motivo antes = direto_avaliar(m, t, &ds);
	int r = 0;
	bool direto = false;
	if (antes == DIR_SIM) {
		r = direto_trocar(m, t, ds);
		direto = r != 0;
		if (r > 0)
			quadro_direto(m, t, ds);
		else if (r == 0)
			antes = (enum direto_motivo)t->dir_motivo;
	}
	if (!direto && t->dir_ativo) {
		/* De direto para composto: o quadro da cena e o histórico estão
		 * velhos (a cena inteira, o histórico refeito, a saída inteira). */
		t->dir_ativo = false;
		t->hist_limpo = true;
		t->dir_inteira = true;
		dano_tela_tudo(m, i);
	}
	if (!direto) {
		float f = 1.0f;
		if (m->viscosidade > 0 && t->desde_mudanca < 6 * m->viscosidade)
			f = 1.0f - expf((float)(-fmax(dt, 0.5) / m->viscosidade));
		quadro_tela(m, t, f);
	}
	/* O horário dos quadros: o que foi desenhado espera a troca. */
	apresentacao_juntar(m, i);

	if (m->drm && !direto) {
		/* A troca com o dano da saída deste quadro (sem dano: inteira). */
		int ret[4 * DANO_MAX], n = 0;
		for (int k = 0; !m->sem_dano && k < t->ult_saida.n; k++, n++)
			memcpy(ret + 4 * k, &t->ult_saida.r[k], sizeof(int) * 4);
		r = motor_saida_trocar_tela_dano(&m->tela, i, ret, n);
		direto_composta(m, t, r);
	} else if (!m->drm) {
		glFinish();
	}
	if (m->drm) {
		if (r > 0) {
			t->esperando = true;
		} else if (r < 0 && !direto) {
			int e = m->tela.telas[i].erro;
			fprintf(stderr, "lume-moldura: %s\n", motor_saida_erro());
			/* Sem o "master" (a troca de terminal no meio) não é falha
			 * da placa; o resto é: a tela sai (telas.c). */
			if (e != EACCES && e != EPERM && e != EBUSY && e != EINTR && e != EAGAIN &&
			    m->ntelas > 1)
				telas_falhou(m, i);
		}
	}
	apresentacao_quadro(m, i, r);
	bloqueio_quadro(m, i, r);
	/* O plano do cursor aparece depois de um quadro sem o cursor pintado:
	 * já, se o do modeset está na tela; senão, quando a troca terminar
	 * (desenho_virou). */
	if (m->drm && r >= 0)
		cursor_quadro_enviado(m, i, r == 0);
	/* Os monitores que esperavam este quadro para ligar. */
	ocioso_quadro_feito(m);
	sup_quadros_feitos(m, i, moldura_agora_ms());
	t->quadros++;

	/* Depois de um quadro composto, a decisão de novo: se agora a tela
	 * pode ir direto (a viscosidade assentou, o modo ligou...), outro
	 * quadro já, para ir. Sem tela, o motivo de agora no --telas. */
	if (!direto) {
		struct sup *dep;
		enum direto_motivo depois = direto_avaliar(m, t, &dep);
		if (depois != antes && (depois == DIR_SIM || depois == DIR_SEM_DRM))
			agendar_tela(m, t);
	}
	/* O feedback das superfícies (a tranche de scanout entrou ou saiu). */
	dmabuf_feedback_revisar(m);

	/* Ainda assentando (ou a Ruptura animando): outro quadro logo. */
	if (!direto && ((m->viscosidade > 0 && t->desde_mudanca < 6 * m->viscosidade) ||
	    (m->r != NULL && ruptura_animando(m))))
		agendar_tela(m, t);
}

void
desenho_virou(struct moldura *m, int i)
{
	if (i < 0 || i >= m->ntelas)
		return;
	m->telas[i].esperando = false;
	/* O quadro chegou à tela: o horário para o wp_presentation, e o
	 * locked, se era o último quadro bloqueado que faltava. */
	apresentacao_virou(m, i);
	/* O buffer do programa que saiu da tela volta a ele (o release). */
	direto_virou(m, &m->telas[i]);
	bloqueio_virou(m, i);
	/* O quadro sem o cursor pintado chegou à tela: o plano dela pode
	 * mostrar o cursor (só quando ele ainda espera por isso). */
	cursor_quadro_saiu(m, i);
	if (m->telas[i].agendada)
		desenho_tela(m, i);
}

/* As telas que querem quadro e já podem: sem tela, as que o relógio
 * deixa (o ritmo de cada uma); com a tela, as sem troca no ar. */
void
desenho_quadro(struct moldura *m)
{
	double agora = motor_saida_agora_ms();
	for (int i = 0; i < m->ntelas; i++) {
		struct tela *t = &m->telas[i];
		if (!t->agendada || t->esperando)
			continue;
		if (!m->drm && saida_ritmo_falta(t->hz, agora, t->ultimo) > 0.5)
			continue;
		desenho_tela(m, i);
	}
	/* As que ainda esperam o relógio delas. */
	ritmo(m);
}

bool
desenho_esperando(const struct moldura *m)
{
	for (int i = 0; i < m->ntelas; i++)
		if (m->telas[i].esperando)
			return true;
	return false;
}

/* --- as capturas (captura.c) ---------------------------------------------- */

/* Um alvo fora da tela de w x h pixels, mostrando lw x lh lógicos a partir
 * de (lx, ly), limpo (transparente). */
static void
vista_fora(GLuint fb, int w, int h, float lx, float ly, float lw, float lh)
{
	glBindFramebuffer(GL_FRAMEBUFFER, fb);
	glViewport(0, 0, w, h);
	vista[0] = lx;
	vista[1] = ly;
	vista[2] = lw;
	vista[3] = lh;
	vista_escala = (float)w / lw;
	glClearColor(0, 0, 0, 0);
	glClear(GL_COLOR_BUFFER_BIT);
	glEnable(GL_BLEND);
	glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
	fora_da_tela = true;
}

static void
vista_volta(struct moldura *m)
{
	(void)m;
	fora_da_tela = false;
	glDisable(GL_BLEND);
}

void
desenho_captura_janela(struct moldura *m, struct janela *j, GLuint fb, int w, int h,
    bool com_cursor)
{
	struct sup *s = janela_sup(j);
	if (s == NULL || s->w <= 0 || s->h <= 0)
		return;
	/* A superfície da janela (sem a barra e o fio da moldura), com as
	 * subsuperfícies e a tinta dela, na origem. */
	vista_fora(fb, w, h, 0, 0, (float)s->w, (float)s->h);
	conteudo(m, s, 0, 0, intensidade_de(m, j));
	struct imagem_cursor ic;
	if (com_cursor && janelas_visivel(j) && desenho_cursor_imagem(m, &ic)) {
		float sx = (float)(j->x - janela_gx(j)), sy = (float)(j->y - janela_gy(j));
		textura(m, ic.tex, (float)m->px - ic.hx - sx, (float)m->py - ic.hy - sy, ic.w, ic.h,
		    0, 0, 1, 1, ic.bgra);
	}
	vista_volta(m);
}

void
desenho_captura_tela(struct moldura *m, int i, GLuint fb)
{
	const struct tela *t = &m->telas[i];
	/* O quadro assentado da tela, no alvo inteiro... */
	glBindFramebuffer(GL_READ_FRAMEBUFFER, t->fb_hist[t->lido]);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fb);
	glBlitFramebuffer(0, 0, t->pw, t->ph, 0, 0, t->pw, t->ph, GL_COLOR_BUFFER_BIT, GL_NEAREST);
	/* ... e o cursor por cima, como o passo 5 o pintaria nesta tela. */
	glBindFramebuffer(GL_FRAMEBUFFER, fb);
	glViewport(0, 0, t->pw, t->ph);
	vista[0] = (float)t->lx;
	vista[1] = (float)t->ly;
	vista[2] = (float)t->lw;
	vista[3] = (float)t->lh;
	vista_escala = (float)t->pw / (float)t->lw;
	glEnable(GL_BLEND);
	glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
	struct imagem_cursor ic;
	if (desenho_cursor_imagem(m, &ic))
		textura(m, ic.tex, (float)m->px - ic.hx, (float)m->py - ic.hy, ic.w, ic.h,
		    0, 0, 1, 1, ic.bgra);
	vista_volta(m);
}

void
desenho_captura_cursor(struct moldura *m, GLuint fb, int w, int h)
{
	struct imagem_cursor ic;
	bool tem = desenho_cursor_imagem(m, &ic);
	vista_fora(fb, w, h, 0, 0, tem ? ic.w : 1, tem ? ic.h : 1);
	if (tem)
		textura(m, ic.tex, 0, 0, ic.w, ic.h, 0, 0, 1, 1, ic.bgra);
	vista_volta(m);
}

/* --- os pedaços que a Ruptura usa (ruptura.c) ------------------------------ */

GLuint
desenho_programa(const char *fs)
{
	return programa(fs);
}

void
desenho_usar(struct moldura *m, GLuint p)
{
	usar(m, p);
}

void
desenho_quad(struct moldura *m, float x, float y, float w, float h, float u0, float v0,
    float u1, float v1)
{
	quad(m, x, y, w, h, u0, v0, u1, v1);
}

void
desenho_textura(struct moldura *m, GLuint tex, float x, float y, float w, float h,
    float u0, float v0, float u1, float v1, bool bgra)
{
	textura(m, tex, x, y, w, h, u0, v0, u1, v1, bgra);
}

void
desenho_alvo(GLuint *fb, GLuint *tex, int w, int h)
{
	alvo(fb, tex, w, h);
}

/* Um desenho fora da tela (numa textura de w x h pixels): o quad de 0 a 1
 * cobre tudo. */
void
desenho_vista_textura(int w, int h)
{
	glViewport(0, 0, w, h);
	vista[0] = vista[1] = 0;
	vista[2] = vista[3] = 1;
	vista_escala = 1;
}

void
desenho_renderizar(struct moldura *m, motor *mot, const motor_cena *c, GLuint tex)
{
	renderizar(m, mot, c, tex);
}

int
desenho_px(const struct moldura *m, int logico)
{
	return px_motor(m, logico);
}

void
desenho_caber(motor_fonte *f, const char *texto, float tam, float largura, char *saida,
    size_t n)
{
	caber(f, texto, tam, largura, saida, n);
}

/* --- o buffer de um cliente vira textura ---------------------------------- */

void
desenho_enviar(struct sup *s, struct wl_resource *buf)
{
	struct wl_shm_buffer *shm = wl_shm_buffer_get(buf);
	if (shm == NULL)
		return;	/* só wl_shm por enquanto */
	int w = wl_shm_buffer_get_width(shm), h = wl_shm_buffer_get_height(shm);
	int passo = wl_shm_buffer_get_stride(shm);
	uint32_t formato = wl_shm_buffer_get_format(shm);

	/* A textura que apontava para um dmabuf não é escrita: começa outra. */
	if (s->tex && s->gpu) {
		glDeleteTextures(1, &s->tex);
		s->tex = 0;
		s->tw = s->th = 0;
	}
	s->gpu = false;
	s->invertida = false;
	if (!s->tex) {
		glGenTextures(1, &s->tex);
		glBindTexture(GL_TEXTURE_2D, s->tex);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	} else {
		glBindTexture(GL_TEXTURE_2D, s->tex);
	}
	wl_shm_buffer_begin_access(shm);
	glPixelStorei(GL_UNPACK_ROW_LENGTH, passo / 4);
	if (w != s->tw || h != s->th)
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE,
		    wl_shm_buffer_get_data(shm));
	else
		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE,
		    wl_shm_buffer_get_data(shm));
	glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
	wl_shm_buffer_end_access(shm);
	s->tw = w;
	s->th = h;
	s->opaca = formato == WL_SHM_FORMAT_XRGB8888;
}

/* --- quando desenhar ------------------------------------------------------
 * Cada tela no seu ritmo: com a tela, o quadro seguinte vai quando a troca
 * anterior dela terminar (main.c chama desenho_virou); sem tela, pelo
 * relógio, a cada 1/hz dela. */

static void
quadro_ocioso(void *dados)
{
	struct moldura *m = dados;
	m->ocioso_marcado = false;
	desenho_quadro(m);
}

/* Arma o que vai chamar desenho_quadro: o ocioso do laço (com a tela) ou
 * o relógio da tela mais apressada (sem tela). */
static void
ritmo(struct moldura *m)
{
	if (m->drm) {
		for (int i = 0; i < m->ntelas && !m->ocioso_marcado; i++)
			if (m->telas[i].agendada && !m->telas[i].esperando) {
				wl_event_loop_add_idle(m->laco, quadro_ocioso, m);
				m->ocioso_marcado = true;
			}
		return;
	}
	double agora = motor_saida_agora_ms(), menor = -1;
	for (int i = 0; i < m->ntelas; i++) {
		const struct tela *t = &m->telas[i];
		if (!t->agendada)
			continue;
		double f = saida_ritmo_falta(t->hz, agora, t->ultimo);
		if (menor < 0 || f < menor)
			menor = f;
	}
	if (menor >= 0)
		wl_event_source_timer_update(m->t_quadro, menor < 1 ? 1 : (int)ceil(menor));
}

static void
agendar_tela(struct moldura *m, struct tela *t)
{
	if (!m->vt_ativa || m->apagada || t->morta)
		return;
	t->agendada = true;
	ritmo(m);
}

void
desenho_agendar(struct moldura *m)
{
	if (!m->vt_ativa || m->apagada)
		return;
	for (int i = 0; i < m->ntelas; i++)
		if (!m->telas[i].morta)
			m->telas[i].agendada = true;
	ritmo(m);
}

void
desenho_mudou(struct moldura *m)
{
	m->sujo = true;
	for (int i = 0; i < m->ntelas; i++)
		m->telas[i].mudou = true;
	desenho_agendar(m);
}

void
desenho_tela_mudou(struct moldura *m)
{
	for (int i = 0; i < m->ntelas; i++)
		m->telas[i].hist_limpo = true;
	dano_tudo_telas(m);
	desenho_mudou(m);
}
