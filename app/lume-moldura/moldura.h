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
 *   apresentacao.c  o horário dos quadros (wp_presentation): quando o
 *                 conteúdo de cada superfície chegou à tela
 *   ocioso.c      a ociosidade: o tempo desde a última atividade, apagar
 *                 os monitores (DPMS), as notificações de ociosidade
 *                 (ext_idle_notifier_v1) e os inibidores
 *                 (zwp_idle_inhibit_manager_v1)
 *   bloqueio.c    a tela de bloqueio (ext_session_lock_manager_v1): o
 *                 estado bloqueado, as superfícies de bloqueio e o aviso
 *                 quando o programa de bloqueio para
 *   camadas.c     os painéis e papéis de parede de outros programas
 *                 (zwlr_layer_shell_v1): as quatro camadas, a âncora, as
 *                 zonas exclusivas e a área útil de cada tela
 *   captura.c     a captura de tela e de janela (ext_image_copy_capture_v1,
 *                 ext_image_capture_source_v1), a do cursor, e a lista das
 *                 janelas (ext_foreign_toplevel_list_v1)
 *   permissoes.c  quem pode usar os protocolos sensíveis: os programas da
 *                 caixa (numa jail) não veem a captura, a lista das janelas,
 *                 o bloqueio, as camadas nem a ociosidade
 *   cursor.c      o cursor por hardware: o plano do cursor de cada tela
 *                 (as contas puras em cursor-contas.h)
 *   xcursor.c     os temas de cursores: a cadeia do Inherits=, achar e ler
 *                 os arquivos (o leitor de XCursor em xcursor-contas.h)
 *   formas.c      as formas do cursor (wp_cursor_shape_manager_v1), qual
 *                 imagem o cursor mostra e a animação dos do tema
 *   ruptura.c     a interface Ruptura (a outra sessão): vidro escuro, a
 *                 barra de comando no alto, a doca, os widgets à direita e
 *                 o Início (docs/RUPTURA.md)
 *   dano.c        o dano: o que mudou em cada tela, para redesenhar só
 *                 aquilo (as contas puras em dano-contas.h)
 *   direto.c      a tela cheia direto na placa: o buffer do programa em
 *                 tela cheia vai no plano primário, sem compor (as contas
 *                 puras em direto-contas.h)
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
#include "dano-contas.h"
#include "direto-contas.h"

#define VERSAO_MOLDURA	"3.0"

/* A barra de título e o painel do alto: 30 na interface Lume; 34 e 32 na
 * Ruptura (main.c escolhe antes de tudo). */
extern int moldura_barra, moldura_painel;
#define BARRA		moldura_barra	/* a barra de título (as abas) */
#define PAINEL		moldura_painel	/* o painel (a barra de comando) no alto */
#define BORDA		6	/* a margem invisível de redimensionar */
#define MAX_PILHA	16	/* janelas numa pilha de abas */
#define MAX_TECLAS	32

/* Os botões e algumas teclas do evdev (linux/input-event-codes.h), aqui
 * para não depender do cabeçalho. */
#define BTN_ESQ		0x110
#define BTN_DIR		0x111
#define BTN_MEIO	0x112

/* Uma janela da tela que sai, e onde estava nela (telas.c, janelas.c). */
struct janela_lugar {
	struct janela *j;
	double fx, fy;			/* o canto, em fração da área útil */
	bool max, cheia;
};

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
 * verdade dividido por ela. Cada uma é uma saída do lume-motor (a de mesmo
 * índice em moldura.tela.telas): o seu quadro, o seu histórico da
 * viscosidade e a sua troca de página. */
struct tela {
	struct moldura *m;
	int indice;
	uint32_t id;			/* o da saída no lume-motor */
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
	bool cur_pronto;		/* um quadro sem o pintado já está nesta tela */
	bool cur_limpo;			/* o quadro no ar desta tela saiu sem o pintado */
	/* o desenho desta tela (desenho.c): o quadro novo e o histórico da
	 * viscosidade (a tinta assentando), do tamanho dela */
	GLuint fb_quadro, tex_quadro, fb_hist[2], tex_hist[2];
	int lido;
	bool hist_limpo;
	bool foto_feita;		/* a foto pedida já tem esta tela */
	/* o ritmo desta tela (desenho.c) */
	bool agendada;			/* quer um quadro */
	bool esperando;			/* a troca de página está no ar */
	bool mudou;			/* a cena mudou desde o último quadro dela */
	bool morta;			/* a placa dela falhou: sai no próximo passo */
	double ultimo;			/* o último quadro (ms, monotônico) */
	double desde_mudanca;		/* ms desde a última mudança (a viscosidade) */
	uint32_t quadros;		/* quantos quadros (o --estado) */
	/* o locked da tela de bloqueio (bloqueio.c) */
	bool bloq_falta;		/* ainda não mostrou um quadro bloqueado */
	bool bloq_troca;		/* o quadro bloqueado espera a troca */
	/* o dano desta tela (dano.c, desenho.c): o da cena que espera o
	 * próximo quadro (lógico, global), ou ela inteira */
	struct dano dano;
	bool dano_tudo;
	struct dano_mistura mistura;	/* a viscosidade (em pixels dela) */
	struct dano_anel anel;		/* os danos de saída (a idade do buffer) */
	struct peca *retrato;		/* o que o último quadro desenhou */
	int nretrato, cap_retrato;
	uint64_t assinatura;		/* o papel, a tinta, o tamanho... do último */
	bool cur_pintado;		/* o último quadro pintou o cursor... */
	struct dano_ret cur_ret;	/* ... aqui (pixels, com a folga) */
	/* o último quadro, para o controle (o "dano" e o "telas") */
	struct dano ult_cena, ult_mistura;
	struct dano ult_saida;		/* o que mudou na saída (a troca, as capturas) */
	struct dano ult_redesenho;	/* o que foi redesenhado nela (com a idade) */
	int ult_idade;			/* -1: sem a extensão */
	int ult_pct;			/* a área redesenhada, em % da tela */
	/* a tela cheia direto na placa (direto.c): a decisão do último quadro
	 * (e a de depois dele), o buffer do cliente na tela e no ar, o que o
	 * plano primário aceita e os pares que a placa recusou */
	int dir_motivo;			/* enum direto_motivo */
	int dir_janela;			/* o id da janela de cima (0: nenhuma) */
	uint32_t dir_sup_serie;		/* a superfície dela (sup.serie: só compara) */
	bool dir_so_formato;		/* só o formato impede (a tranche de scanout) */
	bool dir_ativo;			/* o último quadro foi direto */
	bool dir_inteira;		/* o próximo composto: a saída inteira (sem a idade) */
	struct direto_bufs dir_bufs;
	uint32_t dir_fb, dir_fb_voo;	/* o framebuffer do cliente na tela, no ar */
	struct direto_par dir_plano[DIRETO_MAX_PLANO];
	int dir_nplano;
	bool dir_plano_lido, dir_in_formats;
	struct direto_par dir_recusados[DIRETO_MAX_RECUSADOS];
	int dir_nrecusados;
	unsigned dir_versao;		/* muda com o plano e os recusados (o feedback) */
	uint32_t diretos;		/* as trocas diretas (o controle) */
};

