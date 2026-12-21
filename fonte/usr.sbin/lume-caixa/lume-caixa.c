/*-
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * lume-caixa: os apps da loja numa caixa, com as permissões do manifesto.
 *
 * Cada app com manifesto (/usr/share/lume/loja/permissoes/APP.toml) roda
 * numa jail montada na hora: o sistema só para leitura, uma pasta pessoal
 * privada do app (~/.local/share/lume/caixas/APP), só as pastas da pessoa
 * que o manifesto libera, a rede só se ele disser, a placa de vídeo, o som
 * e a câmera só se ele disser, e os tetos de memória, processador e
 * processos pelo rctl. O manifesto vem com o sistema (é o teto); a pessoa
 * pode apertar mais em ~/.config/lume/permissoes/APP.toml, nunca afrouxar.
 *
 * Quem monta a caixa é o serviço "caixa" do vigia (root, este mesmo
 * programa com --servir): o app pede pelo nome ("vigia pedir caixa"), e o
 * vigia diz quem pediu. O app roda com o usuário de quem pediu.
 *
 *   lume-caixa APP [ARGUMENTOS...]   abre o app na caixa
 *   lume-caixa lista                 os apps com manifesto
 *   lume-caixa mostrar APP           o teto, o que a pessoa apertou e o que vale
 *   lume-caixa apertar APP CHAVE VALOR  aperta uma permissão (a pessoa)
 *   lume-caixa ligar|desligar APP    o menu abre o app pela caixa (root)
 *   lume-caixa --servir              o serviço (o vigia o sobe)
 *
 * O seletor de arquivos: o app na caixa só vê as pastas que o manifesto
 * libera, mas "Arquivo > Abrir" mostra todas as da pessoa. Quem mostra a
 * janela é o lume-portal, rodando com o usuário fora da jail, num barramento
 * D-Bus só daquela caixa (o portal FileChooser do freedesktop, que o Qt e o
 * GTK já usam); o arquivo escolhido é montado (nullfs, um arquivo só) em
 * /var/run/lume-docs/N/ dentro da caixa. Os arquivos dados como argumento
 * ("abrir com") entram do mesmo jeito. O mesmo portal mostra os outros
 * diálogos do sistema: imprimir (o documento sai por um fd para o CUPS de
 * fora), escolher a cor, abrir um link ou um arquivo com o programa padrão
 * de fora (depois de a pessoa dizer que sim; o xdg-open da caixa,
 * /usr/libexec/lume-caixa/xdg-open, vai pelo portal) e o tema (Papel ou
 * Papel noite).
 *
 * A ideia vem do sistema do Nintendo 3DS (documentação pública): cada
 * programa declara o que usa, e uma cópia que vem do sistema é o teto.
 * Nenhum código, formato ou nome de lá.
 */

#include <sys/param.h>
#include <sys/jail.h>
#include <sys/mount.h>
#include <sys/rctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <sys/wait.h>

#include <ctype.h>
#include <dirent.h>
#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <jail.h>
#include <limits.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <unistd.h>

#define	PERMISSOES	"/usr/share/lume/loja/permissoes"
#define	CAIXAS		"/var/run/lume-caixa"
#define	SOCKET		"/var/run/lume-caixa.sock"
#define	ATALHOS		"/var/db/lume/caixas/applications"
#define	VIGIA		"/var/run/vigia.sock"
#define	RULESET_BASE	4700	/* + 1 gpu, 2 som, 4 câmera */
#define	MAX_PASTAS	16
#define	MAX_ARGS	128
#define	MAX_ENV		64
#define	MAX_DOCS	64	/* arquivos concedidos por caixa */
#define	PORTAL		"/usr/bin/lume-portal"
#define	DBUS_DAEMON	"/usr/local/bin/dbus-daemon"

/* As pastas da pessoa que um manifesto pode liberar: o nome no manifesto,
 * a variável do xdg-user-dirs e o nome padrão em português. */
static const struct {
	const char *nome, *xdg, *padrao;
} PASTAS[] = {
	{ "documentos", "XDG_DOCUMENTS_DIR", "Documentos" },
	{ "imagens", "XDG_PICTURES_DIR", "Imagens" },
	{ "musica", "XDG_MUSIC_DIR", "Música" },
	{ "videos", "XDG_VIDEOS_DIR", "Vídeos" },
	{ "downloads", "XDG_DOWNLOAD_DIR", "Downloads" },
	{ "area-de-trabalho", "XDG_DESKTOP_DIR", "Área de Trabalho" },
	{ "modelos", "XDG_TEMPLATES_DIR", "Modelos" },
	{ "publico", "XDG_PUBLICSHARE_DIR", "Público" },
};
#define	NPASTAS	(sizeof(PASTAS) / sizeof(PASTAS[0]))

/* O que vale para um app. */
struct manifesto {
	char id[64];		/* o nome do arquivo (o app) */
	char nome[64];
	char comando[PATH_MAX];
	char desktop[128];
	/* pastas: 0 não vê, 1 só leitura, 2 lê e escreve */
	int pastas[NPASTAS];
	bool rede, gpu, som, camera, x11, dbus;
	long long memoria;	/* bytes; 0 sem teto */
	int cpu;		/* % de um núcleo; 0 sem teto */
	int processos;		/* 0 sem teto */
	bool tem[16];		/* a pessoa disse esta chave (no arquivo dela) */
};

enum { K_PASTAS, K_REDE, K_GPU, K_SOM, K_CAMERA, K_X11, K_DBUS, K_MEMORIA, K_CPU,
    K_PROCESSOS };

static bool servidor;

/* As variáveis fixas do ambiente dos filhos (char[], não literais: o
 * environ e o execle querem char *). */
static char E_PATH_CURTO[] = "PATH=/usr/local/bin:/usr/bin:/bin";
static char E_PATH[] = "PATH=/usr/local/bin:/usr/bin:/bin:/usr/local/sbin:/usr/sbin:/sbin";
/* Com o portal, o xdg-open (e o xdg-email) da caixa vêm primeiro: os links
 * saem pelo portal, com o sim da pessoa. */
static char E_PATH_PORTAL[] = "PATH=/usr/libexec/lume-caixa:/usr/local/bin:/usr/bin:/bin:"
    "/usr/local/sbin:/usr/sbin:/sbin";
static char E_BROWSER[] = "BROWSER=/usr/libexec/lume-caixa/xdg-open";
static char E_SHELL[] = "SHELL=/bin/sh";
static char E_PORTAL_FD[] = "LUME_PORTAL_FD=3";
static char E_BARRAMENTO[] = "DBUS_SESSION_BUS_ADDRESS=unix:path=/var/run/lume-portal/bus";
static char E_GTK[] = "GTK_USE_PORTAL=1";
static char E_GDK[] = "GDK_DEBUG=portals";
static char E_PLASMA[] = "PLASMA_INTEGRATION_USE_PORTAL=1";
static char E_TEMA_KDE[] = "QT_QPA_PLATFORMTHEME=kde";
static char E_TEMA_PORTAL[] = "QT_QPA_PLATFORMTHEME=xdgdesktopportal";

static bool
nome_valido(const char *n)
{
	if (n == NULL || *n == '\0' || strlen(n) > 60)
		return (false);
	for (const char *p = n; *p; p++)
		if (!isalnum((unsigned char)*p) && *p != '-' && *p != '_' && *p != '.')
			return (false);
	return (n[0] != '.');
}

/* --- o manifesto (TOML simples) ---------------------------------------------- */

static char *
aparar(char *s)
{
	while (isspace((unsigned char)*s))
		s++;
	char *e = s + strlen(s);
	while (e > s && isspace((unsigned char)e[-1]))
		*--e = '\0';
	return (s);
}

/* "texto" -> texto (sem escapes). */
static bool
texto(char *v, char *saida, size_t n)
{
	size_t l = strlen(v);
	if (l < 2 || v[0] != '"' || v[l - 1] != '"')
		return (false);
	v[l - 1] = '\0';
	return (strlcpy(saida, v + 1, n) < n);
}

static long long
tamanho(const char *v)
{
	char *fim;
	double x = strtod(v, &fim);
	switch (toupper((unsigned char)*fim)) {
	case 'K': x *= 1024; break;
	case 'M': x *= 1024 * 1024; break;
	case 'G': x *= 1024.0 * 1024 * 1024; break;
	default: break;
	}
	return ((long long)x);
}

static bool
booleano(const char *v, bool *b)
{
	if (strcmp(v, "true") == 0 || strcmp(v, "sim") == 0)
		*b = true;
	else if (strcmp(v, "false") == 0 || strcmp(v, "nao") == 0 || strcmp(v, "não") == 0)
		*b = false;
	else
		return (false);
	return (true);
}

/* Lê um manifesto de um descritor aberto. erro recebe a primeira linha
 * errada. */
static bool
ler_manifesto(int fd, struct manifesto *m, char *erro, size_t nerro)
{
	FILE *f = fdopen(fd, "r");
	char linha[1024];
	int n = 0;

	if (f == NULL)
		return (false);
	while (fgets(linha, sizeof(linha), f) != NULL) {
		n++;
		char *c = strchr(linha, '#');
		/* (um # dentro de texto não é usado por nenhuma chave) */
		if (c != NULL)
			*c = '\0';
		char *k = aparar(linha);
		if (*k == '\0' || *k == '[')
			continue;
		char *v = strchr(k, '=');
		if (v == NULL)
			goto ruim;
		*v++ = '\0';
		k = aparar(k);
		v = aparar(v);
		bool b;
		if (strcmp(k, "nome") == 0) {
			if (!texto(v, m->nome, sizeof(m->nome)))
				goto ruim;
		} else if (strcmp(k, "comando") == 0) {
			if (!texto(v, m->comando, sizeof(m->comando)))
				goto ruim;
		} else if (strcmp(k, "desktop") == 0) {
			if (!texto(v, m->desktop, sizeof(m->desktop)))
				goto ruim;
		} else if (strcmp(k, "pastas") == 0) {
			size_t l = strlen(v);
			if (l < 2 || v[0] != '[' || v[l - 1] != ']')
				goto ruim;
			v[l - 1] = '\0';
			memset(m->pastas, 0, sizeof(m->pastas));
			m->tem[K_PASTAS] = true;
			for (char *ctx, *t = strtok_r(v + 1, ",", &ctx); t; t = strtok_r(NULL, ",", &ctx)) {
				char nome[64];
				t = aparar(t);
				if (*t == '\0')
					continue;
				if (!texto(t, nome, sizeof(nome)))
					goto ruim;
				int modo = 2;
				char *dp = strchr(nome, ':');
				if (dp != NULL) {
					*dp++ = '\0';
					if (strcmp(dp, "leitura") != 0)
						goto ruim;
					modo = 1;
				}
				size_t i;
				for (i = 0; i < NPASTAS; i++)
					if (strcmp(PASTAS[i].nome, nome) == 0)
						break;
				if (i == NPASTAS)
					goto ruim;
				m->pastas[i] = modo;
			}
		} else if (strcmp(k, "rede") == 0 && booleano(v, &b)) {
			m->rede = b;
			m->tem[K_REDE] = true;
		} else if (strcmp(k, "gpu") == 0 && booleano(v, &b)) {
			m->gpu = b;
			m->tem[K_GPU] = true;
		} else if (strcmp(k, "som") == 0 && booleano(v, &b)) {
			m->som = b;
			m->tem[K_SOM] = true;
		} else if (strcmp(k, "camera") == 0 && booleano(v, &b)) {
			m->camera = b;
			m->tem[K_CAMERA] = true;
		} else if (strcmp(k, "x11") == 0 && booleano(v, &b)) {
			m->x11 = b;
			m->tem[K_X11] = true;
		} else if (strcmp(k, "dbus") == 0 && booleano(v, &b)) {
			m->dbus = b;
			m->tem[K_DBUS] = true;
		} else if (strcmp(k, "memoria") == 0) {
			char t[32];
			if (!texto(v, t, sizeof(t)) || (m->memoria = tamanho(t)) <= 0)
				goto ruim;
			m->tem[K_MEMORIA] = true;
		} else if (strcmp(k, "cpu") == 0) {
			if ((m->cpu = atoi(v)) <= 0)
				goto ruim;
			m->tem[K_CPU] = true;
		} else if (strcmp(k, "processos") == 0) {
			if ((m->processos = atoi(v)) <= 0)
				goto ruim;
			m->tem[K_PROCESSOS] = true;
		} else {
			goto ruim;
		}
	}
	fclose(f);
	return (true);
ruim:
	snprintf(erro, nerro, "linha %d", n);
	fclose(f);
	return (false);
}

