PROG=	lume-caixa
MAN=	lume-caixa.8
LIBADD=	jail

# O menu acha os atalhos dos apps na caixa (lume caixa ligar) antes dos
# originais: /var/db/lume/caixas vem primeiro no XDG_DATA_DIRS.
FILESGROUPS=	PERFIL
PERFIL=		lume-caixa.sh
PERFILDIR=	/etc/profile.d
PERFILMODE=	0644

.include <bsd.prog.mk>