struct moldura;
struct janela;
struct peca;
struct xsup;
struct xjan;
struct bloqueio;
struct gbm_bo;
struct temas;
struct xcursor_img;
struct xcursor_quadro;

enum papel {
	P_NENHUM,
	P_XDG,		/* uma janela ou um menu (xdg_surface) */
	P_SUB,		/* uma subsuperfície */
	P_CURSOR,
	P_XWAYLAND,	/* uma janela do X11 (pelo Xwayland) */
	P_BLOQUEIO,	/* a tela de bloqueio (ext_session_lock_surface_v1) */
	P_CAMADA,	/* um painel, um papel de parede (zwlr_layer_surface_v1) */
};

struct sup_bloqueio;
struct camada;

/* Uma wl_region (protocolo.c): só os retângulos somados, poucos; uma
 * subtração ou retângulos demais a tornam "complexa" (para a região opaca,
 * a tela cheia direto: complexa não cobre nada). */
#define MAX_REGIAO	8
struct regiao {
	struct dano_ret r[MAX_REGIAO];
	int n;
	bool complexa;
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
	int p_transformacao;		/* wl_surface.set_buffer_transform */
	struct dano p_dano;		/* wl_surface.damage (na superfície) */
	struct dano p_dano_buf;		/* wl_surface.damage_buffer (no buffer) */
	struct regiao p_opaca;		/* wl_surface.set_opaque_region */
	struct regiao opaca_reg;	/* a que vale (no espaço da superfície) */
	struct wl_list p_quadros;	/* wl_callback (frame) */
	/* o que vale */
	GLuint tex;
	int tw, th;			/* o buffer, em pixels */
	int w, h;			/* a superfície (buffer / escala) */
	int escala;
	int transformacao;
	/* o dano do conteúdo (dano.c): o dos commits que ainda não foi para
	 * as telas (no espaço da superfície), o do último commit (a captura
	 * de janela) e quem ela é (muda a cada superfície nova) */
	struct dano dano, dano_commit;
	bool dano_inteiro, dano_commit_inteiro;
	uint32_t serie;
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
	struct sup_bloqueio *bloq;	/* se é uma superfície de bloqueio */
	struct camada *camada;		/* se é uma superfície de camada */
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
	/* o horário dos quadros (apresentacao.c): os pedidos do próximo
	 * commit e os do conteúdo atual, que esperam um quadro */
	struct wl_list p_apres, apres;
	uint32_t visto_quadro;		/* o último quadro (de qualquer tela) que a desenhou */
	int visto_tela;			/* a tela desse quadro */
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
	unsigned barra_versao;		/* muda a cada vez que a barra é desenhada */
	float tinta;			/* 1: e-ink; 0: as cores (fotos, vídeo) */
	bool redimensionando;
	/* a captura (captura.c) */
	uint32_t commits;		/* conta os commits das superfícies dela */
	char ident[24];			/* o identifier da lista, a cada vez que aparece */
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
	struct camada *camada;		/* o pai é uma superfície de camada */
	bool orfa;			/* a camada pai acabou: não aparece */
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

/* As camadas de zwlr_layer_shell_v1, de baixo para cima (as janelas ficam
 * entre BAIXO e TOPO). */
enum nivel {
	C_FUNDO,	/* background: os papéis de parede */
	C_BAIXO,	/* bottom */
	C_TOPO,		/* top: os painéis (com o painel da moldura) */
	C_CIMA,		/* overlay: por cima de tudo, menos o cursor */
};

/* O estado de uma superfície de camada que vale no commit. */
struct camada_estado {
	uint32_t nivel, ancora, teclado;
	int32_t zona;			/* a zona exclusiva (-1, 0 ou a faixa) */
	int32_t mt, md, mb, me;		/* as margens: cima, direita, baixo, esquerda */
	uint32_t w, h;			/* o tamanho pedido (0: a moldura escolhe) */
};

/* Uma superfície de camada (um painel, um papel de parede, um aviso). */
struct camada {
	struct wl_resource *res;
	struct moldura *m;
	struct sup *s;			/* NULL: a superfície morreu */
	int tela;
	char nome[64];			/* o namespace */
	struct camada_estado p, e;	/* o pedido (até o commit) e o que vale */
	uint32_t serial;		/* o último configure */
	int cw, ch;			/* o tamanho do último configure */
	bool configurou;		/* mandou o configure (depois do commit inicial) */
	bool confirmou;			/* o cliente respondeu (ack) */
	bool mapeada;
	bool fechada;			/* mandou closed: nada mais vale */
	int x, y;			/* o canto na tela (lógico) */
	struct wl_list link;		/* moldura.camadas, pela ordem de criação */
};

struct programa {
	char nome[128];
	char exec[512];
	char id[96];			/* o nome do .desktop, sem a extensão */
	char classe[96];		/* StartupWMClass */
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

/* As interfaces: a Lume (o papel, a tinta do e-ink, o painel) e a Ruptura
 * (o vidro escuro). As duas dividem o servidor; só o desenho e as peças da
 * área de trabalho mudam. */
enum interface {
	IF_LUME,
	IF_RUPTURA,
};

struct ruptura;

struct moldura {
	struct wl_display *d;
	enum interface interface;
	struct ruptura *r;		/* a Ruptura (ruptura.c), se é ela */
	struct wl_event_loop *laco;
	const char *nome_socket;
	bool sair;

