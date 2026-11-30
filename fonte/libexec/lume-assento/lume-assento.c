/*-
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * lume-assento: entrega a placa de vídeo, o teclado e o mouse à sessão
 * gráfica de quem não é root (o lume-moldura).
 *
 * É um serviço do vigia com "registro": ninguém fala com ele direto. A
 * sessão pede "vigia pedir assento"; o vigia confere a lista de acesso do
 * serviço (/etc/vigia/servicos/assento.conf: o grupo video), conecta aqui e
 * diz quem é o cliente na primeira linha ("cliente UID GID PID"). O socket
 * é do root (0600): só o vigia chega.
 *
 * Os pedidos, uma linha cada:
 *   abrir /dev/dri/cardN | /dev/input/eventN
 *	"ok" com o descritor (SCM_RIGHTS), ou "erro: ...". A placa já vem
 *	como "master" do DRM, se ninguém tiver.
 *   soltar	solta o "master" das placas (a troca de terminal)
 *   pegar	pega de volta
 *
 * Quando a sessão sai, os teclados e mouses que ela abriu são revogados
 * (EVIOCREVOKE): um programa que tenha ficado com uma cópia não lê mais.
 */

#include <sys/types.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/un.h>

#include <dev/evdev/input.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <regex.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <unistd.h>

#define	SOCKET		"/var/run/lume-assento.sock"
#define	MAX_CLIENTES	8
#define	MAX_DISP	64

/* drm.h (no driver da placa, fora da base). */
#define	DRM_IOCTL_SET_MASTER	_IO('d', 0x1e)
#define	DRM_IOCTL_DROP_MASTER	_IO('d', 0x1f)

struct disp {
	int	 fd;
	int	 drm;
	char	 caminho[64];
};

struct cliente {
	int	 fd;
	int	 conhecido;	/* já mandou a linha do vigia */
	uid_t	 uid;
	pid_t	 pid;
	struct disp disp[MAX_DISP];
	int	 ndisp;
	char	 buf[512];
	size_t	 n;
};

static struct cliente clientes[MAX_CLIENTES];
static int nclientes;

static int
mandar_fd(int c, int fd)
{
	struct msghdr msg;
	struct iovec iov;
	union {
		struct cmsghdr h;
		char espaco[CMSG_SPACE(sizeof(int))];
	} u;
	struct cmsghdr *cm;
	char ok[] = "ok\n";

	memset(&msg, 0, sizeof(msg));
	memset(&u, 0, sizeof(u));
	iov.iov_base = ok;
	iov.iov_len = sizeof(ok) - 1;
	msg.msg_iov = &iov;
	msg.msg_iovlen = 1;
	msg.msg_control = u.espaco;
	msg.msg_controllen = sizeof(u.espaco);
	cm = CMSG_FIRSTHDR(&msg);
	cm->cmsg_level = SOL_SOCKET;
	cm->cmsg_type = SCM_RIGHTS;
	cm->cmsg_len = CMSG_LEN(sizeof(int));
	memcpy(CMSG_DATA(cm), &fd, sizeof(int));
	return (sendmsg(c, &msg, MSG_NOSIGNAL) == -1 ? -1 : 0);
}

/* Só a placa de vídeo e os dispositivos de entrada, pelo caminho real. */
static int
permitido(const char *pedido, char *real, int *drm)
{
	regex_t r;
	int ok;

	if (realpath(pedido, real) == NULL)
		return (0);
	*drm = 0;
	if (regcomp(&r, "^/dev/(dri/card[0-9]+|input/event[0-9]+|drm/[0-9]+)$",
	    REG_EXTENDED | REG_NOSUB) != 0)
		return (0);
	ok = regexec(&r, real, 0, NULL, 0) == 0;
	regfree(&r);
	*drm = strncmp(real, "/dev/dri/", 9) == 0 || strncmp(real, "/dev/drm/", 9) == 0;
	return (ok);
}

static void
abrir(struct cliente *c, const char *pedido)
{
	char real[PATH_MAX];
	int drm, fd;

	if (!permitido(pedido, real, &drm)) {
		dprintf(c->fd, "erro: %s não é uma placa de vídeo nem um "
		    "dispositivo de entrada\n", pedido);
		return;
	}
	if (c->ndisp == MAX_DISP) {
		dprintf(c->fd, "erro: dispositivos demais\n");
		return;
	}
	if ((fd = open(real, O_RDWR | O_NONBLOCK | O_CLOEXEC)) == -1) {
		dprintf(c->fd, "erro: %s: %s\n", real, strerror(errno));
		return;
	}
	if (drm)
		(void)ioctl(fd, DRM_IOCTL_SET_MASTER, 0);
	if (mandar_fd(c->fd, fd) == -1) {
		close(fd);
		return;
	}
	c->disp[c->ndisp].fd = fd;
	c->disp[c->ndisp].drm = drm;
	strlcpy(c->disp[c->ndisp].caminho, real, sizeof(c->disp[0].caminho));
	c->ndisp++;
	syslog(LOG_INFO, "uid %u (pid %d): %s", (unsigned)c->uid, (int)c->pid,
	    real);
}

