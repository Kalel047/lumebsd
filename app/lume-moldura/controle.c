/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * O controle do lume-moldura: um socket ao lado do socket do Wayland
 * ($XDG_RUNTIME_DIR/<socket>.lume), com pedidos de uma linha. Serve para
 * os testes (e para scripts): uma foto da tela, a lista das janelas, o
 * ponteiro e as teclas de mentira, abrir um programa. A mesma linha de
 * comando do lume-moldura é o cliente (--foto, --janelas, --tecla...).
 *
 * Só o dono abre o socket (0600, numa pasta 0700 do dono: a moldura
 * confere e corrige a pasta). O "destravar" (soltar a tela bloqueada sem o
 * programa de bloqueio) ainda confere quem está do outro lado: o mesmo
 * usuário da moldura, e ninguém mais (nem o root).
 *
 * Aqui também: a configuração (~/.config/lume/moldura) e lançar programas.
 */
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "moldura.h"
#include "papel.h"

/* --- lançar programas ------------------------------------------------------ */

void
lancar(struct moldura *m, const char *comando)
{
	(void)m;
	if (comando == NULL || !*comando)
		return;
	pid_t p = fork();
	if (p == 0) {
		setsid();
		sigset_t tudo;
		sigemptyset(&tudo);
		sigprocmask(SIG_SETMASK, &tudo, NULL);
		signal(SIGPIPE, SIG_DFL);
		int nulo = open("/dev/null", O_RDONLY);
		if (nulo >= 0) {
			dup2(nulo, 0);
			close(nulo);
		}
		execl("/bin/sh", "sh", "-c", comando, (char *)NULL);
		_exit(127);
	}
}

/* --- a configuração --------------------------------------------------------- */

static const char *EXCECOES[] = {
	/* fotos, vídeo, edição de imagem e jogos: a cor é o trabalho (a mesma
	 * lista do filtro do KWin, o lume-tinta) */
	"gwenview", "showfoto", "digikam", "darktable", "rawtherapee", "shotwell", "eog",
	"loupe", "nomacs", "qimgv", "imv", "vlc", "mpv", "haruna", "celluloid", "totem",
	"smplayer", "kaffeine", "dragon", "elisa", "kodi", "gimp", "krita", "inkscape",
	"kolourpaint", "kdenlive", "shotcut", "openshot", "obs", "blender", "scribus",
	"steam", "retroarch", "dolphin-emu", "pcsx2", "ppsspp", "minecraft",
};

static bool
no_caminho(const char *prog)
{
	const char *path = getenv("PATH");
	char copia[2048], c[PATH_MAX];
	if (path == NULL)
		path = "/bin:/usr/bin:/usr/local/bin";
	snprintf(copia, sizeof(copia), "%s", path);
	for (char *ctx, *p = strtok_r(copia, ":", &ctx); p; p = strtok_r(NULL, ":", &ctx)) {
		snprintf(c, sizeof(c), "%s/%s", p, prog);
		if (access(c, X_OK) == 0)
			return true;
	}
	return false;
}

/* O teclado da sessão gráfica: o que o "lume configurar" escreveu para o X. */
static void
teclado_do_sistema(struct moldura *m)
{
	const char *e = getenv("XKB_DEFAULT_LAYOUT");
	if (e != NULL) {
		snprintf(m->teclado, sizeof(m->teclado), "%s", e);
		if ((e = getenv("XKB_DEFAULT_VARIANT")) != NULL)
			snprintf(m->variante, sizeof(m->variante), "%s", e);
		return;
	}
	FILE *f = fopen("/usr/local/etc/X11/xorg.conf.d/00-lume-teclado.conf", "r");
	char linha[256];
	if (f == NULL)
		return;
	while (fgets(linha, sizeof(linha), f) != NULL) {
		char *q, *v;
		if ((q = strstr(linha, "\"XkbLayout\"")) != NULL || (q = strstr(linha, "\"XkbVariant\"")) != NULL) {
			bool layout = strstr(linha, "XkbLayout") != NULL;
			v = strchr(q + 3, '"');
			if (v == NULL || (v = strchr(v + 1, '"')) == NULL)
				continue;
			v++;
			char *fim = strchr(v, '"');
			if (fim == NULL)
				continue;
			*fim = '\0';
			if (layout)
				snprintf(m->teclado, sizeof(m->teclado), "%s", v);
			else
				snprintf(m->variante, sizeof(m->variante), "%s", v);
		}
	}
	fclose(f);
}

