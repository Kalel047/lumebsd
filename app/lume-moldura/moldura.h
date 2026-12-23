/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * lume-moldura: o compositor Wayland do LumeBSD.
 *
 * Um servidor Wayland feito aqui, sem biblioteca de compositor por baixo:
 * só a libwayland-server (o protocolo), a libinput (teclado e mouse), o
 * xkbcommon (o mapa do teclado) e o lume-motor (a tela pelo DRM/KMS, o
 * texto vetorial e o papel). As janelas dos programas viram texturas na
 * GPU; cada uma passa pela tinta do e-ink (as fotos e os vídeos ficam com
 * cor) e o quadro inteiro assenta sobre o anterior (a viscosidade). As
 * molduras, as abas, o painel e o menu de programas são desenhados pelo
 * motor, com as letras em curvas.
 *
 * Arquivos:
 *   main.c        a linha de comando, a tela (DRM ou sem tela), o laço
 *   protocolo.c   wl_compositor, wl_surface, wl_subcompositor, wl_output,
 *                 xdg_wm_base (janelas e menus), a decoração do servidor
 *   assento.c     wl_seat (teclado e ponteiro), a área de transferência,
 *                 a libinput e o serviço "assento" do vigia
 *   janelas.c     o gerente de janelas: lugar, foco, mover, redimensionar,
 *                 maximizar, as pilhas de abas, os atalhos, o menu
 *   desenho.c     o desenho na GPU (GLES 3), a tinta, a viscosidade
 *   controle.c    o socket de controle (fotos e testes) e os programas
 *   telas.c       os monitores: o arranjo lado a lado, a escala de cada um
 *                 (fracionária também), wl_output, xdg_output, o viewporter
 *                 e a escala fracionária dos clientes
 *   cursor.c      o cursor por hardware: o plano do cursor de cada tela
 *                 (as contas puras em cursor-contas.h)
 */
#ifndef LUME_MOLDURA_H
#define LUME_MOLDURA_H

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>

#include <GLES3/gl31.h>
#include <wayland-server-core.h>
#include <wayland-server-protocol.h>
#include <xkbcommon/xkbcommon.h>

#include "xdg-shell-protocol.h"
#include "xdg-decoration-unstable-v1-protocol.h"

#include "motor.h"
#include "saida.h"

#define VERSAO_MOLDURA	"3.0"

#define BARRA		30	/* a barra de título (as abas) */
#define PAINEL		30	/* o painel no alto da tela */
#define BORDA		6	/* a margem invisível de redimensionar */
#define MAX_PILHA	16	/* janelas numa pilha de abas */
#define MAX_TECLAS	32

/* Os botões e algumas teclas do evdev (linux/input-event-codes.h), aqui
 * para não depender do cabeçalho. */
#define BTN_ESQ		0x110
#define BTN_DIR		0x111
#define BTN_MEIO	0x112

struct item_painel {
	struct janela *j;
	int x, w;
};

#define MENU_X		4
#define MENU_W		400
#define MENU_ITEM	28
#define MENU_ITENS	16

#define MAX_TELAS	SAIDA_MAX_TELAS

/* Um monitor. As telas ficam lado a lado, alinhadas no alto, da esquerda
 * para a direita (a primeira é a principal: o painel e o menu ficam nela).
 * Cada uma tem a sua escala (1, 1,25, 1,5, 2...): o lógico é o pixel de
 * verdade dividido por ela. */
struct tela {
	struct moldura *m;
	int indice;
	char nome[32];			/* eDP-1, HDMI-A-1, Virtual-1 */
	char modelo[64];
	int fx, pw, ph;			/* no quadro, em pixels de verdade */
	float escala;
	int lx, ly, lw, lh;		/* no espaço lógico */
	float hz;
	int mm_w, mm_h;
	bool interna;
	struct wl_global *global;	/* o wl_output */
	/* o plano do cursor desta tela (cursor.c) */
	struct gbm_bo *cur_bo[2];	/* alternados a cada imagem nova */
	int cur_bo_atual;
	unsigned cur_serie;		/* a imagem que está no plano (0: nenhuma) */
	float cur_escala;		/* e em que escala */
	bool cur_visivel;
	int cur_x, cur_y;		/* o canto da imagem, em pixels da tela */
};

