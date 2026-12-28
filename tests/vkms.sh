#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# O compositor (lume-moldura) no DRM de verdade, numa placa de mentira do
# kernel: o vkms (o DRM virtual do Linux). Se o módulo existir, a moldura
# liga na placa dele (o caminho "propria" do lume-motor, com GBM e EGL) e
# confere:
#   - o --estado diz saida=drm e a tela do vkms (saidas=NOME@cardN:propria);
#   - os quadros andam (cada quadro com a tela espera a troca de página do
#     anterior: quadros que contam são trocas que terminaram);
#   - o cursor vai no plano da placa (cursor=hardware) e continua nele
#     depois de mexer o ponteiro;
#   - a foto sai do quadro da tela (o caminho do DRM);
#   - "telas reler" lê os conectores de novo e não muda nada.
# Sem o módulo (ou sem sudo), diz que pulou e sai com 0: a falta dele não
# é falha.
#
#   sh tests/vkms.sh LUME-MOLDURA PASTA
set -u

MOLDURA=$(realpath "$1"); PASTA=$2
pular() { echo "vkms: pulou ($*)"; exit 0; }
falhas=0
ok()     { echo "  ok    $*"; }
falhou() { echo "  FALHOU $*"; falhas=$((falhas + 1)); }

command -v sudo > /dev/null 2>&1 || pular "sem sudo"
sudo -n true 2> /dev/null || pular "o sudo pede senha"
# enable_cursor: o plano do cursor (o padrão nos kernels novos; um
# parâmetro que o módulo não conhece só gera um aviso).
if [ ! -d /sys/module/vkms ]; then
	if ! sudo modprobe vkms enable_cursor=1 2> /dev/null; then
		# No runner do GitHub, o vkms vem no linux-modules-extra.
		sudo apt-get install -y -q "linux-modules-extra-$(uname -r)" > /dev/null 2>&1 &&
		    sudo modprobe vkms enable_cursor=1 2> /dev/null || pular "sem o módulo vkms"
	fi
fi
# A placa do vkms: o dispositivo dele (platform/vkms nos kernels antigos,
# faux/vkms nos novos, às vezes sem o link do driver) ou o driver.
card=
for c in /sys/class/drm/card[0-9]*; do
	case "$(basename "$c")" in *-*) continue ;; esac	# os conectores (card0-HDMI-A-1)
	d=$(basename "$(readlink -f "$c/device" 2> /dev/null)")
	drv=
	[ -e "$c/device/driver" ] && drv=$(basename "$(readlink -f "$c/device/driver")")
	case "$d $drv" in
	*vkms*) card=$(basename "$c"); break ;;
	esac
done
[ -n "$card" ] || pular "o vkms não criou a placa"
echo "vkms: a placa /dev/dri/$card"

mkdir -p "$PASTA"
PASTA=$(realpath "$PASTA")
R=$(sudo mktemp -d)
sudo chmod 700 "$R"
mm() { sudo env XDG_RUNTIME_DIR="$R" WAYLAND_DISPLAY=lume-vkms "$MOLDURA" "$@"; }
campo() { mm --estado | tr ' ' '\n' | sed -n "s/^$1=//p"; }
sudo env XDG_RUNTIME_DIR="$R" LIBGL_ALWAYS_SOFTWARE=1 XCURSOR_THEME=nenhum \
    LUME_MOLDURA_SEM_X=1 "$MOLDURA" --dispositivo "/dev/dri/$card" --sem-x --socket lume-vkms \
    > "$PASTA/moldura-vkms.log" 2>&1 < /dev/null &
i=0
while [ $i -lt 80 ] && ! sudo test -S "$R/lume-vkms.lume"; do sleep 0.25; i=$((i + 1)); done
if ! sudo test -S "$R/lume-vkms.lume"; then
	cat "$PASTA/moldura-vkms.log"
	echo "vkms: a moldura não abriu na placa do vkms"
	exit 1
fi
head -3 "$PASTA/moldura-vkms.log"

s=$(campo saidas)
if [ "$(campo saida)" = drm ] && echo "$s" | grep -q "@$card:propria:"; then
	ok "no DRM: saida=drm, a tela do vkms ($s)"
else
	falhou "o --estado no DRM ($(mm --estado))"
fi
q0=$(echo "$s" | sed 's/.*://')
# Mudanças: cada uma pede quadro, que só sai depois da troca anterior.
for k in 1 2 3 4 5 6; do
	mm --mover $((100 + k * 40)) $((100 + k * 30)) > /dev/null
	mm --tinta nao > /dev/null
	sleep 0.2
	mm --tinta sim > /dev/null
	sleep 0.2
done
s=$(campo saidas)
q1=$(echo "$s" | sed 's/.*://')
if [ "${q1:-0}" -ge $((${q0:-0} + 3)) ]; then
	ok "os quadros andam (de $q0 para $q1): as trocas de página terminam"
else
	falhou "os quadros pararam ($q0, $q1): a troca de página não terminou"
fi
c=$(campo cursor)
if [ "$c" = hardware ]; then
	ok "o cursor no plano da placa (cursor=hardware), depois de mexer o ponteiro"
else
	falhou "o plano do cursor (cursor=$c; $(grep -i cursor "$PASTA/moldura-vkms.log" | tr '\n' ';'))"
fi
if mm --foto "$PASTA/vkms.png" > /dev/null && [ -s "$PASTA/vkms.png" ]; then
	ok "a foto do quadro da tela no DRM"
else
	falhou "a foto no DRM"
fi
if mm --telas reler > /dev/null && [ "$(campo telas)" = 1 ]; then
	ok "telas reler: os conectores lidos de novo, a mesma tela"
else
	falhou "telas reler ($(campo telas))"
fi
mm --sair > /dev/null
sleep 1
sudo rm -rf "$R"
echo
if [ $falhas -eq 0 ]; then echo "vkms: tudo certo"; else echo "vkms: $falhas falha(s)"; cat "$PASTA/moldura-vkms.log"; exit 1; fi
