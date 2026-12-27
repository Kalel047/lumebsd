/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Quem pode usar os protocolos sensíveis da moldura.
 *
 * Os programas da caixa (os apps que o lume-caixa abre, cada um numa jail
 * do FreeBSD) não veem os globais que mostram ou seguram a sessão inteira:
 * a captura de tela (ext_image_copy_capture_manager_v1 e as duas fábricas
 * de fonte), a lista das janelas de todos (ext_foreign_toplevel_list_v1),
 * a tela de bloqueio (ext_session_lock_manager_v1), as camadas por cima de
 * tudo (zwlr_layer_shell_v1) e o aviso de que a pessoa está parada
 * (ext_idle_notifier_v1). Os outros globais continuam. O filtro vale para
 * o registro (o global nem aparece) e para o bind (a libwayland recusa um
 * global escondido, mesmo pelo número).
 *
 * Quem está na caixa: pelas credenciais do socket (o pid do outro lado),
 * o kernel diz a jail do processo (sysctl KERN_PROC_PID, ki_jid); jid
 * diferente de 0 é jail. Se não dá para saber (o processo já saiu, o
 * socket não diz o pid), conta como da caixa: na dúvida, esconde.
 *
 * Fora do FreeBSD não há jail: ninguém é da caixa, a não ser os pids da
 * variável LUME_MOLDURA_TESTE_CAIXA (separados por vírgula). Ela existe só
 * para os testes (tests/moldura.sh) e não vale no FreeBSD.
 *
 * A resposta de cada cliente fica guardada até ele sair (o filtro é
 * chamado para cada global, a cada registro).
 *
 * O manifesto do app (APP.toml) ainda não tem uma permissão para estes
 * protocolos: por enquanto a caixa nunca os vê.
 */
#include <sys/types.h>
#if defined(__FreeBSD__)
#include <sys/param.h>
#include <sys/socket.h>
#include <sys/sysctl.h>
#include <sys/ucred.h>
#include <sys/un.h>
#include <sys/user.h>
#endif

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "moldura.h"
#include "ext-foreign-toplevel-list-v1-protocol.h"
#include "ext-idle-notify-v1-protocol.h"
#include "ext-image-capture-source-v1-protocol.h"
#include "ext-image-copy-capture-v1-protocol.h"
#include "ext-session-lock-v1-protocol.h"
#include "wlr-layer-shell-unstable-v1-protocol.h"

/* O que já se sabe de um cliente. */
struct visto {
	struct wl_client *c;
	bool caixa;
	struct wl_listener saiu;
	struct wl_list link;
};

static struct wl_list vistos;

static const struct wl_interface *const SENSIVEIS[] = {
	&ext_image_copy_capture_manager_v1_interface,
	&ext_output_image_capture_source_manager_v1_interface,
	&ext_foreign_toplevel_image_capture_source_manager_v1_interface,
	&ext_foreign_toplevel_list_v1_interface,
	&ext_session_lock_manager_v1_interface,
	&zwlr_layer_shell_v1_interface,
	&ext_idle_notifier_v1_interface,
};

#if defined(__FreeBSD__)
/* O pid do outro lado do socket, se a libwayland não disse. */
static pid_t
pid_do_socket(struct wl_client *c)
{
	struct xucred x;
	socklen_t n = sizeof(x);
	memset(&x, 0, sizeof(x));
	if (getsockopt(wl_client_get_fd(c), SOL_LOCAL, LOCAL_PEERCRED, &x, &n) != 0 ||
	    x.cr_version != XUCRED_VERSION)
		return 0;
	return x.cr_pid;
}

/* A jail do processo: 0 fora de jail, -1 se não deu para saber. */
static int
jail_de(pid_t pid)
{
	int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PID, (int)pid };
	struct kinfo_proc kp;
	size_t n = sizeof(kp);
	memset(&kp, 0, sizeof(kp));
	if (sysctl(mib, 4, &kp, &n, NULL, 0) != 0 || n < sizeof(kp))
		return -1;
	return kp.ki_jid;
}
#else
/* Os pids da variável de teste. */
static bool
na_lista_de_teste(pid_t pid)
{
	const char *e = getenv("LUME_MOLDURA_TESTE_CAIXA");
	char t[512];
	if (e == NULL || pid <= 0)
		return false;
	snprintf(t, sizeof(t), "%s", e);
	for (char *ctx, *p = strtok_r(t, ",", &ctx); p; p = strtok_r(NULL, ",", &ctx))
		if (strtol(p, NULL, 10) == (long)pid)
			return true;
	return false;
}
#endif

/* Pergunta ao sistema (sem a lembrança). */
static bool
perguntar(struct wl_client *c)
{
	pid_t pid = 0;
	uid_t u;
	gid_t g;
	wl_client_get_credentials(c, &pid, &u, &g);
#if defined(__FreeBSD__)
	if (pid <= 0)
		pid = pid_do_socket(c);
	if (pid <= 0) {
		fprintf(stderr, "lume-moldura: um cliente sem pid no socket: tratado como da caixa\n");
		return true;
	}
	int jid = jail_de(pid);
	if (jid < 0) {
		fprintf(stderr, "lume-moldura: a jail do pid %d não se sabe: tratado como da caixa\n",
		    (int)pid);
		return true;
	}
	return jid != 0;
#else
	return na_lista_de_teste(pid);
#endif
}

static void
visto_saiu(struct wl_listener *l, void *dados)
{
	struct visto *v = wl_container_of(l, v, saiu);
	(void)dados;
	wl_list_remove(&v->saiu.link);
	wl_list_remove(&v->link);
	free(v);
}

bool
cliente_na_caixa(struct wl_client *c)
{
	struct visto *v;
	wl_list_for_each(v, &vistos, link)
		if (v->c == c)
			return v->caixa;
	bool caixa = perguntar(c);
	v = calloc(1, sizeof(*v));
	if (v == NULL)
		return caixa;
	v->c = c;
	v->caixa = caixa;
	v->saiu.notify = visto_saiu;
	wl_client_add_destroy_listener(c, &v->saiu);
	wl_list_insert(&vistos, &v->link);
	if (caixa && getenv("LUME_MOLDURA_DEPURAR"))
		fprintf(stderr, "lume-moldura: um cliente da caixa: sem os protocolos sensíveis\n");
	return caixa;
}

bool
permissoes_sensivel(const struct wl_interface *i)
{
	for (size_t k = 0; k < sizeof(SENSIVEIS) / sizeof(SENSIVEIS[0]); k++)
		if (SENSIVEIS[k] == i)
			return true;
	return false;
}

static bool
filtro(const struct wl_client *c, const struct wl_global *g, void *dados)
{
	(void)dados;
	if (!permissoes_sensivel(wl_global_get_interface(g)))
		return true;
	return !cliente_na_caixa((struct wl_client *)c);
}

void
permissoes_iniciar(struct moldura *m)
{
	wl_list_init(&vistos);
	wl_display_set_global_filter(m->d, filtro, m);
}
