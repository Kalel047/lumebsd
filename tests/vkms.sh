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
#   - "telas reler" lê os conectores de novo e não muda nada;
#   - com o DIRETO-CLIENTE (tests/direto-cliente.c), a tela cheia direto: o
#     feedback do linux-dmabuf v4 (o main_device é a placa do vkms); uma
#     janela em tela cheia com buffers XRGB8888 lineares do gbm (ou burros)
#     do tamanho do modo, sem a tinta, vai direto (direto:sim no --telas,
#     as trocas diretas contando, o CRTC mostrando o framebuffer do
#     cliente); os buffers voltam ao programa só depois da troca seguinte
#     (nenhum release antes do presented do commit que o substituiu) e os
#     presented têm zero_copy; ligar a tinta volta a compor, sem tela preta
#     (a foto igual à de antes de ir direto). Se o vkms (ou o Mesa dele)
#     não importa os buffers, essa parte diz por quê e pula.
# Sem o módulo (ou sem sudo), diz que pulou e sai com 0: a falta dele não
# é falha.
#
#   sh tests/vkms.sh LUME-MOLDURA PASTA [DIRETO-CLIENTE]
set -u

MOLDURA=$(realpath "$1"); PASTA=$2
CLIENTE=; [ -n "${3:-}" ] && CLIENTE=$(realpath "$3")
AQUI=$(dirname "$(realpath "$0")")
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
# Com a viscosidade do padrão (35 ms): o cliente manda quadros sem parar
# (como um vídeo) e a tela cheia vai direto mesmo assim, sem esperar a tela
# assentar.
sudo mkdir -p "$R/casa/.config/lume"
echo "viscosidade = 35" | sudo tee "$R/casa/.config/lume/moldura" > /dev/null
mm() { sudo env XDG_RUNTIME_DIR="$R" WAYLAND_DISPLAY=lume-vkms "$MOLDURA" "$@"; }
campo() { mm --estado | tr ' ' '\n' | sed -n "s/^$1=//p"; }
sudo env XDG_RUNTIME_DIR="$R" HOME="$R/casa" LIBGL_ALWAYS_SOFTWARE=1 XCURSOR_THEME=nenhum \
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

# A tela cheia direto (com o cliente).
direto() { mm --telas | sed -n 's/^tela 0 .* direto:\([^ ]*\).*/\1/p'; }
tcampo() { mm --telas | sed -n "s/^tela 0 .* $1=\([^ ]*\).*/\1/p"; }
cli() { sudo env XDG_RUNTIME_DIR="$R" WAYLAND_DISPLAY=lume-vkms "$CLIENTE" "$@"; }
# espera_direto PREFIXO: o direto da tela 0 começa com ele (até 10 s).
espera_direto() {
	i=0
	while [ $i -lt 40 ]; do
		case "$(direto)" in "$1"*) return 0 ;; esac
		sleep 0.25; i=$((i + 1))
	done
	return 1
}
cores_ok() {
	# As faixas do cliente (vermelha, verde, azul): nenhum ponto preto.
	r=$(python3 "$AQUI/pixel.py" "$1" 50 100 "$2" 100 "$3" 100 2> /dev/null) || return 1
	! echo "$r" | grep -q '^0 0 0$'
}
if [ -z "$CLIENTE" ]; then
	echo "vkms: a tela cheia direto pulou (sem o direto-cliente)"