struct moldura;
struct janela;
struct xsup;
struct xjan;
struct gbm_bo;

enum papel {
	P_NENHUM,
	P_XDG,		/* uma janela ou um menu (xdg_surface) */
	P_SUB,		/* uma subsuperfície */
	P_CURSOR,
	P_XWAYLAND,	/* uma janela do X11 (pelo Xwayland) */
};

/* Uma wl_surface. */
struct sup {
	struct wl_resource *res;
	struct moldura *m;
	/* o que o cliente mandou e ainda não confirmou (commit) */
	struct wl_resource *p_buf;
	struct wl_listener p_buf_morreu;
	bool p_anexou;
	int p_dx, p_dy;
	int p_escala;
	bool p_dano;
	struct wl_list p_quadros;	/* wl_callback (frame) */
	/* o que vale */
	GLuint tex;
	int tw, th;			/* o buffer, em pixels */
	int w, h;			/* a superfície (buffer / escala) */
	int escala;
	bool opaca;			/* XRGB: sem alfa */
	bool tem_buffer;
	bool gpu;			/* a textura é um dmabuf (RGBA na ordem certa) */
	bool invertida;			/* o dmabuf veio de cabeça para baixo */
	struct wl_resource *buf_gpu;	/* o dmabuf em uso (volta no próximo) */
	struct wl_listener buf_gpu_morreu;
	struct wl_list quadros;
	enum papel papel;
	struct xsup *xdg;
	struct sub *sub;		/* se é uma subsuperfície */
	struct xjan *xw;		/* se é de uma janela do X11 */
	struct wl_list subs;		/* struct sub.link, de baixo para cima */
	struct wl_list link;		/* moldura.sups */
	int cursor_hx, cursor_hy;
	/* o viewporter (wp_viewport): a parte do buffer e o tamanho na tela */
	struct wl_resource *viewport, *fracionaria;
	double p_vsx, p_vsy, p_vsw, p_vsh;	/* -1: o buffer inteiro */
	int p_vdw, p_vdh;		/* -1: o tamanho do buffer */
	double vsx, vsy, vsw, vsh;
	int vdw, vdh;
	int tela;			/* em que monitor está (-1: nenhum ainda) */
	/* os pixels de um cursor, copiados no commit (cursor.c): B, G, R, A,
	 * pré-multiplicado; NULL se não servem para o plano */
	uint8_t *cur_px;
	int cur_w, cur_h;
	unsigned cur_serie;		/* muda a cada commit */
	const char *cur_falta;		/* por que não servem (dmabuf, formato...) */
};

struct sub {
	struct wl_resource *res;
	struct sup *s, *pai;
	int x, y, px, py;
	bool p_pos;
	struct wl_list link;		/* sup.subs do pai */
};

/* Um xdg_surface: a base de uma janela (toplevel) ou de um menu (popup). */
struct xsup {
	struct wl_resource *res;
	struct sup *s;
	struct janela *j;
	struct popup *p;
	int gx, gy, gw, gh;		/* a geometria (sem a sombra do cliente) */
	bool tem_geo;
	int pgx, pgy, pgw, pgh;
	bool p_geo;
	uint32_t serial;		/* o último configure mandado */
	bool configurou;		/* já mandou o primeiro configure */
	bool confirmou;			/* o cliente já respondeu (ack) */
};

/* Uma pilha de abas: as janelas dividem um lugar; uma aparece. */
struct pilha {
	struct janela *j[MAX_PILHA];
	int n;
	int atual;
};

