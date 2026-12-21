#!/bin/sh
#
# O xdg-email dos apps na caixa (lume-caixa): o mailto: vai pelo portal,
# como um link (o resto dos argumentos do xdg-email fica de fora).

para=
for a; do
	case "$a" in
	mailto:*) para="$a" ;;
	-*) ;;
	*@*) para="mailto:$a" ;;
	esac
done
if [ -z "$para" ]; then
	echo "uso: xdg-email ENDEREÇO | mailto:..." >&2
	exit 1
fi
exec /usr/bin/lume-portal --abrir "$para"
