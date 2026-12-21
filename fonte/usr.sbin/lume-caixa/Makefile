PROG=	lume-caixa
MAN=	lume-caixa.8
LIBADD=	jail

# O menu acha os atalhos dos apps na caixa (lume caixa ligar) antes dos
# originais: /var/db/lume/caixas vem primeiro no XDG_DATA_DIRS.
FILESGROUPS=	PERFIL ABRIR
PERFIL=		lume-caixa.sh
PERFILDIR=	/etc/profile.d
PERFILMODE=	0644

# Dentro da caixa, o xdg-open e o xdg-email vão pelo portal (lume-portal
# --abrir): o PATH do app começa por aqui.
ABRIR=		xdg-open.sh xdg-email.sh
ABRIRDIR=	/usr/libexec/lume-caixa
ABRIRMODE=	0555
ABRIRNAME_xdg-open.sh=	xdg-open
ABRIRNAME_xdg-email.sh=	xdg-email

.include <bsd.prog.mk>
