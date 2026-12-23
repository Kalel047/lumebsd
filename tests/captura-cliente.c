/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Um cliente Wayland de teste para a captura de tela e a lista das janelas
 * do lume-moldura (veja tests/moldura.sh, com duas telas: 1280x800 e
 * 1920x1200 em 1,5).
 *
 *   tests/captura-cliente PASTA          (um programa de fora da caixa)
 *   tests/captura-cliente --caixa PASTA  (o pid dele em LUME_MOLDURA_TESTE_CAIXA)
 *
 * De fora da caixa, com a tinta desligada (as cores exatas), confere:
 *
 *   - ext_foreign_toplevel_list_v1: a janela de teste aparece com o
 *     identifier, o title e o app_id certos e o done; o título novo chega
 *     com outro done; uma segunda janela tem outro identifier e, fechada,
 *     manda closed;
 *   - a captura de uma tela: o buffer_size (1280x800; a segunda, na escala
 *     1,5, 1920x1200), ARGB8888 e XRGB8888, o transform, o damage, o
 *     presentation_time e o ready; a cor da janela no lugar dela; a cópia
 *     vai para PASTA/captura-tela.png (e a da segunda, captura-tela2.png),
 *     com uma foto do controle logo depois (captura-foto.png), para o
 *     tests/moldura.sh comparar os pixels; com paint_cursors a seta aparece
 *     na cópia, sem ela não;
 *   - a captura de uma janela: o tamanho do buffer dela, a cor exata (a
 *     tinta desligada) em todos os pixels, mesmo coberta por outra janela e
 *     minimizada; um buffer de outro tamanho falha com buffer_constraints; um segundo frame espera um commit novo; um buffer
 *     novo de outro tamanho manda as restrições de novo e o frame que
 *     esperava falha;
 *   - com a tela bloqueada: a captura da janela falha (unknown) e o buffer
 *     fica como estava; a da tela vem, sem a janela;
 *   - o cursor (create_pointer_cursor_session): enter, position e hotspot
 *     ao entrar na tela e na janela, leave ao sair; a cópia da imagem dele
 *     (a seta);
 *   - os erros do protocolo: capture duas vezes, capture sem buffer,
 *     create_frame com outro frame vivo;
 *   - a janela fechada: closed na alça, stopped na sessão e o frame que
 *     esperava falha (stopped);
 *   - os números dos globais sensíveis vão para PASTA/captura-globais.txt.
 *
 * Com --caixa: nenhum global sensível aparece no registro (a captura, as
 * fontes, a lista das janelas, o bloqueio, as camadas, a ociosidade), os
 * outros sim, e o bind pelo número de um deles é recusado.
 *
 * O controle é o socket $XDG_RUNTIME_DIR/$WAYLAND_DISPLAY.lume. Escreve
 * "ok ..." ou "FALHOU ..." para cada passo; sai com 0 se tudo deu certo.
 *
 * Compilar: o wayland-scanner gera client-header e private-code do
 * xdg-shell, do ext-session-lock-v1, do ext-foreign-toplevel-list-v1, do
 * ext-image-capture-source-v1 e do ext-image-copy-capture-v1 (veja o
 * .github/workflows/verificar.yml).
 */
#define _GNU_SOURCE
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>

#include <errno.h>
#include <poll.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <wayland-client.h>

#include "ext-foreign-toplevel-list-v1-client-protocol.h"
#include "ext-image-capture-source-v1-client-protocol.h"
#include "ext-image-copy-capture-v1-client-protocol.h"
#include "ext-session-lock-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

static int falhas;
static const char *pasta = ".";

static void ok(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void falhou(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static void
ok(const char *fmt, ...)
{
	va_list a;
	va_start(a, fmt);
	printf("  ok    ");
	vprintf(fmt, a);
	printf("\n");
	fflush(stdout);
	va_end(a);
}

static void
falhou(const char *fmt, ...)
{
	va_list a;
	va_start(a, fmt);
	printf("  FALHOU ");
	vprintf(fmt, a);
	printf("\n");
	fflush(stdout);
	va_end(a);
	falhas++;
}

static int64_t
agora_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* --- o controle da moldura ------------------------------------------------------ */

static bool
controle_ler(const char *pedido, char *resp, size_t tam)
{
	const char *dir = getenv("XDG_RUNTIME_DIR"), *w = getenv("WAYLAND_DISPLAY");
	struct sockaddr_un sun = { .sun_family = AF_UNIX };
	char buf[8192];
	size_t n = 0;
	ssize_t r;

	if (resp == NULL) {
		resp = buf;
		tam = sizeof(buf);
	}
	resp[0] = '\0';
	if (dir == NULL || w == NULL)
		return false;
	snprintf(sun.sun_path, sizeof(sun.sun_path), "%s/%s.lume", dir, w);
	int s = socket(AF_UNIX, SOCK_STREAM, 0);
	if (s < 0 || connect(s, (struct sockaddr *)&sun, sizeof(sun)) != 0) {
		if (s >= 0)
			close(s);
		return false;
	}
	if (write(s, pedido, strlen(pedido)) < 0) {
		close(s);
		return false;
	}
	while (n < tam - 1 && (r = read(s, resp + n, tam - 1 - n)) > 0)
		n += (size_t)r;
	resp[n] = '\0';
	close(s);
	return strncmp(resp, "ok", 2) == 0 || strstr(resp, "fim\n") != NULL;
}

static bool controle(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static bool
controle(const char *fmt, ...)
{
	char pedido[512];
	va_list a;
	va_start(a, fmt);
	vsnprintf(pedido, sizeof(pedido), fmt, a);
	va_end(a);
	return controle_ler(pedido, NULL, 0);
}

static const char *
estado(const char *campo)
{
	static char resp[2048], v[128];
	char chave[64];
	v[0] = '\0';
	if (!controle_ler("estado\n", resp, sizeof(resp)))
		return v;
	snprintf(chave, sizeof(chave), " %s=", campo);
	const char *p = strstr(resp, chave);
	if (p == NULL)
		return v;
	p += strlen(chave);
	size_t n = strcspn(p, " \n");
	if (n >= sizeof(v))
		n = sizeof(v) - 1;
	memcpy(v, p, n);
	v[n] = '\0';
	return v;
}

/* A linha de uma janela no controle (pelo app_id): o id, x, y, w, h. */
static bool
janela_lugar(const char *app_id, int *id, int *x, int *y, int *w, int *h)
{
	char resp[8192];
	controle_ler("janelas\n", resp, sizeof(resp));
	for (char *ctx, *l = strtok_r(resp, "\n", &ctx); l; l = strtok_r(NULL, "\n", &ctx)) {
		char app[128], tit[128];
		if (sscanf(l, "%d\t%127[^\t]\t%127[^\t]\t%d\t%d\t%d\t%d", id, app, tit, x, y, w, h) == 7 &&
		    strcmp(app, app_id) == 0)
			return true;
	}
	return false;
}

/* --- um PNG sem compressão (os blocos "stored" do deflate) ---------------------- */

static uint32_t
crc(uint32_t c, const unsigned char *p, size_t n)
{
	c = ~c;
	for (size_t i = 0; i < n; i++) {
		c ^= p[i];
		for (int k = 0; k < 8; k++)
			c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1)));
	}
	return ~c;
}

static void
be32(unsigned char *p, uint32_t v)
{
	p[0] = (unsigned char)(v >> 24);
	p[1] = (unsigned char)(v >> 16);
	p[2] = (unsigned char)(v >> 8);
	p[3] = (unsigned char)v;
}