	/* a tela */
	saida tela;
	bool drm;
	bool vt_ativa;
	int w, h;			/* todas as telas, em pixels lógicos */
	int pw, ph;			/* o arranjo, em pixels de verdade */
	float escala;			/* a maior das telas (as peças do motor) */
	float hz;
	int tty;
	struct tela telas[MAX_TELAS];
	int ntelas;
	float escala_opcao;		/* --escala (0: a da configuração) */
	struct wl_list xsaidas;		/* os zxdg_output_v1 (telas.c) */
	bool mortas_marcado;		/* a limpeza das telas que falharam já vem */
	struct wl_event_source *t_reler;	/* reler os conectores, logo depois do aviso */
	struct wl_event_source *f_escuta;	/* o devd ou o uevent do kernel */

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
	/* as formas (formas.c, wp_cursor_shape_manager_v1) e o tema
	 * (xcursor.c) */
	int cursor_forma;		/* a forma que o cliente pediu (0: nenhuma) */
	int forma_nossa;		/* a da moldura sob o ponteiro (bordas, painel) */
	uint32_t enter_serial;		/* o último enter do ponteiro... */
	struct wl_client *enter_cliente;	/* ... e a quem */
	char tema_cursor[64];		/* da configuração (tema_cursor) */
	int tamanho_cursor;		/* da configuração (tamanho_cursor) */
	struct temas *temas;		/* a cadeia do tema e os cursores lidos */
	const struct xcursor_img *ct;	/* o cursor do tema à mostra (NULL: nenhum) */
	const char *ct_nome;		/* o nome dele no tema */
	float ct_escala;		/* os pixels por lógico da imagem */
	int ct_quadro;			/* o quadro da animação */
	unsigned ct_serie;		/* muda a cada imagem ou quadro novo */
	unsigned ct_tex_serie;		/* a que está na textura */
	GLuint ct_tex;
	struct wl_event_source *ct_tempo;	/* a animação */
	bool ct_animando;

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
	bool cur_funcionou;		/* a placa já aceitou uma chamada */
	bool cur_avisou_imagem;
	bool cur_dependia;		/* o último movimento redesenhou */

	/* o desenho */
	GLuint p_janela, p_cor, p_fundo, p_mistura, p_textura;
	GLuint vao, vbo;
	GLuint tex_seta;
	motor *mot_barra, *mot_painel, *mot_menu;
	int pecas_w;			/* o m->w e a escala em que as peças foram feitas */
	float pecas_escala;
	motor_fonte *fonte;
	GLuint painel_tex, menu_tex;
	bool painel_sujo, menu_sujo;
	unsigned painel_versao, menu_versao, aviso_versao;	/* a cada desenho */
	bool sem_dano;			/* LUME_MOLDURA_SEM_DANO: toda tela inteira */
	bool sem_direto;		/* LUME_MOLDURA_SEM_DIRETO: sempre compor */
	uint32_t proxima_serie;		/* a das superfícies (sup.serie) */
	bool sujo;
	bool ocioso_marcado;		/* o desenho_quadro do ocioso já vem */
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
	uint8_t *foto_px;		/* a foto sendo montada (desenho.c) */
	int foto_resposta;		/* o cliente esperando a foto (-1) */

	/* a configuração (~/.config/lume/moldura) */
	char teclado[64], variante[64];
	float escala_config;		/* 0: automática */
	char escala_nome[8][32];	/* escala.NOME = 1.5 */
	float escala_valor[8];
	int nescalas;
	char ordem[256];		/* ordem = HDMI-A-1 eDP-1 */
	char placa[32];			/* placa = card1: a que desenha */
	char terminal[256];
	char excecoes[64][48];
	int nexcecoes;