static void
padrao(struct manifesto *m, const char *app)
{
	memset(m, 0, sizeof(*m));
	strlcpy(m->id, app, sizeof(m->id));
	strlcpy(m->nome, app, sizeof(m->nome));
	strlcpy(m->comando, app, sizeof(m->comando));
	m->x11 = true;
}

static bool
ler_teto(const char *app, struct manifesto *m, char *erro, size_t nerro)
{
	char c[PATH_MAX];
	padrao(m, app);
	snprintf(c, sizeof(c), "%s/%s.toml", PERMISSOES, app);
	int fd = open(c, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) {
		snprintf(erro, nerro, "o app '%s' não tem manifesto (%s)", app, c);
		return (false);
	}
	char e[64];
	if (!ler_manifesto(fd, m, e, sizeof(e))) {
		snprintf(erro, nerro, "%s: %s com defeito", c, e);
		return (false);
	}
	memset(m->tem, 0, sizeof(m->tem));
	return (true);
}

/* O que a pessoa apertou: só vale o que fica dentro do teto. */
static void
apertar(struct manifesto *teto, const struct manifesto *u)
{
	if (u->tem[K_PASTAS])
		for (size_t i = 0; i < NPASTAS; i++)
			if (u->pastas[i] < teto->pastas[i])
				teto->pastas[i] = u->pastas[i];
	if (u->tem[K_REDE]) teto->rede = teto->rede && u->rede;
	if (u->tem[K_GPU]) teto->gpu = teto->gpu && u->gpu;
	if (u->tem[K_SOM]) teto->som = teto->som && u->som;
	if (u->tem[K_CAMERA]) teto->camera = teto->camera && u->camera;
	if (u->tem[K_X11]) teto->x11 = teto->x11 && u->x11;
	if (u->tem[K_DBUS]) teto->dbus = teto->dbus && u->dbus;
	if (u->tem[K_MEMORIA] && (teto->memoria == 0 || u->memoria < teto->memoria))
		teto->memoria = u->memoria;
	if (u->tem[K_CPU] && (teto->cpu == 0 || u->cpu < teto->cpu))
		teto->cpu = u->cpu;
	if (u->tem[K_PROCESSOS] && (teto->processos == 0 || u->processos < teto->processos))
		teto->processos = u->processos;
}

/* O arquivo da pessoa, aberto só se for dela (sem seguir links). */
static int
abrir_da_pessoa(const char *caminho, uid_t uid)
{
	struct stat st;
	int fd = open(caminho, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0)
		return (-1);
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != uid) {
		close(fd);
		return (-1);
	}
	return (fd);
}

static bool
ler_efetivo(const char *app, const struct passwd *pw, struct manifesto *m,
    struct manifesto *u, char *erro, size_t nerro)
{
	char c[PATH_MAX], e[64];
	if (!ler_teto(app, m, erro, nerro))
		return (false);
	padrao(u, app);
	snprintf(c, sizeof(c), "%s/.config/lume/permissoes/%s.toml", pw->pw_dir, app);
	int fd = abrir_da_pessoa(c, pw->pw_uid);
	if (fd >= 0) {
		if (!ler_manifesto(fd, u, e, sizeof(e))) {
			snprintf(erro, nerro, "%s: %s com defeito", c, e);
			return (false);
		}
		apertar(m, u);
	}
	return (true);
}

/* --- as pastas da pessoa (xdg-user-dirs) ------------------------------------ */

static void
pasta_da_pessoa(const struct passwd *pw, size_t i, char *saida, size_t n)
{
	char c[PATH_MAX], linha[1024];
	snprintf(saida, n, "%s/%s", pw->pw_dir, PASTAS[i].padrao);
	snprintf(c, sizeof(c), "%s/.config/user-dirs.dirs", pw->pw_dir);
	int fd = abrir_da_pessoa(c, pw->pw_uid);
	FILE *f = fd >= 0 ? fdopen(fd, "r") : NULL;
	if (f == NULL)
		return;
	size_t l = strlen(PASTAS[i].xdg);
	while (fgets(linha, sizeof(linha), f) != NULL) {
		if (strncmp(linha, PASTAS[i].xdg, l) != 0 || linha[l] != '=')
			continue;
		char *v = aparar(linha + l + 1);
		size_t vl = strlen(v);
		if (vl < 2 || v[0] != '"' || v[vl - 1] != '"')
			continue;
		v[vl - 1] = '\0';
		v++;
		if (strncmp(v, "$HOME/", 6) == 0)
			snprintf(saida, n, "%s/%s", pw->pw_dir, v + 6);
		else if (v[0] == '/')
			strlcpy(saida, v, n);
	}
	fclose(f);
}

/* --- o cliente ------------------------------------------------------------- */

static int
mandar_fds(int s, const char *linha, const int *fds, int nfds)
{
	struct msghdr msg = { 0 };
	struct iovec iov = { (void *)(uintptr_t)linha, strlen(linha) };
	union {
		struct cmsghdr h;
		char espaco[CMSG_SPACE(sizeof(int) * 3)];
	} u;
	msg.msg_iov = &iov;
	msg.msg_iovlen = 1;
	if (nfds > 0) {
		memset(&u, 0, sizeof(u));
		msg.msg_control = u.espaco;
		msg.msg_controllen = CMSG_SPACE(sizeof(int) * (size_t)nfds);
		struct cmsghdr *cm = CMSG_FIRSTHDR(&msg);
		cm->cmsg_level = SOL_SOCKET;
		cm->cmsg_type = SCM_RIGHTS;
		cm->cmsg_len = CMSG_LEN(sizeof(int) * (size_t)nfds);
		memcpy(CMSG_DATA(cm), fds, sizeof(int) * (size_t)nfds);
	}
	return (sendmsg(s, &msg, MSG_NOSIGNAL) < 0 ? -1 : 0);
}

/* Pede um serviço ao vigia; devolve o socket ligado. */
static int
vigia_pedir(const char *servico)
{
	struct sockaddr_un sun = { .sun_family = AF_UNIX };
	char buf[512];
	int s, fd = -1;

	strlcpy(sun.sun_path, VIGIA, sizeof(sun.sun_path));
	if ((s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0)) < 0)
		return (-1);
	if (connect(s, (struct sockaddr *)&sun, SUN_LEN(&sun)) != 0) {
		close(s);
		errx(1, "o vigia não está rodando (service vigia start)");
	}
	dprintf(s, "pedir %s 10\n", servico);
	struct msghdr msg = { 0 };
	struct iovec iov = { buf, sizeof(buf) - 1 };
	union {
		struct cmsghdr h;
		char espaco[CMSG_SPACE(sizeof(int))];
	} u;
	msg.msg_iov = &iov;
	msg.msg_iovlen = 1;
	msg.msg_control = u.espaco;
	msg.msg_controllen = sizeof(u.espaco);
	ssize_t r = recvmsg(s, &msg, 0);
	close(s);
	if (r <= 0)
		errx(1, "o vigia não respondeu");
	buf[r] = '\0';
	if (strncmp(buf, "erro: ", 6) == 0) {
		buf[strcspn(buf, "\n")] = '\0';
		errx(1, "%s", buf + 6);
	}
	struct cmsghdr *cm = CMSG_FIRSTHDR(&msg);
	if (cm != NULL && cm->cmsg_type == SCM_RIGHTS)
		memcpy(&fd, CMSG_DATA(cm), sizeof(int));
	if (fd < 0)
		errx(1, "resposta inesperada do vigia");
	return (fd);
}

/* As variáveis que entram na caixa (o resto fica de fora). */
static bool
variavel_passa(const char *e)
{
	static const char *nomes[] = { "DISPLAY", "WAYLAND_DISPLAY", "XDG_RUNTIME_DIR",
	    "XAUTHORITY", "LANG", "LANGUAGE", "TZ", "TERM", "XDG_CURRENT_DESKTOP",
	    "XDG_SESSION_TYPE", "QT_QPA_PLATFORM", "QT_QPA_PLATFORMTHEME", "GDK_BACKEND",
	    "MOZ_ENABLE_WAYLAND", "SDL_VIDEODRIVER", "XCURSOR_THEME", "XCURSOR_SIZE",
	    "KDE_FULL_SESSION", "DBUS_SESSION_BUS_ADDRESS", "LIBGL_ALWAYS_SOFTWARE", NULL };
	if (strncmp(e, "LC_", 3) == 0)
		return (true);
	for (int i = 0; nomes[i]; i++) {
		size_t l = strlen(nomes[i]);
		if (strncmp(e, nomes[i], l) == 0 && e[l] == '=')
			return (true);
	}
	return (false);
}

static volatile sig_atomic_t parar;

static void
ao_sinal(int s)
{
	(void)s;
	parar = 1;
}

static int
cliente(const char *app, int argc, char **argv)
{
	extern char **environ;
	char buf[512];
	int s, fds[3] = { 0, 1, 2 };

	if (!nome_valido(app))
		errx(2, "nome de app inválido: %s", app);
	s = vigia_pedir("caixa");
	dprintf(s, "abrir %s\n", app);
	for (int i = 0; i < argc; i++) {
		char real[PATH_MAX];
		if (strchr(argv[i], '\n') != NULL)
			errx(2, "argumento com quebra de linha");
		/* Um arquivo (ou pasta) que existe: o serviço o põe na caixa. */
		const char *c = argv[i];
		if (strncmp(c, "file://", 7) == 0 && c[7] == '/')
			c += 7;
		if (c[0] != '-' && realpath(c, real) != NULL && strchr(real, '\n') == NULL)
			dprintf(s, "doc %s\n", real);
		else
			dprintf(s, "arg %s\n", argv[i]);
	}
	for (char **e = environ; *e; e++)
		if (variavel_passa(*e) && strchr(*e, '\n') == NULL)
			dprintf(s, "env %s\n", *e);
	if (mandar_fds(s, "fim\n", fds, 3) != 0)
		err(1, "o serviço da caixa");

	signal(SIGINT, ao_sinal);
	signal(SIGTERM, ao_sinal);
	signal(SIGHUP, ao_sinal);
	/* A primeira linha: ok ou erro. Depois, "saiu N" quando o app sai. */
	size_t n = 0;
	int codigo = 1;
	while (!parar) {
		ssize_t r = read(s, buf + n, sizeof(buf) - 1 - n);
		if (r <= 0)
			break;
		n += (size_t)r;
		buf[n] = '\0';
		char *nl;
		while ((nl = strchr(buf, '\n')) != NULL) {
			*nl = '\0';
			if (strncmp(buf, "erro: ", 6) == 0)
				errx(1, "%s", buf + 6);
			if (strncmp(buf, "saiu ", 5) == 0) {
				codigo = atoi(buf + 5);
				close(s);
				return (codigo);
			}
			n -= (size_t)(nl + 1 - buf);
			memmove(buf, nl + 1, n + 1);
		}
	}
	/* Fechar o socket fecha a caixa (o serviço tira a jail). */
	close(s);
	return (parar ? 128 + SIGTERM : codigo);
}