static void
pedaco(FILE *f, const char *tipo, const unsigned char *d, size_t n)
{
	unsigned char t[8];
	be32(t, (uint32_t)n);
	memcpy(t + 4, tipo, 4);
	fwrite(t, 1, 8, f);
	if (n > 0)
		fwrite(d, 1, n, f);
	uint32_t c = crc(crc(0, (const unsigned char *)tipo, 4), d, n);
	be32(t, c);
	fwrite(t, 1, 4, f);
}

/* Grava os pixels (0xAARRGGBB, "passo" bytes por linha) como PNG RGBA. */
static bool
salvar_png(const char *nome, const void *px, int w, int h, int passo, bool opaco)
{
	size_t linha = (size_t)w * 4 + 1, bruto = linha * (size_t)h;
	unsigned char *r = malloc(bruto);
	size_t blocos = bruto / 65535 + 1;
	unsigned char *z = malloc(bruto + blocos * 5 + 6);
	if (r == NULL || z == NULL)
		return false;
	for (int y = 0; y < h; y++) {
		unsigned char *l = r + (size_t)y * linha;
		const unsigned char *o = (const unsigned char *)px + (size_t)y * (size_t)passo;
		l[0] = 0;
		for (int x = 0; x < w; x++) {
			uint32_t v;
			memcpy(&v, o + x * 4, 4);
			l[1 + x * 4] = (unsigned char)(v >> 16);
			l[2 + x * 4] = (unsigned char)(v >> 8);
			l[3 + x * 4] = (unsigned char)v;
			l[4 + x * 4] = opaco ? 255 : (unsigned char)(v >> 24);
		}
	}
	size_t n = 0;
	uint32_t a = 1, b = 0;
	z[n++] = 0x78;
	z[n++] = 0x01;
	for (size_t i = 0; i < bruto;) {
		size_t k = bruto - i > 65535 ? 65535 : bruto - i;
		z[n++] = i + k == bruto ? 1 : 0;
		z[n++] = (unsigned char)k;
		z[n++] = (unsigned char)(k >> 8);
		z[n++] = (unsigned char)~k;
		z[n++] = (unsigned char)(~k >> 8);
		memcpy(z + n, r + i, k);
		for (size_t j = 0; j < k; j++) {
			a = (a + r[i + j]) % 65521;
			b = (b + a) % 65521;
		}
		n += k;
		i += k;
	}
	be32(z + n, b << 16 | a);
	n += 4;
	char caminho[1024];
	snprintf(caminho, sizeof(caminho), "%s/%s", pasta, nome);
	FILE *f = fopen(caminho, "wb");
	if (f == NULL) {
		free(r);
		free(z);
		return false;
	}
	static const unsigned char assinatura[8] = { 0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a };
	unsigned char ihdr[13];
	be32(ihdr, (uint32_t)w);
	be32(ihdr + 4, (uint32_t)h);
	ihdr[8] = 8;
	ihdr[9] = 6;
	ihdr[10] = ihdr[11] = ihdr[12] = 0;
	fwrite(assinatura, 1, 8, f);
	pedaco(f, "IHDR", ihdr, 13);
	pedaco(f, "IDAT", z, n);
	pedaco(f, "IEND", NULL, 0);
	fclose(f);
	free(r);
	free(z);
	return true;
}

/* --- a conexão -------------------------------------------------------------------- */

struct con {
	struct wl_display *dpy;
	struct wl_registry *reg;
	struct wl_compositor *comp;
	struct wl_shm *shm;
	struct wl_seat *seat;
	struct wl_pointer *ptr;
	struct wl_output *saidas[2];
	int nsaidas;
	struct xdg_wm_base *wm;
	struct ext_session_lock_manager_v1 *trancas;
	struct ext_foreign_toplevel_list_v1 *lista;
	struct ext_output_image_capture_source_manager_v1 *fontes_telas;
	struct ext_foreign_toplevel_image_capture_source_manager_v1 *fontes_janelas;
	struct ext_image_copy_capture_manager_v1 *captura;
	/* os nomes dos globais vistos (para o --caixa) */
	char vistos[64][64];
	uint32_t nomes[64];
	int nvistos;
	bool caixa;			/* não liga nada além do básico */
};

static const char *const SENSIVEIS[] = {
	"ext_image_copy_capture_manager_v1",
	"ext_output_image_capture_source_manager_v1",
	"ext_foreign_toplevel_image_capture_source_manager_v1",
	"ext_foreign_toplevel_list_v1",
	"ext_session_lock_manager_v1",
	"zwlr_layer_shell_v1",
	"ext_idle_notifier_v1",
};
#define NSENSIVEIS (int)(sizeof(SENSIVEIS) / sizeof(SENSIVEIS[0]))

static const struct ext_foreign_toplevel_list_v1_listener lista_ouvir;

static void
global(void *d, struct wl_registry *r, uint32_t nome, const char *iface, uint32_t v)
{
	struct con *c = d;
	(void)v;
	if (c->nvistos < 64) {
		snprintf(c->vistos[c->nvistos], sizeof(c->vistos[0]), "%s", iface);
		c->nomes[c->nvistos++] = nome;
	}
	if (strcmp(iface, "wl_compositor") == 0)
		c->comp = wl_registry_bind(r, nome, &wl_compositor_interface, 4);
	else if (strcmp(iface, "wl_shm") == 0)
		c->shm = wl_registry_bind(r, nome, &wl_shm_interface, 1);
	else if (strcmp(iface, "wl_seat") == 0)
		c->seat = wl_registry_bind(r, nome, &wl_seat_interface, 5);
	else if (strcmp(iface, "wl_output") == 0 && c->nsaidas < 2)
		c->saidas[c->nsaidas++] = wl_registry_bind(r, nome, &wl_output_interface, 1);
	else if (strcmp(iface, "xdg_wm_base") == 0)
		c->wm = wl_registry_bind(r, nome, &xdg_wm_base_interface, 1);
	else if (c->caixa)
		return;
	else if (strcmp(iface, "ext_session_lock_manager_v1") == 0)
		c->trancas = wl_registry_bind(r, nome, &ext_session_lock_manager_v1_interface, 1);
	else if (strcmp(iface, "ext_foreign_toplevel_list_v1") == 0) {
		c->lista = wl_registry_bind(r, nome, &ext_foreign_toplevel_list_v1_interface, 1);
		ext_foreign_toplevel_list_v1_add_listener(c->lista, &lista_ouvir, c);
	} else if (strcmp(iface, "ext_output_image_capture_source_manager_v1") == 0)
		c->fontes_telas = wl_registry_bind(r, nome,
		    &ext_output_image_capture_source_manager_v1_interface, 1);
	else if (strcmp(iface, "ext_foreign_toplevel_image_capture_source_manager_v1") == 0)
		c->fontes_janelas = wl_registry_bind(r, nome,
		    &ext_foreign_toplevel_image_capture_source_manager_v1_interface, 1);
	else if (strcmp(iface, "ext_image_copy_capture_manager_v1") == 0)
		c->captura = wl_registry_bind(r, nome, &ext_image_copy_capture_manager_v1_interface, 1);
}

static void
global_saiu(void *d, struct wl_registry *r, uint32_t nome)
{
	(void)d; (void)r; (void)nome;
}

static const struct wl_registry_listener registro = { global, global_saiu };