struct janela {
	struct wl_resource *res;
	struct xsup *xs;		/* uma janela Wayland (xdg_toplevel)... */
	struct xjan *xw;		/* ...ou uma do X11 (pelo Xwayland) */
	struct moldura *m;
	int id;
	char titulo[256];
	char app[128];
	int x, y;			/* o canto do conteúdo na tela */
	int w, h;			/* o tamanho pedido (0: o cliente escolhe) */
	bool max, cheia, minimizada, mapeada, colocada;
	int min_w, min_h, max_w, max_h;
	int antes_x, antes_y, antes_w, antes_h;
	bool ssd;			/* a moldura é nossa */
	struct wl_resource *deco;
	struct pilha *pilha;
	struct janela *pai;
	GLuint barra_tex;
	int barra_w;
	bool barra_suja;
	float tinta;			/* 1: e-ink; 0: as cores (fotos, vídeo) */
	bool redimensionando;
	struct wl_list link;		/* moldura.janelas, de baixo para cima */
};

struct posic {
	int w, h;
	int ax, ay, aw, ah;
	uint32_t ancora, gravidade, ajuste;
	int ox, oy;
};

struct popup {
	struct wl_resource *res;
	struct xsup *xs;
	struct xsup *pai;
	struct posic pos;
	int x, y, w, h;			/* em relação à geometria do pai */
	bool grab;
	bool mapeado;
	struct wl_list link;		/* moldura.popups, de baixo para cima */
};

/* Uma janela do X11, do gerente de janelas X da moldura (xwm.c). */
struct xjan {
	uint32_t id;			/* a janela X */
	struct moldura *m;
	int x, y, w, h;
	bool solta;			/* override-redirect ou menu: sem moldura,
					   no lugar que o app disse */
	bool mapeada_x;			/* o app mapeou */
	uint32_t sup_id;		/* o WL_SURFACE_ID ainda sem superfície */
	struct sup *s;
	struct janela *j;		/* a janela da moldura, se gerenciada */
	char titulo[256];
	char classe[128];
	uint32_t transiente;
	bool deletar;			/* WM_DELETE_WINDOW */
	bool tomar_foco;		/* WM_TAKE_FOCUS */
	bool sem_moldura;		/* _MOTIF_WM_HINTS: o app desenha a dele */
	int min_w, min_h, max_w, max_h;
	struct wl_list link;		/* moldura.xjans */
};

struct programa {
	char nome[128];
	char exec[512];
};

/* A área de transferência: o que um cliente ofereceu (wl_data_source). */
struct fonte_dados {
	struct wl_resource *res;
	struct moldura *m;
	char *tipos[32];
	int ntipos;
	uint32_t acoes;			/* as ações de arrastar (copiar, mover) */
	struct arrasto *arrasto;	/* se é a fonte de um arrasto */
	/* Uma fonte sem cliente Wayland (res == NULL): a área de
	 * transferência do X11, pelo xwm.c. */
	void (*enviar)(struct fonte_dados *f, const char *tipo, int fd);
	void (*cancelar)(struct fonte_dados *f);
};

/* Arrastar e soltar entre os programas (wl_data_device.start_drag). */
struct arrasto {
	struct moldura *m;
	struct fonte_dados *f;		/* NULL: só dentro do mesmo programa */
	struct wl_client *origem;
	struct sup *icone;
	struct sup *alvo;		/* a superfície debaixo do ponteiro */
	struct wl_resource *oferta;	/* a oferta no programa do alvo */
	struct wl_resource *disp;	/* o wl_data_device do alvo */
	bool aceito;			/* o alvo aceitou um tipo */
	uint32_t acao;
	bool soltou;			/* esperando o alvo terminar (finish) */
};

/* Como o cursor aparece (cursor.c). */
enum cursor_modo {
	CURSOR_SOFTWARE,	/* pintado no quadro (sem tela, ou "cursor = software") */
	CURSOR_HARDWARE,	/* no plano do cursor da placa */
	CURSOR_QUEDA,		/* a placa recusou: pintado até o fim da sessão */
};

enum interacao {
	I_NADA,
	I_MOVER,
	I_REDIM,
	I_CLIENTE,		/* botão apertado sobre um cliente */
};

struct moldura {
	struct wl_display *d;
	struct wl_event_loop *laco;
	const char *nome_socket;
	bool sair;

	/* a tela */
	saida tela;
	bool drm;
	bool vt_ativa;
	int w, h;			/* todas as telas, em pixels lógicos */
	int pw, ph;			/* o quadro, em pixels de verdade */
	float escala;			/* a maior das telas (as peças do motor) */
	float hz;
	int tty;
	struct tela telas[MAX_TELAS];
	int ntelas;

