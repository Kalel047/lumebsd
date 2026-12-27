/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Os temas de cursores do lume-moldura: achar o tema, a cadeia dos que ele
 * herda e o arquivo de cada nome de cursor, ler o arquivo inteiro e passar
 * ao leitor de XCursor (as contas em xcursor-contas.h).
 *
 *   - O tema: "tema_cursor = NOME" em ~/.config/lume/moldura; sem a
 *     chave, XCURSOR_THEME; sem ela, "default". "nenhum" não procura
 *     nada (a seta da moldura). O tamanho: "tamanho_cursor = N", ou
 *     XCURSOR_SIZE, ou 24 (em pixels lógicos; a imagem escolhida é a do
 *     tamanho nominal mais perto de N vezes a maior escala das telas).
 *   - As pastas, nesta ordem: ~/.local/share/icons, ~/.icons,
 *     /usr/local/share/icons (o FreeBSD) e /usr/share/icons. Os cursores
 *     de um tema ficam na subpasta cursors/ dele, um arquivo por nome.
 *   - A herança: o index.theme do tema (o primeiro achado nas pastas),
 *     linha Inherits= da seção [Icon Theme], nomes separados por vírgula
 *     ou ponto e vírgula. A cadeia vai em largura: o tema, os que ele
 *     herda, os que esses herdam...; no máximo 8 temas e nenhum repetido
 *     (um laço no index.theme só para ali).
 *   - Um nome: procurado em cada tema da cadeia, pela ordem, em cada
 *     pasta; o primeiro arquivo que serve vale. Um arquivo estragado é
 *     pulado (com um aviso, uma vez) e a procura continua.
 *
 * Os nomes de tema e de cursor vêm de fora (o index.theme é de quem fez o
 * tema): sem "/", sem "." nem "..", e curtos. O arquivo tem de ser um
 * arquivo comum (o link simbólico, que os temas usam muito, é seguido) e
 * de no máximo 32 MiB.
 *
 * O que foi lido fica guardado (o nome e o tamanho pedido; também o que
 * faltou), até o tamanho pedido mudar.
 */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "moldura.h"
#include "xcursor-contas.h"

#define MAX_CADEIA	8
#define MAX_PASTAS	4
#define MAX_GUARDADOS	96
#define LADO_NOME	64

struct guardado {
	char nome[LADO_NOME];
	int pedido;
	bool falta;			/* procurado e não achado */
	struct xcursor_img img;
};

struct temas {
	char pastas[MAX_PASTAS][PATH_MAX];
	int npastas;
	char cadeia[MAX_CADEIA][LADO_NOME];
	int ncadeia;
	int tamanho;
	struct guardado g[MAX_GUARDADOS];
	int ng;
	bool avisou_estragado;
};

/* Um nome que pode virar parte de um caminho. */
static bool
nome_serve(const char *n)
{
	size_t l = strlen(n);
	if (l == 0 || l >= LADO_NOME || strcmp(n, ".") == 0 || strcmp(n, "..") == 0)
		return false;
	for (size_t i = 0; i < l; i++)
		if (n[i] == '/' || (unsigned char)n[i] < 0x20)
			return false;
	return true;
}

static bool
pasta_existe(const char *c)
{
	struct stat st;
	return stat(c, &st) == 0 && S_ISDIR(st.st_mode);
}

/* O tema existe em alguma pasta (com cursors/ ou com index.theme)? */
static bool
tema_existe(const struct temas *t, const char *tema)
{
	char c[PATH_MAX];
	for (int i = 0; i < t->npastas; i++) {
		snprintf(c, sizeof(c), "%s/%s", t->pastas[i], tema);
		if (pasta_existe(c))
			return true;
	}
	return false;
}

