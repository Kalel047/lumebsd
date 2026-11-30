/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * As saídas do lume-motor: a tela (DRM/KMS) ou nenhuma (para PNG).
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
	drmModeCrtc *crtc_antes;
	struct gbm_device *gbm;
	struct gbm_surface *superficie;
	struct gbm_bo *bo_anterior;
	bool modo_ligado;
	/* troca sem esperar (o compositor): o quadro que vai entrar */
	struct gbm_bo *bo_proximo;
	int viradas;
} saida;

bool motor_saida_sem_tela(saida *s, int w, int h);
bool motor_saida_png(saida *s, const char *arquivo);
bool motor_saida_drm(saida *s, const char *dispositivo);
/* O mesmo, com o dispositivo já aberto (por quem tem a permissão: o
 * serviço "assento" do vigia). */
bool motor_saida_drm_fd(saida *s, int fd);
/* Mostra o quadro (na tela: espera o vblank). */
bool motor_saida_mostrar(saida *s);
/* Sem esperar o vblank (para quem tem um laço de eventos): manda o quadro
 * e volta. Devolve 1 se a troca ficou pendente (quando o fd do DRM, s->fd,
 * tiver o que ler, motor_saida_eventos devolve quantas terminaram), 0 se o
 * quadro já está na tela (o primeiro, que liga o modo) e -1 num erro
 * (motor_saida_erro). */
int motor_saida_trocar(saida *s);
int motor_saida_eventos(saida *s);
/* Liga o modo de novo no próximo quadro (a volta de outro terminal). */
void motor_saida_religar(saida *s);
void motor_saida_fechar(saida *s);
double motor_saida_agora_ms(void);
const char *motor_saida_erro(void);

#endif