static void
ping(void *d, struct xdg_wm_base *w, uint32_t s)
{
	(void)d;
	xdg_wm_base_pong(w, s);
}

static const struct xdg_wm_base_listener wm_ouvir = { ping };

static bool
viu(const struct con *c, const char *iface)
{
	for (int i = 0; i < c->nvistos; i++)
		if (strcmp(c->vistos[i], iface) == 0)
			return true;
	return false;
}

static bool
abrir(struct con *c, bool caixa)
{
	memset(c, 0, sizeof(*c));
	c->caixa = caixa;
	c->dpy = wl_display_connect(NULL);
	if (c->dpy == NULL)
		return false;
	c->reg = wl_display_get_registry(c->dpy);
	wl_registry_add_listener(c->reg, &registro, c);
	wl_display_roundtrip(c->dpy);
	if (c->wm != NULL)
		xdg_wm_base_add_listener(c->wm, &wm_ouvir, c);
	if (c->seat != NULL)
		c->ptr = wl_seat_get_pointer(c->seat);
	wl_display_roundtrip(c->dpy);
	return c->comp && c->shm && c->wm && c->nsaidas > 0;
}

/* Despacha até *cond ficar verdadeiro ou o prazo (ms) passar. */
static bool
esperar(struct con *c, const int *cond, int ms)
{
	int64_t fim = agora_ms() + ms;
	if (wl_display_dispatch_pending(c->dpy) < 0)
		return false;
	while (cond == NULL || !*cond) {
		while (wl_display_prepare_read(c->dpy) != 0)
			if (wl_display_dispatch_pending(c->dpy) < 0)
				return false;
		if (cond != NULL && *cond) {
			wl_display_cancel_read(c->dpy);
			break;
		}
		if (wl_display_flush(c->dpy) < 0 && errno != EAGAIN) {
			wl_display_cancel_read(c->dpy);
			return false;
		}
		int64_t falta = fim - agora_ms();
		if (falta <= 0) {
			wl_display_cancel_read(c->dpy);
			return cond == NULL;
		}
		struct pollfd p = { .fd = wl_display_get_fd(c->dpy), .events = POLLIN };
		if (poll(&p, 1, (int)falta) > 0) {
			if (wl_display_read_events(c->dpy) < 0)
				return false;
		} else {
			wl_display_cancel_read(c->dpy);
		}
		if (wl_display_dispatch_pending(c->dpy) < 0)
			return false;
	}
	return true;
}

static void
dormir(struct con *c, int ms)
{
	esperar(c, NULL, ms);
}

/* O código do último erro do protocolo, se foi na interface "i". */
static int
erro_em(struct con *c, const struct wl_interface *i)
{
	const struct wl_interface *qual = NULL;
	uint32_t id;
	if (wl_display_get_error(c->dpy) != EPROTO)
		return -1;
	uint32_t cod = wl_display_get_protocol_error(c->dpy, &qual, &id);
	return qual == i ? (int)cod : -2;
}

/* --- os buffers --------------------------------------------------------------------- */

struct buf {
	struct wl_buffer *b;
	uint32_t *px;
	int w, h, passo;
	size_t tam;
};

static bool
buf_novo(struct con *c, struct buf *b, int w, int h, uint32_t formato, uint32_t cor)
{
	memset(b, 0, sizeof(*b));
	b->w = w;
	b->h = h;
	b->passo = w * 4;
	b->tam = (size_t)b->passo * (size_t)h;
	int fd = memfd_create("captura-cliente", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, (off_t)b->tam) != 0)
		return false;
	b->px = mmap(NULL, b->tam, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (b->px == MAP_FAILED) {
		close(fd);
		return false;
	}
	for (size_t i = 0; i < b->tam / 4; i++)
		b->px[i] = cor;
	struct wl_shm_pool *pool = wl_shm_create_pool(c->shm, fd, (int32_t)b->tam);
	b->b = wl_shm_pool_create_buffer(pool, 0, w, h, b->passo, formato);
	wl_shm_pool_destroy(pool);
	close(fd);
	return true;
}

static void
buf_fim(struct buf *b)
{
	if (b->b != NULL)
		wl_buffer_destroy(b->b);
	if (b->px != NULL && b->px != MAP_FAILED)
		munmap(b->px, b->tam);
	memset(b, 0, sizeof(*b));
}

static uint32_t
pixel(const struct buf *b, int x, int y)
{
	return b->px[(size_t)y * (size_t)(b->passo / 4) + (size_t)x];
}

static bool
perto(uint32_t a, uint32_t b, int tol)
{
	for (int s = 0; s < 24; s += 8) {
		int d = (int)((a >> s) & 0xff) - (int)((b >> s) & 0xff);
		if (d > tol || d < -tol)
			return false;
	}
	return true;
}

static int
luz(uint32_t v)
{
	int r = (v >> 16) & 0xff, g = (v >> 8) & 0xff, b = v & 0xff;
	return r < g ? (r < b ? r : b) : (g < b ? g : b);
}

/* --- as janelas --------------------------------------------------------------------- */

struct janela {
	struct con *c;
	struct wl_surface *s;
	struct xdg_surface *x;
	struct xdg_toplevel *t;
	int configurou;
	uint32_t serial;
	struct buf b[4];
	int nb;
};

static void
j_xsup(void *d, struct xdg_surface *x, uint32_t s)
{
	struct janela *j = d;
	(void)x;
	j->serial = s;
	j->configurou = 1;
}

static const struct xdg_surface_listener j_xsup_ouvir = { j_xsup };

static void
j_top(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *e)
{
	(void)d; (void)t; (void)w; (void)h; (void)e;
}

static void
j_fechar(void *d, struct xdg_toplevel *t)
{
	(void)d; (void)t;
}

static const struct xdg_toplevel_listener j_top_ouvir = { .configure = j_top, .close = j_fechar };

static void
pintar(struct janela *j, int w, int h, uint32_t cor)
{
	struct buf *b = &j->b[j->nb++ % 4];
	buf_fim(b);
	buf_novo(j->c, b, w, h, WL_SHM_FORMAT_XRGB8888, cor);
	wl_surface_attach(j->s, b->b, 0, 0);
	wl_surface_damage_buffer(j->s, 0, 0, w, h);
	wl_surface_commit(j->s);
	wl_display_flush(j->c->dpy);
}

static bool
janela_abrir(struct con *c, struct janela *j, const char *titulo, const char *app, int w, int h,
    uint32_t cor)
{
	memset(j, 0, sizeof(*j));
	j->c = c;
	j->s = wl_compositor_create_surface(c->comp);
	j->x = xdg_wm_base_get_xdg_surface(c->wm, j->s);
	xdg_surface_add_listener(j->x, &j_xsup_ouvir, j);
	j->t = xdg_surface_get_toplevel(j->x);
	xdg_toplevel_add_listener(j->t, &j_top_ouvir, j);
	xdg_toplevel_set_title(j->t, titulo);
	xdg_toplevel_set_app_id(j->t, app);
	wl_surface_commit(j->s);
	if (!esperar(c, &j->configurou, 5000))
		return false;
	xdg_surface_ack_configure(j->x, j->serial);
	pintar(j, w, h, cor);
	wl_display_roundtrip(c->dpy);
	return true;
}

static void
janela_fechar(struct janela *j)
{
	xdg_toplevel_destroy(j->t);
	xdg_surface_destroy(j->x);
	wl_surface_destroy(j->s);
	for (int i = 0; i < 4; i++)
		buf_fim(&j->b[i]);
}