/* Lê um arquivo comum inteiro (no máximo "max" bytes). NULL se não deu. */
static uint8_t *
ler_inteiro(const char *caminho, size_t max, size_t *tam)
{
	int fd = open(caminho, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0)
		return NULL;
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
	    (uint64_t)st.st_size > max) {
		close(fd);
		return NULL;
	}
	size_t n = (size_t)st.st_size, lido = 0;
	uint8_t *b = malloc(n + 1);
	if (b == NULL) {
		close(fd);
		return NULL;
	}
	while (lido < n) {
		ssize_t r = read(fd, b + lido, n - lido);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			break;
		lido += (size_t)r;
	}
	close(fd);
	b[lido] = '\0';		/* o index.theme é lido como texto */
	*tam = lido;
	return b;
}

/* Os temas que "tema" herda (o Inherits= do index.theme), na cadeia. */
static void
herdar(struct temas *t, const char *tema)
{
	char c[PATH_MAX];
	uint8_t *txt = NULL;
	size_t tam = 0;
	for (int i = 0; i < t->npastas && txt == NULL; i++) {
		snprintf(c, sizeof(c), "%s/%s/index.theme", t->pastas[i], tema);
		txt = ler_inteiro(c, 256 * 1024, &tam);
	}
	if (txt == NULL)
		return;
	bool secao = false;
	char *salvo = NULL;
	for (char *l = strtok_r((char *)txt, "\n", &salvo); l != NULL; l = strtok_r(NULL, "\n", &salvo)) {
		while (isspace((unsigned char)*l))
			l++;
		size_t n = strlen(l);
		while (n > 0 && isspace((unsigned char)l[n - 1]))
			l[--n] = '\0';
		if (l[0] == '[') {
			secao = strcmp(l, "[Icon Theme]") == 0;
			continue;
		}
		if (!secao || strncmp(l, "Inherits", 8) != 0)
			continue;
		char *v = l + 8;
		while (isspace((unsigned char)*v))
			v++;
		if (*v != '=')
			continue;
		v++;
		/* Os nomes, por vírgula ou ponto e vírgula. */
		char *s2 = NULL;
		for (char *h = strtok_r(v, ",;", &s2); h != NULL; h = strtok_r(NULL, ",;", &s2)) {
			while (isspace((unsigned char)*h))
				h++;
			size_t hn = strlen(h);
			while (hn > 0 && isspace((unsigned char)h[hn - 1]))
				h[--hn] = '\0';
			if (!nome_serve(h) || t->ncadeia >= MAX_CADEIA)
				continue;
			bool repetido = false;
			for (int k = 0; k < t->ncadeia && !repetido; k++)
				repetido = strcmp(t->cadeia[k], h) == 0;
			if (!repetido && tema_existe(t, h))
				snprintf(t->cadeia[t->ncadeia++], LADO_NOME, "%s", h);
		}
		break;	/* uma linha Inherits só */
	}
	free(txt);
}

static void
soltar_guardados(struct temas *t)
{
	for (int i = 0; i < t->ng; i++)
		xcursor_soltar(&t->g[i].img);
	t->ng = 0;
}

