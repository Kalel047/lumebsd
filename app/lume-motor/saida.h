/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * As saídas do lume-motor: as telas (DRM/KMS, de uma placa ou de várias)
 * ou nenhuma (para PNG e para os testes).
 *
 * Cada monitor é uma saída sua: o seu buffer do tamanho do modo dele, a
 * sua troca de página e o seu ritmo. Um contexto EGL só, na placa
 * principal (a que desenha); cada tela diz onde o quadro dela é desenhado
 * (motor_saida_alvo) e quando vai para a tela (motor_saida_trocar_tela):
 *
 *   - na placa principal: uma superfície GBM e uma EGLSurface por tela (o
 *     mesmo EGLContext, trocando com eglMakeCurrent);
 *   - noutra placa, importando (PRIME): os buffers na placa da tela,
 *     exportados como dmabuf e importados na principal como EGLImage; o
 *     quadro é desenhado num framebuffer da principal e copiado pela GPU
 *     para o buffer importado antes da troca;
 *   - noutra placa, copiando: buffers burros na placa da tela; o quadro
 *     sai da principal por glReadPixels;
 *   - sem tela: um framebuffer comum por tela, sem DRM.
 *
 * As contas que não precisam de placa estão em saida-contas.h.
 */
#ifndef LUME_SAIDA_H
#define LUME_SAIDA_H

#include <stdbool.h>
#include <stdint.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>
#include <xf86drmMode.h>

#include "saida-contas.h"

struct gbm_device;
struct gbm_surface;
struct gbm_bo;

#define SAIDA_MAX_TELAS		8
#define SAIDA_MAX_PLACAS	8

/* Uma placa de vídeo aberta. */
typedef struct saida_placa {
	char nome[16];			/* card0, card1... */
	int fd;
	struct gbm_device *gbm;
	bool boot;			/* a placa de boot */
	bool relogio_mono;		/* o vblank vem no relógio monotônico */
	int ligados;			/* os monitores ligados na última leitura */
	int importa;			/* o teste de importar: -1 não fez, 0 não, 1 sim */
} saida_placa;

/* Um buffer da tela que não é da placa principal (importar e copiar). */
typedef struct saida_buf {
	struct gbm_bo *bo;		/* importar: o buffer na placa da tela */
	void *img;			/* importar: o EGLImage na principal */
	GLuint rb, fb;			/* importar: o alvo da cópia na principal */
	uint32_t alca, passo;		/* copiar: o buffer burro */
	uint8_t *mapa;
	size_t tam;
	uint32_t fb_drm;		/* o framebuffer do KMS (na placa da tela) */
} saida_buf;

/* Um monitor (um conector com o seu CRTC) e a saída dele. */
typedef struct saida_tela {
	uint32_t id;			/* o mesmo enquanto a tela existir */
	char nome[32];			/* eDP-1, HDMI-A-1, DP-2, Virtual-1... */
	char modelo[64];		/* do EDID, se houver */
	int placa;			/* em s->placas (-1: sem tela) */
	uint32_t conector, crtc;
	drmModeModeInfo modo;
	drmModeCrtc *antes;
	int x, w, h;			/* x: o lugar no arranjo (pixels) */
	int mm_w, mm_h;			/* o tamanho de verdade (0: não sabe) */
	float hz;
	bool interna;			/* a tela do notebook (eDP, LVDS, DSI) */
	enum saida_caminho caminho;
	/* própria: a superfície GBM e a EGLSurface dela */
	struct gbm_surface *superficie;
	EGLSurface surf;
	struct gbm_bo *bo_anterior, *bo_proximo;
	/* própria: um framebuffer de fora (motor_saida_trocar_fb, o buffer de
	 * um programa) na troca no ar, ou na tela */
	bool fora_no_ar, fora_na_tela;
	/* sem tela, importar e copiar: o alvo do desenho, na principal */
	GLuint fb, rb;
	saida_buf buf[2];
	uint8_t *copia;			/* copiar: o quadro lido (RGBA) */
	/* importar e copiar: o que falta em cada buffer (o dano desde que ele
	 * foi escrito; os dois alternam, então cada um tem idade 2) */
	struct saida_caixa falta[2];
	int buf_tela;			/* o buffer na tela (-1: nenhum) */
	int buf_prox;			/* o que vai na próxima troca */
	/* a troca de página */
	bool modo_ligado;
	bool pendente;			/* trocou e o evento ainda não veio */
	uint16_t geracao;		/* muda quando uma troca no ar é esquecida
					 * (motor_saida_religar): o evento dela,
					 * se ainda vier, não conta */
	int viradas;
	/* O último quadro mostrado: o vblank da troca (a sequência, os
	 * segundos e os microssegundos que o DRM manda). */
	unsigned int virou_seq, virou_seg, virou_us;
	int erro;			/* o errno da última troca que falhou */
} saida_tela;