/* --- a lista das janelas ------------------------------------------------------------ */

struct alca {
	struct ext_foreign_toplevel_handle_v1 *h;
	char titulo[128], app[128], ident[64];
	int dones, fechada;
	bool usada;
};

static struct alca alcas[16];

static void
a_fechada(void *d, struct ext_foreign_toplevel_handle_v1 *h)
{
	(void)h;
	((struct alca *)d)->fechada = 1;
}

static void
a_feito(void *d, struct ext_foreign_toplevel_handle_v1 *h)
{
	(void)h;
	((struct alca *)d)->dones++;
}

static void
a_titulo(void *d, struct ext_foreign_toplevel_handle_v1 *h, const char *t)
{
	(void)h;
	snprintf(((struct alca *)d)->titulo, sizeof(alcas[0].titulo), "%s", t);
}

static void
a_app(void *d, struct ext_foreign_toplevel_handle_v1 *h, const char *a)
{
	(void)h;
	snprintf(((struct alca *)d)->app, sizeof(alcas[0].app), "%s", a);
}

static void
a_ident(void *d, struct ext_foreign_toplevel_handle_v1 *h, const char *i)
{
	(void)h;
	snprintf(((struct alca *)d)->ident, sizeof(alcas[0].ident), "%s", i);
}

static const struct ext_foreign_toplevel_handle_v1_listener alca_ouvir = {
	a_fechada, a_feito, a_titulo, a_app, a_ident,
};

static void
l_janela(void *d, struct ext_foreign_toplevel_list_v1 *l, struct ext_foreign_toplevel_handle_v1 *h)
{
	(void)d; (void)l;
	for (int i = 0; i < 16; i++)
		if (!alcas[i].usada) {
			alcas[i].usada = true;
			alcas[i].h = h;
			ext_foreign_toplevel_handle_v1_add_listener(h, &alca_ouvir, &alcas[i]);
			return;
		}
}

static int lista_acabou;

static void
l_acabou(void *d, struct ext_foreign_toplevel_list_v1 *l)
{
	(void)d; (void)l;
	lista_acabou = 1;
}

static const struct ext_foreign_toplevel_list_v1_listener lista_ouvir = { l_janela, l_acabou };

static struct alca *
alca_de(const char *app)
{
	for (int i = 0; i < 16; i++)
		if (alcas[i].usada && !alcas[i].fechada && strcmp(alcas[i].app, app) == 0)
			return &alcas[i];
	return NULL;
}

/* --- a captura ---------------------------------------------------------------------- */

struct sessao {
	struct ext_image_copy_capture_session_v1 *s;
	int w, h, done, parou;
	bool argb, xrgb;
};

static void
s_tamanho(void *d, struct ext_image_copy_capture_session_v1 *s, uint32_t w, uint32_t h)
{
	struct sessao *x = d;
	(void)s;
	x->w = (int)w;
	x->h = (int)h;
	x->argb = x->xrgb = false;
	x->done = 0;
}

static void
s_shm(void *d, struct ext_image_copy_capture_session_v1 *s, uint32_t f)
{
	struct sessao *x = d;
	(void)s;
	if (f == WL_SHM_FORMAT_ARGB8888)
		x->argb = true;
	if (f == WL_SHM_FORMAT_XRGB8888)
		x->xrgb = true;
}

static void
s_disp(void *d, struct ext_image_copy_capture_session_v1 *s, struct wl_array *a)
{
	(void)d; (void)s; (void)a;
}

static void
s_dmabuf(void *d, struct ext_image_copy_capture_session_v1 *s, uint32_t f, struct wl_array *a)
{
	(void)d; (void)s; (void)f; (void)a;
}

static void
s_feito(void *d, struct ext_image_copy_capture_session_v1 *s)
{
	(void)s;
	((struct sessao *)d)->done++;
}

static void
s_parou(void *d, struct ext_image_copy_capture_session_v1 *s)
{
	(void)s;
	((struct sessao *)d)->parou = 1;
}

static const struct ext_image_copy_capture_session_v1_listener sessao_ouvir = {
	s_tamanho, s_shm, s_disp, s_dmabuf, s_feito, s_parou,
};

static bool
sessao_abrir(struct con *c, struct sessao *x, struct ext_image_capture_source_v1 *f, uint32_t op)
{
	memset(x, 0, sizeof(*x));
	x->s = ext_image_copy_capture_manager_v1_create_session(c->captura, f, op);
	ext_image_copy_capture_session_v1_add_listener(x->s, &sessao_ouvir, x);
	return esperar(c, &x->done, 3000);
}

struct quadro {
	struct ext_image_copy_capture_frame_v1 *f;
	int pronto, falhou, motivo, transform, danos, horario;
	int dx, dy, dw, dh;
	uint64_t seg;
};

static void
q_transform(void *d, struct ext_image_copy_capture_frame_v1 *f, uint32_t t)
{
	(void)f;
	((struct quadro *)d)->transform = (int)t;
}

static void
q_dano(void *d, struct ext_image_copy_capture_frame_v1 *f, int32_t x, int32_t y, int32_t w, int32_t h)
{
	struct quadro *q = d;
	(void)f;
	q->danos++;
	q->dx = x;
	q->dy = y;
	q->dw = w;
	q->dh = h;
}

static void
q_horario(void *d, struct ext_image_copy_capture_frame_v1 *f, uint32_t hi, uint32_t lo, uint32_t ns)
{
	struct quadro *q = d;
	(void)f; (void)ns;
	q->horario = 1;
	q->seg = (uint64_t)hi << 32 | lo;
}

static void
q_pronto(void *d, struct ext_image_copy_capture_frame_v1 *f)
{
	(void)f;
	((struct quadro *)d)->pronto = 1;
}

static void
q_falhou(void *d, struct ext_image_copy_capture_frame_v1 *f, uint32_t motivo)
{
	struct quadro *q = d;
	(void)f;
	q->falhou = 1;
	q->motivo = (int)motivo;
}

static const struct ext_image_copy_capture_frame_v1_listener quadro_ouvir = {
	q_transform, q_dano, q_horario, q_pronto, q_falhou,
};

/* Um frame com o buffer "b": manda o capture (não espera). */
static void
quadro_pedir(struct sessao *x, struct quadro *q, struct buf *b)
{
	memset(q, 0, sizeof(*q));
	q->transform = -1;
	q->f = ext_image_copy_capture_session_v1_create_frame(x->s);
	ext_image_copy_capture_frame_v1_add_listener(q->f, &quadro_ouvir, q);
	ext_image_copy_capture_frame_v1_attach_buffer(q->f, b->b);
	ext_image_copy_capture_frame_v1_damage_buffer(q->f, 0, 0, b->w, b->h);
	ext_image_copy_capture_frame_v1_capture(q->f);
}

/* Espera o ready ou o failed. */
static bool
quadro_esperar(struct con *c, struct quadro *q, int ms)
{
	int64_t fim = agora_ms() + ms;
	while (!q->pronto && !q->falhou && agora_ms() < fim)
		if (!esperar(c, NULL, 20))
			return false;
	return q->pronto || q->falhou;
}

static void
quadro_fim(struct quadro *q)
{
	if (q->f != NULL)
		ext_image_copy_capture_frame_v1_destroy(q->f);
	q->f = NULL;
}