/* --- o serviço: montar a caixa -------------------------------------------- */

struct copia;

struct caixa {
	char raiz[PATH_MAX];
	char nome[MAXHOSTNAMELEN];
	int jid;
	bool rctl;
	int ndocs;		/* /var/run/lume-docs/N */
	pid_t barramento;	/* o dbus-daemon da caixa (o usuário, fora) */
	pid_t portal;		/* o lume-portal (idem) */
	int portal_fd;		/* os pedidos do lume-portal */
	struct copia *copias;	/* MAX_DOCS */
	int ncopias;
};

static bool
montar(struct caixa *c, const char *tipo, const char *de, const char *em, bool leitura)
{
	struct iovec iov[8];
	int n = 0;
#define	PAR(k, v)	do { iov[n].iov_base = (void *)(uintptr_t)(k); iov[n++].iov_len = strlen(k) + 1; \
			     iov[n].iov_base = (void *)(uintptr_t)(v); iov[n++].iov_len = strlen(v) + 1; } while (0)
	PAR("fstype", tipo);
	PAR("fspath", em);
	if (de != NULL)
		PAR("from", de);
	if (strcmp(tipo, "tmpfs") == 0)
		PAR("size", "536870912");
#undef PAR
	if (nmount(iov, (unsigned)n, (leitura ? MNT_RDONLY : 0) | MNT_NOSUID) != 0) {
		syslog(LOG_ERR, "montar %s %s em %s: %m", tipo, de ? de : "", em);
		return (false);
	}
	(void)c;
	return (true);
}

/* Desmonta tudo debaixo de uma raiz, do mais fundo para o mais raso, pelo
 * fsid (sem andar por caminhos que o app pode ter mexido). */
static void
desmontar_debaixo(const char *raiz)
{
	size_t l = strlen(raiz);
	for (int volta = 0; volta < 4; volta++) {
		struct statfs *mnt;
		int n = getmntinfo(&mnt, MNT_NOWAIT), achou = 0;
		for (int i = n - 1; i >= 0; i--) {
			if (strncmp(mnt[i].f_mntonname, raiz, l) != 0 ||
			    (mnt[i].f_mntonname[l] != '/' && mnt[i].f_mntonname[l] != '\0'))
				continue;
			char id[64];
			snprintf(id, sizeof(id), "FSID:%d:%d", mnt[i].f_fsid.val[0],
			    mnt[i].f_fsid.val[1]);
			if (unmount(id, MNT_BYFSID) != 0)
				(void)unmount(id, MNT_BYFSID | MNT_FORCE);
			achou++;
		}
		if (achou == 0)
			break;
	}
}

static void
desmontar(struct caixa *c)
{
	desmontar_debaixo(c->raiz);
	rmdir(c->raiz);
}

/* mkdir -p, como quem está rodando agora. */
static void
criar_pastas(const char *caminho, mode_t modo)
{
	char t[PATH_MAX];
	strlcpy(t, caminho, sizeof(t));
	for (char *p = t + 1; *p; p++)
		if (*p == '/') {
			*p = '\0';
			mkdir(t, modo);
			*p = '/';
		}
	mkdir(t, modo);
}

/* Faz uma coisa como a pessoa (num filho com o uid dela). */
static bool
como_pessoa(const struct passwd *pw, void (*f)(const void *), const void *dados)
{
	pid_t p = fork();
	if (p < 0)
		return (false);
	if (p == 0) {
		if (setgroups(1, &pw->pw_gid) != 0 || setgid(pw->pw_gid) != 0 ||
		    setuid(pw->pw_uid) != 0)
			_exit(1);
		f(dados);
		_exit(0);
	}
	int st;
	waitpid(p, &st, 0);
	return (WIFEXITED(st) && WEXITSTATUS(st) == 0);
}

struct dados_privado {
	char privado[PATH_MAX];
	const char *subpastas[NPASTAS];
	int nsub;
};

static void
fazer_privado(const void *d)
{
	const struct dados_privado *dp = d;
	char c[PATH_MAX];
	criar_pastas(dp->privado, 0700);
	for (int i = 0; i < dp->nsub; i++) {
		snprintf(c, sizeof(c), "%s/%s", dp->privado, dp->subpastas[i]);
		mkdir(c, 0700);
	}
}

/* O conjunto de regras do devfs: o mínimo, mais a placa, o som e a câmera
 * se o manifesto libera. */
static int
regras_devfs(const struct manifesto *m)
{
	int n = RULESET_BASE + (m->gpu ? 1 : 0) + (m->som ? 2 : 0) + (m->camera ? 4 : 0);
	char cmd[1024];
	snprintf(cmd, sizeof(cmd),
	    "devfs rule -s %d delset >/dev/null 2>&1; devfs rule -s %d add hide && "
	    "devfs rule -s %d add path null unhide && devfs rule -s %d add path zero unhide && "
	    "devfs rule -s %d add path random unhide && devfs rule -s %d add path urandom unhide && "
	    "devfs rule -s %d add path full unhide && devfs rule -s %d add path 'fd' unhide && "
	    "devfs rule -s %d add path 'fd/*' unhide && devfs rule -s %d add path stdin unhide && "
	    "devfs rule -s %d add path stdout unhide && devfs rule -s %d add path stderr unhide && "
	    "devfs rule -s %d add path pts unhide && devfs rule -s %d add path 'pts/*' unhide && "
	    "devfs rule -s %d add path ptmx unhide && devfs rule -s %d add path tty unhide",
	    n, n, n, n, n, n, n, n, n, n, n, n, n, n, n, n);
	if (system(cmd) != 0)
		return (-1);
	if (m->gpu) {
		snprintf(cmd, sizeof(cmd), "devfs rule -s %d add path dri unhide && "
		    "devfs rule -s %d add path 'dri/*' unhide && devfs rule -s %d add path drm unhide && "
		    "devfs rule -s %d add path 'drm/*' unhide", n, n, n, n);
		system(cmd);
	}
	if (m->som) {
		snprintf(cmd, sizeof(cmd), "devfs rule -s %d add path 'dsp*' unhide && "
		    "devfs rule -s %d add path 'mixer*' unhide && devfs rule -s %d add path sndstat unhide",
		    n, n, n);
		system(cmd);
	}
	if (m->camera) {
		snprintf(cmd, sizeof(cmd), "devfs rule -s %d add path 'video*' unhide", n);
		system(cmd);
	}
	return (n);
}

static bool
racct_ligado(void)
{
	int v = 0;
	size_t l = sizeof(v);
	return (sysctlbyname("kern.racct.enable", &v, &l, NULL, 0) == 0 && v == 1);
}

static void
regra(struct caixa *c, const char *recurso, long long valor)
{
	char r[256];
	snprintf(r, sizeof(r), "jail:%s:%s:deny=%lld", c->nome, recurso, valor);
	if (rctl_add_rule(r, strlen(r) + 1, NULL, 0) != 0)
		syslog(LOG_WARNING, "rctl %s: %m", r);
	else
		c->rctl = true;
}

/* Monta DE (um caminho dentro da raiz) em EM (idem), de dentro de um
 * chroot na raiz: links no caminho não levam para fora. */
static bool
montar_no_chroot(const char *raiz, const char *de, const char *em, bool leitura)
{
	pid_t p = fork();
	if (p < 0)
		return (false);
	if (p == 0) {
		struct iovec iov[6];
		int n = 0;
		if (chroot(raiz) != 0 || chdir("/") != 0)
			_exit(1);
#define	PAR(k, v)	do { iov[n].iov_base = (void *)(uintptr_t)(k); iov[n++].iov_len = strlen(k) + 1; \
			     iov[n].iov_base = (void *)(uintptr_t)(v); iov[n++].iov_len = strlen(v) + 1; } while (0)
		PAR("fstype", "nullfs");
		PAR("fspath", em);
		PAR("from", de);
#undef PAR
		_exit(nmount(iov, (unsigned)n, (leitura ? MNT_RDONLY : 0) | MNT_NOSUID) == 0 ? 0 : 1);
	}
	int st;
	waitpid(p, &st, 0);
	if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) {
		syslog(LOG_ERR, "montar %s em %s (na caixa %s) falhou", de, em, raiz);
		return (false);
	}
	return (true);
}