static void
master(struct cliente *c, int pegar)
{
	int i, falhou = 0;

	for (i = 0; i < c->ndisp; i++)
		if (c->disp[i].drm && ioctl(c->disp[i].fd, pegar ?
		    DRM_IOCTL_SET_MASTER : DRM_IOCTL_DROP_MASTER, 0) == -1)
			falhou = errno;
	if (falhou)
		dprintf(c->fd, "erro: %s\n", strerror(falhou));
	else
		dprintf(c->fd, "ok\n");
}

static void
tirar(int i)
{
	struct cliente *c = &clientes[i];
	int k, v = 0;

	for (k = 0; k < c->ndisp; k++) {
		if (c->disp[k].drm)
			(void)ioctl(c->disp[k].fd, DRM_IOCTL_DROP_MASTER, 0);
		else
			(void)ioctl(c->disp[k].fd, EVIOCREVOKE, v);
		close(c->disp[k].fd);
	}
	if (c->conhecido)
		syslog(LOG_INFO, "uid %u (pid %d) saiu", (unsigned)c->uid,
		    (int)c->pid);
	close(c->fd);
	clientes[i] = clientes[--nclientes];
}

static void
linha(struct cliente *c, char *l)
{
	unsigned u, g;
	int p;

	l[strcspn(l, "\r\n")] = '\0';
	if (!c->conhecido) {
		if (sscanf(l, "cliente %u %u %d", &u, &g, &p) != 3) {
			dprintf(c->fd, "erro: peça pelo vigia (vigia pedir "
			    "assento)\n");
			return;
		}
		c->uid = (uid_t)u;
		c->pid = (pid_t)p;
		c->conhecido = 1;
		return;
	}
	if (strncmp(l, "abrir ", 6) == 0)
		abrir(c, l + 6);
	else if (strcmp(l, "soltar") == 0)
		master(c, 0);
	else if (strcmp(l, "pegar") == 0)
		master(c, 1);
	else
		dprintf(c->fd, "erro: pedido desconhecido\n");
}

/* Devolve 0 se o cliente saiu. */
static int
ler(struct cliente *c)
{
	ssize_t r;
	char *nl;

	r = read(c->fd, c->buf + c->n, sizeof(c->buf) - 1 - c->n);
	if (r <= 0)
		return (0);
	c->n += (size_t)r;
	c->buf[c->n] = '\0';
	while ((nl = strchr(c->buf, '\n')) != NULL) {
		*nl = '\0';
		linha(c, c->buf);
		c->n -= (size_t)(nl + 1 - c->buf);
		memmove(c->buf, nl + 1, c->n + 1);
	}
	if (c->n == sizeof(c->buf) - 1)
		return (0);
	return (1);
}

int
main(void)
{
	struct sockaddr_un sun;
	struct pollfd pf[MAX_CLIENTES + 1];
	uid_t uid;
	gid_t gid;
	int l, c, i, n;

	openlog("lume-assento", LOG_PID, LOG_DAEMON);
	signal(SIGPIPE, SIG_IGN);
	if ((l = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0)) == -1) {
		syslog(LOG_ERR, "socket: %m");
		return (1);
	}
	memset(&sun, 0, sizeof(sun));
	sun.sun_family = AF_UNIX;
	strlcpy(sun.sun_path, SOCKET, sizeof(sun.sun_path));
	unlink(SOCKET);
	umask(077);
	if (bind(l, (struct sockaddr *)&sun, SUN_LEN(&sun)) == -1 ||
	    listen(l, 8) == -1) {
		syslog(LOG_ERR, "%s: %m", SOCKET);
		return (1);
	}
	for (;;) {
		pf[0].fd = l;
		pf[0].events = POLLIN;
		for (i = 0; i < nclientes; i++) {
			pf[i + 1].fd = clientes[i].fd;
			pf[i + 1].events = POLLIN;
		}
		n = poll(pf, (nfds_t)nclientes + 1, -1);
		if (n == -1) {
			if (errno == EINTR)
				continue;
			syslog(LOG_ERR, "poll: %m");
			return (1);
		}
		for (i = nclientes - 1; i >= 0; i--)
			if (pf[i + 1].revents & (POLLIN | POLLHUP | POLLERR))
				if (!ler(&clientes[i]))
					tirar(i);
		if (pf[0].revents & POLLIN) {
			if ((c = accept4(l, NULL, NULL, SOCK_CLOEXEC)) == -1)
				continue;
			/* Só o vigia (root) conecta. */
			if (getpeereid(c, &uid, &gid) == -1 || uid != 0 ||
			    nclientes == MAX_CLIENTES) {
				close(c);
				continue;
			}
			memset(&clientes[nclientes], 0, sizeof(clientes[0]));
			clientes[nclientes++].fd = c;
		}
	}
}