/* Captura uma vez (frame novo, espera, destrói): true com ready. */
static bool
capturar(struct con *c, struct sessao *x, struct buf *b, struct quadro *q, int ms)
{
	quadro_pedir(x, q, b);
	bool r = quadro_esperar(c, q, ms) && q->pronto;
	quadro_fim(q);
	return r;
}

/* --- o cursor ----------------------------------------------------------------------- */

struct cursor {
	struct ext_image_copy_capture_cursor_session_v1 *c;
	int entrou, saiu, dentro, x, y, hx, hy, posicoes;
};

static void
c_entrou(void *d, struct ext_image_copy_capture_cursor_session_v1 *c)
{
	struct cursor *k = d;
	(void)c;
	k->entrou++;
	k->dentro = 1;
}

static void
c_saiu(void *d, struct ext_image_copy_capture_cursor_session_v1 *c)
{
	struct cursor *k = d;
	(void)c;
	k->saiu++;
	k->dentro = 0;
}

static void
c_lugar(void *d, struct ext_image_copy_capture_cursor_session_v1 *c, int32_t x, int32_t y)
{
	struct cursor *k = d;
	(void)c;
	k->x = x;
	k->y = y;
	k->posicoes++;
}

static void
c_ponta(void *d, struct ext_image_copy_capture_cursor_session_v1 *c, int32_t x, int32_t y)
{
	struct cursor *k = d;
	(void)c;
	k->hx = x;
	k->hy = y;
}

static const struct ext_image_copy_capture_cursor_session_v1_listener cursor_ouvir = {
	c_entrou, c_saiu, c_lugar, c_ponta,
};

/* Move o ponteiro (pelo controle) e espera um pouco (o quadro). */
static void
mover(struct con *c, int x, int y)
{
	controle("mover %d %d\n", x, y);
	dormir(c, 150);
}

/* --- os testes ---------------------------------------------------------------------- */

#define COR1	0xffc03020u
#define COR2	0xff2050d0u
#define COR3	0xff30a040u

static struct ext_image_capture_source_v1 *
fonte_tela(struct con *c, int i)
{
	return ext_output_image_capture_source_manager_v1_create_source(c->fontes_telas, c->saidas[i]);
}

/* O identifier, o title e o app_id da janela de teste; o título novo; a
 * segunda janela. */
static void
testar_lista(struct con *c, struct janela *j)
{
	struct alca *a = alca_de("captura-cliente");
	if (a != NULL && strcmp(a->titulo, "Captura") == 0 && a->ident[0] && a->dones >= 1)
		ok("a lista das janelas: title \"%s\", app_id \"%s\", identifier \"%s\" e o done",
		    a->titulo, a->app, a->ident);
	else
		falhou("a janela de teste na lista (%s)", a ? a->titulo : "não veio");
	if (a == NULL)
		return;
	int dones = a->dones;
	xdg_toplevel_set_title(j->t, "Captura 2");
	wl_display_roundtrip(c->dpy);
	dormir(c, 100);
	if (strcmp(a->titulo, "Captura 2") == 0 && a->dones > dones)
		ok("o título novo chega à alça, com outro done");
	else
		falhou("o título novo na alça (%s, dones %d -> %d)", a->titulo, dones, a->dones);

	struct janela o;
	if (!janela_abrir(c, &o, "Outra", "captura-outra", 200, 150, COR3)) {
		falhou("a segunda janela não abriu");
		return;
	}
	dormir(c, 100);
	struct alca *b = alca_de("captura-outra");
	if (b != NULL && b->ident[0] && strcmp(b->ident, a->ident) != 0 && strcmp(b->titulo, "Outra") == 0)
		ok("a segunda janela: outro identifier (%s)", b->ident);
	else
		falhou("a segunda janela na lista (%s)", b ? b->ident : "não veio");
	janela_fechar(&o);
	wl_display_roundtrip(c->dpy);
	dormir(c, 100);
	if (b != NULL && b->fechada)
		ok("a segunda janela fechada: closed na alça");
	else
		falhou("a segunda janela fechada sem o closed");
}

static void
testar_tela(struct con *c, int jx, int jy, int jw, int jh)
{
	struct sessao s;
	struct quadro q;
	struct buf b;
	if (!sessao_abrir(c, &s, fonte_tela(c, 0), 0)) {
		falhou("a sessão da tela não mandou as restrições");
		return;
	}
	if (s.w == 1280 && s.h == 800 && s.argb && s.xrgb)
		ok("a sessão da tela: buffer_size 1280x800, ARGB8888 e XRGB8888, done");
	else
		falhou("as restrições da tela (%dx%d argb=%d xrgb=%d)", s.w, s.h, s.argb, s.xrgb);
	/* O ponteiro longe (na segunda tela, no canto): fora da foto e da
	 * captura da primeira. */
	mover(c, 1280 + 1200, 750);
	dormir(c, 400);
	buf_novo(c, &b, s.w, s.h, WL_SHM_FORMAT_XRGB8888, 0);
	quadro_pedir(&s, &q, &b);
	bool veio = quadro_esperar(c, &q, 3000) && q.pronto;
	if (veio && q.transform == WL_OUTPUT_TRANSFORM_NORMAL && q.danos >= 1 && q.dw == s.w &&
	    q.dh == s.h && q.horario && q.seg > 0)
		ok("a captura da tela: ready, com transform normal, o damage inteiro e o horário");
	else
		falhou("a captura da tela (pronto=%d falhou=%d motivo=%d transform=%d danos=%d horario=%d)",
		    q.pronto, q.falhou, q.motivo, q.transform, q.danos, q.horario);
	quadro_fim(&q);
	if (veio) {
		uint32_t meio = pixel(&b, jx + jw / 2, jy + jh / 2);
		if (perto(meio, COR1, 3) && luz(pixel(&b, 40, 700)) > 150)
			ok("a captura da tela: a cor da janela no lugar dela (%06x) e o papel fora",
			    meio & 0xffffff);
		else
			falhou("os pixels da captura da tela (janela %06x, papel %06x)", meio & 0xffffff,
			    pixel(&b, 40, 700) & 0xffffff);
		salvar_png("captura-tela.png", b.px, b.w, b.h, b.passo, true);
		controle("foto %s/captura-foto.png\n", pasta);
	}
	buf_fim(&b);

	/* A segunda tela: 1920x1200 (1280x800 lógicos em 1,5). */
	struct sessao s2;
	if (sessao_abrir(c, &s2, fonte_tela(c, 1), 0) && s2.w == 1920 && s2.h == 1200) {
		ok("a segunda tela, na escala 1,5: buffer_size 1920x1200");
		buf_novo(c, &b, s2.w, s2.h, WL_SHM_FORMAT_ARGB8888, 0);
		if (capturar(c, &s2, &b, &q, 3000))
			salvar_png("captura-tela2.png", b.px, b.w, b.h, b.passo, true);
		else
			falhou("a captura da segunda tela");
		buf_fim(&b);
	} else {
		falhou("a segunda tela (%dx%d)", s2.w, s2.h);
	}
	ext_image_copy_capture_session_v1_destroy(s2.s);

	/* Um segundo frame espera um quadro novo; e o cursor: com
	 * paint_cursors a seta aparece, sem ela não. */
	struct sessao sc;
	sessao_abrir(c, &sc, fonte_tela(c, 0), EXT_IMAGE_COPY_CAPTURE_MANAGER_V1_OPTIONS_PAINT_CURSORS);
	int cx = jx + jw / 2, cy = jy + jh / 2;
	mover(c, cx, cy);
	dormir(c, 400);
	struct buf b1, b2;
	buf_novo(c, &b1, 1280, 800, WL_SHM_FORMAT_XRGB8888, 0);
	buf_novo(c, &b2, 1280, 800, WL_SHM_FORMAT_XRGB8888, 0);
	/* A sessão sem o cursor já copiou: o frame espera o próximo quadro. */
	quadro_pedir(&s, &q, &b1);
	struct quadro q2;
	bool com = capturar(c, &sc, &b2, &q2, 3000);
	bool sem = quadro_esperar(c, &q, 3000) && q.pronto;
	quadro_fim(&q);
	/* A seta: tinta dentro dela (3, 10 a partir da ponta, que fica em 1, 1). */
	uint32_t p1 = sem ? pixel(&b1, cx + 2, cy + 9) : 0, p2 = com ? pixel(&b2, cx + 2, cy + 9) : 0;
	if (sem && com && perto(p1, COR1, 3) && luz(p2) < 0x60 && !perto(p2, COR1, 40))
		ok("paint_cursors: a seta na cópia (%06x); sem a opção, a janela (%06x)",
		    p2 & 0xffffff, p1 & 0xffffff);
	else
		falhou("paint_cursors (com=%d %06x, sem=%d %06x)", com, p2 & 0xffffff, sem, p1 & 0xffffff);
	buf_fim(&b1);
	buf_fim(&b2);
	ext_image_copy_capture_session_v1_destroy(sc.s);
	ext_image_copy_capture_session_v1_destroy(s.s);
}