	/* os recursos dos clientes (wl_resource_get_link) */
	struct wl_list ponteiros, teclados, saidas, disp_dados;
	struct wl_list sups, janelas, popups;
	int proximo_id;

	/* o teclado */
	struct xkb_context *xkb;
	struct xkb_keymap *mapa;
	struct xkb_state *est;
	int mapa_fd;
	uint32_t mapa_tam;
	uint32_t teclas[MAX_TECLAS];
	int nteclas;
	uint32_t mods[4];		/* deprimidos, travados, presos, grupo */
	struct sup *foco_t;
	struct janela *ativa, *anterior;

	/* o ponteiro */
	double px, py;
	struct sup *foco_p;
	double fx, fy;			/* a origem da superfície em foco */
	int botoes;
	enum interacao inter;
	struct janela *alvo;
	uint32_t bordas;
	double ix, iy;
	int jx, jy, jw, jh;
	struct sup *cursor;		/* o cursor do cliente; NULL: o nosso */
	bool cursor_escondido;
	bool cursor_nosso;

	/* o cursor por hardware (cursor.c) */
	enum cursor_modo cur_modo;
	bool cur_software;		/* a configuração: "cursor = software" */
	int cur_lim_w, cur_lim_h;	/* o plano (DRM_CAP_CURSOR_WIDTH e HEIGHT) */
	int cur_tipo;			/* a imagem de agora: nenhuma, a seta, a do cliente */
	const struct sup *cur_sup;	/* (só para comparar: não lê) */
	unsigned cur_sup_serie;
	int cur_hx, cur_hy;
	unsigned cur_serie;		/* muda a cada imagem nova */
	unsigned cur_contador;		/* a série dos commits dos cursores */
	bool cur_imagem_queda;		/* esta imagem não vai no plano: pintada */
	bool cur_pronto;		/* um quadro sem o pintado já está na tela */
	bool cur_limpo;			/* o quadro no ar saiu sem o pintado */
	bool cur_funcionou;		/* a placa já aceitou uma chamada */
	bool cur_avisou_imagem;
	bool cur_dependia;		/* o último movimento redesenhou */

	/* o desenho */
	GLuint p_janela, p_cor, p_fundo, p_mistura, p_textura;
	GLuint vao, vbo;
	GLuint fb_quadro, tex_quadro, fb_hist[2], tex_hist[2];
	int lido;
	bool hist_limpo;
	GLuint tex_seta;
	motor *mot_barra, *mot_painel, *mot_menu;
	motor_fonte *fonte;
	GLuint painel_tex, menu_tex;
	bool painel_sujo, menu_sujo;
	bool sujo;
	bool agendado;
	bool esperando_flip;
	double desde_mudanca;
	double ultimo_quadro;
	struct wl_event_source *t_quadro, *t_relogio, *t_entrada;
	float viscosidade, grao, tinta;
	bool tinta_ligada;
	bool noite;
	float papel[3], cor_tinta[3];

	/* o menu de programas */
	bool menu_aberto;
	char filtro[64];
	int sel;
	struct programa *progs;
	int nprogs;
	int vistos[32];
	int nvistos;

	/* a área de transferência e o arrasto */
	struct fonte_dados *selecao;
	struct arrasto *arrasto;
	int soltos;			/* arrastos que terminaram num alvo */

	/* o Xwayland (xwm.c) */
	struct wl_list xjans;
	struct xwm *xwm;

	/* a entrada */
	struct libinput *li;
	struct wl_event_source *f_entrada;
	char vistos_disp[64][32];
	int ndisp;
	int assento;			/* o socket do serviço "assento" (-1) */

	/* o controle */
	int ctl;
	char ctl_caminho[PATH_MAX];
	char foto[PATH_MAX];
	int foto_resposta;		/* o cliente esperando a foto (-1) */