	/* a ociosidade (ocioso.c) */
	int apagar;			/* minutos sem atividade até apagar (0: nunca) */
	int64_t atividade;		/* ms (monotônico): a última tecla, mouse, toque */
	int64_t fim_inibicao;		/* ms: quando o último inibidor deixou de valer */
	bool apagada;			/* os monitores desligados (DPMS) */
	bool inibido;			/* algum inibidor numa superfície visível */
	bool sem_dpms;			/* os conectores não têm a propriedade DPMS */
	struct wl_list notificacoes, inibidores;
	struct wl_event_source *t_ocioso;

	/* o horário dos quadros (apresentacao.c) */
	struct wl_list apres_voo;	/* desenhados, esperando a troca de página */
	uint32_t quadro_n;		/* o número do quadro sendo desenhado */
	int tela_desenho;		/* a tela sendo desenhada */
	bool acender_depois;		/* ligar os monitores depois do próximo quadro */

	/* a tela de bloqueio (bloqueio.c) */
	bool bloqueada;			/* nada da sessão aparece nem recebe entrada */
	struct bloqueio *bloqueio;	/* o bloqueio que vale (NULL: sem programa) */
	int bloqueio_espera;		/* o locked espera um quadro ou a troca */
	struct janela *antes_bloqueio;	/* a janela ativa, para depois */
	struct wl_list sups_bloqueio;	/* struct sup_bloqueio.link */
	motor *mot_aviso;
	GLuint aviso_tex;
	int aviso_w, aviso_h;		/* a textura do aviso, em pixels lógicos */
	bool aviso_sujo;

	/* as camadas (camadas.c) */
	struct wl_list camadas;		/* struct camada.link, pela ordem de criação */
	struct camada *camada_foco;	/* a on_demand que a pessoa clicou */
	int util[MAX_TELAS][4];		/* a área útil de cada tela, a última vista */

	/* a configuração da Ruptura */
	char fixos[512];		/* os programas fixos na doca */
	char bloquear[256];		/* o comando de bloquear a tela */
	bool menos_movimento, menos_transparencia, mais_contraste;

