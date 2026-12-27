/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * As saídas do lume-motor: a tela (DRM/KMS) ou nenhuma (para PNG).
 *
 * Com vários monitores na mesma placa, um quadro só, largo, que cada
 * monitor mostra a partir do seu x (lado a lado, alinhados no alto): um
 * CRTC por monitor, todos trocando o mesmo buffer.
 */
#ifndef LUME_SAIDA_H
#define LUME_SAIDA_H

#include <stdbool.h>
#include <stdint.h>

#include <EGL/egl.h>
#include <GLES3/gl31.h>
#include <xf86drmMode.h>

struct gbm_device;
struct gbm_surface;
struct gbm_bo;

#define SAIDA_MAX_TELAS 4

/* Um monitor (um conector com o seu CRTC). */
typedef struct saida_tela {
	char nome[32];			/* eDP-1, HDMI-A-1, DP-2... */
	char modelo[64];		/* do EDID, se houver */
	uint32_t conector, crtc;
	drmModeModeInfo modo;
	drmModeCrtc *antes;
	int x, w, h;			/* no quadro: a partir de x, w x h */
	int mm_w, mm_h;			/* o tamanho de verdade (0: não sabe) */
	float hz;
	bool interna;			/* a tela do notebook (eDP, LVDS, DSI) */
} saida_tela;

typedef struct saida {
	int w, h;
	float hz;
	/* EGL */
	EGLDisplay dpy;
	EGLConfig cfg;
	EGLContext ctx;
	EGLSurface surf;
	/* sem tela */
	GLuint fb, rb;
	/* DRM/KMS */
	int fd;
	uint32_t conector, crtc;
	drmModeModeInfo modo;
	struct gbm_device *gbm;
	struct gbm_surface *superficie;
	struct gbm_bo *bo_anterior;
	bool modo_ligado;
	/* troca sem esperar (o compositor): o quadro que vai entrar */
	struct gbm_bo *bo_proximo;
	int viradas;
	/* os monitores (telas[0] é o de cima: conector, crtc e modo) */
	saida_tela telas[SAIDA_MAX_TELAS];
	int ntelas;
	int pendentes;			/* as trocas que ainda não terminaram */
	/* O último quadro mostrado: o vblank da troca (a sequência, os
	 * segundos e os microssegundos que o DRM manda). Com vários monitores,
	 * o do último que virou (o quadro só termina quando todos viraram). */
	unsigned int virou_seq, virou_seg, virou_us;
} saida;

bool motor_saida_sem_tela(saida *s, int w, int h);
bool motor_saida_png(saida *s, const char *arquivo);
bool motor_saida_drm(saida *s, const char *dispositivo);
/* O mesmo, com o dispositivo já aberto (por quem tem a permissão: o
 * serviço "assento" do vigia). */
bool motor_saida_drm_fd(saida *s, int fd);
/* Até "max" monitores ligados na placa (a tela do notebook primeiro; a
 * ordem, se "ordem" não for NULL: nomes separados por espaço ou vírgula,
 * os que não estão nela depois). */
bool motor_saida_drm_varias(saida *s, int fd, int max, const char *ordem);
/* Mostra o quadro (na tela: espera o vblank). */
bool motor_saida_mostrar(saida *s);
/* Sem esperar o vblank (para quem tem um laço de eventos): manda o quadro
 * e volta. Devolve 1 se a troca ficou pendente (quando o fd do DRM, s->fd,
 * tiver o que ler, motor_saida_eventos devolve quantas terminaram), 0 se o
 * quadro já está na tela (o primeiro, que liga o modo) e -1 num erro
 * (motor_saida_erro). */
int motor_saida_trocar(saida *s);
/* Quando motor_saida_eventos devolve mais que 0, virou_seq, virou_seg e
 * virou_us dizem quando o quadro chegou à tela. */
int motor_saida_eventos(saida *s);
/* Liga o modo de novo no próximo quadro (a volta de outro terminal). */
void motor_saida_religar(saida *s);
void motor_saida_fechar(saida *s);
double motor_saida_agora_ms(void);
const char *motor_saida_erro(void);

#endif