static void
ler_config(struct moldura *m, const char *caminho)
{
	FILE *f = fopen(caminho, "r");
	char linha[512];
	if (f == NULL)
		return;
	while (fgets(linha, sizeof(linha), f) != NULL) {
		char *k = linha, *v;
		while (isspace((unsigned char)*k))
			k++;
		if (*k == '#' || *k == '\0' || (v = strchr(k, '=')) == NULL)
			continue;
		*v++ = '\0';
		for (char *e = v + strlen(v); e > v && isspace((unsigned char)e[-1]); )
			*--e = '\0';
		while (isspace((unsigned char)*v))
			v++;
		for (char *e = k + strlen(k); e > k && isspace((unsigned char)e[-1]); )
			*--e = '\0';
		if (strcmp(k, "teclado") == 0)
			snprintf(m->teclado, sizeof(m->teclado), "%s", v);
		else if (strcmp(k, "variante") == 0)
			snprintf(m->variante, sizeof(m->variante), "%s", v);
		else if (strcmp(k, "terminal") == 0)
			snprintf(m->terminal, sizeof(m->terminal), "%s", v);
		else if (strcmp(k, "tinta") == 0) {
			m->tinta = strtof(v, NULL);
			m->tinta_ligada = m->tinta > 0;
		} else if (strcmp(k, "grao") == 0)
			m->grao = strtof(v, NULL);
		else if (strcmp(k, "viscosidade") == 0)
			m->viscosidade = strtof(v, NULL);
		else if (strcmp(k, "escala") == 0)
			m->escala_config = strcmp(v, "auto") == 0 ? 0 : telas_arredondar(strtof(v, NULL));
		else if (strncmp(k, "escala.", 7) == 0 && k[7] && m->nescalas < 7) {
			/* A escala de um monitor: escala.HDMI-A-1 = 1.25 */
			snprintf(m->escala_nome[m->nescalas], sizeof(m->escala_nome[0]), "%s", k + 7);
			m->escala_valor[m->nescalas++] = strcmp(v, "auto") == 0 ? 0 :
			    telas_arredondar(strtof(v, NULL));
		} else if (strcmp(k, "ordem") == 0)
			snprintf(m->ordem, sizeof(m->ordem), "%s", v);
		else if (strcmp(k, "placa") == 0)
			snprintf(m->placa, sizeof(m->placa), "%s", v);
		else if (strcmp(k, "cursor") == 0)
			m->cur_software = strcmp(v, "software") == 0;
		else if (strcmp(k, "tema_cursor") == 0)
			snprintf(m->tema_cursor, sizeof(m->tema_cursor), "%s", v);
		else if (strcmp(k, "tamanho_cursor") == 0)
			m->tamanho_cursor = atoi(v);
		else if (strcmp(k, "tema") == 0)
			m->noite = strcmp(v, "noite") == 0;
		else if (strcmp(k, "cores") == 0 && m->nexcecoes < 64)
			snprintf(m->excecoes[m->nexcecoes++], 48, "%s", v);
		else if (strcmp(k, "apagar") == 0) {
			/* Minutos sem atividade até apagar a tela; 0: nunca. */
			m->apagar = atoi(v);
			if (m->apagar < 0)
				m->apagar = 0;
		}
		else if (strcmp(k, "interface") == 0)
			m->interface = strcmp(v, "ruptura") == 0 ? IF_RUPTURA : IF_LUME;
		else if (strcmp(k, "fixos") == 0)
			snprintf(m->fixos, sizeof(m->fixos), "%s", v);
		else if (strcmp(k, "bloquear") == 0)
			snprintf(m->bloquear, sizeof(m->bloquear), "%s", v);
		else if (strcmp(k, "movimento") == 0)
			m->menos_movimento = strcmp(v, "reduzido") == 0;
		else if (strcmp(k, "transparencia") == 0)
			m->menos_transparencia = strcmp(v, "reduzida") == 0;
		else if (strcmp(k, "contraste") == 0)
			m->mais_contraste = strcmp(v, "alto") == 0;
	}
	fclose(f);
}

