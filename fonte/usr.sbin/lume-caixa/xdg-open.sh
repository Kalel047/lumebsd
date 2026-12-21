#!/bin/sh
#
# O xdg-open dos apps na caixa (lume-caixa): o link (http, https, mailto) ou
# o arquivo vai pelo portal da caixa, e a pessoa diz se ele abre fora, no
# programa padrão dela. Um arquivo abre como uma cópia só para ler.

if [ $# -ne 1 ]; then
	echo "uso: xdg-open LINK | ARQUIVO" >&2
	exit 1
fi
exec /usr/bin/lume-portal --abrir "$1"