bool
xcursor_iniciar(struct moldura *m)
{
	struct temas *t = calloc(1, sizeof(*t));
	if (t == NULL)
		return false;
	m->temas = t;

	/* O tamanho, em pixels lógicos. */
	const char *e = getenv("XCURSOR_SIZE");
	t->tamanho = m->tamanho_cursor > 0 ? m->tamanho_cursor : (e != NULL ? atoi(e) : 0);
	if (t->tamanho <= 0)
		t->tamanho = 24;
	if (t->tamanho < 8)
		t->tamanho = 8;
	if (t->tamanho > 256)
		t->tamanho = 256;

	/* As pastas. */
	const char *casa = getenv("HOME");
	if (casa != NULL && casa[0] == '/') {
		snprintf(t->pastas[t->npastas++], PATH_MAX, "%s/.local/share/icons", casa);
		snprintf(t->pastas[t->npastas++], PATH_MAX, "%s/.icons", casa);
	}
	snprintf(t->pastas[t->npastas++], PATH_MAX, "/usr/local/share/icons");
	snprintf(t->pastas[t->npastas++], PATH_MAX, "/usr/share/icons");

	/* O tema e a cadeia. */
	const char *tema = m->tema_cursor[0] ? m->tema_cursor : getenv("XCURSOR_THEME");
	bool pedido = tema != NULL && *tema;
	if (!pedido)
		tema = "default";
	if (strcmp(tema, "nenhum") == 0)
		return false;
	if (!nome_serve(tema) || !tema_existe(t, tema)) {
		if (pedido)
			fprintf(stderr, "lume-moldura: o tema de cursores \"%s\" não existe: "
			    "a seta da moldura\n", tema);
		return false;
	}
	snprintf(t->cadeia[t->ncadeia++], LADO_NOME, "%s", tema);
	for (int i = 0; i < t->ncadeia; i++)
		herdar(t, t->cadeia[i]);
	if (getenv("LUME_MOLDURA_DEPURAR")) {
		fprintf(stderr, "lume-moldura: o tema de cursores %s, tamanho %d; a cadeia:",
		    tema, t->tamanho);
		for (int i = 0; i < t->ncadeia; i++)
			fprintf(stderr, " %s", t->cadeia[i]);
		fputc('\n', stderr);
	}
	return true;
}

int
xcursor_tamanho(const struct moldura *m)
{
	return m->temas != NULL ? m->temas->tamanho : 24;
}

const char *
xcursor_tema(const struct moldura *m)
{
	return m->temas != NULL && m->temas->ncadeia > 0 ? m->temas->cadeia[0] : NULL;
}

/* O arquivo do nome em algum tema da cadeia, lido (img preenchida). */
static bool
procurar(struct temas *t, const char *nome, int pedido, struct xcursor_img *img)
{
	char c[PATH_MAX];
	for (int k = 0; k < t->ncadeia; k++)
		for (int i = 0; i < t->npastas; i++) {
			snprintf(c, sizeof(c), "%s/%s/cursors/%s", t->pastas[i], t->cadeia[k], nome);
			size_t tam = 0;
			uint8_t *b = ler_inteiro(c, XCURSOR_MAX_ARQUIVO, &tam);
			if (b == NULL)
				continue;
			const char *erro = xcursor_ler(b, tam, pedido, img);
			free(b);
			if (erro == NULL)
				return true;
			if (!t->avisou_estragado) {
				fprintf(stderr, "lume-moldura: o cursor %s não serve (%s); "
				    "os outros estragados não avisam\n", c, erro);
				t->avisou_estragado = true;
			}
		}
	return false;
}

const struct xcursor_img *
xcursor_achar(struct moldura *m, const char *nome, int pedido)
{
	struct temas *t = m->temas;
	if (t == NULL || t->ncadeia == 0 || !nome_serve(nome))
		return NULL;
	for (int i = 0; i < t->ng; i++)
		if (t->g[i].pedido == pedido && strcmp(t->g[i].nome, nome) == 0)
			return t->g[i].falta ? NULL : &t->g[i].img;
	/* Cheio: começa de novo (só com muitos nomes em vários tamanhos).
	 * Quem usa um guardado o procura de novo a cada revisão. */
	if (t->ng == MAX_GUARDADOS) {
		m->ct = NULL;
		soltar_guardados(t);
	}
	struct guardado *g = &t->g[t->ng++];
	memset(g, 0, sizeof(*g));
	snprintf(g->nome, sizeof(g->nome), "%s", nome);
	g->pedido = pedido;
	g->falta = !procurar(t, nome, pedido, &g->img);
	return g->falta ? NULL : &g->img;
}

void
xcursor_fechar(struct moldura *m)
{
	if (m->temas == NULL)
		return;
	soltar_guardados(m->temas);
	free(m->temas);
	m->temas = NULL;
	m->ct = NULL;
}