void
moldura_config(struct moldura *m)
{
	static const char *terminais[] = { "konsole", "qterminal", "foot", "alacritty",
	    "weston-terminal", NULL };
	m->tinta = 1.0f;
	m->tinta_ligada = true;
	m->grao = 0.6f;
	m->viscosidade = 35.0f;
	m->apagar = 10;
	for (size_t i = 0; i < sizeof(EXCECOES) / sizeof(EXCECOES[0]); i++)
		snprintf(m->excecoes[m->nexcecoes++], 48, "%s", EXCECOES[i]);
	for (int i = 0; terminais[i]; i++)
		if (no_caminho(terminais[i])) {
			snprintf(m->terminal, sizeof(m->terminal), "%s", terminais[i]);
			break;
		}
	teclado_do_sistema(m);
	ler_config(m, "/etc/lume/moldura");
	const char *casa = getenv("HOME");
	if (casa != NULL) {
		char c[PATH_MAX];
		snprintf(c, sizeof(c), "%s/.config/lume/moldura", casa);
		ler_config(m, c);
	}
	const float dia[] = { LUME_PAPEL_DIA }, tinta_dia[] = { LUME_TINTA_DIA };
	const float noite[] = { LUME_PAPEL_NOITE }, tinta_noite[] = { LUME_TINTA_NOITE };
	memcpy(m->papel, m->noite ? noite : dia, sizeof(m->papel));
	memcpy(m->cor_tinta, m->noite ? tinta_noite : tinta_dia, sizeof(m->cor_tinta));
}

/* --- o servidor do controle ------------------------------------------------- */

/* Quem está do outro lado do socket é o mesmo usuário da moldura? */
static bool
mesmo_usuario(int c)
{
	uid_t u;
#if defined(SO_PEERCRED)
	struct ucred cr;
	socklen_t n = sizeof(cr);
	if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cr, &n) != 0)
		return false;
	u = cr.uid;
#else
	gid_t g;
	if (getpeereid(c, &u, &g) != 0)
		return false;
#endif
	return u == getuid();
}

static const char *
estado_janela(struct moldura *m, struct janela *j, char *buf, size_t n)
{
	snprintf(buf, n, "%s%s%s%s%s%s", j->xw ? "x11," : "", m->ativa == j ? "ativa," : "",
	    j->max ? "max," : "", j->minimizada ? "minimizada," : "",
	    j->cheia ? "cheia," : "", janelas_visivel(j) ? "visivel" : "escondida");
	return buf;
}