/* Copia os arquivos comuns do /var/run (sem sockets, sem pastas). */
static void
copiar_var_run(const char *destino)
{
	DIR *d = opendir("/var/run");
	struct dirent *e;
	if (d == NULL)
		return;
	while ((e = readdir(d)) != NULL) {
		struct stat st;
		char buf[16384];
		if (e->d_name[0] == '.' || fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0 ||
		    !S_ISREG(st.st_mode) || st.st_size > (off_t)sizeof(buf) * 64)
			continue;
		int in = openat(dirfd(d), e->d_name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
		if (in < 0)
			continue;
		char c[PATH_MAX];
		snprintf(c, sizeof(c), "%s/%s", destino, e->d_name);
		int out = open(c, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
		    st.st_mode & 0644);
		if (out >= 0) {
			ssize_t r;
			while ((r = read(in, buf, sizeof(buf))) > 0)
				(void)write(out, buf, (size_t)r);
			close(out);
		}
		close(in);
	}
	closedir(d);
}

/* Monta a raiz da caixa e cria a jail. */
static bool
montar_caixa(struct caixa *c, const struct manifesto *m, const struct passwd *pw,
    const char *runtime, char *xauth, size_t nxauth, char *erro, size_t nerro)
{
	char casa[PATH_MAX], em[PATH_MAX], de[PATH_MAX];
	struct dados_privado dp = { .nsub = 0 };
	struct stat st;

	if (realpath(pw->pw_dir, casa) == NULL) {
		snprintf(erro, nerro, "a pasta pessoal %s não existe", pw->pw_dir);
		return (false);
	}
	/* A pasta privada do app, criada pela pessoa. */
	snprintf(dp.privado, sizeof(dp.privado), "%s/.local/share/lume/caixas/%s", casa, m->id);
	for (size_t i = 0; i < NPASTAS; i++) {
		if (m->pastas[i] == 0)
			continue;
		char real[PATH_MAX];
		pasta_da_pessoa(pw, i, real, sizeof(real));
		const char *base = strrchr(real, '/');
		dp.subpastas[dp.nsub++] = strdup(base ? base + 1 : real);
	}
	if (!como_pessoa(pw, fazer_privado, &dp)) {
		snprintf(erro, nerro, "não criou %s", dp.privado);
		return (false);
	}

	/* A raiz: o sistema só para leitura. */
	mkdir(CAIXAS, 0755);
	if (mkdir(c->raiz, 0755) != 0 && errno != EEXIST) {
		snprintf(erro, nerro, "%s: %s", c->raiz, strerror(errno));
		return (false);
	}
	if (!montar(c, "nullfs", "/", c->raiz, true))
		goto falhou;
	snprintf(em, sizeof(em), "%s/dev", c->raiz);
	if (!montar(c, "devfs", NULL, em, false))
		goto falhou;
	int rs = regras_devfs(m);
	char cmd[PATH_MAX + 64];
	snprintf(cmd, sizeof(cmd), "devfs -m '%s' ruleset %d && devfs -m '%s' rule applyset",
	    em, rs, em);
	if (rs < 0 || system(cmd) != 0) {
		snprintf(erro, nerro, "as regras do devfs");
		goto falhou;
	}
	snprintf(em, sizeof(em), "%s/tmp", c->raiz);
	if (!montar(c, "tmpfs", "tmpfs", em, false))
		goto falhou;
	chmod(em, 01777);
	snprintf(em, sizeof(em), "%s/var/tmp", c->raiz);
	if (stat(em, &st) == 0 && !montar(c, "tmpfs", "tmpfs", em, false))
		goto falhou;
	chmod(em, 01777);

	/* As casas: só a da pessoa, que é a pasta privada do app. O pai da
	 * casa vira um tmpfs (as outras casas não aparecem). */
	char pai[PATH_MAX];
	strlcpy(pai, casa, sizeof(pai));
	char *barra = strrchr(pai, '/');
	if (barra == NULL || barra == pai) {
		snprintf(erro, nerro, "pasta pessoal estranha: %s", casa);
		goto falhou;
	}
	*barra = '\0';
	snprintf(em, sizeof(em), "%s%s", c->raiz, pai);
	if (!montar(c, "tmpfs", "tmpfs", em, false))
		goto falhou;
	snprintf(em, sizeof(em), "%s%s", c->raiz, casa);
	mkdir(em, 0700);
	chown(em, pw->pw_uid, pw->pw_gid);
	if (!montar(c, "nullfs", dp.privado, em, false))
		goto falhou;
	/* O /var/run da caixa: um tmpfs (os sockets do sistema não entram), com
	 * as cópias do que os programas leem de lá (os hints do ld-elf.so, o
	 * os-release). */
	snprintf(em, sizeof(em), "%s/var/run", c->raiz);
	if (!montar(c, "tmpfs", "tmpfs", em, false))
		goto falhou;
	copiar_var_run(em);

	/* As pastas liberadas, por cima das subpastas da privada. O ponto de
	 * montagem passa pela pasta privada, que é da pessoa: ela poderia trocar
	 * uma subpasta por um link para fora da caixa. Então cada pasta é
	 * montada primeiro num lugar só do root (/var/run/lume-pastas/N, no
	 * tmpfs da caixa) e depois, de dentro de um chroot na raiz, no lugar
	 * dela (um link ali só leva para dentro da própria caixa). */
	snprintf(em, sizeof(em), "%s/var/run/lume-pastas", c->raiz);
	mkdir(em, 0700);
	int k = 0;
	for (size_t i = 0; i < NPASTAS; i++) {
		if (m->pastas[i] == 0)
			continue;
		pasta_da_pessoa(pw, i, de, sizeof(de));
		const char *nome = dp.subpastas[k++];
		char real[PATH_MAX], palco[PATH_MAX], dentro[PATH_MAX];
		if (realpath(de, real) == NULL || stat(real, &st) != 0 || !S_ISDIR(st.st_mode) ||
		    st.st_uid != pw->pw_uid)
			continue;	/* a pasta não existe (ou não é da pessoa) */
		snprintf(palco, sizeof(palco), "/var/run/lume-pastas/%zu", i);
		snprintf(em, sizeof(em), "%s%s", c->raiz, palco);
		mkdir(em, 0700);
		if (!montar(c, "nullfs", real, em, m->pastas[i] == 1))
			goto falhou;
		snprintf(dentro, sizeof(dentro), "%s/%s", casa, nome);
		if (!montar_no_chroot(c->raiz, palco, dentro, m->pastas[i] == 1))
			goto falhou;
	}

	/* O X11 e o runtime da sessão (o Wayland, o som). */
	if (m->x11 && stat("/tmp/.X11-unix", &st) == 0) {
		snprintf(em, sizeof(em), "%s/tmp/.X11-unix", c->raiz);
		mkdir(em, 01777);
		if (!montar(c, "nullfs", "/tmp/.X11-unix", em, false))
			goto falhou;
	}
	if (runtime != NULL && runtime[0] == '/' && stat(runtime, &st) == 0 &&
	    st.st_uid == pw->pw_uid && S_ISDIR(st.st_mode)) {
		char rp[PATH_MAX], rpai[PATH_MAX];
		if (realpath(runtime, rp) != NULL) {
			strlcpy(rpai, rp, sizeof(rpai));
			char *b = strrchr(rpai, '/');
			if (b != NULL && b != rpai) {
				*b = '\0';
				/* O /tmp e o /var/run já são tmpfs da caixa; outro
				 * pai ganha um (as pastas dos outros não aparecem). */
				if (strcmp(rpai, "/tmp") != 0 && strcmp(rpai, "/var/run") != 0 &&
				    strncmp(rpai, "/var/run/", 9) != 0) {
					snprintf(em, sizeof(em), "%s%s", c->raiz, rpai);
					if (!montar(c, "tmpfs", "tmpfs", em, false))
						goto falhou;
				}
				snprintf(em, sizeof(em), "%s%s", c->raiz, rp);
				criar_pastas(em, 0755);
				if (!montar(c, "nullfs", rp, em, false))
					goto falhou;
			}
		}
	}
	/* O cookie do X: uma cópia no /tmp da caixa. */
	xauth[0] = '\0';
	if (m->x11 && xauth != NULL) {
		char orig[PATH_MAX];
		snprintf(orig, sizeof(orig), "%s/.Xauthority", casa);
		int fd = abrir_da_pessoa(orig, pw->pw_uid);
		if (fd >= 0) {
			char dst[PATH_MAX], buf[8192];
			snprintf(dst, sizeof(dst), "%s/tmp/.Xauthority-caixa", c->raiz);
			int o = open(dst, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
			if (o >= 0) {
				ssize_t r;
				while ((r = read(fd, buf, sizeof(buf))) > 0)
					(void)write(o, buf, (size_t)r);
				fchown(o, pw->pw_uid, pw->pw_gid);
				close(o);
				strlcpy(xauth, "/tmp/.Xauthority-caixa", nxauth);
			}
			close(fd);
		}
	}

	/* A jail. */
	char nrs[16];
	snprintf(nrs, sizeof(nrs), "%d", rs);
	c->jid = jail_setv(JAIL_CREATE, "path", c->raiz, "name", c->nome,
	    "host.hostname", m->id, "persist", NULL,
	    "ip4", m->rede ? "inherit" : "disable", "ip6", m->rede ? "inherit" : "disable",
	    "enforce_statfs", "2", "children.max", "0", "devfs_ruleset", nrs,
	    "sysvshm", m->x11 ? "inherit" : "new", "sysvsem", "new", "sysvmsg", "new",
	    NULL);
	if (c->jid < 0) {
		snprintf(erro, nerro, "a jail: %s", jail_errmsg);
		goto falhou;
	}
	if (racct_ligado()) {
		if (m->memoria > 0)
			regra(c, "memoryuse", m->memoria);
		if (m->cpu > 0)
			regra(c, "pcpu", m->cpu);
		if (m->processos > 0)
			regra(c, "maxproc", m->processos);
	} else if (m->memoria || m->cpu || m->processos) {
		syslog(LOG_NOTICE, "%s: sem kern.racct.enable=1, os tetos de memória e "
		    "processador não valem", m->id);
	}
	for (int i = 0; i < dp.nsub; i++)
		free((void *)(uintptr_t)dp.subpastas[i]);
	return (true);
falhou:
	if (erro[0] == '\0')
		snprintf(erro, nerro, "não montou a caixa (veja /var/log/messages)");
	for (int i = 0; i < dp.nsub; i++)
		free((void *)(uintptr_t)dp.subpastas[i]);
	desmontar(c);
	return (false);
}

static void
tirar_caixa(struct caixa *c)
{
	if (c->jid > 0) {
		jail_remove(c->jid);
		c->jid = -1;
	}
	if (c->rctl) {
		char r[256];
		snprintf(r, sizeof(r), "jail:%s", c->nome);
		rctl_remove_rule(r, strlen(r) + 1, NULL, 0);
	}
	desmontar(c);
}

struct pedido_env {
	char **env;
	int nenv;
};

/* --- o serviço: o seletor de arquivos e os arquivos dados ----------------- */

/* Vira a pessoa (com os grupos dela, menos os de administração). */
static bool
virar_pessoa(const struct passwd *pw)
{
	gid_t grupos[NGROUPS_MAX], sobram[NGROUPS_MAX];
	int ng = NGROUPS_MAX, ns = 0;
	getgrouplist(pw->pw_name, pw->pw_gid, grupos, &ng);
	for (int i = 0; i < ng; i++) {
		struct group *gr = getgrgid(grupos[i]);
		const char *gn = gr ? gr->gr_name : "";
		if (strcmp(gn, "wheel") == 0 || strcmp(gn, "operator") == 0)
			continue;
		sobram[ns++] = grupos[i];
	}
	return (setgroups(ns, sobram) == 0 && setgid(pw->pw_gid) == 0 &&
	    setuid(pw->pw_uid) == 0);
}

/* Um arquivo que entrou na caixa como cópia: o app escreve à vontade (até
 * salvar num temporário e renomear, como o Qt e o GTK fazem), e cada mudança
 * volta para o arquivo de verdade, como a pessoa. */
struct copia {
	char real[PATH_MAX];	/* o arquivo da pessoa */
	char palco[PATH_MAX];	/* a cópia, visto de fora da jail */
	struct timespec mt;	/* como estava na última volta */
	off_t tam;
	ino_t ino;
	bool sujo;
	struct timespec quando;	/* a última mudança vista */
};

#define	COPIA_MAX	(64LL * 1024 * 1024)	/* maior que isso: montado */

enum { ABRIR, SALVAR };

struct conferido {
	int ok;
	bool escrever;
	bool pasta;
	bool existe;
	ino_t ino;
	off_t tam;
	char real[PATH_MAX];
};

/* Confere, como a pessoa, o caminho: ABRIR (ela abre; e escreve?) ou
 * SALVAR (ela escreve na pasta, e no arquivo se ele já existe). */
static bool
conferir_como_pessoa(const struct passwd *pw, const char *caminho, int modo,
    struct conferido *r)
{
	int fds[2];
	memset(r, 0, sizeof(*r));
	if (pipe2(fds, O_CLOEXEC) != 0)
		return (false);
	pid_t p = fork();
	if (p < 0) {
		close(fds[0]);
		close(fds[1]);
		return (false);
	}
	if (p == 0) {
		struct conferido c;
		struct stat st;
		int fd = -1;
		memset(&c, 0, sizeof(c));
		close(fds[0]);
		if (!virar_pessoa(pw))
			goto fim;
		if (modo == SALVAR && realpath(caminho, c.real) == NULL) {
			/* Um arquivo novo: a pasta existe e a pessoa escreve nela. */
			char pasta[PATH_MAX], rp[PATH_MAX];
			strlcpy(pasta, caminho, sizeof(pasta));
			char *b = strrchr(pasta, '/');
			if (b == NULL || b[1] == '\0' || strcmp(b, "/.") == 0 || strcmp(b, "/..") == 0)
				goto fim;
			*b = '\0';
			if (realpath(pasta[0] ? pasta : "/", rp) == NULL ||
			    access(rp, W_OK | X_OK) != 0)
				goto fim;
			snprintf(c.real, sizeof(c.real), "%s/%s", strcmp(rp, "/") == 0 ? "" : rp,
			    b + 1);
			c.escrever = true;
			c.ok = 1;
			goto fim;
		}
		if (c.real[0] == '\0' && realpath(caminho, c.real) == NULL)
			goto fim;
		if (stat(c.real, &st) != 0 || !(S_ISREG(st.st_mode) || S_ISDIR(st.st_mode)) ||
		    (modo == SALVAR && !S_ISREG(st.st_mode)))
			goto fim;
		c.existe = true;
		c.pasta = S_ISDIR(st.st_mode);
		const int base = O_NOFOLLOW | O_CLOEXEC | (c.pasta ? O_DIRECTORY : 0);
		if (!c.pasta)
			fd = open(c.real, O_RDWR | base);
		c.escrever = fd >= 0 || (c.pasta && access(c.real, W_OK) == 0);
		if (fd < 0)
			fd = open(c.real, O_RDONLY | base);
		if (fd >= 0 && fstat(fd, &st) == 0 && (modo == ABRIR || c.escrever)) {
			c.ino = st.st_ino;
			c.tam = st.st_size;
			c.ok = 1;
		}
fim:
		(void)write(fds[1], &c, sizeof(c));
		_exit(0);
	}
	close(fds[1]);
	ssize_t n = read(fds[0], r, sizeof(*r));
	close(fds[0]);
	waitpid(p, NULL, 0);
	r->real[sizeof(r->real) - 1] = '\0';
	return (n == (ssize_t)sizeof(*r) && r->ok == 1);
}

/* Copia DE para PARA como a pessoa. PARA_NOVO: cria PARA (O_EXCL); senão,
 * escreve num temporário ao lado de PARA e renomeia por cima. */
static bool
copiar_como_pessoa(const struct passwd *pw, const char *de, const char *para, bool para_novo)
{
	pid_t p = fork();
	if (p < 0)
		return (false);
	if (p == 0) {
		char tmp[PATH_MAX], buf[65536];
		struct stat st;
		int in = -1, out;
		mode_t modo = 0644;
		if (!virar_pessoa(pw))
			_exit(1);
		if (de != NULL) {
			in = open(de, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
			if (in < 0 || fstat(in, &st) != 0 || !S_ISREG(st.st_mode))
				_exit(1);
			modo = st.st_mode & 0666;
		}
		if (para_novo) {
			out = open(para, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
			    modo | 0600);
		} else {
			if (stat(para, &st) == 0)
				modo = st.st_mode & 07777;
			char pasta[PATH_MAX];
			strlcpy(pasta, para, sizeof(pasta));
			char *b = strrchr(pasta, '/');
			if (b == NULL)
				_exit(1);
			*b = '\0';
			snprintf(tmp, sizeof(tmp), "%s/.%s.lume-XXXXXX", pasta, b + 1);
			out = mkstemp(tmp);
			if (out >= 0)
				(void)fchmod(out, modo);
		}
		if (out < 0)
			_exit(1);
		ssize_t r = 0;
		while (in >= 0 && (r = read(in, buf, sizeof(buf))) > 0)
			if (write(out, buf, (size_t)r) != r) {
				r = -1;
				break;
			}
		if (r < 0 || fsync(out) != 0 || close(out) != 0) {
			if (!para_novo)
				unlink(tmp);
			_exit(1);
		}
		if (!para_novo && rename(tmp, para) != 0) {
			unlink(tmp);
			_exit(1);
		}
		_exit(0);
	}
	int st;
	waitpid(p, &st, 0);
	return (WIFEXITED(st) && WEXITSTATUS(st) == 0);
}

/* Põe um arquivo (ou pasta) da pessoa na caixa, em /var/run/lume-docs/N/;
 * devolve em DENTRO o caminho que o app vê. O /var/run da caixa é um tmpfs
 * do root: o app não mexe no caminho até lá.
 *   - um documento em que a pessoa escreve (até 64 MB), ou um arquivo para
 *     salvar: uma cópia numa pasta do app, que volta a cada mudança;
 *   - uma pasta, um arquivo grande ou só para ler: montado (nullfs, nosuid,
 *     noexec; o nullfs ainda confere as permissões do arquivo de verdade). */
static bool
conceder(struct caixa *c, const struct passwd *pw, const char *caminho, int modo,
    char *dentro, size_t n, char *erro, size_t nerro)
{
	struct conferido r;
	char pasta[PATH_MAX], em[PATH_MAX];
	struct stat st;

	if (c->ndocs >= MAX_DOCS) {
		snprintf(erro, nerro, "arquivos demais nesta caixa");
		return (false);
	}
	if (!conferir_como_pessoa(pw, caminho, modo, &r)) {
		snprintf(erro, nerro, "não abriu %s", caminho);
		return (false);
	}
	if (strncmp(r.real, CAIXAS "/", strlen(CAIXAS) + 1) == 0 || strcmp(r.real, "/") == 0) {
		snprintf(erro, nerro, "%s não entra na caixa", r.real);
		return (false);
	}
	const char *nome = strrchr(r.real, '/');
	nome = (nome != NULL && nome[1] != '\0') ? nome + 1 : "arquivo";
	snprintf(pasta, sizeof(pasta), "%s/var/run/lume-docs", c->raiz);
	mkdir(pasta, 0755);
	snprintf(pasta, sizeof(pasta), "%s/var/run/lume-docs/%d", c->raiz, c->ndocs);
	snprintf(em, sizeof(em), "%s/%s", pasta, nome);
	const bool copia = !r.pasta && r.escrever && (modo == SALVAR || r.tam <= COPIA_MAX);

	if (copia) {
		/* A pasta é do app (ele cria temporários e renomeia ali). */
		if (mkdir(pasta, 0700) != 0 || chown(pasta, pw->pw_uid, pw->pw_gid) != 0 ||
		    !copiar_como_pessoa(pw, r.existe ? r.real : NULL, em, true) ||
		    lstat(em, &st) != 0 || !S_ISREG(st.st_mode)) {
			snprintf(erro, nerro, "não copiou %s para a caixa", r.real);
			return (false);
		}
		struct copia *k = &c->copias[c->ncopias++];
		strlcpy(k->real, r.real, sizeof(k->real));
		strlcpy(k->palco, em, sizeof(k->palco));
		k->mt = st.st_mtim;
		k->tam = st.st_size;
		k->ino = st.st_ino;
		k->sujo = false;
	} else {
		if (mkdir(pasta, 0755) != 0)
			goto falhou;
		if (r.pasta) {
			if (mkdir(em, 0755) != 0)
				goto falhou;
		} else {
			int fd = open(em, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
			if (fd < 0)
				goto falhou;
			close(fd);
		}
		struct iovec iov[6];
		int k = 0;
#define	PAR(a, b)	do { iov[k].iov_base = (void *)(uintptr_t)(a); iov[k++].iov_len = strlen(a) + 1; \
			     iov[k].iov_base = (void *)(uintptr_t)(b); iov[k++].iov_len = strlen(b) + 1; } while (0)
		PAR("fstype", "nullfs");
		PAR("fspath", em);
		PAR("from", r.real);
#undef PAR
		if (nmount(iov, (unsigned)k, (r.escrever ? 0 : MNT_RDONLY) | MNT_NOSUID |
		    MNT_NOEXEC) != 0) {
			syslog(LOG_ERR, "conceder %s em %s: %m", r.real, em);
			goto falhou;
		}
		/* O que foi montado é o que a pessoa abriu (o caminho não mudou). */
		if (stat(em, &st) != 0 || st.st_ino != r.ino) {
			(void)unmount(em, MNT_FORCE);
			snprintf(erro, nerro, "%s mudou no meio", r.real);
			return (false);
		}
	}
	snprintf(dentro, n, "/var/run/lume-docs/%d/%s", c->ndocs, nome);
	c->ndocs++;
	syslog(LOG_INFO, "%s: %s entrou na caixa (%s)", c->nome, r.real,
	    copia ? "uma cópia que volta" : r.escrever ? "lê e escreve" : "só lê");
	return (true);
falhou:
	snprintf(erro, nerro, "não montou %s na caixa", r.real);
	return (false);
}

static double
segundos(const struct timespec *a, const struct timespec *b)
{
	return ((double)(a->tv_sec - b->tv_sec) + (double)(a->tv_nsec - b->tv_nsec) / 1e9);
}

/* As cópias que mudaram voltam para os arquivos de verdade, depois de um
 * segundo quietas (TUDO: agora, todas as que mudaram; é o fim da caixa). */
static void
voltar_copias(struct caixa *c, const struct passwd *pw, bool tudo)
{
	struct timespec agora;
	clock_gettime(CLOCK_MONOTONIC, &agora);
	for (int i = 0; i < c->ncopias; i++) {
		struct copia *k = &c->copias[i];
		struct stat st;
		if (lstat(k->palco, &st) != 0 || !S_ISREG(st.st_mode))
			continue;	/* no meio de um renomear */
		if (st.st_ino != k->ino || st.st_size != k->tam ||
		    st.st_mtim.tv_sec != k->mt.tv_sec || st.st_mtim.tv_nsec != k->mt.tv_nsec) {
			k->sujo = true;
			k->quando = agora;
			k->ino = st.st_ino;
			k->tam = st.st_size;
			k->mt = st.st_mtim;
		}
		if (!k->sujo || (!tudo && segundos(&agora, &k->quando) < 1.0))
			continue;
		if (copiar_como_pessoa(pw, k->palco, k->real, false)) {
			k->sujo = false;
			syslog(LOG_INFO, "%s: %s salvo", c->nome, k->real);
		} else {
			syslog(LOG_WARNING, "%s: não salvou %s", c->nome, k->real);
			k->quando = agora;	/* tenta de novo daqui a pouco */
		}
	}
}

/* O barramento só desta caixa: sem serviços que se ativam sozinhos (o app
 * não sobe nada fora da jail), só o portal. */
static const char CONFIG_BARRAMENTO[] =
    "<!DOCTYPE busconfig PUBLIC \"-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN\"\n"
    " \"http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd\">\n"
    "<busconfig>\n"
    "  <type>session</type>\n"
    "  <keep_umask/>\n"
    "  <listen>unix:tmpdir=/tmp</listen>\n"
    "  <auth>EXTERNAL</auth>\n"
    "  <policy context=\"default\">\n"
    "    <allow send_destination=\"*\" eavesdrop=\"false\"/>\n"
    "    <allow eavesdrop=\"false\"/>\n"
    "    <allow own=\"*\"/>\n"
    "  </policy>\n"
    "  <limit name=\"max_connections_per_user\">64</limit>\n"
    "  <limit name=\"max_message_size\">1048576</limit>\n"
    "</busconfig>\n";

/* Espera uma linha num fd (até MS milissegundos). */
static bool
esperar_linha(int fd, int ms, char *linha, size_t n)
{
	size_t k = 0;
	while (k + 1 < n) {
		struct pollfd pf = { fd, POLLIN, 0 };
		if (poll(&pf, 1, ms) <= 0)
			return (false);
		if (read(fd, linha + k, 1) != 1)
			return (false);
		if (linha[k] == '\n') {
			linha[k] = '\0';
			return (true);
		}
		k++;
	}
	return (false);
}

/* Sobe o barramento da caixa e o lume-portal (como a pessoa, fora da jail).
 * Devolve falso (e a caixa segue sem portal) se faltar alguma coisa. */
static bool
subir_portal(struct caixa *c, const struct manifesto *m, const struct passwd *pw,
    const struct pedido_env *pe)
{
	char pasta[PATH_MAX], conf[PATH_MAX], end[PATH_MAX + 32], linha[PATH_MAX + 64];
	int pp[2], sp[2];

	if (access(PORTAL, X_OK) != 0 || access(DBUS_DAEMON, X_OK) != 0)
		return (false);
	snprintf(conf, sizeof(conf), "%s/var/run/lume-portal.conf", c->raiz);
	int fd = open(conf, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
	if (fd < 0)
		return (false);
	(void)write(fd, CONFIG_BARRAMENTO, sizeof(CONFIG_BARRAMENTO) - 1);
	close(fd);
	snprintf(pasta, sizeof(pasta), "%s/var/run/lume-portal", c->raiz);
	if (mkdir(pasta, 0700) != 0 || chown(pasta, pw->pw_uid, pw->pw_gid) != 0)
		return (false);
	snprintf(end, sizeof(end), "unix:path=%s/bus", pasta);

	/* O dbus-daemon: diz o endereço quando já está ouvindo. */
	if (pipe2(pp, O_CLOEXEC) != 0)
		return (false);
	c->barramento = fork();
	if (c->barramento == 0) {
		char a1[PATH_MAX + 32], a2[PATH_MAX + 48];
		if (!virar_pessoa(pw) || dup2(pp[1], 3) != 3)
			_exit(126);
		closefrom(4);
		snprintf(a1, sizeof(a1), "--config-file=%s", conf);
		snprintf(a2, sizeof(a2), "--address=%s", end);
		char *env[] = { E_PATH_CURTO, NULL };
		execle(DBUS_DAEMON, "dbus-daemon", a1, a2, "--nofork", "--nopidfile",
		    "--print-address=3", (char *)NULL, env);
		_exit(127);
	}
	close(pp[1]);
	bool ouviu = c->barramento > 0 && esperar_linha(pp[0], 5000, linha, sizeof(linha));
	close(pp[0]);
	if (!ouviu) {
		syslog(LOG_WARNING, "%s: o barramento da caixa não subiu", m->id);
		return (false);
	}

	/* O lume-portal: os pedidos vêm pelo socket. */
	if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sp) != 0)
		return (false);
	c->portal = fork();
	if (c->portal == 0) {
		char *env[MAX_ENV + 16], h[PATH_MAX + 8], us[64], b[PATH_MAX + 64], ap[96];
		int ne = 0;
		if (!virar_pessoa(pw) || dup2(sp[1], 3) != 3)
			_exit(126);
		closefrom(4);
		snprintf(h, sizeof(h), "HOME=%s", pw->pw_dir);
		snprintf(us, sizeof(us), "USER=%s", pw->pw_name);
		snprintf(b, sizeof(b), "LUME_PORTAL_BARRAMENTO=%s", end);
		snprintf(ap, sizeof(ap), "LUME_PORTAL_APP=%s", m->nome[0] ? m->nome : m->id);
		env[ne++] = h;
		env[ne++] = us;
		env[ne++] = b;
		env[ne++] = ap;
		env[ne++] = E_PORTAL_FD;
		env[ne++] = E_PATH_CURTO;
		for (int i = 0; i < pe->nenv && ne < MAX_ENV + 14; i++)
			if (strncmp(pe->env[i], "DBUS_SESSION_BUS_ADDRESS=", 25) != 0)
				env[ne++] = pe->env[i];
		env[ne] = NULL;
		if (chdir(pw->pw_dir) != 0)
			(void)chdir("/");
		execle(PORTAL, "lume-portal", (char *)NULL, env);
		_exit(127);
	}
	close(sp[1]);
	if (c->portal < 0 || !esperar_linha(sp[0], 8000, linha, sizeof(linha)) ||
	    strcmp(linha, "pronto") != 0) {
		syslog(LOG_WARNING, "%s: o lume-portal não subiu", m->id);
		close(sp[0]);
		return (false);
	}
	c->portal_fd = sp[0];
	return (true);
}

/* Um pedido do lume-portal: "abrir CAMINHO" ou "salvar CAMINHO". */
static void
atender_portal(struct caixa *c, const struct passwd *pw, char *buf, size_t *n)
{
	ssize_t r = read(c->portal_fd, buf + *n, 4096 - 1 - *n);
	if (r <= 0) {
		close(c->portal_fd);
		c->portal_fd = -1;
		return;
	}
	*n += (size_t)r;
	buf[*n] = '\0';
	char *nl;
	while ((nl = strchr(buf, '\n')) != NULL) {
		*nl = '\0';
		char dentro[PATH_MAX], erro[PATH_MAX + 64] = "";
		const bool abrir = strncmp(buf, "abrir /", 7) == 0;
		if (abrir || strncmp(buf, "salvar /", 8) == 0) {
			if (conceder(c, pw, buf + (abrir ? 6 : 7), abrir ? ABRIR : SALVAR, dentro,
			    sizeof(dentro), erro, sizeof(erro)))
				dprintf(c->portal_fd, "ok %s\n", dentro);
			else
				dprintf(c->portal_fd, "erro %s\n", erro);
		} else {
			dprintf(c->portal_fd, "erro pedido desconhecido\n");
		}
		*n -= (size_t)(nl + 1 - buf);
		memmove(buf, nl + 1, *n + 1);
	}
	if (*n >= 4096 - 1) {
		close(c->portal_fd);
		c->portal_fd = -1;
	}
}

static void
descer_portal(struct caixa *c)
{
	if (c->portal_fd >= 0)
		close(c->portal_fd);
	c->portal_fd = -1;
	if (c->portal > 0) {
		kill(c->portal, SIGTERM);
		waitpid(c->portal, NULL, 0);
	}
	if (c->barramento > 0) {
		kill(c->barramento, SIGTERM);
		waitpid(c->barramento, NULL, 0);
	}
	c->portal = c->barramento = 0;
}

/* --- o serviço: atender um pedido ------------------------------------------ */

struct pedido {
	char app[64];
	char *args[MAX_ARGS];
	bool doc[MAX_ARGS];	/* o argumento é um arquivo a pôr na caixa */
	int nargs;
	char *env[MAX_ENV];
	int nenv;
	int fds[3];
};

static bool
ler_pedido(int s, uid_t *uid, struct pedido *p)
{
	char buf[16384];
	size_t n = 0;
	bool cliente = false, fim = false;

	p->fds[0] = p->fds[1] = p->fds[2] = -1;
	while (!fim) {
		struct msghdr msg = { 0 };
		struct iovec iov = { buf + n, sizeof(buf) - 1 - n };
		union {
			struct cmsghdr h;
			char espaco[CMSG_SPACE(sizeof(int) * 3)];
		} u;
		if (iov.iov_len == 0)
			return (false);
		msg.msg_iov = &iov;
		msg.msg_iovlen = 1;
		msg.msg_control = u.espaco;
		msg.msg_controllen = sizeof(u.espaco);
		ssize_t r = recvmsg(s, &msg, MSG_CMSG_CLOEXEC);
		if (r <= 0)
			return (false);
		struct cmsghdr *cm = CMSG_FIRSTHDR(&msg);
		if (cm != NULL && cm->cmsg_type == SCM_RIGHTS) {
			int k = (int)((cm->cmsg_len - CMSG_LEN(0)) / sizeof(int));
			int fds[3];
			memcpy(fds, CMSG_DATA(cm), sizeof(int) * (size_t)MIN(k, 3));
			for (int i = 0; i < MIN(k, 3); i++)
				p->fds[i] = fds[i];
		}
		n += (size_t)r;
		buf[n] = '\0';
		char *nl;
		while ((nl = strchr(buf, '\n')) != NULL) {
			*nl = '\0';
			unsigned u2, g;
			int pid;
			if (!cliente) {
				if (sscanf(buf, "cliente %u %u %d", &u2, &g, &pid) != 3)
					return (false);
				*uid = (uid_t)u2;
				cliente = true;
			} else if (strncmp(buf, "abrir ", 6) == 0) {
				strlcpy(p->app, buf + 6, sizeof(p->app));
			} else if (strncmp(buf, "arg ", 4) == 0 && p->nargs < MAX_ARGS - 1) {
				p->args[p->nargs++] = strdup(buf + 4);
			} else if (strncmp(buf, "doc /", 5) == 0 && p->nargs < MAX_ARGS - 1) {
				p->doc[p->nargs] = true;
				p->args[p->nargs++] = strdup(buf + 4);
			} else if (strncmp(buf, "env ", 4) == 0 && p->nenv < MAX_ENV - 1 &&
			    variavel_passa(buf + 4)) {
				p->env[p->nenv++] = strdup(buf + 4);
			} else if (strcmp(buf, "fim") == 0) {
				fim = true;
			}
			n -= (size_t)(nl + 1 - buf);
			memmove(buf, nl + 1, n + 1);
		}
	}
	return (cliente && nome_valido(p->app));
}

static const char *
env_de(const struct pedido *p, const char *nome)
{
	size_t l = strlen(nome);
	for (int i = 0; i < p->nenv; i++)
		if (strncmp(p->env[i], nome, l) == 0 && p->env[i][l] == '=')
			return (p->env[i] + l + 1);
	return (NULL);
}

static void
atender(int s)
{
	struct pedido p = { .nargs = 0 };
	struct manifesto m, u;
	struct copia copias[MAX_DOCS];
	struct caixa c = { .jid = -1, .portal_fd = -1, .copias = copias };
	char erro[512] = "", xauth[64] = "";
	uid_t uid = (uid_t)-1;

	if (!ler_pedido(s, &uid, &p)) {
		dprintf(s, "erro: pedido com defeito\n");
		return;
	}
	struct passwd *pw = getpwuid(uid);
	if (pw == NULL || uid == 0) {
		dprintf(s, "erro: o usuário %u não existe (ou é o root)\n", (unsigned)uid);
		return;
	}
	if (!ler_efetivo(p.app, pw, &m, &u, erro, sizeof(erro))) {
		dprintf(s, "erro: %s\n", erro);
		return;
	}
	snprintf(c.nome, sizeof(c.nome), "lume-%u-%s-%d", (unsigned)uid, m.id, (int)getpid());
	for (char *q = c.nome; *q; q++)
		if (*q == '.')
			*q = '_';
	snprintf(c.raiz, sizeof(c.raiz), "%s/%s", CAIXAS, c.nome);
	const char *runtime = env_de(&p, "XDG_RUNTIME_DIR");
	if (!montar_caixa(&c, &m, pw, runtime, xauth, sizeof(xauth), erro, sizeof(erro))) {
		dprintf(s, "erro: %s\n", erro);
		return;
	}
	syslog(LOG_INFO, "%s: caixa %d para %s (rede %s, gpu %s, som %s)", m.id, c.jid,
	    pw->pw_name, m.rede ? "sim" : "não", m.gpu ? "sim" : "não", m.som ? "sim" : "não");

	/* Os arquivos dados como argumento entram na caixa (o app recebe o
	 * caminho de dentro; o que não entrar vai como veio). */
	for (int i = 0; i < p.nargs; i++) {
		char dentro[PATH_MAX], e2[PATH_MAX + 64];
		if (p.doc[i] && conceder(&c, pw, p.args[i], ABRIR, dentro, sizeof(dentro), e2,
		    sizeof(e2))) {
			free(p.args[i]);
			p.args[i] = strdup(dentro);
		}
	}
	/* O seletor de arquivos (sem o D-Bus da sessão: com ele, o app já fala
	 * com o portal de verdade, e o manifesto disse que pode). */
	struct pedido_env pe = { p.env, p.nenv };
	bool portal = !m.dbus && m.x11 && subir_portal(&c, &m, pw, &pe);

	pid_t app = fork();
	if (app == 0) {
		/* O app: dentro da jail, com o usuário (e os grupos dele, menos os
		 * de administração). */
		if (jail_attach(c.jid) != 0 || !virar_pessoa(pw))
			_exit(126);
		for (int i = 0; i < 3; i++)
			if (p.fds[i] >= 0)
				dup2(p.fds[i], i);
		closefrom(3);
		char *env[MAX_ENV + 24];
		int ne = 0;
		char h[PATH_MAX + 8], us[64], ln[64], cx[96], xa[96];
		snprintf(h, sizeof(h), "HOME=%s", pw->pw_dir);
		snprintf(us, sizeof(us), "USER=%s", pw->pw_name);
		snprintf(ln, sizeof(ln), "LOGNAME=%s", pw->pw_name);
		snprintf(cx, sizeof(cx), "LUME_CAIXA=%s", m.id);
		env[ne++] = h;
		env[ne++] = us;
		env[ne++] = ln;
		env[ne++] = cx;
		env[ne++] = E_SHELL;
		env[ne++] = portal ? E_PATH_PORTAL : E_PATH;
		if (xauth[0]) {
			snprintf(xa, sizeof(xa), "XAUTHORITY=%s", xauth);
			env[ne++] = xa;
		}
		const char *tema = env_de(&p, "QT_QPA_PLATFORMTHEME");
		for (int i = 0; i < p.nenv; i++) {
			if (strncmp(p.env[i], "XAUTHORITY=", 11) == 0)
				continue;
			if (!m.dbus && strncmp(p.env[i], "DBUS_SESSION_BUS_ADDRESS=", 25) == 0)
				continue;
			if (portal && (strncmp(p.env[i], "QT_QPA_PLATFORMTHEME=", 21) == 0 ||
			    strncmp(p.env[i], "BROWSER=", 8) == 0 || strncmp(p.env[i], "PATH=", 5) == 0))
				continue;
			env[ne++] = p.env[i];
		}
		if (portal) {
			/* O barramento da caixa, e os toolkits usando o portal. */
			env[ne++] = E_BARRAMENTO;
			env[ne++] = E_GTK;
			env[ne++] = E_GDK;
			env[ne++] = E_PLASMA;
			env[ne++] = E_BROWSER;
			env[ne++] = (tema != NULL && strcmp(tema, "kde") == 0) ?
			    E_TEMA_KDE : E_TEMA_PORTAL;
		}
		env[ne] = NULL;
		char *argv[MAX_ARGS + 2];
		int na = 0;
		argv[na++] = m.comando;
		for (int i = 0; i < p.nargs; i++)
			argv[na++] = p.args[i];
		argv[na] = NULL;
		if (chdir(pw->pw_dir) != 0)
			(void)chdir("/");
		extern char **environ;
		environ = env;
		execvp(m.comando, argv);
		dprintf(2, "lume-caixa: %s: %s\n", m.comando, strerror(errno));
		_exit(127);
	}
	for (int i = 0; i < 3; i++)
		if (p.fds[i] >= 0)
			close(p.fds[i]);
	if (app < 0) {
		dprintf(s, "erro: fork\n");
		descer_portal(&c);
		tirar_caixa(&c);
		return;
	}
	dprintf(s, "ok %d\n", c.jid);

	/* Espera o app sair, ou quem pediu ir embora (fecha a caixa). */
	int codigo = -1;
	char pbuf[4096];
	size_t pn = 0;
	for (;;) {
		int st;
		pid_t r = waitpid(app, &st, WNOHANG);
		if (r == app) {
			codigo = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
			break;
		}
		struct pollfd pf[2] = { { s, POLLIN, 0 }, { c.portal_fd, POLLIN, 0 } };
		if (poll(pf, c.portal_fd >= 0 ? 2 : 1, 300) > 0) {
			char lixo[64];
			if ((pf[0].revents & (POLLHUP | POLLERR)) ||
			    ((pf[0].revents & POLLIN) && read(s, lixo, sizeof(lixo)) <= 0)) {
				kill(app, SIGTERM);
				break;
			}
			if (c.portal_fd >= 0 && (pf[1].revents & (POLLIN | POLLHUP | POLLERR)))
				atender_portal(&c, pw, pbuf, &pn);
		}
		voltar_copias(&c, pw, false);
	}
	descer_portal(&c);
	voltar_copias(&c, pw, true);
	tirar_caixa(&c);
	waitpid(app, NULL, WNOHANG);
	if (codigo >= 0)
		dprintf(s, "saiu %d\n", codigo);
	syslog(LOG_INFO, "%s: caixa de %s fechada (%d)", m.id, pw->pw_name, codigo);
}

/* Caixas que ficaram de uma vez anterior (o serviço caiu): tira as jails e
 * desmonta tudo debaixo de /var/run/lume-caixa. */
static void
limpar_restos(void)
{
	struct statfs *mnt;
	int n = getmntinfo(&mnt, MNT_NOWAIT);
	size_t l = strlen(CAIXAS);

	/* As jails: pelo nome. */
	char nome[MAXHOSTNAMELEN], ultimo[16];
	snprintf(ultimo, sizeof(ultimo), "0");
	for (;;) {
		int jid = jail_getv(0, "lastjid", ultimo, "name", nome, NULL);
		if (jid <= 0)
			break;
		snprintf(ultimo, sizeof(ultimo), "%d", jid);
		if (strncmp(nome, "lume-", 5) == 0) {
			jail_remove(jid);
			char r[256];
			snprintf(r, sizeof(r), "jail:%s", nome);
			rctl_remove_rule(r, strlen(r) + 1, NULL, 0);
		}
	}
	for (int i = n - 1; i >= 0; i--)
		if (strncmp(mnt[i].f_mntonname, CAIXAS, l) == 0 && mnt[i].f_mntonname[l] == '/')
			(void)unmount(mnt[i].f_mntonname, MNT_FORCE);
	DIR *d = opendir(CAIXAS);
	if (d != NULL) {
		struct dirent *e;
		while ((e = readdir(d)) != NULL)
			if (e->d_name[0] != '.')
				(void)unlinkat(dirfd(d), e->d_name, AT_REMOVEDIR);
		closedir(d);
	}
}

static void
filho_saiu(int s)
{
	(void)s;
	int e = errno;
	while (waitpid(-1, NULL, WNOHANG) > 0)
		;
	errno = e;
}

static int
servir(void)
{
	struct sockaddr_un sun = { .sun_family = AF_UNIX };
	int l;

	servidor = true;
	openlog("lume-caixa", LOG_PID, LOG_DAEMON);
	if (geteuid() != 0)
		errx(1, "--servir é para o vigia (root)");
	signal(SIGPIPE, SIG_IGN);
	signal(SIGCHLD, filho_saiu);
	limpar_restos();
	if ((l = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0)) < 0)
		err(1, "socket");
	strlcpy(sun.sun_path, SOCKET, sizeof(sun.sun_path));
	unlink(SOCKET);
	umask(077);
	if (bind(l, (struct sockaddr *)&sun, SUN_LEN(&sun)) != 0 || listen(l, 16) != 0) {
		syslog(LOG_ERR, "%s: %m", SOCKET);
		return (1);
	}
	umask(022);
	for (;;) {
		uid_t uid;
		gid_t gid;
		int c = accept4(l, NULL, NULL, SOCK_CLOEXEC);
		if (c < 0)
			continue;
		/* Só o vigia (root) conecta: ele diz quem é o cliente. */
		if (getpeereid(c, &uid, &gid) != 0 || uid != 0) {
			close(c);
			continue;
		}
		pid_t p = fork();
		if (p == 0) {
			close(l);
			signal(SIGCHLD, SIG_DFL);
			atender(c);
			_exit(0);
		}
		close(c);
	}
}

/* --- o que a pessoa vê e muda ---------------------------------------------- */

/* Um rótulo alinhado (em letras, não em bytes: "vídeo" tem 6 bytes). */
static void
rotulo(const char *r)
{
	int letras = 0;
	for (const char *p = r; *p; p++)
		if ((*p & 0xc0) != 0x80)
			letras++;
	printf("  %s%*s", r, 13 - letras, "");
}

static void
mostrar_um(const char *titulo, const struct manifesto *m, bool so_ditas)
{
	printf("%s:\n", titulo);
	if (!so_ditas || m->tem[K_PASTAS]) {
		rotulo("pastas");
		bool alguma = false;
		for (size_t i = 0; i < NPASTAS; i++)
			if (m->pastas[i]) {
				printf("%s%s%s", alguma ? ", " : "", PASTAS[i].nome,
				    m->pastas[i] == 1 ? " (só leitura)" : "");
				alguma = true;
			}
		printf("%s\n", alguma ? "" : "nenhuma (só a pasta própria do app)");
	}
#define	SIMNAO(k, campo, r) \
	if (!so_ditas || m->tem[k]) { rotulo(r); printf("%s\n", m->campo ? "sim" : "não"); }
	SIMNAO(K_REDE, rede, "internet");
	SIMNAO(K_GPU, gpu, "vídeo");
	SIMNAO(K_SOM, som, "som");
	SIMNAO(K_CAMERA, camera, "câmera");
	SIMNAO(K_X11, x11, "x11");
	SIMNAO(K_DBUS, dbus, "dbus");
#undef SIMNAO
	if (!so_ditas || m->tem[K_MEMORIA]) {
		if (m->memoria)
			{ rotulo("memória"); printf("%lld MB\n", m->memoria / (1024 * 1024)); }
		else
			{ rotulo("memória"); printf("sem teto\n"); }
	}
	if (!so_ditas || m->tem[K_CPU]) {
		if (m->cpu)
			{ rotulo("processador"); printf("%d%%\n", m->cpu); }
		else
			{ rotulo("processador"); printf("sem teto\n"); }
	}
	if (!so_ditas || m->tem[K_PROCESSOS]) {
		if (m->processos)
			{ rotulo("processos"); printf("%d\n", m->processos); }
		else
			{ rotulo("processos"); printf("sem teto\n"); }
	}
}

static struct passwd *
eu(void)
{
	struct passwd *pw = getpwuid(getuid());
	if (pw == NULL)
		errx(1, "quem é você?");
	return (pw);
}

static int
cmd_lista(void)
{
	DIR *d = opendir(PERMISSOES);
	struct dirent *e;
	char erro[512];
	int n = 0;

	if (d == NULL) {
		printf("Nenhum app com manifesto.\n");
		return (0);
	}
	while ((e = readdir(d)) != NULL) {
		char app[64];
		size_t l = strlen(e->d_name);
		if (l < 6 || strcmp(e->d_name + l - 5, ".toml") != 0 || l - 5 >= sizeof(app))
			continue;
		memcpy(app, e->d_name, l - 5);
		app[l - 5] = '\0';
		struct manifesto m;
		if (!nome_valido(app) || !ler_teto(app, &m, erro, sizeof(erro)))
			continue;
		char c[PATH_MAX];
		snprintf(c, sizeof(c), "%s/%s", ATALHOS, m.desktop);
		printf("%-20s %-28s %s\n", app, m.nome,
		    m.desktop[0] && access(c, F_OK) == 0 ? "na caixa" : "fora da caixa");
		n++;
	}
	closedir(d);
	if (n == 0)
		printf("Nenhum app com manifesto.\n");
	return (0);
}

static int
cmd_mostrar(const char *app)
{
	struct manifesto teto, ef, u;
	char erro[512];
	struct passwd *pw = eu();

	if (!nome_valido(app))
		errx(2, "nome de app inválido: %s", app);
	if (!ler_teto(app, &teto, erro, sizeof(erro)))
		errx(1, "%s", erro);
	if (!ler_efetivo(app, pw, &ef, &u, erro, sizeof(erro)))
		errx(1, "%s", erro);
	printf("%s (%s)\n\n", teto.nome, app);
	mostrar_um("O que o app pode (o teto, do sistema)", &teto, false);
	bool disse = false;
	for (size_t i = 0; i < sizeof(u.tem) / sizeof(u.tem[0]); i++)
		disse |= u.tem[i];
	if (disse) {
		printf("\n");
		mostrar_um("O que você apertou (~/.config/lume/permissoes)", &u, true);
		printf("\n");
		mostrar_um("O que vale", &ef, false);
	}
	if (!racct_ligado() && (ef.memoria || ef.cpu || ef.processos))
		printf("\n(Os tetos de memória e processador só valem com "
		    "kern.racct.enable=1 no /boot/loader.conf.)\n");
	return (0);
}

/* Escreve o arquivo da pessoa com as chaves que ela disse. */
static void
gravar_da_pessoa(const char *caminho, const struct manifesto *u)
{
	char tmp[PATH_MAX];
	snprintf(tmp, sizeof(tmp), "%s.novo", caminho);
	FILE *f = fopen(tmp, "w");
	if (f == NULL)
		err(1, "%s", tmp);
	fprintf(f, "# O que você apertou neste app (lume caixa mostrar %s).\n"
	    "# Só vale o que fica dentro do que o sistema deixa.\n", u->nome);
	if (u->tem[K_PASTAS]) {
		fprintf(f, "pastas = [");
		bool p = false;
		for (size_t i = 0; i < NPASTAS; i++)
			if (u->pastas[i]) {
				fprintf(f, "%s\"%s%s\"", p ? ", " : "", PASTAS[i].nome,
				    u->pastas[i] == 1 ? ":leitura" : "");
				p = true;
			}
		fprintf(f, "]\n");
	}
#define	B(k, campo) if (u->tem[k]) fprintf(f, "%s = %s\n", #campo, u->campo ? "true" : "false")
	B(K_REDE, rede);
	B(K_GPU, gpu);
	B(K_SOM, som);
	B(K_CAMERA, camera);
	B(K_X11, x11);
	B(K_DBUS, dbus);
#undef B
	if (u->tem[K_MEMORIA])
		fprintf(f, "memoria = \"%lldM\"\n", u->memoria / (1024 * 1024));
	if (u->tem[K_CPU])
		fprintf(f, "cpu = %d\n", u->cpu);
	if (u->tem[K_PROCESSOS])
		fprintf(f, "processos = %d\n", u->processos);
	if (fclose(f) != 0 || rename(tmp, caminho) != 0)
		err(1, "%s", caminho);
}

static int
cmd_apertar(const char *app, const char *chave, const char *valor)
{
	struct manifesto teto, u;
	char c[PATH_MAX], erro[512], linha[256];
	struct passwd *pw = eu();

	if (!nome_valido(app))
		errx(2, "nome de app inválido: %s", app);
	if (getuid() == 0)
		errx(2, "o root não usa a caixa; rode como a pessoa");
	if (!ler_teto(app, &teto, erro, sizeof(erro)))
		errx(1, "%s", erro);
	padrao(&u, app);
	snprintf(c, sizeof(c), "%s/.config/lume/permissoes/%s.toml", pw->pw_dir, app);
	int fd = abrir_da_pessoa(c, pw->pw_uid);
	if (fd >= 0 && !ler_manifesto(fd, &u, erro, sizeof(erro)))
		errx(1, "%s: %s com defeito", c, erro);
	strlcpy(u.nome, app, sizeof(u.nome));
	if (strcmp(chave, "esquecer") == 0) {
		unlink(c);
		printf("%s volta ao que o sistema deixa.\n", app);
		return (0);
	}
	/* A chave "pastas" recebe a lista separada por vírgulas. */
	if (strcmp(chave, "pastas") == 0) {
		char lista[200], *ctx;
		strlcpy(lista, valor, sizeof(lista));
		snprintf(linha, sizeof(linha), "pastas = [");
		bool p = false;
		for (char *t = strtok_r(lista, ",", &ctx); t; t = strtok_r(NULL, ",", &ctx)) {
			t = aparar(t);
			if (*t == '\0' || strcmp(t, "nenhuma") == 0)
				continue;
			strlcat(linha, p ? ", \"" : "\"", sizeof(linha));
			strlcat(linha, t, sizeof(linha));
			strlcat(linha, "\"", sizeof(linha));
			p = true;
		}
		strlcat(linha, "]\n", sizeof(linha));
	} else if (strcmp(chave, "memoria") == 0) {
		snprintf(linha, sizeof(linha), "memoria = \"%s\"\n", valor);
	} else {
		snprintf(linha, sizeof(linha), "%s = %s\n", chave, valor);
	}
	int p[2];
	if (pipe(p) != 0)
		err(1, "pipe");
	(void)write(p[1], linha, strlen(linha));
	close(p[1]);
	if (!ler_manifesto(p[0], &u, erro, sizeof(erro)))
		errx(2, "valor inválido para %s: %s", chave, valor);
	snprintf(linha, sizeof(linha), "%s/.config", pw->pw_dir);
	mkdir(linha, 0755);
	strlcat(linha, "/lume", sizeof(linha));
	mkdir(linha, 0755);
	strlcat(linha, "/permissoes", sizeof(linha));
	mkdir(linha, 0755);
	gravar_da_pessoa(c, &u);
	apertar(&teto, &u);
	printf("Feito. Na próxima vez que abrir, %s:\n", app);
	mostrar_um("vale", &teto, false);
	return (0);
}

/* --- ligar e desligar: o menu abre o app pela caixa ------------------------ */

static bool
achar_desktop(const char *nome, char *saida, size_t n)
{
	static const char *dirs[] = { "/usr/local/share/applications",
	    "/usr/share/applications", NULL };
	for (int i = 0; dirs[i]; i++) {
		snprintf(saida, n, "%s/%s", dirs[i], nome);
		if (access(saida, R_OK) == 0)
			return (true);
	}
	return (false);
}

static int
cmd_ligar(const char *app, bool ligar)
{
	struct manifesto m;
	char erro[512], orig[PATH_MAX], dst[PATH_MAX], linha[4096];

	if (!nome_valido(app))
		errx(2, "nome de app inválido: %s", app);
	if (geteuid() != 0)
		errx(1, "ligar e desligar são para o root (use: doas lume caixa ...)");
	if (!ler_teto(app, &m, erro, sizeof(erro)))
		errx(1, "%s", erro);
	if (m.desktop[0] == '\0' || strchr(m.desktop, '/') != NULL)
		errx(1, "o manifesto de %s não diz o atalho (desktop)", app);
	snprintf(dst, sizeof(dst), "%s/%s", ATALHOS, m.desktop);
	if (!ligar) {
		if (unlink(dst) != 0 && errno != ENOENT)
			err(1, "%s", dst);
		printf("%s abre fora da caixa.\n", m.nome);
		return (0);
	}
	if (!achar_desktop(m.desktop, orig, sizeof(orig)))
		errx(1, "o atalho %s não existe (o app está instalado?)", m.desktop);
	criar_pastas(ATALHOS, 0755);
	FILE *in = fopen(orig, "r");
	char tmp[PATH_MAX];
	snprintf(tmp, sizeof(tmp), "%s.novo", dst);
	FILE *out = fopen(tmp, "w");
	if (in == NULL || out == NULL)
		err(1, "%s", in == NULL ? orig : tmp);
	/* Cada Exec= (o principal e as ações) passa pela caixa: o primeiro
	 * pedaço (o programa) sai, os argumentos ficam. */
	while (fgets(linha, sizeof(linha), in) != NULL) {
		if (strncmp(linha, "TryExec=", 8) == 0 || strncmp(linha, "DBusActivatable=", 16) == 0)
			continue;
		if (strncmp(linha, "Exec=", 5) == 0) {
			char *resto = linha + 5;
			while (*resto && !isspace((unsigned char)*resto)) {
				if (*resto == '"') {	/* programa entre aspas */
					char *q = strchr(resto + 1, '"');
					resto = q ? q + 1 : resto + strlen(resto);
				} else {
					resto++;
				}
			}
			fprintf(out, "Exec=/usr/sbin/lume-caixa %s%s", app,
			    *resto ? resto : "\n");
			continue;
		}
		fputs(linha, out);
	}
	fprintf(out, "X-Lume-Caixa=%s\n", app);
	fclose(in);
	if (fclose(out) != 0 || rename(tmp, dst) != 0)
		err(1, "%s", dst);
	chmod(dst, 0644);
	printf("%s abre na caixa (o menu passa a usar a caixa na próxima sessão).\n", m.nome);
	return (0);
}

static void
uso(void)
{
	fprintf(stderr,
	    "uso: lume caixa APP [ARGUMENTOS...]   abre o app na caixa\n"
	    "     lume caixa lista                 os apps com manifesto\n"
	    "     lume caixa mostrar APP           o que o app pode\n"
	    "     lume caixa apertar APP CHAVE VALOR\n"
	    "                                      tira uma permissão (rede false,\n"
	    "                                      pastas documentos:leitura, memoria 1G...)\n"
	    "     lume caixa apertar APP esquecer  volta ao que o sistema deixa\n"
	    "     lume caixa ligar|desligar APP    o menu abre o app pela caixa (root)\n");
	exit(2);
}

int
main(int argc, char **argv)
{
	if (argc < 2)
		uso();
	if (strcmp(argv[1], "--servir") == 0 && argc == 2)
		return (servir());
	if (strcmp(argv[1], "lista") == 0 && argc == 2)
		return (cmd_lista());
	if (strcmp(argv[1], "mostrar") == 0 && argc == 3)
		return (cmd_mostrar(argv[2]));
	if (strcmp(argv[1], "apertar") == 0 && (argc == 5 ||
	    (argc == 4 && strcmp(argv[3], "esquecer") == 0)))
		return (cmd_apertar(argv[2], argv[3], argc == 5 ? argv[4] : ""));
	if ((strcmp(argv[1], "ligar") == 0 || strcmp(argv[1], "desligar") == 0) && argc == 3)
		return (cmd_ligar(argv[2], argv[1][0] == 'l'));
	if (argv[1][0] == '-')
		uso();
	if (getuid() == 0)
		errx(2, "o root não usa a caixa; abra o app como a pessoa");
	return (cliente(argv[1], argc - 2, argv + 2));
}
