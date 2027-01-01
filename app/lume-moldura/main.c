/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * lume-moldura: o compositor Wayland do LumeBSD (veja moldura.h).
 *
 *   lume-moldura [--sessao] [--dispositivo /dev/dri/cardN] [--socket NOME]
 *                [--executar COMANDO]...
 *   lume-moldura --sem-tela LxA [--entrada] [--socket NOME] [--executar ...]
 *
 * Com a tela: num console de texto (ou pela sessão "LumeBSD
 * (experimental)" da tela de login), direto na placa de vídeo pelo
 * DRM/KMS. Quem não é root pede ao vigia o serviço "assento", que entrega
 * a placa, o teclado e o mouse. Sem tela (--sem-tela): o mesmo compositor
 * num contexto EGL sem janela, para os testes e as fotos.
 *
 * O controle (fotos, a lista das janelas, teclas e cliques de mentira):
 *   lume-moldura --foto ARQ.png | --janelas | --estado | --mover X Y |
 *                --clicar [esq|dir|meio] | --apertar | --soltar |
 *                --tecla ctrl+super+e | --texto TEXTO | --rolar N |
 *                --abrir COMANDO | --ativar ID | --tinta sim|nao |
 *                --menu sim|nao | --ocioso SEGUNDOS | --destravar | --sair |
 *                --telas [reler | mais LxA[@E][:HZ] | menos NOME] |
 *                --dano [tudo]
 */
#include <dirent.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#if defined(__FreeBSD__)
#include <sys/consio.h>
#include <sys/kbio.h>
#define LUME_VT 1
#elif defined(__linux__)
#include <linux/kd.h>
#include <linux/vt.h>
#define LUME_VT 1
#endif

#include <xf86drm.h>
#include <xf86drmMode.h>

#include "moldura.h"

static struct termios termios_antes;
static bool vt_configurada;

uint32_t
moldura_agora_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

void
moldura_sair(struct moldura *m)
{
	m->sair = true;
	wl_display_terminate(m->d);
}

/* --- o terminal (vt): o modo gráfico e a troca com Ctrl+Alt+Fn ------------- */

#ifdef LUME_VT
static void
vt_soltar(struct moldura *m)
{
	m->vt_ativa = false;
	entrada_suspender(m, true);
	/* Os quadros que esperavam a troca não vão chegar; e se a tela estava
	 * apagada, liga para o outro terminal. */
	apresentacao_descartar_voo(m);
	/* Bloqueando: o outro terminal na tela já não mostra a sessão. */
	bloqueio_vt(m);
	ocioso_vt(m, false);
	assento_drm(m, false);
	ioctl(m->tty, VT_RELDISP, 1);
}

static void
vt_pegar(struct moldura *m)
{
	ioctl(m->tty, VT_RELDISP, VT_ACKACQ);
	assento_drm(m, true);
	motor_saida_religar(&m->tela);
	cursor_religar(m);	/* a imagem e a posição de novo, depois do modeset */
	m->vt_ativa = true;
	/* As trocas no ar antes de sair não vão terminar. */
	for (int i = 0; i < m->ntelas; i++)
		m->telas[i].esperando = false;
	entrada_suspender(m, false);
	ocioso_vt(m, true);
	desenho_tela_mudou(m);
}

static bool
vt_configurar(struct moldura *m)
{
	struct vt_mode modo = { 0 };

	m->tty = -1;
	if (!isatty(0))
		return false;
	m->tty = 0;
	if (ioctl(m->tty, KDSETMODE, KD_GRAPHICS) != 0) {
		m->tty = -1;
		return false;
	}
	tcgetattr(m->tty, &termios_antes);
	struct termios cru = termios_antes;
	cfmakeraw(&cru);
	cru.c_lflag &= ~(unsigned)(ISIG | ECHO);
	tcsetattr(m->tty, TCSANOW, &cru);
#if defined(__FreeBSD__)
	ioctl(m->tty, KDSKBMODE, K_RAW);
	modo.frsig = SIGIO;
#else
	ioctl(m->tty, KDSKBMODE, K_OFF);
#endif
	modo.mode = VT_PROCESS;
	modo.relsig = SIGUSR1;
	modo.acqsig = SIGUSR2;
	ioctl(m->tty, VT_SETMODE, &modo);
	vt_configurada = true;
	return true;
}

static void
vt_restaurar(struct moldura *m)
{
	struct vt_mode modo = { .mode = VT_AUTO };
	if (!vt_configurada)
		return;
	ioctl(m->tty, VT_SETMODE, &modo);
#if defined(__FreeBSD__)
	ioctl(m->tty, KDSKBMODE, K_XLATE);
#else
	ioctl(m->tty, KDSKBMODE, K_UNICODE);
#endif
	ioctl(m->tty, KDSETMODE, KD_TEXT);
	tcsetattr(m->tty, TCSANOW, &termios_antes);
}

void
moldura_vt(struct moldura *m, int n)
{
	if (m->tty >= 0 && vt_configurada)
		ioctl(m->tty, VT_ACTIVATE, n);
}

static int
sinal_vt(int sig, void *dados)
{
	struct moldura *m = dados;
	if (sig == SIGUSR1)
		vt_soltar(m);
	else
		vt_pegar(m);
	return 0;
}
#else
void
moldura_vt(struct moldura *m, int n)
{
	(void)m;
	(void)n;
}
#endif

/* --- os sinais e os relógios ----------------------------------------------- */

static int
sinal_sair(int sig, void *dados)
{
	(void)sig;
	moldura_sair(dados);
	return 0;
}

static int
sinal_filho(int sig, void *dados)
{
	(void)sig;
	(void)dados;
	while (waitpid(-1, NULL, WNOHANG) > 0)
		;
	return 0;
}

static int
relogio(void *dados)
{
	struct moldura *m = dados;
	time_t t = time(NULL);
	m->painel_sujo = true;
	desenho_mudou(m);
	/* No próximo minuto cheio. */
	wl_event_source_timer_update(m->t_relogio, (int)(60 - t % 60) * 1000 + 50);
	return 0;
}

static int
quadro_tempo(void *dados)
{
	desenho_quadro(dados);
	return 0;
}

/* O fd de uma placa tem eventos: as telas dela cuja troca terminou. */
static int
drm_pronto(int fd, uint32_t mascara, void *dados)
{
	struct moldura *m = dados;
	(void)mascara;
	for (int p = 0; p < m->tela.nplacas; p++) {
		if (m->tela.placas[p].fd != fd)
			continue;
		uint32_t viraram = motor_saida_eventos_placa(&m->tela, p);
		for (int i = 0; i < m->ntelas; i++)
			if (viraram & (1u << i))
				desenho_virou(m, i);
	}
	return 0;
}

/* --- a tela ---------------------------------------------------------------- */

/* Uma placa só (--dispositivo, ou a volta quando as várias não dão). */
static bool
abrir_uma(struct moldura *m, const char *d, int fd)
{
	const char *nome = strrchr(d, '/') ? strrchr(d, '/') + 1 : d;
	/* Todos os monitores ligados nesta placa. */
	if (motor_saida_drm_placas(&m->tela, &fd, &nome, 1, 0, MAX_TELAS, m->ordem[0] ? m->ordem : NULL))
		return true;
	fprintf(stderr, "lume-moldura: %s: %s\n", d, motor_saida_erro());
	motor_saida_fechar(&m->tela);
	return false;
}

/* As placas: todas as /dev/dri/card0 a card7 (pelo serviço "assento"); a
 * principal desenha (a de boot, ou a da chave "placa" da configuração) e
 * os monitores das outras recebem o quadro dela (saida.h). */
static bool
abrir_telas(struct moldura *m, const char *dispositivo)
{
	if (dispositivo != NULL) {
		int fd = assento_abrir(m, dispositivo, O_RDWR);
		if (fd < 0) {
			fprintf(stderr, "lume-moldura: %s: %s\n", dispositivo, strerror(-fd));
			return false;
		}
		return abrir_uma(m, dispositivo, fd);
	}
	int fds[SAIDA_MAX_PLACAS];
	char nomes[SAIDA_MAX_PLACAS][16];
	const char *pnomes[SAIDA_MAX_PLACAS];
	struct saida_placa_info info[SAIDA_MAX_PLACAS];
	int n = 0;
	for (int i = 0; i < 8 && n < SAIDA_MAX_PLACAS; i++) {
		char d[64];
		snprintf(d, sizeof(d), "/dev/dri/card%d", i);
		if (access(d, F_OK) != 0)
			continue;
		int fd = assento_abrir(m, d, O_RDWR);
		if (fd < 0) {
			fprintf(stderr, "lume-moldura: %s: %s\n", d, strerror(-fd));
			continue;
		}
		/* Só as de KMS (uma placa só de cálculo não mostra nada). */
		drmModeRes *res = drmModeGetResources(fd);
		if (res == NULL) {
			close(fd);
			continue;
		}
		drmModeFreeResources(res);
		snprintf(nomes[n], sizeof(nomes[n]), "card%d", i);
		pnomes[n] = nomes[n];
		fds[n] = fd;
		info[n].nome = nomes[n];
		info[n].aberta = true;
		info[n].boot = motor_saida_placa_boot(fd, nomes[n]);
		info[n].ligados = motor_saida_ligados(fd);
		n++;
	}
	int p = saida_placa_principal(info, n, m->placa);
	if (p < 0)
		return false;
	if (motor_saida_drm_placas(&m->tela, fds, pnomes, n, p, MAX_TELAS,
	    m->ordem[0] ? m->ordem : NULL))
		return true;
	fprintf(stderr, "lume-moldura: /dev/dri/%s: %s\n", nomes[p], motor_saida_erro());
	/* As várias não deram: cada uma sozinha, como antes. */
	motor_saida_fechar(&m->tela);
	for (int i = 0; i < 8; i++) {
		char d[64];
		snprintf(d, sizeof(d), "/dev/dri/card%d", i);
		if (access(d, F_OK) != 0)
			continue;
		int fd = assento_abrir(m, d, O_RDWR);
		if (fd >= 0 && abrir_uma(m, d, fd))
			return true;
	}
	return false;
}

/* Uma pasta do dono (os sockets do Wayland e do controle ficam nela): só
 * ele entra (0700). */
static bool
pasta_do_dono(const char *d)
{
	struct stat st;
	if (lstat(d, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != getuid())
		return false;
	return (st.st_mode & 077) == 0 || chmod(d, 0700) == 0;
}

static void
pasta_runtime(void)
{
	if (getenv("XDG_RUNTIME_DIR") != NULL)
		return;
	char d[64];
	snprintf(d, sizeof(d), "/tmp/lume-runtime-%u", (unsigned)getuid());
	mkdir(d, 0700);
	/* Em /tmp, outro usuário pode ter criado a pasta antes: então uma
	 * pasta nova, com o nome sorteado. */
	if (!pasta_do_dono(d)) {
		snprintf(d, sizeof(d), "/tmp/lume-runtime-%u-XXXXXX", (unsigned)getuid());
		if (mkdtemp(d) == NULL)
			return;
	}
	setenv("XDG_RUNTIME_DIR", d, 1);
}

/* O programa existe (caminho inteiro, ou no PATH)? */
static bool
executavel(const char *prog)
{
	if (strchr(prog, '/'))
		return access(prog, X_OK) == 0;
	char path[4096], c[PATH_MAX];
	const char *p = getenv("PATH");
	strlcpy(path, p ? p : "/usr/bin:/bin:/usr/local/bin", sizeof(path));
	for (char *ctx, *d = strtok_r(path, ":", &ctx); d; d = strtok_r(NULL, ":", &ctx)) {
		snprintf(c, sizeof(c), "%s/%s", d, prog);
		if (access(c, X_OK) == 0)
			return true;
	}
	return false;
}

/* Uma lista "A;B;C" do .desktop tem o nome? */
static bool
na_lista(const char *lista, const char *nome)
{
	char t[512];
	strlcpy(t, lista, sizeof(t));
	for (char *ctx, *x = strtok_r(t, ";", &ctx); x; x = strtok_r(NULL, ";", &ctx))
		if (strcmp(x, nome) == 0)
			return true;
	return false;
}

/* Um programa da partida automática (XDG autostart): o Exec, se a entrada
 * vale para esta sessão; vazio se não. */
static bool
ler_partida(const char *caminho, char *exec, size_t n)
{
	FILE *f = fopen(caminho, "r");
	char linha[1024], tryexec[512] = "";
	bool grupo = false, ok = true;
	exec[0] = '\0';
	if (f == NULL)
		return false;
	while (fgets(linha, sizeof(linha), f) != NULL) {
		linha[strcspn(linha, "\r\n")] = '\0';
		if (linha[0] == '[') {
			grupo = strcmp(linha, "[Desktop Entry]") == 0;
			continue;
		}
		if (!grupo)
			continue;
		if (strncmp(linha, "Exec=", 5) == 0)
			strlcpy(exec, linha + 5, n);
		else if (strncmp(linha, "TryExec=", 8) == 0)
			strlcpy(tryexec, linha + 8, sizeof(tryexec));
		else if (strcmp(linha, "Hidden=true") == 0)
			ok = false;
		else if (strncmp(linha, "OnlyShowIn=", 11) == 0 && !na_lista(linha + 11, "Lume"))
			ok = false;
		else if (strncmp(linha, "NotShowIn=", 10) == 0 && na_lista(linha + 10, "Lume"))
			ok = false;
		else if (strncmp(linha, "X-GNOME-Autostart-enabled=false", 31) == 0)
			ok = false;
	}
	fclose(f);
	if (tryexec[0] && !executavel(tryexec))
		ok = false;
	/* Os códigos %f, %u... não valem aqui. */
	for (char *p = exec; (p = strchr(p, '%')) != NULL;) {
		if (p[1] == '%') {
			memmove(p, p + 1, strlen(p));
			p++;
		} else if (p[1]) {
			memmove(p, p + 2, strlen(p + 1));
		} else {
			*p = '\0';
		}
	}
	return ok && exec[0];
}

/* A partida automática: ~/.config/autostart e as pastas do XDG_CONFIG_DIRS
 * (o primeiro com um nome ganha), como no KDE e no GNOME. */
static void
partida_automatica(struct moldura *m)
{
	char dirs[2048], visto[4096] = "|";
	const char *casa = getenv("HOME"), *xdg = getenv("XDG_CONFIG_DIRS");
	snprintf(dirs, sizeof(dirs), "%s/.config:%s", casa ? casa : "/nonexistent",
	    xdg && *xdg ? xdg : "/usr/local/etc/xdg:/etc/xdg");
	for (char *ctx, *d = strtok_r(dirs, ":", &ctx); d; d = strtok_r(NULL, ":", &ctx)) {
		char pasta[PATH_MAX];
		snprintf(pasta, sizeof(pasta), "%s/autostart", d);
		DIR *dd = opendir(pasta);
		if (dd == NULL)
			continue;
		struct dirent *e;
		while ((e = readdir(dd)) != NULL) {
			size_t l = strlen(e->d_name);
			if (l < 9 || strcmp(e->d_name + l - 8, ".desktop") != 0)
				continue;
			char marca[300];
			snprintf(marca, sizeof(marca), "|%s|", e->d_name);
			if (strstr(visto, marca) != NULL)
				continue;
			if (strlen(visto) + l + 2 < sizeof(visto)) {
				strlcat(visto, e->d_name, sizeof(visto));
				strlcat(visto, "|", sizeof(visto));
			}
			char arq[PATH_MAX], exec[1024];
			snprintf(arq, sizeof(arq), "%s/%s", pasta, e->d_name);
			if (ler_partida(arq, exec, sizeof(exec))) {
				if (getenv("LUME_MOLDURA_DEPURAR"))
					fprintf(stderr, "lume-moldura: partida automática: %s\n", exec);
				lancar(m, exec);
			}
		}
		closedir(dd);
	}
	/* O servidor de mídia, mesmo sem a entrada (a instalação antiga). */
	if (strstr(visto, "|lume-midia.desktop|") == NULL && access("/usr/bin/lume-midia", X_OK) == 0)
		lancar(m, "/usr/bin/lume-midia");
}

/* A sessão: a partida automática (o servidor de mídia, os eventos, o
 * Recado...) e o que a pessoa quiser em ~/.config/lume/moldura-inicio. */
static void
sessao(struct moldura *m)
{
	char c[PATH_MAX];
	const char *casa = getenv("HOME");
	partida_automatica(m);
	if (casa != NULL) {
		snprintf(c, sizeof(c), "%s/.config/lume/moldura-inicio", casa);
		if (access(c, X_OK) == 0)
			lancar(m, c);
	}
}

static _Noreturn void
uso(void)
{
	fprintf(stderr,
	    "uso: lume-moldura [--sessao] [--dispositivo /dev/dri/cardN] [--socket NOME]\n"
	    "                  [--executar COMANDO]...\n"
	    "     lume-moldura --sem-tela LxA[@ESCALA][:HZ][,...] [--entrada] [--socket NOME]\n"
	    "                  [--executar ...]   (várias: monitores lado a lado; HZ: o ritmo)\n"
	    "     (--sem-x: sem o Xwayland; --escala E: 1, 1.25, 1.5, 2... em todas as telas;\n"
	    "      --interface ruptura|lume: a Ruptura, o vidro escuro, ou a Lume, o papel)\n"
	    "     lume-moldura --foto ARQ | --janelas | --estado | --tecla COMBO | ...\n"
	    "(man lume-moldura)\n");
	exit(2);
}

int moldura_barra = 30, moldura_painel = 30;

int
main(int argc, char **argv)
{
	static struct moldura mold;
	struct moldura *m = &mold;
	const char *dispositivo = NULL, *socket = NULL, *executar[16];
	int nexecutar = 0, nvirtuais = 0;
	float escala = 0;
	saida_tela virtuais[MAX_TELAS];
	float escalas_virtuais[MAX_TELAS];
	bool com_sessao = false, entrada = false, com_x = true;
	const char *interface = NULL;

	setlocale(LC_ALL, "");
	if (argc > 1 && strncmp(argv[1], "--", 2) == 0 &&
	    strcmp(argv[1], "--sem-tela") != 0 && strcmp(argv[1], "--sessao") != 0 &&
	    strcmp(argv[1], "--dispositivo") != 0 && strcmp(argv[1], "--socket") != 0 &&
	    strcmp(argv[1], "--executar") != 0 && strcmp(argv[1], "--entrada") != 0 &&
	    strcmp(argv[1], "--sem-x") != 0 && strcmp(argv[1], "--escala") != 0 &&
	    strcmp(argv[1], "--interface") != 0) {
		if (strcmp(argv[1], "--ajuda") == 0 || strcmp(argv[1], "--help") == 0)
			uso();
		pasta_runtime();
		return controle_cliente(argc, argv);
	}
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--sem-tela") == 0 && i + 1 < argc) {
			/* LxA, ou várias telas: 1920x1080,2560x1440@1.5 */
			char t[256], *ctx;
			snprintf(t, sizeof(t), "%s", argv[++i]);
			nvirtuais = 0;
			for (char *x = strtok_r(t, ",", &ctx); x; x = strtok_r(NULL, ",", &ctx)) {
				int w, h;
				float e = 0, hz = 60;
				if (nvirtuais == MAX_TELAS || !telas_virtual(x, &w, &h, &e, &hz))
					uso();
				saida_tela *v = &virtuais[nvirtuais];
				memset(v, 0, sizeof(*v));
				snprintf(v->nome, sizeof(v->nome), "Virtual-%d", nvirtuais + 1);
				v->x = nvirtuais > 0 ? virtuais[nvirtuais - 1].x + virtuais[nvirtuais - 1].w : 0;
				v->w = w;
				v->h = h;
				v->hz = hz;
				escalas_virtuais[nvirtuais] = e;
				nvirtuais++;
			}
			if (nvirtuais == 0)
				uso();
		} else if (strcmp(argv[i], "--dispositivo") == 0 && i + 1 < argc) {
			dispositivo = argv[++i];
		} else if (strcmp(argv[i], "--socket") == 0 && i + 1 < argc) {
			socket = argv[++i];
		} else if (strcmp(argv[i], "--executar") == 0 && i + 1 < argc && nexecutar < 16) {
			executar[nexecutar++] = argv[++i];
		} else if (strcmp(argv[i], "--sessao") == 0) {
			com_sessao = true;
		} else if (strcmp(argv[i], "--entrada") == 0) {
			entrada = true;
		} else if (strcmp(argv[i], "--sem-x") == 0) {
			com_x = false;
		} else if (strcmp(argv[i], "--interface") == 0 && i + 1 < argc) {
			interface = argv[++i];
			if (strcmp(interface, "ruptura") != 0 && strcmp(interface, "lume") != 0)
				uso();
		} else if (strcmp(argv[i], "--escala") == 0 && i + 1 < argc) {
			escala = strtof(argv[++i], NULL);
			if (!(escala >= 1 && escala <= 3))
				uso();
		} else {
			uso();
		}
	}
	signal(SIGPIPE, SIG_IGN);
	pasta_runtime();

	m->ctl = -1;
	m->tty = -1;
	m->assento = -1;
	m->d = wl_display_create();
	if (m->d == NULL) {
		fprintf(stderr, "lume-moldura: não criou o display do Wayland\n");
		return 1;
	}
	m->laco = wl_display_get_event_loop(m->d);
	moldura_config(m);
	/* A interface: a da opção (a sessão do login), ou a da configuração. */
	if (interface != NULL)
		m->interface = strcmp(interface, "ruptura") == 0 ? IF_RUPTURA : IF_LUME;
	if (m->interface == IF_RUPTURA) {
		/* O vidro escuro: sem a tinta do e-ink nem a viscosidade. */
		moldura_barra = 34;
		moldura_painel = 32;
		m->tinta_ligada = false;
		m->viscosidade = 0;
		m->grao = 0;
	}
	/* A escala de cada tela virtual (LxA@E) vale como "escala.Virtual-N"
	 * (a última da lista vale: acima da configuração). */
	for (int i = 0; i < nvirtuais; i++)
		if (escalas_virtuais[i] > 0) {
			int k = m->nescalas < 8 ? m->nescalas++ : 7;
			snprintf(m->escala_nome[k], sizeof(m->escala_nome[0]), "%s", virtuais[i].nome);
			m->escala_valor[k] = escalas_virtuais[i];
		}

	/* A tela. */
	if (nvirtuais > 0) {
		if (!motor_saida_sem_tela_varias(&m->tela, nvirtuais, virtuais)) {
			fprintf(stderr, "lume-moldura: sem tela: %s\n", motor_saida_erro());
			return 1;
		}
		m->hz = 60;
	} else {
		if (!abrir_telas(m, dispositivo)) {
			fprintf(stderr, "lume-moldura: não abriu a placa de vídeo (lume video testar; "
			    "rode num console de texto, ou --sem-tela LxA para testar)\n");
			return 1;
		}
		m->drm = true;
		m->hz = m->tela.hz;
		entrada = true;
	}
	/* As telas e a escala de cada uma: a da opção, a da configuração
	 * (escala.NOME = 1.25, ou escala = 1.5 para todas), ou automática (2
	 * nas telas de 3200 pixels de largura ou mais). */
	m->pw = m->tela.w;
	m->ph = m->tela.h;
	telas_montar(m, m->tela.ntelas, m->tela.telas, escala);
	m->px = m->telas[0].lx + m->telas[0].lw / 2.0;
	m->py = m->telas[0].ly + m->telas[0].lh / 2.0;
	m->vt_ativa = true;

	if (!protocolo_iniciar(m) || !assento_iniciar(m)) {
		fprintf(stderr, "lume-moldura: não iniciou o protocolo (o mapa do teclado?)\n");
		return 1;
	}
	dano_iniciar(m);
	if (!desenho_iniciar(m)) {
		fprintf(stderr, "lume-moldura: não iniciou o desenho\n");
		return 1;
	}
	if (m->interface == IF_RUPTURA && !ruptura_iniciar(m)) {
		fprintf(stderr, "lume-moldura: não iniciou a Ruptura\n");
		return 1;
	}
	/* O tema dos cursores (tema_cursor, XCURSOR_THEME ou default; sem
	 * tema, a seta da moldura) e o cursor no plano da placa, com a tela
	 * (cursor = software desliga). Os mesmos nas duas interfaces: a
	 * Ruptura não desenha cursor próprio (o passo 5 de desenho.c pinta,
	 * ou o plano da placa mostra, por cima da cena dela). */
	xcursor_iniciar(m);
	cursor_iniciar(m);
	/* A tela cheia direto na placa (o plano primário de cada tela). */
	direto_iniciar(m);
	/* Os buffers da GPU, se a placa importa dmabuf. */
	bool gpu = dmabuf_iniciar(m);
	if (entrada && !entrada_iniciar(m))
		fprintf(stderr, "lume-moldura: sem a libinput: sem teclado e mouse\n");

	if (socket != NULL) {
		if (wl_display_add_socket(m->d, socket) != 0) {
			fprintf(stderr, "lume-moldura: socket %s: %s\n", socket, strerror(errno));
			return 1;
		}
		m->nome_socket = socket;
	} else if ((m->nome_socket = wl_display_add_socket_auto(m->d)) == NULL) {
		fprintf(stderr, "lume-moldura: sem socket do Wayland\n");
		return 1;
	}
	if (!controle_iniciar(m))
		fprintf(stderr, "lume-moldura: sem o socket de controle\n");

	/* O ambiente dos programas que abrirem daqui. */
	setenv("WAYLAND_DISPLAY", m->nome_socket, 1);
	setenv("XDG_SESSION_TYPE", "wayland", 1);
	setenv("XDG_CURRENT_DESKTOP", "Lume", 1);
	setenv("QT_QPA_PLATFORM", "wayland", 1);
	setenv("GDK_BACKEND", "wayland", 1);
	setenv("MOZ_ENABLE_WAYLAND", "1", 1);
	setenv("SDL_VIDEODRIVER", "wayland", 1);
	unsetenv("DISPLAY");

	/* O Xwayland, para os programas que só falam X11 (DISPLAY chega
	 * quando ele estiver pronto). */
	if (com_x && getenv("LUME_MOLDURA_SEM_X") == NULL && !xwm_iniciar(m))
		fprintf(stderr, "lume-moldura: sem o Xwayland\n");

	wl_event_loop_add_signal(m->laco, SIGTERM, sinal_sair, m);
	wl_event_loop_add_signal(m->laco, SIGINT, sinal_sair, m);
	wl_event_loop_add_signal(m->laco, SIGCHLD, sinal_filho, m);
	m->t_quadro = wl_event_loop_add_timer(m->laco, quadro_tempo, m);
	m->t_relogio = wl_event_loop_add_timer(m->laco, relogio, m);
	relogio(m);
	if (m->drm) {
		/* Os eventos de troca de cada placa. */
		for (int p = 0; p < m->tela.nplacas; p++)
			wl_event_loop_add_fd(m->laco, m->tela.placas[p].fd, WL_EVENT_READABLE, drm_pronto, m);
		/* Um monitor ligado ou tirado com a moldura aberta. */
		telas_escutar(m);
#ifdef LUME_VT
		if (vt_configurar(m)) {
			wl_event_loop_add_signal(m->laco, SIGUSR1, sinal_vt, m);
			wl_event_loop_add_signal(m->laco, SIGUSR2, sinal_vt, m);
		}
#endif
	}

	printf("lume-moldura %s%s: %dx%d a %.0f Hz, escala %g (%s), %d tela%s, dmabuf %s, cursor %s, socket %s\n",
	    VERSAO_MOLDURA, m->r != NULL ? " (Ruptura)" : "", m->pw, m->ph, m->hz, (double)m->telas[0].escala,
	    m->drm ? "DRM/KMS" : "sem tela", m->ntelas, m->ntelas == 1 ? "" : "s",
	    gpu ? "sim" : "não", cursor_modo_nome(m), m->nome_socket);
	for (int i = 0; i < m->ntelas; i++)
		printf("  %s: %dx%d em %d,%d (lógico %dx%d), escala %g, %.0f Hz%s%s\n",
		    m->telas[i].nome, m->telas[i].pw, m->telas[i].ph, m->telas[i].lx,
		    m->telas[i].ly, m->telas[i].lw, m->telas[i].lh, (double)m->telas[i].escala,
		    (double)m->telas[i].hz, m->telas[i].modelo[0] ? ", " : "", m->telas[i].modelo);
	fflush(stdout);
	if (com_sessao)
		sessao(m);
	for (int i = 0; i < nexecutar; i++)
		lancar(m, executar[i]);
	desenho_mudou(m);

	wl_display_run(m->d);

	xwm_fechar(m);
	wl_display_destroy_clients(m->d);
	direto_fechar(m);	/* os buffers dos programas na tela, antes das placas */
	controle_fechar(m);
	cursor_fechar(m);	/* antes de devolver a tela */
	formas_fechar(m);
	xcursor_fechar(m);
#ifdef LUME_VT
	vt_restaurar(m);
#endif
	motor_saida_fechar(&m->tela);
	wl_display_destroy(m->d);
	return 0;
}