static void
responder(struct moldura *m, int c, char *linha)
{
	char *ctx, *verbo = strtok_r(linha, " \t\r\n", &ctx);
	char *a = verbo ? strtok_r(NULL, " \t\r\n", &ctx) : NULL;
	char *b = a ? strtok_r(NULL, " \t\r\n", &ctx) : NULL;
	uint32_t ms = moldura_agora_ms();

	if (verbo == NULL) {
		dprintf(c, "erro: pedido vazio\n");
	} else if (strcmp(verbo, "foto") == 0 && a != NULL) {
		if (m->foto_resposta >= 0)
			close(m->foto_resposta);
		snprintf(m->foto, sizeof(m->foto), "%s", a);
		m->foto_resposta = c;
		desenho_mudou(m);
		return;	/* responde quando o quadro sair */
	} else if (strcmp(verbo, "janelas") == 0) {
		struct janela *j;
		char est[96];
		wl_list_for_each(j, &m->janelas, link) {
			if (!j->mapeada)
				continue;
			int pn = j->pilha ? j->pilha->n : 0;
			struct sup *s = janela_sup(j);
			dprintf(c, "%d\t%s\t%s\t%d\t%d\t%d\t%d\t%s\tpilha=%d\ttinta=%.0f\tbuffer=%dx%d@%d%s\n",
			    j->id, j->app, j->titulo, j->x, j->y, janelas_largura(j), janelas_altura(j),
			    estado_janela(m, j, est, sizeof(est)), pn, j->tinta, s ? s->tw : 0,
			    s ? s->th : 0, s ? s->escala : 0, s && s->gpu ? ",gpu" : "");
		}
		dprintf(c, "fim\n");
	} else if (strcmp(verbo, "estado") == 0) {
		int n = 0, np = 0;
		struct janela *j;
		struct popup *p;
		struct xjan *xj;
		wl_list_for_each(j, &m->janelas, link)
			n += j->mapeada;
		wl_list_for_each(p, &m->popups, link)
			np += p->mapeado;
		wl_list_for_each(xj, &m->xjans, link)
			np += xj->solta && xj->mapeada_x && xj->s != NULL;
		char rup[512] = "", tl[512] = "";
		if (m->r != NULL)
			ruptura_estado(m, rup, sizeof(rup));
		telas_estado(m, tl, sizeof(tl));
		dprintf(c, "ok escala=%g tela=%dx%d hz=%.0f saida=%s janelas=%d menus=%d menu=%s tinta=%s "
		    "ponteiro=%.0f,%.0f teclado=%s%s%s socket=%s x11=%s soltos=%d telas=%d saidas=%s "
		    "ocioso=%lld apagada=%s apagar=%d bloqueada=%s bloqueio=%s camadas=%d capturas=%d cursor=%s "
		    "cursor_forma=%s dano=%s direto=%d interface=%s%s\n",
		    (double)m->telas[0].escala, m->w, m->h, m->hz,
		    m->drm ? "drm" : "sem-tela", n, np, m->menu_aberto ? "aberto" : "fechado",
		    m->tinta_ligada ? "sim" : "nao", m->px, m->py,
		    m->teclado[0] ? m->teclado : "us", m->variante[0] ? ":" : "", m->variante,
		    m->nome_socket, xwm_display(m) ? xwm_display(m) : "nao", m->soltos, m->ntelas, tl,
		    (long long)((ocioso_agora() - m->atividade) / 1000), m->apagada ? "sim" : "nao",
		    m->apagar, m->bloqueada ? "sim" : "nao", bloqueio_estado(m), camadas_contar(m),
		    captura_contar(m), cursor_modo_nome(m), formas_estado(m), m->sem_dano ? "nao" : "sim",
		    direto_contar(m), m->r != NULL ? "ruptura" : "lume", rup);
	} else if (strcmp(verbo, "telas") == 0) {
		/* Sem nada: a lista. "reler": os conectores de novo (o que o
		 * aviso do devd faz); sem tela, "mais LxA[@E][:HZ]" e "menos
		 * NOME" põem e tiram telas de mentira (os testes). */
		char t[2048];
		bool ok = true;
		if (a != NULL && strcmp(a, "reler") == 0)
			telas_reler(m);
		else if (a != NULL && strcmp(a, "mais") == 0)
			ok = b != NULL && telas_mais(m, b);
		else if (a != NULL && strcmp(a, "menos") == 0)
			ok = b != NULL && telas_menos(m, b);
		else if (a != NULL)
			ok = false;
		if (!ok) {
			dprintf(c, "erro: telas %s %s não deu\n", a, b ? b : "");
		} else {
			telas_listar(m, t, sizeof(t));
			dprintf(c, "%sfim\n", t);
		}
	} else if (strcmp(verbo, "dano") == 0) {
		/* Os testes: sem nada, por tela, os retângulos do último quadro
		 * (a cena, a mistura, a saída e o que foi redesenhado nela, em
		 * pixels da tela); "tudo" força o próximo quadro inteiro. */
		if (a != NULL && strcmp(a, "tudo") == 0) {
			dano_tudo_telas(m);
			desenho_mudou(m);
			dprintf(c, "ok\n");
		} else if (a != NULL) {
			dprintf(c, "erro: dano %s não existe (dano, dano tudo)\n", a);
		} else {
			char t[8192];
			dano_listar(m, t, sizeof(t));
			dprintf(c, "%sfim\n", t);
		}
	} else if (strcmp(verbo, "mover") == 0 && b != NULL) {
		/* O mouse e as teclas de mentira contam como atividade. */
		ocioso_atividade(m);
		assento_ponteiro_mover(m, atof(a), atof(b), ms);
		dprintf(c, "ok\n");
	} else if (strcmp(verbo, "botao") == 0 && b != NULL) {
		uint32_t bt = strcmp(a, "dir") == 0 ? BTN_DIR : strcmp(a, "meio") == 0 ? BTN_MEIO : BTN_ESQ;
		ocioso_atividade(m);
		assento_ponteiro_botao(m, bt, atoi(b) != 0, ms);
		dprintf(c, "ok\n");
	} else if (strcmp(verbo, "tecla") == 0 && b != NULL) {
		ocioso_atividade(m);
		assento_tecla(m, (uint32_t)atoi(a), atoi(b) != 0, ms);
		dprintf(c, "ok\n");
	} else if (strcmp(verbo, "rolar") == 0 && a != NULL) {
		ocioso_atividade(m);
		assento_ponteiro_rolar(m, atof(a), 0, ms);
		dprintf(c, "ok\n");
	} else if (strcmp(verbo, "ocioso") == 0 && a != NULL) {
		/* Os testes: como se a última atividade tivesse sido há tantos
		 * segundos (0: atividade agora). */
		ocioso_simular(m, atoi(a));
		dprintf(c, "ok\n");
	} else if (strcmp(verbo, "tinta") == 0 && a != NULL) {
		m->tinta_ligada = strcmp(a, "sim") == 0;
		desenho_mudou(m);
		dprintf(c, "ok\n");
	} else if (strcmp(verbo, "menu") == 0 && a != NULL) {
		janelas_menu(m, strcmp(a, "sim") == 0);
		dprintf(c, "ok\n");
	} else if (strcmp(verbo, "ativar") == 0 && a != NULL) {
		struct janela *j = janelas_de_id(m, atoi(a));
		if (j != NULL)
			janelas_ativar(m, j);
		dprintf(c, j ? "ok\n" : "erro: janela %s não existe\n", a);
	} else if (strcmp(verbo, "destravar") == 0) {
		/* A recuperação: só o mesmo usuário (pelo socket, conferido do
		 * outro lado também). */
		if (!mesmo_usuario(c)) {
			dprintf(c, "erro: destravar só aceita o mesmo usuário da moldura\n");
		} else if (!m->bloqueada) {
			dprintf(c, "ok a tela não estava bloqueada\n");
		} else {
			fprintf(stderr, "lume-moldura: destravada pelo controle (bloqueio %s)\n",
			    bloqueio_estado(m));
			bloqueio_destravar(m);
			dprintf(c, "ok destravada\n");
		}
	} else if (strcmp(verbo, "sair") == 0) {
		dprintf(c, "ok\n");
		moldura_sair(m);
	} else {
		dprintf(c, "erro: pedido desconhecido '%s'\n", verbo);
	}
	close(c);
}