	/* a configuração (~/.config/lume/moldura) */
	char teclado[64], variante[64];
	float escala_config;		/* 0: automática */
	char escala_nome[8][32];	/* escala.NOME = 1.5 */
	float escala_valor[8];
	int nescalas;
	char ordem[256];		/* ordem = HDMI-A-1 eDP-1 */
	char terminal[256];
	char excecoes[64][48];
	int nexcecoes;
};

/* main.c */
uint32_t moldura_agora_ms(void);
void moldura_sair(struct moldura *m);

/* protocolo.c */
bool protocolo_iniciar(struct moldura *m);
struct sup *sup_de(struct wl_resource *r);
void sup_quadros_feitos(struct moldura *m, uint32_t ms);
void janela_configurar(struct janela *j);
void janela_remover(struct janela *j);
struct janela *janela_nova(struct moldura *m);
void popup_fechar_todos(struct moldura *m);
void xsup_origem(struct xsup *x, int *ox, int *oy);
bool popup_e_da_cadeia(struct moldura *m, struct sup *s);

/* assento.c */
bool assento_iniciar(struct moldura *m);
void assento_teclado_foco(struct moldura *m, struct sup *s);
void assento_ponteiro_mover(struct moldura *m, double x, double y, uint32_t ms);
void assento_ponteiro_botao(struct moldura *m, uint32_t botao, bool apertou, uint32_t ms);
void assento_ponteiro_rolar(struct moldura *m, double v, double hz, uint32_t ms);
void assento_tecla(struct moldura *m, uint32_t tecla, bool apertou, uint32_t ms);
void assento_sup_morreu(struct moldura *m, struct sup *s);
void assento_fonte_morreu(struct moldura *m, struct fonte_dados *f);
void assento_dados_criar(struct wl_client *c, struct moldura *m);
bool assento_arrasto_mover(struct moldura *m, uint32_t ms);
void assento_selecao(struct moldura *m, struct fonte_dados *f);
bool assento_arrasto_soltar(struct moldura *m);
bool entrada_iniciar(struct moldura *m);
void entrada_suspender(struct moldura *m, bool suspender);
int assento_abrir(struct moldura *m, const char *caminho, int flags);
void assento_drm(struct moldura *m, bool pegar);

/* janelas.c */
void janelas_mapeou(struct moldura *m, struct janela *j);
void janelas_saiu(struct moldura *m, struct janela *j);
void janelas_ativar(struct moldura *m, struct janela *j);
void janelas_mover_inicio(struct moldura *m, struct janela *j);
void janelas_redim_inicio(struct moldura *m, struct janela *j, uint32_t bordas);
void janelas_maximizar(struct moldura *m, struct janela *j, bool sim);
void janelas_tela_cheia(struct moldura *m, struct janela *j, bool sim);
void janelas_minimizar(struct moldura *m, struct janela *j);
void janelas_para_tela(struct moldura *m, struct janela *j, int passo);
bool janelas_visivel(const struct janela *j);
/* O que está debaixo do ponteiro: a superfície de um cliente (e a origem
 * dela na tela) ou nada (a moldura, o painel, a área de trabalho). */
struct sup *janelas_sup_em(struct moldura *m, double x, double y, double *ox, double *oy);
/* Devolve true se o clique foi da moldura (barra, bordas, painel, menu). */
bool janelas_clique(struct moldura *m, uint32_t botao, bool apertou);
void janelas_arrastar(struct moldura *m);
bool janelas_atalho(struct moldura *m, xkb_keysym_t sym, uint32_t tecla);
bool janelas_menu_tecla(struct moldura *m, xkb_keysym_t sym, const char *utf8);
void janelas_empilhar(struct moldura *m, struct janela *j, struct janela *sobre);
void janelas_desempilhar(struct moldura *m, struct janela *j);
void janelas_aba(struct moldura *m, struct janela *j, int passo);
void janelas_menu(struct moldura *m, bool abrir);
void janelas_programas(struct moldura *m);
void janelas_tinta_de(struct moldura *m, struct janela *j);
struct janela *janelas_de_id(struct moldura *m, int id);
int janelas_painel(struct moldura *m, struct item_painel *itens, int max);
int janelas_abas(const struct janela *j, int *largura_aba);
int janelas_largura(const struct janela *j);
struct sup *janela_sup(const struct janela *j);
int janela_gx(const struct janela *j);
int janela_gy(const struct janela *j);
void janelas_fechar(struct janela *j);
int janelas_altura(const struct janela *j);
void janelas_menu_filtrar(struct moldura *m);
int janelas_menu_altura(const struct moldura *m);
void janelas_foto(struct moldura *m);
void moldura_vt(struct moldura *m, int n);
/* O desenho depende de onde está o ponteiro (arrastar, o menu, o painel,
 * a moldura de uma janela)? Com o cursor por hardware, mover o mouse só
 * redesenha nesses casos. */
