#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# O dano do lume-moldura (redesenhar só o que mudou), sem tela: com o
# tests/dano-cliente.c (janelas e menus de wl_shm que mudam aos pedaços),
# depois de cada passo, a foto do controle com o dano ligado é igual (até
# 1/255 por canal) à foto no mesmo estado depois de "dano tudo" (o quadro
# seguinte inteiro):
#   - duas janelas abrem;
#   - uma anda (arrastada pela barra: sobe para a frente e o fio muda);
#   - um pedaço de 10x10 de outra muda, com um damage_buffer só nele; e
#     esse quadro redesenha menos de 5 % da tela (dano= no --telas);
#   - um menu (xdg_popup) abre e fecha.
# Em quatro molduras:
#   - a Lume sem a viscosidade, numa tela;
#   - a Lume sem a viscosidade, em duas telas (a segunda em escala 1,5; a
#     janela anda até ficar nas duas);
#   - a Lume com a viscosidade (a foto depois de a tela assentar);
#   - a Ruptura.
# E o --estado diz dano=sim; com LUME_MOLDURA_SEM_DANO=1, dano=nao e todo
# quadro inteiro (dano=100).
#
#   sh tests/dano.sh LUME-MOLDURA PASTA DANO-CLIENTE
set -eu

MOLDURA=$(realpath "$1"); PASTA=$2; CLIENTE=$(realpath "$3")
AQUI=$(dirname "$(realpath "$0")")
mkdir -p "$PASTA"
PASTA=$(realpath "$PASTA")
export XDG_RUNTIME_DIR="$PASTA/rt"
rm -rf "$XDG_RUNTIME_DIR"
mkdir -m 700 "$XDG_RUNTIME_DIR"
export LIBGL_ALWAYS_SOFTWARE=1
export XCURSOR_THEME=nenhum
export HOME="$PASTA/casa"
unset XDG_CONFIG_HOME
mkdir -p "$HOME/.config/lume"
falhas=0

ok()    { echo "  ok    $*"; }
falhou() { echo "  FALHOU $*"; falhas=$((falhas + 1)); }
m()     { "$MOLDURA" "$@"; }
espera() {
	t=$1; shift
	i=0
	while [ $i -lt $((t * 4)) ]; do
		if "$@" >/dev/null 2>&1; then return 0; fi
		sleep 0.25; i=$((i + 1))
	done
	return 1
}
campo_estado() { m --estado | tr ' ' '\n' | sed -n "s/^$1=//p"; }
campo_tela() { m --telas | sed -n "s/^tela $1 .* $2=\([^ ]*\).*/\1/p"; }
# O lugar de uma janela pelo título: x y w h (o conteúdo).
janela() { m --janelas | awk -F'\t' -v t="$1" '$3 == t { print $4, $5, $6, $7 }'; }

PID=
CPID=
parar() {
	[ -n "$CPID" ] && { echo sair >&3 2>/dev/null || true; exec 3>&-; wait "$CPID" 2>/dev/null || true; }
	[ -n "$PID" ] && { m --sair > /dev/null 2>&1 || kill "$PID" 2>/dev/null || true; wait "$PID" 2>/dev/null || true; }
	PID=
	CPID=
}
trap 'parar' EXIT

# A moldura (o nome do socket e as opções) e o cliente, pela fila.
abrir() {
	nome=$1; shift
	export WAYLAND_DISPLAY="dano-$nome"
	"$MOLDURA" --sem-x --socket "$WAYLAND_DISPLAY" "$@" > "$PASTA/$nome-moldura.log" 2>&1 &
	PID=$!
	espera 20 test -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY.lume" || { cat "$PASTA/$nome-moldura.log"; exit 1; }
	rm -f "$PASTA/$nome-fila"
	mkfifo "$PASTA/$nome-fila"
	CLOG="$PASTA/$nome-cliente.log"
	"$CLIENTE" < "$PASTA/$nome-fila" > "$CLOG" 2>&1 &
	CPID=$!
	exec 3> "$PASTA/$nome-fila"
	espera 20 grep -q "^pronto inicio" "$CLOG" || { cat "$CLOG"; exit 1; }
}

# pede PEDIDO...: manda ao cliente e espera o "pronto" dele.
pede() {
	n=$(wc -l < "$CLOG")
	echo "$*" >&3
	i=0
	while [ $i -lt 80 ]; do
		if [ "$(wc -l < "$CLOG")" -gt "$n" ] && tail -n 1 "$CLOG" | grep -q "^pronto"; then
			return 0
		fi
		sleep 0.25; i=$((i + 1))
	done
	falhou "o cliente não respondeu a '$*' ($(tail -n 3 "$CLOG" | tr '\n' ';'))"
	return 1
}