static int
controle_pronto(int fd, uint32_t mascara, void *dados)
{
	struct moldura *m = dados;
	char linha[1024];
	size_t n = 0;
	(void)mascara;
	int c = accept(fd, NULL, NULL);
	if (c < 0)
		return 0;
	fcntl(c, F_SETFD, FD_CLOEXEC);
	struct timeval tv = { 2, 0 };
	setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	while (n < sizeof(linha) - 1) {
		ssize_t r = read(c, linha + n, sizeof(linha) - 1 - n);
		if (r <= 0)
			break;
		n += (size_t)r;
		if (memchr(linha, '\n', n))
			break;
	}
	linha[n] = '\0';
	/* "abrir" leva o resto da linha: guarda antes do strtok. */
	if (strncmp(linha, "abrir ", 6) == 0) {
		linha[strcspn(linha, "\r\n")] = '\0';
		lancar(m, linha + 6);
		dprintf(c, "ok\n");
		close(c);
		return 0;
	}
	responder(m, c, linha);
	return 0;
}

static void
caminho_controle(char *buf, size_t n, const char *socket)
{
	const char *dir = getenv("XDG_RUNTIME_DIR");
	snprintf(buf, n, "%s/%s.lume", dir ? dir : "/tmp", socket);
}

/* A pasta do socket: do dono, e só ele entra (0700). Uma pasta de outro
 * usuário não serve; uma do dono aberta para os outros é fechada. */