typedef struct saida {
	int w, h;			/* o arranjo inteiro (lado a lado) */
	float hz;			/* o da primeira tela */
	/* EGL, na placa principal (ou sem tela) */
	EGLDisplay dpy;
	EGLConfig cfg;
	EGLContext ctx;
	bool sem_superficie;		/* EGL_KHR_surfaceless_context */
	int atual;			/* a tela da EGLSurface corrente (-1) */
	/* sem EGL_KHR_surfaceless_context: uma superfície pequena para o
	 * contexto ficar corrente quando nenhuma tela própria está */
	struct gbm_surface *reserva_sup;
	EGLSurface reserva;
	/* o alvo da primeira tela sem tela (o demonstrador e o PNG) */
	GLuint fb, rb;
	/* DRM/KMS */
	int fd;				/* a placa principal */
	struct gbm_device *gbm;
	saida_placa placas[SAIDA_MAX_PLACAS];
	int nplacas;
	int principal;			/* em placas (-1: sem tela) */
	/* os monitores, na ordem do arranjo */
	saida_tela telas[SAIDA_MAX_TELAS];
	int ntelas;
	uint32_t proximo_id;
	/* as extensões que importar precisa */
	bool importa;
	/* a idade do buffer (EGL_EXT_buffer_age ou EGL_KHR_partial_update) e a
	 * troca com dano (eglSwapBuffersWithDamageKHR ou EXT; NULL: sem) */
	bool tem_idade;
	void *troca_dano;
} saida;

/* Sem tela: uma tela de w x h (o demonstrador, o PNG). */
bool motor_saida_sem_tela(saida *s, int w, int h);
/* Sem tela, várias: cada modelo diz o nome, w, h e hz (o resto não vale). */
bool motor_saida_sem_tela_varias(saida *s, int n, const saida_tela *modelos);
bool motor_saida_png(saida *s, const char *arquivo);
/* Uma imagem w x h RGBA de baixo para cima (como o glReadPixels) em PNG. */
bool motor_png_gravar(const char *arquivo, int w, int h, const void *px);

bool motor_saida_drm(saida *s, const char *dispositivo);
/* O mesmo, com o dispositivo já aberto (por quem tem a permissão: o
 * serviço "assento" do vigia). */
bool motor_saida_drm_fd(saida *s, int fd);
/* Até "max" monitores ligados numa placa (a tela do notebook primeiro; a
 * ordem, se "ordem" não for NULL: nomes separados por espaço ou vírgula,
 * os que não estão nela depois). */
bool motor_saida_drm_varias(saida *s, int fd, int max, const char *ordem);
/* Várias placas, já abertas: "principal" desenha (o índice em fds; veja
 * saida_placa_principal); os monitores de todas, até "max". "nomes": os
 * nomes das placas (card0...). */
bool motor_saida_drm_placas(saida *s, const int *fds, const char *const *nomes, int n,
    int principal, int max, const char *ordem);
/* Quantos monitores estão ligados numa placa (sem abrir nada). */
int motor_saida_ligados(int fd);
/* A placa de boot (Linux: boot_vga no sysfs; FreeBSD: a do sysctl
 * hw.pci.default_vgapci_unit, pelo PCI). */
bool motor_saida_placa_boot(int fd, const char *nome);

/* Faz da tela "i" o alvo e devolve o framebuffer do GL onde desenhar o
 * quadro dela (0: a EGLSurface da tela, já corrente). O quadro tem o
 * tamanho da tela (telas[i].w x h), de baixo para cima como sempre no GL. */