/* Confere todos os pixels de uma captura de janela. */
static bool
toda(const struct buf *b, uint32_t cor, bool argb)
{
	for (int y = 0; y < b->h; y++)
		for (int x = 0; x < b->w; x++) {
			uint32_t v = pixel(b, x, y);
			if ((v & 0xffffff) != (cor & 0xffffff) || (argb && (v >> 24) != 0xff))
				return false;
		}
	return true;
}

static void
testar_janela(struct con *c, struct janela *j, int id)
{
	struct alca *a = alca_de("captura-cliente");
	if (a == NULL)
		return;
	struct ext_image_capture_source_v1 *f =
	    ext_foreign_toplevel_image_capture_source_manager_v1_create_source(c->fontes_janelas, a->h);
	struct sessao s;
	struct quadro q;
	struct buf b;
	if (sessao_abrir(c, &s, f, 0) && s.w == 400 && s.h == 300)
		ok("a sessão da janela: o tamanho do buffer dela (400x300)");
	else
		falhou("as restrições da janela (%dx%d)", s.w, s.h);

	/* Coberta por outra janela: a captura é da janela só. */
	struct janela o;
	janela_abrir(c, &o, "Por cima", "captura-cima", 500, 400, COR3);
	dormir(c, 200);
	buf_novo(c, &b, 400, 300, WL_SHM_FORMAT_ARGB8888, 0);
	if (capturar(c, &s, &b, &q, 3000) && toda(&b, COR1, true))
		ok("a captura da janela coberta: só ela, a cor exata em todos os pixels (alfa 255)");
	else
		falhou("a captura da janela coberta (%06x, pronto=%d)", pixel(&b, 10, 10), q.pronto);
	janela_fechar(&o);
	wl_display_roundtrip(c->dpy);

	/* Um buffer de outro tamanho, e um de outro formato. */
	struct buf errado;
	buf_novo(c, &errado, 399, 300, WL_SHM_FORMAT_XRGB8888, 0);
	quadro_pedir(&s, &q, &errado);
	if (quadro_esperar(c, &q, 2000) && q.falhou &&
	    q.motivo == EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS)
		ok("um buffer de outro tamanho: failed com buffer_constraints");
	else
		falhou("o buffer de outro tamanho (pronto=%d falhou=%d motivo=%d)", q.pronto, q.falhou,
		    q.motivo);
	quadro_fim(&q);
	buf_fim(&errado);
	buf_novo(c, &errado, 400, 301, WL_SHM_FORMAT_ARGB8888, 0);
	quadro_pedir(&s, &q, &errado);
	if (quadro_esperar(c, &q, 2000) && q.falhou &&
	    q.motivo == EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS)
		ok("um buffer de outra altura (ARGB8888): failed com buffer_constraints");
	else
		falhou("o buffer de outra altura (pronto=%d falhou=%d motivo=%d)", q.pronto, q.falhou,
		    q.motivo);
	quadro_fim(&q);
	buf_fim(&errado);

	/* O segundo frame espera um commit novo. */
	quadro_pedir(&s, &q, &b);
	quadro_esperar(c, &q, 700);
	bool esperou = !q.pronto && !q.falhou;
	pintar(j, 400, 300, COR2);
	bool veio = quadro_esperar(c, &q, 3000) && q.pronto;
	quadro_fim(&q);
	if (esperou && veio && toda(&b, COR2, true))
		ok("o segundo frame espera o commit novo da janela, e vem com a cor nova");
	else
		falhou("o segundo frame (esperou=%d veio=%d %06x)", esperou, veio, pixel(&b, 10, 10));

	/* Minimizada: o último conteúdo. */
	xdg_toplevel_set_minimized(j->t);
	wl_display_roundtrip(c->dpy);
	dormir(c, 200);
	pintar(j, 400, 300, COR1);
	memset(b.px, 0, b.tam);
	if (capturar(c, &s, &b, &q, 3000) && toda(&b, COR1, true))
		ok("minimizada: a captura traz o conteúdo dela");
	else
		falhou("a captura da janela minimizada (%06x)", pixel(&b, 10, 10));
	controle("ativar %d\n", id);
	dormir(c, 200);

	/* Outro tamanho: as restrições de novo, e o frame que esperava falha. */
	quadro_pedir(&s, &q, &b);
	dormir(c, 100);
	s.done = 0;
	pintar(j, 420, 300, COR1);
	quadro_esperar(c, &q, 3000);
	esperar(c, &s.done, 2000);
	if (q.falhou && q.motivo == EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS &&
	    s.done && s.w == 420 && s.h == 300)
		ok("o buffer mudou de tamanho: buffer_size 420x300 e done de novo; o frame falhou");
	else
		falhou("a mudança de tamanho (falhou=%d motivo=%d done=%d %dx%d)", q.falhou, q.motivo,
		    s.done, s.w, s.h);
	quadro_fim(&q);
	buf_fim(&b);
	buf_novo(c, &b, 420, 300, WL_SHM_FORMAT_XRGB8888, 0);
	if (capturar(c, &s, &b, &q, 3000) && toda(&b, COR1, false))
		ok("com o buffer novo (420x300), a captura vem");
	else
		falhou("a captura depois do tamanho novo");

	/* A tela bloqueada: a janela falha e o buffer fica como estava; a
	 * tela vem, sem a janela. */
	if (c->trancas == NULL) {
		falhou("sem o ext_session_lock_manager_v1");
	} else {
		int x, y, w, h, i;
		janela_lugar("captura-cliente", &i, &x, &y, &w, &h);
		struct ext_session_lock_v1 *l = ext_session_lock_manager_v1_lock(c->trancas);
		wl_display_roundtrip(c->dpy);
		dormir(c, 300);
		for (size_t k = 0; k < b.tam / 4; k++)
			b.px[k] = 0x12345678;
		pintar(j, 420, 300, COR2);
		quadro_pedir(&s, &q, &b);
		bool falhou_ = quadro_esperar(c, &q, 2000) && q.falhou &&
		    q.motivo == EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_UNKNOWN;
		quadro_fim(&q);
		bool intacto = pixel(&b, 0, 0) == 0x12345678 && pixel(&b, 200, 150) == 0x12345678;
		if (strcmp(estado("bloqueada"), "sim") == 0 && falhou_ && intacto)
			ok("bloqueada: a captura da janela falha (unknown) e nada é copiado");
		else
			falhou("a captura da janela bloqueada (falhou=%d motivo=%d intacto=%d bloqueada=%s)",
			    q.falhou, q.motivo, intacto, estado("bloqueada"));
		struct sessao st;
		struct buf bt;
		sessao_abrir(c, &st, fonte_tela(c, 0), 0);
		buf_novo(c, &bt, 1280, 800, WL_SHM_FORMAT_XRGB8888, 0);
		bool veio = capturar(c, &st, &bt, &q, 3000);
		uint32_t meio = veio ? pixel(&bt, x + w / 2, y + h / 2) : 0;
		if (veio && luz(meio) > 150 && !perto(meio, COR2, 40) && !perto(meio, COR1, 40))
			ok("bloqueada: a captura da tela vem só com o papel (%06x), sem a janela",
			    meio & 0xffffff);
		else
			falhou("a captura da tela bloqueada (veio=%d %06x)", veio, meio & 0xffffff);
		buf_fim(&bt);
		ext_image_copy_capture_session_v1_destroy(st.s);
		ext_session_lock_v1_unlock_and_destroy(l);
		wl_display_roundtrip(c->dpy);
		dormir(c, 200);
		pintar(j, 420, 300, COR1);
		if (strcmp(estado("bloqueada"), "nao") == 0 && capturar(c, &s, &b, &q, 3000) &&
		    toda(&b, COR1, false))
			ok("destravada: a captura da janela volta");
		else
			falhou("a captura da janela depois do unlock");
	}
	buf_fim(&b);

	/* O cursor na janela: a posição em relação a ela. */
	struct cursor k;
	memset(&k, 0, sizeof(k));
	int x, y, w, h, i;
	janela_lugar("captura-cliente", &i, &x, &y, &w, &h);
	k.c = ext_image_copy_capture_manager_v1_create_pointer_cursor_session(c->captura, f, c->ptr);
	ext_image_copy_capture_cursor_session_v1_add_listener(k.c, &cursor_ouvir, &k);
	mover(c, x + 50, y + 40);
	wl_display_roundtrip(c->dpy);
	bool dentro = k.dentro && k.x == 50 && k.y == 40;
	mover(c, x + w + 100, y + h + 60);
	wl_display_roundtrip(c->dpy);
	if (dentro && !k.dentro && k.saiu >= 1)
		ok("o cursor na janela: enter e position (50, 40) em relação a ela; leave ao sair");
	else
		falhou("o cursor na janela (dentro=%d %d,%d saiu=%d)", dentro, k.x, k.y, k.saiu);

	/* A janela fecha: closed, stopped e o frame que esperava falha. */
	buf_novo(c, &b, 420, 300, WL_SHM_FORMAT_XRGB8888, 0);
	quadro_pedir(&s, &q, &b);
	dormir(c, 100);
	janela_fechar(j);
	wl_display_roundtrip(c->dpy);
	quadro_esperar(c, &q, 2000);
	dormir(c, 100);
	if (a->fechada && s.parou && q.falhou &&
	    q.motivo == EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_STOPPED && k.saiu >= 1)
		ok("a janela fechada: closed na alça, stopped na sessão, o frame falha (stopped)");
	else
		falhou("a janela fechada (closed=%d stopped=%d falhou=%d motivo=%d)", a->fechada, s.parou,
		    q.falhou, q.motivo);
	quadro_fim(&q);
	buf_fim(&b);
	ext_image_copy_capture_cursor_session_v1_destroy(k.c);
	ext_image_copy_capture_session_v1_destroy(s.s);
	ext_image_capture_source_v1_destroy(f);
}