static bool
pasta_segura(const char *dir)
{
	struct stat st;
	if (lstat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
		fprintf(stderr, "lume-moldura: %s não é uma pasta\n", dir);
		return false;
	}
	if (st.st_uid != getuid()) {
		fprintf(stderr, "lume-moldura: a pasta %s é de outro usuário: sem o controle\n", dir);
		return false;
	}
	if ((st.st_mode & 077) != 0) {
		fprintf(stderr, "lume-moldura: a pasta %s abria para os outros (%03o): agora 0700\n",
		    dir, (unsigned)(st.st_mode & 0777));
		if (chmod(dir, 0700) != 0)
			return false;
	}
	return true;
}

bool
controle_iniciar(struct moldura *m)
{
	struct sockaddr_un sun = { .sun_family = AF_UNIX };
	const char *dir = getenv("XDG_RUNTIME_DIR");
	m->foto_resposta = -1;
	if (!pasta_segura(dir ? dir : "/tmp"))
		return false;
	caminho_controle(m->ctl_caminho, sizeof(m->ctl_caminho), m->nome_socket);
	snprintf(sun.sun_path, sizeof(sun.sun_path), "%s", m->ctl_caminho);
	unlink(m->ctl_caminho);
	m->ctl = socket(AF_UNIX, SOCK_STREAM, 0);
	if (m->ctl < 0)
		return false;
	fcntl(m->ctl, F_SETFD, FD_CLOEXEC);
	/* O socket nasce 0600 (sem a janela entre o bind e o chmod). */
	mode_t antes = umask(0077);
	int r = bind(m->ctl, (struct sockaddr *)&sun, sizeof(sun));
	umask(antes);
	if (r != 0 || listen(m->ctl, 8) != 0) {
		close(m->ctl);
		m->ctl = -1;
		return false;
	}
	chmod(m->ctl_caminho, 0600);
	return wl_event_loop_add_fd(m->laco, m->ctl, WL_EVENT_READABLE, controle_pronto, m) != NULL;
}

void
controle_foto_pronta(struct moldura *m)
{
	if (m->foto_resposta < 0)
		return;
	dprintf(m->foto_resposta, "ok\n");
	close(m->foto_resposta);
	m->foto_resposta = -1;
}

void
controle_fechar(struct moldura *m)
{
	if (m->ctl >= 0) {
		close(m->ctl);
		unlink(m->ctl_caminho);
	}
}

/* --- o cliente (a linha de comando) ----------------------------------------- */

static int
conectar(void)
{
	char caminho[PATH_MAX];
	const char *w = getenv("WAYLAND_DISPLAY");
	struct sockaddr_un sun = { .sun_family = AF_UNIX };

	if (w == NULL) {
		/* Sem WAYLAND_DISPLAY: o primeiro lume-moldura da pasta. */
		glob_t g;
		const char *dir = getenv("XDG_RUNTIME_DIR");
		char padrao[PATH_MAX];
		snprintf(padrao, sizeof(padrao), "%s/*.lume", dir ? dir : "/tmp");
		if (glob(padrao, 0, NULL, &g) != 0 || g.gl_pathc == 0) {
			fprintf(stderr, "lume-moldura: nenhuma sessão do lume-moldura aberta\n");
			return -1;
		}
		snprintf(caminho, sizeof(caminho), "%s", g.gl_pathv[0]);
		globfree(&g);
	} else {
		caminho_controle(caminho, sizeof(caminho), w);
	}
	snprintf(sun.sun_path, sizeof(sun.sun_path), "%s", caminho);
	int s = socket(AF_UNIX, SOCK_STREAM, 0);
	if (s < 0 || connect(s, (struct sockaddr *)&sun, sizeof(sun)) != 0) {
		fprintf(stderr, "lume-moldura: %s: %s\n", caminho, strerror(errno));
		if (s >= 0)
			close(s);
		return -1;
	}
	return s;
}