else
	cli --feedback "/dev/dri/$card" > "$PASTA/vkms-feedback.log" 2>&1
	if grep -q "^feedback certo" "$PASTA/vkms-feedback.log"; then
		ok "o feedback v4 no DRM: $(grep '^feedback-superficie' "$PASTA/vkms-feedback.log" | cut -d' ' -f2-)"
	elif grep -q "pulou" "$PASTA/vkms-feedback.log"; then
		echo "  pulou o feedback v4: $(grep pulou "$PASTA/vkms-feedback.log")"
	else
		falhou "o feedback v4 no DRM ($(tr '\n' ';' < "$PASTA/vkms-feedback.log"))"
	fi
	W=$(tcampo pixels | cut -dx -f1)
	cli --gbm "/dev/dri/$card" > "$PASTA/vkms-direto.log" 2>&1 &
	CPID=$!
	i=0
	while [ $i -lt 40 ] && ! grep -q "^direto-cliente" "$PASTA/vkms-direto.log"; do sleep 0.25; i=$((i + 1)); done
	if grep -q "pulou" "$PASTA/vkms-direto.log" || ! grep -q "^direto-cliente: [0-9]" "$PASTA/vkms-direto.log"; then
		echo "  pulou a tela cheia direto: $(head -3 "$PASTA/vkms-direto.log" | tr '\n' ';')"
	else
		head -1 "$PASTA/vkms-direto.log"
		# Com a tinta (a foto de antes de ir direto); depois sem ela.
		mm --mover 300 300 > /dev/null
		espera_direto "nao(tinta)" || true
		sleep 0.5
		mm --foto "$PASTA/vkms-direto-antes.png" > /dev/null
		mm --tinta nao > /dev/null
		if espera_direto "sim("; then
			ok "a janela em tela cheia vai direto ($(direto))"
			d0=$(tcampo diretos)
			sleep 1
			d1=$(tcampo diretos)
			if [ "${d1:-0}" -gt $((${d0:-0} + 5)) ]; then
				ok "as trocas diretas contam (de $d0 para $d1 em 1 s)"
			else
				falhou "as trocas diretas pararam ($d0, $d1)"
			fi
			vistos=
			for k in 1 2 3 4 5 6; do vistos="$vistos $(tcampo fb_direto)"; done
			crtc=$(sudo "$CLIENTE" --crtc "/dev/dri/$card" | sed -n '1s/.* fb=//p')
			for k in 1 2 3 4 5 6; do vistos="$vistos $(tcampo fb_direto)"; done
			if [ -n "$crtc" ] && [ "$crtc" != 0 ] && echo " $vistos " | grep -q " $crtc "; then
				ok "o CRTC mostra o framebuffer do cliente (fb=$crtc; vistos:$vistos)"
			else
				falhou "o CRTC (fb=$crtc; os do cliente:$vistos)"
			fi
			sleep 0.5
			e=$(grep '^estado' "$PASTA/vkms-direto.log" | tail -n 1)
			z=$(echo "$e" | tr ' ' '\n' | sed -n 's/^zero_copy=//p')
			ds=$(echo "$e" | tr ' ' '\n' | sed -n 's/^diretos_soltos=//p')
			cedo=$(echo "$e" | tr ' ' '\n' | sed -n 's/^cedo=//p')
			if [ "${z:-0}" -gt 0 ] && [ "${ds:-0}" -gt 0 ] && [ "${cedo:-1}" = 0 ]; then
				ok "zero_copy e os release só depois da troca seguinte ($e)"
			else
				falhou "os release e o zero_copy ($e)"
			fi
			mm --tinta sim > /dev/null
			if espera_direto "nao(tinta)"; then
				ok "com a tinta, volta a compor (direto:nao(tinta))"
			else
				falhou "a volta para a composição ($(direto))"
			fi
			sleep 0.5
			mm --foto "$PASTA/vkms-direto-depois.png" > /dev/null
			if cores_ok "$PASTA/vkms-direto-depois.png" $((W / 2)) $((W - 50)) &&
			    python3 "$AQUI/fotos-iguais.py" "$PASTA/vkms-direto-antes.png" "$PASTA/vkms-direto-depois.png" > /dev/null; then
				ok "a volta sem tela preta: a foto igual à de antes de ir direto"
			else
				falhou "a foto da volta ($(python3 "$AQUI/fotos-iguais.py" "$PASTA/vkms-direto-antes.png" "$PASTA/vkms-direto-depois.png"))"
			fi
		else
			m=$(direto)
			case "$m" in
			"nao(formato)"|"nao(recusado)"|"nao(sem-dmabuf)"|"nao(outra-placa)")
				echo "  pulou a tela cheia direto: o vkms não aceitou ($m; $(grep -i 'direto\|framebuffer' "$PASTA/moldura-vkms.log" | tail -n 2 | tr '\n' ';'))" ;;
			*)
				falhou "a janela em tela cheia não foi direto (direto:$m)" ;;
			esac
		fi
	fi
	sudo kill "$CPID" 2> /dev/null || kill "$CPID" 2> /dev/null || true
	wait "$CPID" 2> /dev/null || true
fi

mm --sair > /dev/null
sleep 1
sudo rm -rf "$R"
echo
if [ $falhas -eq 0 ]; then echo "vkms: tudo certo"; else echo "vkms: $falhas falha(s)"; cat "$PASTA/moldura-vkms.log"; exit 1; fi
