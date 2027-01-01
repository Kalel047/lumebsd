#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# A tela cheia direto do lume-moldura, sem tela (--sem-tela, sem DRM): a
# decisão de cada tela aparece no --telas (direto:nao(MOTIVO)) mesmo sem ir
# direto de verdade, com o tests/direto-cliente.c (uma janela em tela cheia
# que manda um quadro a cada retorno de quadro):
#   - sem janela: sem-cheia;
#   - wl_shm: sem-dmabuf;
#   - um dmabuf (o llvmpipe importa um memfd): com a tinta, tinta; sem ela,
#     com a seta pintada na tela, cursor; com o cursor escondido sobre a
#     janela, sem-drm (todas as outras condições valem);
#   - o menu de programas aberto: menu; fechado, sem-drm de novo;
#   - ARGB8888: alfa; com a região opaca inteira: sem-drm;
#   - uma subsuperfície: subsuperficie;
#   - com a viscosidade, um cliente que manda quadros sem parar (um vídeo):
#     sem-drm, sem esperar a tela assentar;
#   - LUME_MOLDURA_SEM_DIRETO: desligado;
#   - a Ruptura (sem a tinta): sem-drm;
#   - o --estado diz direto=0 (sem tela nada vai direto), e os buffers
#     voltam ao programa (release) sem nenhum zero_copy;
#   - o feedback do linux-dmabuf versão 4 (LUME_MOLDURA_TESTE_DISPOSITIVO
#     dá a placa de mentira): a tabela, o main_device, as tranches e o done,
#     sem os eventos format e modifier; sem placa, a versão 3.
# O resto da decisão (o plano, os recusados, o modeset) está nas contas
# (tests/direto-contas.c); a troca de verdade, no tests/vkms.sh.
#
#   sh tests/direto.sh LUME-MOLDURA PASTA DIRETO-CLIENTE
set -eu

MOLDURA=$(realpath "$1"); PASTA=$2; CLIENTE=$(realpath "$3")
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
# O direto da tela 0 (sim(ID) ou nao(MOTIVO)).
direto() { m --telas | sed -n 's/^tela 0 .* direto:\([^ ]*\).*/\1/p'; }
tem_direto() { [ "$(direto)" = "$1" ]; }
# motivo NOME QUER: espera o --telas dizer direto:QUER.
motivo() {
	if espera 10 tem_direto "$2"; then
		ok "$1: direto:$2"
	else
		falhou "$1: direto:$(direto), queria $2"
	fi
}

PID=
CPID=
parar_cliente() {
	[ -n "$CPID" ] && { kill "$CPID" 2>/dev/null || true; wait "$CPID" 2>/dev/null || true; }
	CPID=
}
parar() {
	parar_cliente
	[ -n "$PID" ] && { m --sair > /dev/null 2>&1 || kill "$PID" 2>/dev/null || true; wait "$PID" 2>/dev/null || true; }
	PID=
}
trap 'parar' EXIT

# abrir NOME [opções da moldura]: a moldura, sem tela.
abrir() {
	nome=$1; shift
	export WAYLAND_DISPLAY="direto-$nome"
	"$MOLDURA" --sem-x --socket "$WAYLAND_DISPLAY" "$@" > "$PASTA/$nome-moldura.log" 2>&1 &
	PID=$!
	espera 20 test -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY.lume" || { cat "$PASTA/$nome-moldura.log"; exit 1; }
}
# cliente LOG [opções]: o cliente em tela cheia, até ele dizer o tamanho.
cliente() {
	CLOG="$PASTA/$1.log"; shift
	"$CLIENTE" "$@" > "$CLOG" 2>&1 &
	CPID=$!
	espera 20 grep -q "^direto-cliente:" "$CLOG" || { cat "$CLOG"; falhou "o cliente não abriu"; }
}
# O ponteiro sobre a janela (o cliente esconde o cursor no enter).
sobre() { m --mover $(($1 + 1)) $(($2 + 1)) > /dev/null; m --mover "$1" "$2" > /dev/null; }

echo "direto: a Lume sem a viscosidade, uma tela"
echo "viscosidade = 0" > "$HOME/.config/lume/moldura"
LUME_MOLDURA_TESTE_DISPOSITIVO=/dev/null abrir lume --sem-tela 800x500
motivo "sem janela" "nao(sem-cheia)"