static int
pedir(const char *fmt, const char *a, const char *b, bool mostrar)
{
	char resp[4096];
	ssize_t n;
	int ok = 1;
	int s = conectar();
	if (s < 0)
		return 1;
	dprintf(s, fmt, a, b);
	size_t total = 0;
	while ((n = read(s, resp + total, sizeof(resp) - 1 - total)) > 0) {
		total += (size_t)n;
		if (total >= sizeof(resp) - 1) {
			resp[total] = '\0';
			if (mostrar)
				fputs(resp, stdout);
			total = 0;
		}
	}
	resp[total] = '\0';
	close(s);
	if (mostrar || strncmp(resp, "erro", 4) == 0)
		fputs(resp, strncmp(resp, "erro", 4) == 0 ? stderr : stdout);
	if (strncmp(resp, "ok", 2) == 0 || (mostrar && strstr(resp, "fim\n")))
		ok = 0;
	return ok;
}

/* Os nomes das teclas (os códigos do evdev). */
static int
codigo(const char *nome)
{
	static const struct { const char *n; int c; } t[] = {
		{ "ctrl", 29 }, { "shift", 42 }, { "alt", 56 }, { "super", 125 },
		{ "enter", 28 }, { "esc", 1 }, { "backspace", 14 }, { "tab", 15 },
		{ "espaco", 57 }, { "space", 57 }, { "cima", 103 }, { "baixo", 108 },
		{ "esquerda", 105 }, { "direita", 106 }, { "pgup", 104 }, { "pgdown", 109 },
		{ "home", 102 }, { "end", 107 }, { "delete", 111 }, { "print", 99 },
		{ "f1", 59 }, { "f2", 60 }, { "f3", 61 }, { "f4", 62 }, { "f5", 63 },
		{ "f6", 64 }, { "f7", 65 }, { "f8", 66 }, { "f9", 67 }, { "f10", 68 },
		{ "f11", 87 }, { "f12", 88 }, { "menos", 12 }, { "igual", 13 },
		{ "ponto", 52 }, { "virgula", 51 }, { "barra", 53 },
	};
	static const struct { char c; int k; } sinais[] = {
		{ '-', 12 }, { '=', 13 }, { '.', 52 }, { ',', 51 }, { '/', 53 }, { ';', 39 },
		{ '\'', 40 }, { '[', 26 }, { ']', 27 },
	};
	if (strlen(nome) == 1)
		for (size_t i = 0; i < sizeof(sinais) / sizeof(sinais[0]); i++)
			if (nome[0] == sinais[i].c)
				return sinais[i].k;
	static const char letras[] = "qwertyuiop\0\0\0\0asdfghjkl\0\0\0\0\0zxcvbnm";
	for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++)
		if (strcasecmp(nome, t[i].n) == 0)
			return t[i].c;
	if (strlen(nome) == 1) {
		char ch = (char)tolower((unsigned char)nome[0]);
		if (ch >= '1' && ch <= '9')
			return ch - '1' + 2;
		if (ch == '0')
			return 11;
		for (size_t i = 0; i < sizeof(letras); i++)
			if (letras[i] == ch)
				return (int)i + 16;
	}
	return -1;
}

static int
tecla(const char *combo)
{
	char copia[128];
	int codigos[8], n = 0;
	snprintf(copia, sizeof(copia), "%s", combo);
	/* "+" sozinho, ou no fim ("shift++"), é a tecla do mais. */
	for (char *ctx, *p = strtok_r(copia, "+", &ctx); p && n < 8; p = strtok_r(NULL, "+", &ctx)) {
		int c = codigo(p);
		if (c < 0) {
			fprintf(stderr, "lume-moldura: tecla desconhecida '%s'\n", p);
			return 1;
		}
		codigos[n++] = c;
	}
	char a[16];
	for (int i = 0; i < n; i++) {
		snprintf(a, sizeof(a), "%d", codigos[i]);
		if (pedir("tecla %s %s\n", a, "1", false))
			return 1;
	}
	for (int i = n - 1; i >= 0; i--) {
		snprintf(a, sizeof(a), "%d", codigos[i]);
		if (pedir("tecla %s %s\n", a, "0", false))
			return 1;
	}
	return 0;
}