static void
testar_cursor(struct con *c)
{
	struct cursor k;
	memset(&k, 0, sizeof(k));
	struct ext_image_capture_source_v1 *f = fonte_tela(c, 0);
	mover(c, 1280 + 600, 400);
	k.c = ext_image_copy_capture_manager_v1_create_pointer_cursor_session(c->captura, f, c->ptr);
	ext_image_copy_capture_cursor_session_v1_add_listener(k.c, &cursor_ouvir, &k);
	wl_display_roundtrip(c->dpy);
	bool fora = !k.dentro && k.entrou == 0;
	mover(c, 100, 500);
	wl_display_roundtrip(c->dpy);
	struct sessao s;
	memset(&s, 0, sizeof(s));
	s.s = ext_image_copy_capture_cursor_session_v1_get_capture_session(k.c);
	ext_image_copy_capture_session_v1_add_listener(s.s, &sessao_ouvir, &s);
	esperar(c, &s.done, 2000);
	/* A seta: 20x28 lógicos, na textura da maior escala (aqui 1,5: 40x56),
	 * com a ponta em (1, 1) lógico. */
	int e = s.w / 20;
	if (fora && k.dentro && k.entrou == 1 && k.x == 100 && k.y == 500 && e >= 1 &&
	    s.w == 20 * e && s.h == 28 * e && k.hx == e && k.hy == e)
		ok("o cursor na tela: enter, position (100, 500), hotspot (%d, %d), a imagem %dx%d",
		    k.hx, k.hy, s.w, s.h);
	else
		falhou("o cursor na tela (fora=%d dentro=%d entrou=%d %d,%d ponta %d,%d imagem %dx%d)",
		    fora, k.dentro, k.entrou, k.x, k.y, k.hx, k.hy, s.w, s.h);
	struct buf b;
	struct quadro q;
	buf_novo(c, &b, s.w > 0 ? s.w : 1, s.h > 0 ? s.h : 1, WL_SHM_FORMAT_ARGB8888, 0x12345678);
	if (capturar(c, &s, &b, &q, 3000) && e >= 1) {
		uint32_t dentro = pixel(&b, 3 * e, 10 * e), canto = pixel(&b, s.w - 1, 0);
		if ((dentro >> 24) == 0xff && luz(dentro) < 0x60 && (canto >> 24) == 0)
			ok("a imagem do cursor: a tinta da seta (%08x) e o transparente fora (%08x)",
			    dentro, canto);
		else
			falhou("a imagem do cursor (%08x, %08x)", dentro, canto);
	} else {
		falhou("a captura da imagem do cursor");
	}
	buf_fim(&b);
	mover(c, 101, 502);
	wl_display_roundtrip(c->dpy);
	bool moveu = k.x == 101 && k.y == 502;
	mover(c, 1280 + 600, 400);
	wl_display_roundtrip(c->dpy);
	if (moveu && !k.dentro && k.saiu == 1)
		ok("o cursor anda (position 101, 502) e sai para a outra tela (leave)");
	else
		falhou("o cursor andando e saindo (%d,%d dentro=%d saiu=%d)", k.x, k.y, k.dentro, k.saiu);
	ext_image_copy_capture_session_v1_destroy(s.s);
	ext_image_copy_capture_cursor_session_v1_destroy(k.c);
	ext_image_capture_source_v1_destroy(f);
}