	/* a captura (captura.c) */
	struct wl_list cap_listas;	/* ext_foreign_toplevel_list_v1 */
	struct wl_list cap_alcas;	/* ext_foreign_toplevel_handle_v1 */
	struct wl_list cap_fontes;	/* ext_image_capture_source_v1 */
	struct wl_list cap_sessoes;	/* ext_image_copy_capture_session_v1 */
	struct wl_list cap_cursores;	/* ext_image_copy_capture_cursor_session_v1 */
	uint32_t cap_cursor_ger;	/* muda quando a imagem do cursor muda */
};

/* A imagem do cursor de agora (a seta da moldura ou a do programa). */
struct imagem_cursor {
	struct sup *sup;		/* a do programa (NULL: a seta) */
	GLuint tex;
	int tw, th;			/* a textura, em pixels */
	float w, h;			/* o tamanho lógico */
	float hx, hy;			/* a ponta, em lógicos */
	bool bgra;
};

/* main.c */
uint32_t moldura_agora_ms(void);
void moldura_sair(struct moldura *m);

/* protocolo.c */
bool protocolo_iniciar(struct moldura *m);
struct sup *sup_de(struct wl_resource *r);
/* O quadro de uma tela saiu: os retornos de quadro (wl_surface.frame) das
 * superfícies que têm nela a tela principal. */
void sup_quadros_feitos(struct moldura *m, int tela, uint32_t ms);
void janela_configurar(struct janela *j);
void janela_remover(struct janela *j);
struct janela *janela_nova(struct moldura *m);
void popup_fechar_todos(struct moldura *m);
void xsup_origem(struct xsup *x, int *ox, int *oy);
bool popup_e_da_cadeia(struct moldura *m, struct sup *s);
/* O menu de baixo da cadeia (o que tem a janela ou a camada por pai). */
struct popup *popup_raiz(struct popup *p);
/* A superfície de cima de uma subsuperfície (ela mesma, se não for). */
struct sup *sup_raiz(struct sup *s);
/* A superfície é opaca inteira (sem alfa, ou a região opaca a cobre)? */
bool sup_opaca_inteira(const struct sup *s);
/* O menu teve o pai trocado para uma camada: o lugar de novo. */
void popup_novo_pai(struct popup *p);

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
/* O ponteiro de novo sobre o que está debaixo dele (algo apareceu ou
 * sumiu). */
void assento_ponteiro_revisar(struct moldura *m);
/* O bloqueio começou: cancela o arrasto e tira o ponteiro e o teclado de
 * todos. */
void assento_bloquear(struct moldura *m);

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
/* A janela de cima da tela "t" está em tela cheia? */
bool janelas_cheia_na_tela(struct moldura *m, int t);
/* A área útil da tela "t" mudou: as maximizadas acompanham. */
void janelas_area_mudou(struct moldura *m, int t);
/* Uma tela sai (telas.c): as janelas dela, soltas e com o lugar guardado;
 * as das outras andam dx[tela] (o arranjo novo); e as soltas, na tela "t"
 * (do arranjo novo), no mesmo lugar proporcional. */
int janelas_soltar_da_tela(struct moldura *m, int t, struct janela_lugar *l, int max);
void janelas_deslocar(struct moldura *m, int sai, const int *dx);
void janelas_por_na_tela(struct moldura *m, int t, const struct janela_lugar *l, int n);
/* O bloqueio: cancela mover, redimensionar e o menu; e a volta. */
void janelas_bloquear(struct moldura *m);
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
/* A forma do cursor da moldura onde está o ponteiro (os valores do
 * wp_cursor_shape_device_v1): as setas de redimensionar nas bordas, a mão
 * nos itens do painel, senão default. */
int janelas_forma(struct moldura *m);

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
struct dmabuf;
bool dmabuf_iniciar(struct moldura *m);
bool dmabuf_textura(struct sup *s, struct wl_resource *buf);
/* O dmabuf de um wl_buffer (NULL: wl_shm, ou nenhum). */
struct dmabuf *dmabuf_de(struct wl_resource *buf);
void dmabuf_dados(const struct dmabuf *b, uint32_t *formato, uint64_t *mod, int *w, int *h);
/* O framebuffer do KMS do buffer na placa "placa" (gbm_bo_import e
 * drmModeAddFB2), criado na primeira vez e guardado no buffer; 0 se não
 * deu (e não tenta de novo). */
uint32_t dmabuf_fb(struct moldura *m, struct dmabuf *b, int placa);
/* A tela cheia direto segura o buffer enquanto ele está na tela ou no ar
 * (uma referência por troca): o release espera, e o buffer (com o
 * framebuffer) fica mesmo se o programa destruir o wl_buffer. */
void dmabuf_segurar(struct dmabuf *b);
void dmabuf_largar(struct dmabuf *b);
/* O buffer deixou de ser o da superfície: o release agora, ou quando ele
 * sair da tela; e o que voltou a ser o dela (não sai mais). */
void dmabuf_devolver(struct wl_resource *buf);
void dmabuf_em_uso(struct wl_resource *buf);
/* O feedback das superfícies (a tranche de scanout entrou ou saiu): manda
 * de novo o das que mudaram. */
void dmabuf_feedback_revisar(struct moldura *m);

/* telas.c */
float telas_arredondar(float e);
float telas_escala_auto(int pw);
void telas_montar(struct moldura *m, int n, const saida_tela *s, float escala_opcao);
bool telas_iniciar(struct moldura *m);
/* Uma tela de mentira (sem tela): LxA[@ESCALA][:HZ]. */
bool telas_virtual(const char *x, int *w, int *h, float *e, float *hz);
int telas_em(const struct moldura *m, double x, double y);
int telas_da_janela(const struct moldura *m, const struct janela *j);
/* A área de um monitor; "util" tira o painel (na principal) e as zonas
 * exclusivas das camadas. */
void telas_area(const struct moldura *m, int t, bool util, int *x, int *y, int *w, int *h);
void telas_prender(const struct moldura *m, double *x, double *y);
void telas_sup(struct moldura *m, struct sup *s, int t);
void telas_janela(struct moldura *m, struct janela *j);
void telas_sup_morreu(struct sup *s);
int telas_painel_w(const struct moldura *m);
int telas_listar(const struct moldura *m, char *buf, size_t n);
/* O --estado: saidas=NOME[@PLACA]:CAMINHO:HZ:QUADROS,... */
int telas_estado(const struct moldura *m, char *buf, size_t n);
/* A troca de página da tela "i" falhou (a placa): ela sai da moldura como
 * se o monitor fosse desligado, no próximo passo do laço. */
void telas_falhou(struct moldura *m, int i);
/* O monitor da tela "i" saiu (false: a última tela fica). */
bool telas_tirar(struct moldura *m, int i);
/* Relê os conectores de todas as placas: as telas novas entram, as que
 * saíram saem; quantas mudaram. */
int telas_reler(struct moldura *m);
/* Sem tela (os testes): uma tela de mentira a mais (LxA[@E][:HZ]) ou a
 * menos (pelo nome). */
bool telas_mais(struct moldura *m, const char *spec);
bool telas_menos(struct moldura *m, const char *nome);
/* Ouve o aviso de conector mudado (o devd, o uevent do kernel). */
void telas_escutar(struct moldura *m);

/* desenho.c */
/* Os pedaços do desenho que a Ruptura também usa. */
GLuint desenho_programa(const char *fs);
void desenho_usar(struct moldura *m, GLuint p);
void desenho_quad(struct moldura *m, float x, float y, float w, float h, float u0, float v0,
    float u1, float v1);
void desenho_textura(struct moldura *m, GLuint tex, float x, float y, float w, float h,
    float u0, float v0, float u1, float v1, bool bgra);
/* O conteúdo de uma janela; com raio > 0, recortado nos cantos de baixo. */
void desenho_conteudo(struct moldura *m, struct sup *s, float x, float y, float intensidade,
    float rx, float ry, float rw, float rh, float raio);
void desenho_alvo(GLuint *fb, GLuint *tex, int w, int h);
void desenho_vista_textura(int w, int h);
void desenho_renderizar(struct moldura *m, motor *mot, const motor_cena *c, GLuint tex);
motor *desenho_criar_motor(struct moldura *m, int w, int h, bool mascara);
int desenho_px(const struct moldura *m, int logico);
void desenho_caber(motor_fonte *f, const char *texto, float tam, float largura, char *saida,
    size_t n);
/* As camadas de um nível numa tela, e os menus (os das overlays, ou os
 * outros). */
void desenho_camadas(struct moldura *m, const struct tela *t, enum nivel n);
void desenho_menus(struct moldura *m, bool cima);
bool desenho_iniciar(struct moldura *m);
/* Os alvos do desenho de uma tela (o quadro e o histórico): uma tela nova,
 * uma que sai. */
void desenho_tela_nova(struct moldura *m, struct tela *t);
void desenho_tela_saiu(struct moldura *m, struct tela *t);
/* O arranjo mudou (o espaço lógico ou a maior escala): as peças do motor
 * (as barras, o painel, o menu) de novo, no tamanho novo. */
void desenho_pecas_refazer(struct moldura *m);
/* As telas que querem quadro e já podem (o relógio sem tela, o ocioso com
 * a tela). */
void desenho_quadro(struct moldura *m);
/* A troca de página da tela "i" terminou (main.c). */
void desenho_virou(struct moldura *m, int i);
/* Alguma tela tem a troca no ar? */
bool desenho_esperando(const struct moldura *m);
void desenho_enviar(struct sup *s, struct wl_resource *buf);
void desenho_agendar(struct moldura *m);
void desenho_mudou(struct moldura *m);
void desenho_tela_mudou(struct moldura *m);
/* O cursor que o quadro desenha agora (falso: nenhum). */
bool desenho_cursor_imagem(struct moldura *m, struct imagem_cursor *ic);
/* O cursor seria pintado no quadro da tela "tela" (não está no plano)? */
bool desenho_cursor_pintado_em(struct moldura *m, int tela);
/* As capturas: a janela só (sem a moldura, com a tinta dela) ou a imagem
 * do cursor, num alvo fora da tela de w x h pixels. */
void desenho_captura_janela(struct moldura *m, struct janela *j, GLuint fb, int w, int h,
    bool com_cursor);
void desenho_captura_cursor(struct moldura *m, GLuint fb, int w, int h);
/* A tela "tela" do quadro assentado, com o cursor por cima, num alvo do
 * tamanho dela (a captura com paint_cursors, com o cursor no plano). */
void desenho_captura_tela(struct moldura *m, int tela, GLuint fb);

/* apresentacao.c */
bool apresentacao_iniciar(struct moldura *m);
void apresentacao_sup_nova(struct sup *s);
void apresentacao_commit(struct sup *s);
void apresentacao_sup_morreu(struct sup *s);
/* O desenho: a superfície foi desenhada em (x, y) na tela m->tela_desenho. */
void apresentacao_visto(struct moldura *m, struct sup *s, float x, float y);
/* O quadro de uma tela foi desenhado: os pedidos das superfícies vistas
 * nele (as que têm nela a tela principal) esperam a troca dela. */
void apresentacao_juntar(struct moldura *m, int tela);
/* r: o que motor_saida_trocar_tela devolveu (0 também sem tela: já na
 * tela). */
void apresentacao_quadro(struct moldura *m, int tela, int r);
/* A troca de página de uma tela terminou (o horário em
 * m->tela.telas[tela].virou_*). */
void apresentacao_virou(struct moldura *m, int tela);
/* Uma tela saiu: os pedidos dela não vão chegar. */
void apresentacao_tela_saiu(struct moldura *m, int tela);
/* Os quadros esperando a troca não vão chegar (a troca de terminal). */
void apresentacao_descartar_voo(struct moldura *m);

/* ocioso.c */
bool ocioso_iniciar(struct moldura *m);
int64_t ocioso_agora(void);
/* Uma tecla, o mouse, um toque: acende a tela e manda os resumed. */
void ocioso_atividade(struct moldura *m);
/* Os testes: como se a última atividade tivesse sido há "s" segundos. */
void ocioso_simular(struct moldura *m, int s);
/* Confere se algum inibidor está numa superfície visível (a cada quadro). */
void ocioso_revisar(struct moldura *m);
void ocioso_sup_morreu(struct moldura *m, struct sup *s);
/* A troca de terminal: ao sair, acende (o console precisa da tela). */
void ocioso_vt(struct moldura *m, bool voltou);
/* Um quadro foi para a tela: com a tela bloqueada, os monitores só ligam
 * depois dele (nada do quadro antigo aparece). */
void ocioso_quadro_feito(struct moldura *m);

/* bloqueio.c */
bool bloqueio_iniciar(struct moldura *m);
/* A superfície pode receber entrada (sem bloqueio: todas; com: só as de
 * bloqueio do programa que segura o bloqueio). */
bool bloqueio_aceita(struct moldura *m, struct sup *s);
/* O teclado com a tela bloqueada: a superfície da tela do ponteiro. */
struct sup *bloqueio_foco(struct moldura *m);
/* A superfície de bloqueio de uma tela (com buffer), ou NULL. */
struct sup *bloqueio_sup_da_tela(struct moldura *m, int t);
void bloqueio_commit(struct sup *s);
void bloqueio_sup_morreu(struct sup *s);
/* O quadro bloqueado de uma tela foi feito (r: como em
 * apresentacao_quadro) ou chegou à tela (a troca de página); o locked sai
 * quando todas as telas já trocaram um. */
void bloqueio_quadro(struct moldura *m, int tela, int r);
void bloqueio_virou(struct moldura *m, int tela);
/* Uma tela saiu (a superfície de bloqueio dela é descartada); uma entrou
 * ou saiu (o locked pode sair). */
void bloqueio_tela_saiu(struct moldura *m, int tela);
void bloqueio_telas_mudaram(struct moldura *m);
/* A troca de terminal: nada da sessão fica na tela. */
void bloqueio_vt(struct moldura *m);
/* A recuperação pelo controle (destravar): solta sem o programa. */
void bloqueio_destravar(struct moldura *m);
/* "cliente", "sem-programa" ou "nenhum". */
const char *bloqueio_estado(const struct moldura *m);

/* camadas.c */
bool camadas_iniciar(struct moldura *m);
void camadas_commit(struct sup *s);
void camadas_sup_morreu(struct sup *s);
/* A camada de uma superfície (pelas subsuperfícies e pelos menus), ou NULL. */
struct camada *camada_de(struct moldura *m, struct sup *s);
bool camada_visivel(const struct camada *c);
/* A área útil de uma tela: menos o painel da moldura e as zonas
 * exclusivas. */
void camadas_area(const struct moldura *m, int t, int *x, int *y, int *w, int *h);
/* A superfície que segura o teclado (exclusive em top ou overlay), ou NULL. */
struct camada *camadas_exclusiva(struct moldura *m);
/* Um clique: a on_demand clicada ganha o teclado; um clique noutra coisa
 * tira. */
void camadas_clique(struct moldura *m, struct sup *s);
/* O teclado pode ir para esta superfície (a camada dela deixa)? */
bool camadas_teclado_aceita(struct moldura *m, struct sup *s);
/* O lugar e o tamanho de cada camada da tela "t", e a área útil. */
void camadas_arranjar(struct moldura *m, int t);
/* Um menu: -1 não aparece (a camada dele não aparece), 1 é de uma overlay
 * (vai por cima dela), 0 os outros. */
int camadas_popup(struct popup *p);
/* O wl_surface.enter das camadas e dos menus delas (a cada quadro). */
void camadas_telas(struct moldura *m);
/* Uma tela entrou (a área útil dela) ou saiu (as camadas dela recebem
 * closed; as das outras descem um índice). */
void camadas_tela_nova(struct moldura *m, int t);
void camadas_tela_saiu(struct moldura *m, int t);
/* Quantas superfícies de camada estão mapeadas (o --estado). */
int camadas_contar(const struct moldura *m);

/* captura.c */
bool captura_iniciar(struct moldura *m);
/* Um quadro da tela "tela" desenhado: as cópias que esperavam por ele
 * (chamada depois do cursor, antes da troca de página). */
void captura_quadro(struct moldura *m, int tela);
/* Um commit numa superfície (a da janela, uma subsuperfície, o cursor). */
void captura_commit(struct sup *s);
/* A janela apareceu, mudou o título ou o app_id, ou sumiu. */
void captura_janela_mapeou(struct moldura *m, struct janela *j);
void captura_janela_mudou(struct janela *j);
void captura_janela_saiu(struct moldura *m, struct janela *j);
/* Uma tela saiu: as capturas dela param (stopped). */
void captura_tela_saiu(struct moldura *m, int tela);
/* Quantas sessões de captura estão abertas (o --estado). */
int captura_contar(const struct moldura *m);
/* Alguém da captura depende do ponteiro (a sessão do cursor, uma cópia com
 * paint_cursors)? Com o cursor no plano, o movimento pede quadro. */
bool captura_segue_ponteiro(struct moldura *m);
/* Alguma captura quer o quadro composto da tela "tela" (dela, de uma
 * janela nela ou do cursor nela)? (A tela cheia direto não vai.) */
bool captura_quer_quadro(struct moldura *m, int tela);

/* permissoes.c */
void permissoes_iniciar(struct moldura *m);
/* O cliente roda na caixa (numa jail): sem os protocolos sensíveis. */
bool cliente_na_caixa(struct wl_client *c);
bool permissoes_sensivel(const struct wl_interface *i);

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
void cursor_quadro_enviado(struct moldura *m, int tela, bool na_tela);
void cursor_quadro_saiu(struct moldura *m, int tela);
/* A volta do terminal, ou a tela que acende: o modeset pode ter apagado
 * o plano (a imagem e a posição vão de novo depois do primeiro quadro). */
void cursor_religar(struct moldura *m);
/* A tela apaga por ociosidade: o plano some de todas as telas. */
void cursor_apagar(struct moldura *m);
void cursor_fechar(struct moldura *m);
/* Uma tela sai: os buffers do plano dela. */
void cursor_tela_saiu(struct moldura *m, int i);
const char *cursor_modo_nome(const struct moldura *m);

/* xcursor.c: os temas de cursores (o leitor de XCursor em xcursor-contas.h) */
/* O tema (tema_cursor, XCURSOR_THEME ou "default") e a cadeia dos que
 * ele herda; false se nenhum tema existe (a seta da moldura). */
bool xcursor_iniciar(struct moldura *m);
/* As imagens do nome no tema, do tamanho nominal mais perto de "pedido"
 * pixels (lidas uma vez e guardadas); NULL se o tema não tem o nome. */
const struct xcursor_img *xcursor_achar(struct moldura *m, const char *nome, int pedido);
/* O tamanho (tamanho_cursor, XCURSOR_SIZE ou 24) e o nome do tema. */
int xcursor_tamanho(const struct moldura *m);
const char *xcursor_tema(const struct moldura *m);
void xcursor_fechar(struct moldura *m);

/* formas.c: o wp_cursor_shape_manager_v1 e qual imagem o cursor mostra */
enum cursor_img {
	CI_NENHUMA,	/* escondido (o programa pediu o cursor nulo) */
	CI_SETA,	/* a seta da moldura */
	CI_CLIENTE,	/* a superfície de cursor do programa */
	CI_TEMA,	/* um cursor do tema (m->ct, o quadro m->ct_quadro) */
};
bool formas_iniciar(struct moldura *m);
/* Qual imagem vale agora (e, se é do tema, m->ct e o quadro certos; a
 * animação liga ou para). */
enum cursor_img formas_revisar(struct moldura *m);
/* O quadro do tema à mostra (NULL: não é do tema). */
const struct xcursor_quadro *formas_quadro(const struct moldura *m);
/* Para o --estado: o nome no tema, superficie, seta ou nenhum. */
const char *formas_estado(struct moldura *m);
/* Um enter do ponteiro foi para o cliente c (o serial do set_shape). */
void formas_enter(struct moldura *m, struct wl_client *c, uint32_t serial);
void formas_fechar(struct moldura *m);

/* controle.c */
bool controle_iniciar(struct moldura *m);
void controle_foto_pronta(struct moldura *m);
void controle_fechar(struct moldura *m);
int controle_cliente(int argc, char **argv);
void lancar(struct moldura *m, const char *comando);
void moldura_config(struct moldura *m);

/* direto.c: a tela cheia direto na placa */
void direto_iniciar(struct moldura *m);
/* A decisão da tela agora (guardada nela: dir_motivo...); a superfície da
 * janela de cima em "sup". */
enum direto_motivo direto_avaliar(struct moldura *m, struct tela *t, struct sup **sup);
/* A troca direta: 1 no ar; 0 compor neste mesmo ciclo (a placa recusou o
 * buffer: o par vai para os recusados); -1 um erro de passagem (EBUSY, sem
 * o "master"): o quadro se perde, como hoje. */
int direto_trocar(struct moldura *m, struct tela *t, struct sup *s);
/* Um quadro composto foi para a tela (r: o de motor_saida_trocar_tela). */
void direto_composta(struct moldura *m, struct tela *t, int r);
/* A troca da tela terminou: o buffer do cliente que saiu dela volta. */
void direto_virou(struct moldura *m, struct tela *t);
/* A tela saiu, ou a moldura fecha (antes de fechar as placas). */
void direto_tela_saiu(struct moldura *m, struct tela *t);
void direto_fechar(struct moldura *m);
/* A tela em que a superfície tem a tranche de scanout no feedback (-1:
 * nenhuma) e a chave do que ela mostra (muda com a tela, o plano e os
 * recusados). */
int direto_scanout_da_sup(struct moldura *m, const struct sup *s, uint32_t *chave);
/* Quantas telas vão direto agora (o --estado). */
int direto_contar(const struct moldura *m);
/* O pedaço do --telas: direto:sim(ID) ou direto:nao(MOTIVO), as trocas. */
int direto_listar(const struct moldura *m, const struct tela *t, char *buf, size_t n);

/* dano.c: o que mudou em cada tela (redesenhar só aquilo) */
void dano_iniciar(struct moldura *m);
/* Um retângulo lógico (global) mudou: vai para as telas que ele toca. */
void dano_somar_logico(struct moldura *m, double x, double y, double w, double h);
/* Todas as telas inteiras; uma tela inteira. */
void dano_tudo_telas(struct moldura *m);
void dano_tela_tudo(struct moldura *m, int i);
/* Na tela "t" só (o retrato da cena de cada tela, desenho.c). */
void dano_tela_somar(struct tela *t, double x, double y, double w, double h);
/* Uma tela nova, ou que mudou de tamanho: sem o histórico do dano. */
void dano_tela_zerar(struct tela *t);
/* O commit de uma superfície: o dano pendente (o damage e o
 * damage_buffer, na escala, na transformação e no viewporter de agora)
 * vai para o conteúdo dela; "inteira": um buffer novo de outro tamanho,
 * outra escala, transformação ou viewporter. */
void dano_sup_commit(struct sup *s, bool inteira);
/* A superfície está desenhada em (x, y) (lógico, global): o dano do
 * conteúdo dela vai para as telas. */
void dano_sup_na_tela(struct moldura *m, struct sup *s, float x, float y);
/* O dano do conteúdo que não foi para tela nenhuma (a Ruptura, que
 * redesenha tudo). */
void dano_sup_esquecer(struct moldura *m);
/* O "dano" do controle: por tela, os retângulos do último quadro. */
int dano_listar(const struct moldura *m, char *buf, size_t n);

/* ruptura.c */
bool ruptura_iniciar(struct moldura *m);
/* Redesenha as peças que mudaram (antes dos passos das telas). */
void ruptura_pecas(struct moldura *m);
void ruptura_cena(struct moldura *m, const struct tela *t);
/* Está animando (outro quadro logo)? */
bool ruptura_animando(struct moldura *m);
/* A área das janelas numa tela: tira a barra, a doca e os widgets. */
void ruptura_area(const struct moldura *m, int t, int *x, int *y, int *w, int *h);
/* O ponto é da barra, da doca, dos widgets, do Início ou de um menu? */
bool ruptura_em(struct moldura *m, double x, double y);
/* O Início ou um menu da barra está aberto (e o ponto está nele)? */
bool ruptura_paineis_abertos(struct moldura *m);
void ruptura_fechar_menus(struct moldura *m);
bool ruptura_paineis_em(struct moldura *m, double x, double y);
bool ruptura_clique(struct moldura *m, uint32_t botao, bool apertou);
/* Um clique na barra de título de uma janela (os botões à esquerda). */
bool ruptura_clique_titulo(struct moldura *m, struct janela *j, uint32_t botao);
bool ruptura_tecla(struct moldura *m, xkb_keysym_t sym, const char *utf8);
/* Onde as abas começam na barra de título e quanto sobra para elas. */
int ruptura_abas_x0(const struct moldura *m);
bool ruptura_tela_cheia(struct moldura *m, int t);
/* As telas mudaram: a barra e o papel no tamanho da principal. */
void ruptura_telas_mudaram(struct moldura *m);
int ruptura_estado(struct moldura *m, char *buf, size_t n);
/* As formas do cursor: sobre as peças dela (a mão no que se clica) e nos
 * botões da barra de título. */
int ruptura_forma(struct moldura *m);
bool ruptura_no_botao(struct moldura *m, const struct janela *j);

#endif