static int
texto(const char *t)
{
	for (const char *p = t; *p; p++) {
		char c[2] = { *p, 0 }, combo[16];
		if (*p == ' ')
			snprintf(combo, sizeof(combo), "espaco");
		else if (isupper((unsigned char)*p))
			snprintf(combo, sizeof(combo), "shift+%c", tolower((unsigned char)*p));
		else
			snprintf(combo, sizeof(combo), "%s", c);
		if (tecla(combo))
			return 1;
	}
	return 0;
}

int
controle_cliente(int argc, char **argv)
{
	const char *op = argv[1];
	const char *a = argc > 2 ? argv[2] : NULL, *b = argc > 3 ? argv[3] : NULL;

	if (strcmp(op, "--foto") == 0 && a)
		return pedir("foto %s%s\n", a, "", false);
	if (strcmp(op, "--janelas") == 0)
		return pedir("janelas%s%s\n", "", "", true);
	if (strcmp(op, "--estado") == 0)
		return pedir("estado%s%s\n", "", "", true);
	if (strcmp(op, "--telas") == 0) {
		char x[160];
		snprintf(x, sizeof(x), "%s%s%s", a ? " " : "", a ? a : "", b ? " " : "");
		return pedir("telas%s%s\n", x, b ? b : "", true);
	}
	if (strcmp(op, "--dano") == 0)
		return pedir("dano%s%s\n", a ? " " : "", a ? a : "", true);
	if (strcmp(op, "--mover") == 0 && a && b)
		return pedir("mover %s %s\n", a, b, false);
	if (strcmp(op, "--clicar") == 0) {
		const char *bt = a ? a : "esq";
		return pedir("botao %s %s\n", bt, "1", false) || pedir("botao %s %s\n", bt, "0", false);
	}
	if (strcmp(op, "--apertar") == 0)
		return pedir("botao %s %s\n", a ? a : "esq", "1", false);
	if (strcmp(op, "--soltar") == 0)
		return pedir("botao %s %s\n", a ? a : "esq", "0", false);
	if (strcmp(op, "--tecla") == 0 && a)
		return tecla(a);
	if (strcmp(op, "--texto") == 0 && a)
		return texto(a);
	if ((strcmp(op, "--segurar") == 0 || strcmp(op, "--largar") == 0) && a) {
		char k[16];
		int cod = codigo(a);
		if (cod < 0) {
			fprintf(stderr, "lume-moldura: tecla desconhecida '%s'\n", a);
			return 1;
		}
		snprintf(k, sizeof(k), "%d", cod);
		return pedir("tecla %s %s\n", k, op[2] == 's' ? "1" : "0", false);
	}
	if (strcmp(op, "--rolar") == 0 && a)
		return pedir("rolar %s%s\n", a, "", false);
	if (strcmp(op, "--abrir") == 0 && a)
		return pedir("abrir %s%s\n", a, "", false);
	if (strcmp(op, "--ocioso") == 0 && a)
		return pedir("ocioso %s%s\n", a, "", false);
	if (strcmp(op, "--tinta") == 0 && a)
		return pedir("tinta %s%s\n", a, "", false);
	if (strcmp(op, "--menu") == 0 && a)
		return pedir("menu %s%s\n", a, "", false);
	if (strcmp(op, "--ativar") == 0 && a)
		return pedir("ativar %s%s\n", a, "", false);
	if (strcmp(op, "--destravar") == 0)
		return pedir("destravar%s%s\n", "", "", true);
	if (strcmp(op, "--sair") == 0)
		return pedir("sair%s%s\n", "", "", false);
	fprintf(stderr, "lume-moldura: %s: faltou o argumento (veja man lume-moldura)\n", op);
	return 2;
}