/* Os erros do protocolo, cada um numa conexão nova. */
static void
testar_erros(void)
{
	static const char *nomes[] = { "capture duas vezes", "capture sem buffer",
	    "create_frame com outro frame vivo" };
	static const int codigos[] = { EXT_IMAGE_COPY_CAPTURE_FRAME_V1_ERROR_ALREADY_CAPTURED,
	    EXT_IMAGE_COPY_CAPTURE_FRAME_V1_ERROR_NO_BUFFER,
	    EXT_IMAGE_COPY_CAPTURE_SESSION_V1_ERROR_DUPLICATE_FRAME };
	for (int t = 0; t < 3; t++) {
		struct con c;
		if (!abrir(&c, false) || c.captura == NULL) {
			falhou("%s: sem conexão", nomes[t]);
			continue;
		}
		struct sessao s;
		struct buf b;
		sessao_abrir(&c, &s, fonte_tela(&c, 0), 0);
		buf_novo(&c, &b, s.w, s.h, WL_SHM_FORMAT_XRGB8888, 0);
		struct ext_image_copy_capture_frame_v1 *f = ext_image_copy_capture_session_v1_create_frame(s.s);
		const struct wl_interface *i = &ext_image_copy_capture_frame_v1_interface;
		if (t == 0) {
			ext_image_copy_capture_frame_v1_attach_buffer(f, b.b);
			ext_image_copy_capture_frame_v1_capture(f);
			ext_image_copy_capture_frame_v1_capture(f);
		} else if (t == 1) {
			ext_image_copy_capture_frame_v1_capture(f);
		} else {
			ext_image_copy_capture_session_v1_create_frame(s.s);
			i = &ext_image_copy_capture_session_v1_interface;
		}
		wl_display_roundtrip(c.dpy);
		int e = erro_em(&c, i);
		if (e == codigos[t])
			ok("%s: o erro do protocolo (%d)", nomes[t], e);
		else
			falhou("%s: o erro %d (esperava %d)", nomes[t], e, codigos[t]);
		buf_fim(&b);
		wl_display_disconnect(c.dpy);
	}
}

static int
normal(void)
{
	struct con c;
	if (!abrir(&c, false)) {
		printf("  FALHOU sem conexão com o Wayland\n");
		return 1;
	}
	int faltam = 0;
	for (int i = 0; i < NSENSIVEIS; i++)
		faltam += !viu(&c, SENSIVEIS[i]);
	if (faltam == 0 && c.nsaidas == 2)
		ok("de fora da caixa, os %d globais sensíveis aparecem (e as duas telas)", NSENSIVEIS);
	else
		falhou("faltam %d globais sensíveis (telas: %d)", faltam, c.nsaidas);
	if (!c.captura || !c.fontes_telas || !c.fontes_janelas || !c.lista)
		return 1;
	/* Os números deles, para o --caixa tentar o bind. */
	char caminho[1024];
	snprintf(caminho, sizeof(caminho), "%s/captura-globais.txt", pasta);
	FILE *g = fopen(caminho, "w");
	for (int i = 0; g != NULL && i < c.nvistos; i++)
		for (int k = 0; k < NSENSIVEIS; k++)
			if (strcmp(c.vistos[i], SENSIVEIS[k]) == 0)
				fprintf(g, "%u %s\n", c.nomes[i], c.vistos[i]);
	if (g != NULL)
		fclose(g);
	if (strcmp(estado("capturas"), "0") == 0)
		ok("o --estado: capturas=0 antes de alguém capturar");
	else
		falhou("o --estado das capturas (%s)", estado("capturas"));

	/* As cores exatas: a tinta desligada. */
	controle("tinta nao\n");
	struct janela j;
	if (!janela_abrir(&c, &j, "Captura", "captura-cliente", 400, 300, COR1)) {
		falhou("a janela de teste não abriu");
		return 1;
	}
	dormir(&c, 300);
	int id, x, y, w, h;
	if (!janela_lugar("captura-cliente", &id, &x, &y, &w, &h)) {
		falhou("a janela não está no controle");
		return 1;
	}
	printf("janela %d %d %d %d\n", x, y, w, h);
	testar_lista(&c, &j);
	testar_tela(&c, x, y, w, h);
	testar_cursor(&c);
	testar_janela(&c, &j, id);
	testar_erros();
	wl_display_roundtrip(c.dpy);
	dormir(&c, 100);
	if (strcmp(estado("capturas"), "0") == 0)
		ok("as sessões destruídas: capturas=0");
	else
		falhou("sobraram sessões (capturas=%s)", estado("capturas"));
	ext_foreign_toplevel_list_v1_stop(c.lista);
	esperar(&c, &lista_acabou, 2000);
	if (lista_acabou)
		ok("stop na lista: finished");
	else
		falhou("stop na lista sem o finished");
	wl_display_disconnect(c.dpy);
	return falhas == 0 ? 0 : 1;
}

/* O programa da caixa: nenhum global sensível, e o bind pelo número é
 * recusado. */
static int
na_caixa(void)
{
	struct con c;
	if (!abrir(&c, true)) {
		printf("  FALHOU sem conexão com o Wayland (ou sem os globais básicos)\n");
		return 1;
	}
	int vistos = 0;
	for (int i = 0; i < NSENSIVEIS; i++)
		if (viu(&c, SENSIVEIS[i])) {
			falhou("da caixa, o global %s aparece", SENSIVEIS[i]);
			vistos++;
		}
	if (vistos == 0)
		ok("da caixa (pid %d), nenhum dos %d globais sensíveis aparece", (int)getpid(), NSENSIVEIS);
	if (c.comp && c.shm && c.wm && c.seat && c.nsaidas == 2 && viu(&c, "wl_data_device_manager"))
		ok("da caixa, os outros globais continuam (wl_compositor, wl_shm, xdg_wm_base, wl_seat...)");
	else
		falhou("da caixa, faltam globais comuns");
	wl_display_disconnect(c.dpy);

	/* O bind pelo número de cada um (o que o de fora viu). */
	char caminho[1024], linha[256];
	snprintf(caminho, sizeof(caminho), "%s/captura-globais.txt", pasta);
	FILE *g = fopen(caminho, "r");
	int recusados = 0, tentados = 0;
	while (g != NULL && fgets(linha, sizeof(linha), g) != NULL) {
		unsigned nome;
		char iface[128];
		if (sscanf(linha, "%u %127s", &nome, iface) != 2)
			continue;
		tentados++;
		struct wl_display *d = wl_display_connect(NULL);
		if (d == NULL)
			continue;
		/* Com o nome certo da interface e a versão 1: se o global
		 * estivesse visível, o bind passaria. */
		const struct wl_interface falsa = { .name = iface, .version = 1 };
		struct wl_registry *r = wl_display_get_registry(d);
		wl_registry_bind(r, nome, &falsa, 1);
		wl_display_roundtrip(d);
		if (wl_display_get_error(d) != 0)
			recusados++;
		else
			falhou("da caixa, o bind de %s (%u) passou", iface, nome);
		wl_display_disconnect(d);
	}
	if (g != NULL)
		fclose(g);
	if (tentados == NSENSIVEIS && recusados == tentados)
		ok("da caixa, o bind pelo número de cada um dos %d é recusado", tentados);
	else
		falhou("o bind pelo número (%d de %d recusados)", recusados, tentados);
	return falhas == 0 ? 0 : 1;
}

int
main(int argc, char **argv)
{
	bool caixa = argc > 1 && strcmp(argv[1], "--caixa") == 0;
	if (argc > (caixa ? 2 : 1))
		pasta = argv[caixa ? 2 : 1];
	return caixa ? na_caixa() : normal();
}