# par NOME [ASSENTAR]: a foto com o dano e, no mesmo estado, depois de
# "dano tudo"; iguais. ASSENTAR: espera a viscosidade antes de cada foto.
# O relógio e os widgets da Ruptura (o processador, a rede) mudam sozinhos:
# se o minuto ou um widget virou entre as duas fotos, elas diferem sem
# erro do dano. Então até 5 pares; um erro do dano erra em todos.
par() {
	k=1
	while :; do
		[ -n "${2:-}" ] && sleep "$2"
		m --foto "$PASTA/$1-dano.png"
		m --dano tudo > /dev/null
		[ -n "${2:-}" ] && sleep "$2"
		m --foto "$PASTA/$1-tudo.png"
		if r=$(python3 "$AQUI/fotos-iguais.py" "$PASTA/$1-dano.png" "$PASTA/$1-tudo.png"); then
			ok "$1: com o dano, a mesma foto do quadro inteiro"
			return
		fi
		if [ $k -ge 5 ]; then
			falhou "$1: a foto com o dano difere do quadro inteiro: $r"
			m --dano >> "$PASTA/$1-dano.txt" 2>&1 || true
			return
		fi
		echo "  ($1: diferiu ($r), de novo)"
		k=$((k + 1))
		sleep 0.3
	done
}

# arrasta TÍTULO DX DY BARRA: a janela pela barra de título.
arrasta() {
	set -- $(janela "$1") "$2" "$3" "$4"
	x=$(( $1 + $3 / 2 )); y=$(( $2 - $7 / 2 ))
	m --mover "$x" "$y"
	m --apertar
	k=1
	while [ $k -le 5 ]; do
		m --mover $(( x + $5 * k / 5 )) $(( y + $6 * k / 5 ))
		sleep 0.1
		k=$((k + 1))
	done
	m --soltar
}

# Os passos, numa moldura aberta. NOME, a barra, a espera da viscosidade
# (vazia: sem), DX e DY do arrasto, e se confere a economia.
passos() {
	nome=$1; barra=$2; assentar=$3; dx=$4; dy=$5; economia=$6
	pede janela 0 420 300
	pede janela 1 320 220
	if espera 10 sh -c "[ -n \"\$(\"$MOLDURA\" --janelas | grep dano-1)\" ]"; then
		ok "$nome: as duas janelas abriram ($(janela dano-0 | tr ' ' ,) e $(janela dano-1 | tr ' ' ,))"
	else
		falhou "$nome: as janelas não abriram"
		return
	fi
	par "$nome-1-duas" $assentar

	antes=$(janela dano-0)
	arrasta dano-0 "$dx" "$dy" "$barra"
	if [ "$(janela dano-0)" != "$antes" ]; then
		ok "$nome: a janela andou ($antes -> $(janela dano-0))"
	else
		falhou "$nome: a janela não andou ($antes)"
	fi
	par "$nome-2-mover" $assentar

	# Dois pedaços de 10x10 (o primeiro tira do caminho a mistura do
	# quadro inteiro de antes); o segundo é medido.
	pede pedaco 1 30 30 10 10
	pede pedaco 1 60 40 10 10
	if [ "$economia" = sim ]; then
		pct=$(campo_tela 0 dano)
		if [ -n "$pct" ] && [ "$pct" -lt 5 ]; then
			ok "$nome: um pedaço de 10x10 redesenha $pct % da tela"
		else
			falhou "$nome: um pedaço de 10x10 redesenhou ${pct:-?} % da tela ($(m --dano | tr '\n' ';'))"
		fi
	fi
	par "$nome-3-pedaco" $assentar

	pede popup 1 40 40 140 90
	espera 10 sh -c "\"$MOLDURA\" --estado | grep -q ' menus=1 '" || true
	par "$nome-4-menu" $assentar
	pede fecha
	espera 10 sh -c "\"$MOLDURA\" --estado | grep -q ' menus=0 '" || true
	par "$nome-5-fechou" $assentar
}

echo "dano: a Lume sem a viscosidade, uma tela"
echo "viscosidade = 0" > "$HOME/.config/lume/moldura"
abrir lume --sem-tela 1024x640
if [ "$(campo_estado dano)" = sim ]; then ok "o --estado diz dano=sim"; else falhou "o --estado: $(m --estado)"; fi
i=$(campo_tela 0 idade)
if [ "$i" = 1 ]; then ok "sem tela, o alvo guarda o quadro anterior (idade=1)"; else falhou "idade=${i:-?}"; fi
passos lume 30 "" 150 90 sim
parar

echo "dano: a Lume sem a viscosidade, duas telas (a segunda em escala 1,5)"
abrir telas --sem-tela 1024x640,1200x750@1.5
passos telas 30 "" 500 60 sim
parar

echo "dano: a Lume com a viscosidade"
echo "viscosidade = 60" > "$HOME/.config/lume/moldura"
abrir visc --sem-tela 1024x640
passos visc 30 1 150 90 nao
parar

echo "dano: a Ruptura"
rm -f "$HOME/.config/lume/moldura"
abrir ruptura --sem-tela 1280x800 --interface ruptura
passos ruptura 34 "" 150 90 nao
parar

echo "dano: LUME_MOLDURA_SEM_DANO=1"
export LUME_MOLDURA_SEM_DANO=1
abrir sem --sem-tela 800x600
unset LUME_MOLDURA_SEM_DANO
if [ "$(campo_estado dano)" = nao ]; then ok "o --estado diz dano=nao"; else falhou "o --estado: $(m --estado)"; fi
pede janela 0 200 150
pede pedaco 0 10 10 10 10
pct=$(campo_tela 0 dano)
if [ "$pct" = 100 ]; then ok "sem o dano, todo quadro é inteiro (dano=100)"; else falhou "sem o dano: dano=${pct:-?}"; fi
parar

if [ $falhas -eq 0 ]; then
	echo "dano: tudo certo"
else
	echo "dano: $falhas falha(s)"
	exit 1
fi