GLuint motor_saida_alvo(saida *s, int i);
/* Lê o quadro desenhado da tela "i" (antes da troca), w x h RGBA. */
bool motor_saida_ler(saida *s, int i, void *px);
/* Manda o quadro da tela "i" (desenhado no alvo dela) sem esperar o vblank.
 * Devolve 1 se a troca ficou pendente (o evento chega pelo fd da placa
 * dela: motor_saida_eventos_placa), 0 se o quadro já está na tela (o
 * primeiro, que liga o modo; e sempre sem tela) e -1 num erro
 * (motor_saida_erro; o errno em telas[i].erro). */
int motor_saida_trocar_tela(saida *s, int i);
/* A idade do buffer onde o próximo quadro da tela "i" é desenhado (depois
 * de motor_saida_alvo, antes de desenhar): n, o conteúdo dele é o de n
 * quadros atrás; 0, indefinido (redesenhar tudo); -1, a placa não diz
 * (sem EGL_EXT_buffer_age: tudo também). Sem tela, importar e copiar: 1
 * (o alvo é um framebuffer comum, que guarda o quadro anterior). */
int motor_saida_idade(saida *s, int i);
/* O mesmo que motor_saida_trocar_tela, dizendo o que mudou desde o quadro
 * anterior: "n" retângulos (x, y, w, h em pixels da tela, de cima para
 * baixo, como as janelas). A troca passa o dano ao EGL (se a placa
 * aceita); importar e copiar só levam a parte que falta em cada buffer.
 * Sem retângulos (NULL ou n <= 0): a tela inteira, como
 * motor_saida_trocar_tela. */
int motor_saida_trocar_tela_dano(saida *s, int i, const int *ret, int n);
/* A tela cheia direto (o buffer de um programa na tela, sem desenhar):
 * troca a tela "i" para o framebuffer "fb" do KMS, criado na placa dela.
 * Só no caminho da placa que desenha (SAIDA_PROPRIA), com o modo ligado e
 * sem troca no ar (motor_saida_pode_trocar_fb). A superfície GBM da tela
 * não é usada neste quadro (nada de eglSwapBuffers): o buffer dela que
 * estava na tela fica guardado até esta troca terminar e sai no evento,
 * como o de um quadro desenhado. Devolve 1 (a troca ficou pendente: o
 * evento chega por motor_saida_eventos_placa) ou -1 num erro (o errno em
 * telas[i].erro: EBUSY, EACCES... passam; EINVAL é a placa recusando o
 * buffer). */
int motor_saida_trocar_fb(saida *s, int i, uint32_t fb);
bool motor_saida_pode_trocar_fb(const saida *s, int i);
/* Lê os eventos de uma placa: devolve as telas (bits pelo índice) cuja
 * troca terminou; virou_seq, virou_seg e virou_us de cada uma dizem quando
 * o quadro chegou à tela. */
uint32_t motor_saida_eventos_placa(saida *s, int placa);
/* Mostra o quadro de todas as telas e espera o vblank (o demonstrador:
 * desenha no alvo da tela 0 e chama esta). */
bool motor_saida_mostrar(saida *s);
/* Liga o modo de novo no próximo quadro de cada tela (a volta de outro
 * terminal, a tela que acende). Uma troca que ainda estava no ar é
 * esquecida: o evento dela, se vier depois, não conta. */
void motor_saida_religar(saida *s);

/* Os monitores ligados agora em todas as placas (para o hotplug): até max,
 * em "lidos" (o nome, a placa, o conector, o modo, o modelo). */
int motor_saida_conectores(saida *s, saida_tela *lidos, int max);
/* Uma tela nova (de motor_saida_conectores, ou um modelo sem tela: o
 * nome, w, h e hz) no fim do arranjo; devolve o índice ou -1. */
int motor_saida_por(saida *s, const saida_tela *modelo);
/* Tira a tela "i" (o monitor saiu, ou a placa falhou): desliga o CRTC
 * (o que espera uma troca dela no ar terminar), solta os buffers; as
 * telas seguintes descem um índice. Não lê os eventos da placa: os das
 * outras telas continuam para quem os espera (o evento da que saiu, se
 * vier, não conta). */
void motor_saida_tirar(saida *s, int i);
/* O índice da tela de um id (-1). */
int motor_saida_indice(const saida *s, uint32_t id);

void motor_saida_fechar(saida *s);
double motor_saida_agora_ms(void);
const char *motor_saida_erro(void);

#endif