bool janelas_ponteiro_redesenha(struct moldura *m);

/* xwm.c: o Xwayland e o gerente de janelas X */
bool xwm_iniciar(struct moldura *m);
void xwm_fechar(struct moldura *m);
void xwm_sup_nova(struct moldura *m, struct sup *s);
void xwm_sup_morreu(struct moldura *m, struct sup *s);
void xwm_commit(struct moldura *m, struct sup *s);
void xwm_configurar(struct janela *j);
void xwm_mover(struct janela *j);
void xwm_foco(struct moldura *m, struct janela *j);
void xwm_pedir_fechar(struct janela *j);
void xwm_selecao_mudou(struct moldura *m);
const char *xwm_display(struct moldura *m);

/* dmabuf.c */
bool dmabuf_iniciar(struct moldura *m);
bool dmabuf_textura(struct sup *s, struct wl_resource *buf);

/* telas.c */
float telas_arredondar(float e);
float telas_escala_auto(int pw);
void telas_montar(struct moldura *m, int n, const saida_tela *s, float escala_opcao);
bool telas_iniciar(struct moldura *m);
int telas_em(const struct moldura *m, double x, double y);
int telas_da_janela(const struct moldura *m, const struct janela *j);
/* A área de um monitor; "util" tira o painel (na principal). */
void telas_area(const struct moldura *m, int t, bool util, int *x, int *y, int *w, int *h);
void telas_prender(const struct moldura *m, double *x, double *y);
void telas_sup(struct moldura *m, struct sup *s, int t);
void telas_janela(struct moldura *m, struct janela *j);
void telas_sup_morreu(struct sup *s);
int telas_painel_w(const struct moldura *m);
int telas_listar(const struct moldura *m, char *buf, size_t n);

/* desenho.c */
bool desenho_iniciar(struct moldura *m);
void desenho_quadro(struct moldura *m);
void desenho_enviar(struct sup *s, struct wl_resource *buf);
void desenho_agendar(struct moldura *m);
void desenho_mudou(struct moldura *m);
void desenho_tela_mudou(struct moldura *m);

/* cursor.c: o cursor por hardware */
void cursor_iniciar(struct moldura *m);
/* O plano mostra o cursor (o desenho não pinta)? */
bool cursor_em_hardware(const struct moldura *m);
/* A imagem, o ponteiro ou a posição podem ter mudado. */
void cursor_atualizar(struct moldura *m);
/* O commit de uma superfície: guarda os pixels (buf NULL: um dmabuf). */
void cursor_guardar(struct sup *s, struct wl_resource *buf);
void cursor_sup_morreu(struct sup *s);
/* Um quadro foi para a tela (na_tela: o do modeset, já mostrado) e uma
 * troca terminou: depois de um quadro sem o cursor pintado, o plano pode
 * mostrar o cursor. */
void cursor_quadro_enviado(struct moldura *m, bool na_tela);
void cursor_quadro_saiu(struct moldura *m);
/* A volta do terminal: o modeset pode ter apagado o plano. */
void cursor_religar(struct moldura *m);
void cursor_fechar(struct moldura *m);
const char *cursor_modo_nome(const struct moldura *m);

/* controle.c */
bool controle_iniciar(struct moldura *m);
void controle_foto_pronta(struct moldura *m);
void controle_fechar(struct moldura *m);
int controle_cliente(int argc, char **argv);
void lancar(struct moldura *m, const char *comando);
void moldura_config(struct moldura *m);

#endif