# O feedback (a versão 4, com a placa de mentira): o main_device é o de
# /dev/null, a tabela tem 16 bytes por par, sem os eventos antigos.
if "$CLIENTE" --feedback /dev/null > "$PASTA/feedback.log" 2>&1 && grep -q "^feedback certo" "$PASTA/feedback.log"; then
	ok "o feedback v4: $(grep '^feedback-padrao' "$PASTA/feedback.log" | cut -d' ' -f2-)"
else
	falhou "o feedback v4 ($(tr '\n' ';' < "$PASTA/feedback.log"))"
fi

m --tinta nao > /dev/null
cliente shm --shm
motivo "wl_shm" "nao(sem-dmabuf)"
parar_cliente

m --tinta sim > /dev/null
m --mover 2 2 > /dev/null
cliente memfd --memfd
if grep -q "dmabuf v4" "$CLOG"; then ok "o cliente ligou o linux-dmabuf na versão 4"; else falhou "a versão do linux-dmabuf ($(head -1 "$CLOG"))"; fi
motivo "dmabuf com a tinta" "nao(tinta)"
m --tinta nao > /dev/null
motivo "sem a tinta, a seta pintada na tela" "nao(cursor)"
sobre 400 250
motivo "o cursor escondido sobre a janela" "nao(sem-drm)"
if [ "$(campo_estado direto)" = 0 ]; then ok "o --estado diz direto=0"; else falhou "o --estado: direto=$(campo_estado direto)"; fi
m --menu sim > /dev/null
motivo "o menu de programas aberto" "nao(menu)"
m --menu nao > /dev/null
motivo "o menu fechado" "nao(sem-drm)"
sleep 1
set -- $(tail -n 1 "$CLOG" | tr ' ' '\n' | sed -n 's/^\(soltos\|zero_copy\)=//p')
if [ "${1:-0}" = 0 ] && [ "${2:-0}" -gt 10 ]; then
	ok "compondo: os buffers voltam (soltos=$2), nenhum zero_copy"
else
	falhou "os release compondo ($(tail -n 1 "$CLOG"))"
fi
parar_cliente

cliente alfa --memfd --alfa
motivo "ARGB8888 sem a região opaca" "nao(alfa)"
parar_cliente
cliente opaca --memfd --alfa --opaca
sobre 400 250
motivo "ARGB8888 com a região opaca inteira" "nao(sem-drm)"
parar_cliente
cliente sub --memfd --sub
motivo "uma subsuperfície" "nao(subsuperficie)"
parar_cliente
parar

echo "direto: sem a placa, o linux-dmabuf na versão 3"
abrir v3 --sem-tela 640x400
"$CLIENTE" --feedback > "$PASTA/feedback-v3.log" 2>&1 || true
if grep -q "pulou: o linux-dmabuf na versão 3" "$PASTA/feedback-v3.log"; then
	ok "sem a placa que desenha: a versão 3 (sem feedback)"
else
	falhou "sem a placa ($(tr '\n' ';' < "$PASTA/feedback-v3.log"))"
fi
parar

echo "direto: a Lume com a viscosidade (quadros sem parar, como um vídeo)"
echo "viscosidade = 35" > "$HOME/.config/lume/moldura"
abrir visc --sem-tela 800x500
m --tinta nao > /dev/null
m --mover 400 250 > /dev/null
cliente visc --memfd
sobre 400 250
motivo "com a viscosidade, mandando quadros" "nao(sem-drm)"
parar

echo "direto: LUME_MOLDURA_SEM_DIRETO"
echo "viscosidade = 0" > "$HOME/.config/lume/moldura"
LUME_MOLDURA_SEM_DIRETO=1 abrir desligado --sem-tela 800x500
m --tinta nao > /dev/null
m --mover 400 250 > /dev/null
cliente desligado --memfd
sobre 400 250
motivo "desligado" "nao(desligado)"
parar

echo "direto: a Ruptura"
abrir ruptura --sem-tela 1280x800 --interface ruptura
m --mover 640 400 > /dev/null
cliente ruptura --memfd
sobre 640 400
motivo "a Ruptura (sem a tinta)" "nao(sem-drm)"
parar

echo
if [ $falhas -eq 0 ]; then echo "direto: tudo certo"; else echo "direto: $falhas falha(s)"; exit 1; fi
