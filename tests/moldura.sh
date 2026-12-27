#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# O compositor (lume-moldura) sem tela, com apps Qt de verdade pelo
# Wayland, conferido pelo socket de controle (a lista das janelas, o estado
# e fotos):
#   - a janela abre com a moldura do servidor (xdg-decoration) e a tinta;
#   - Ctrl+Super+E empilha duas janelas (abas); um clique na aba troca;
#   - o teclado chega ao app (o título muda: documento modificado);
#   - arrastar e soltar um texto (wl_data_device: oferta, ação, drop);
#   - um menu do app (xdg_popup) abre, e um clique fora o fecha;
#   - o menu de programas abre, procura e fecha;
#   - minimizar e trazer de volta pelo painel; Alt+F4 fecha;
#   - Super+T desliga a tinta (a foto muda);
#   - um programa do X11 (o xterm, pelo Xwayland): a moldura, o teclado (um
#     comando que cria um arquivo), o menu solto dele (Ctrl+clique), copiar e
#     colar entre o X e o Wayland (com o xclip), a pilha com uma janela
#     Wayland e Alt+F4 (WM_DELETE_WINDOW);
#   - --sair encerra;
#   - numa tela 2560x1600 com escala 2, o Qt desenha em buffers 2x;
#   - a sessão (--sessao) roda a partida automática do XDG (a da pessoa
#     ganha da do sistema; Hidden, OnlyShowIn, NotShowIn e TryExec valem).
#
#   - um buffer da GPU (dmabuf, pelo tests/dmabuf-cliente.c): a moldura
#     importa, e as cores chegam certas (sem a tinta);
#   - dois monitores (1280x800 e 1920x1200 em 1,5), pelo
#     tests/telas-cliente.c: um wl_output e um xdg_output para cada um, com
#     a posição e o tamanho lógicos; a janela abre na tela do ponteiro, entra
#     nela (wl_surface.enter), recebe a escala 1,5 (wp_fractional_scale) e
#     desenha um buffer 1,5x com o tamanho lógico pelo viewporter, que a foto
#     mostra pixel a pixel (nítido); Super+Shift+Esquerda leva para a outra
#     tela (leave, enter, a escala 1 e um buffer novo); o Páginas maximiza na
#     segunda tela e a preenche;
#   - o horário dos quadros e a ociosidade, pelo tests/ocioso-cliente.c: o
#     wp_presentation (presented com o relógio e o refresh, discarded em
#     dois commits seguidos, a janela minimizada segura o pedido), o
#     ext_idle_notifier_v1 (idled e resumed, com o "ocioso" e o "mover" do
#     controle) e o zwp_idle_inhibit_manager_v1 (a comum não fica ociosa
#     com o inibidor na janela visível; a de entrada fica); o --estado
#     (ocioso, apagada) e a chave "apagar" da configuração;
#   - a tela de bloqueio e as camadas, pelo tests/camadas-cliente.c: um
#     painel de camada com zona exclusiva empurra a janela maximizada, o
#     erro do set_size, o teclado exclusive, o menu de uma camada; o lock
#     (locked, o configure com o tamanho da tela, o teclado e o ponteiro só
#     na superfície de bloqueio, os atalhos e a área de transferência
#     recusados, o segundo lock com finished, o unlock), o programa que
#     morre (sem-programa, o aviso na foto) e o "destravar" do controle; as
#     fotos com a tela bloqueada não mostram a janela nem as camadas; com
#     duas telas, uma superfície por tela e o teclado que passa com um
#     clique;
#   - a captura de tela e a lista das janelas, pelo tests/captura-cliente.c
#     (duas telas, 1280x800 e 1920x1200 em 1,5): a lista
#     (ext_foreign_toplevel_list_v1), a captura de uma tela e de uma janela
#     (ext_image_copy_capture_v1), o cursor, os erros, a tela bloqueada; as
#     cópias das telas batem pixel a pixel com uma foto do controle; e um
#     cliente "da caixa" (o pid dele em LUME_MOLDURA_TESTE_CAIXA) não vê os
#     globais sensíveis nem consegue o bind deles;
#   - as formas do cursor e o tema de cursores, pelo tests/cursor-cliente.c
#     e o tema de mentira do tests/xcursor-contas: a moldura usa o tema (a
#     seta comum, a mão no painel, a seta de redimensionar na borda), o
#     wp_cursor_shape_manager_v1 (o serial do enter, o nome antigo do tema,
#     o arquivo estragado e a forma que falta caem na seta, a animação, o
#     set_cursor depois, o aparelho inerte, invalid_shape), as cores nas
#     fotos, o tamanho 48 na escala 2 e com XCURSOR_SIZE;
#   - uma troca de quadro por monitor: duas telas de 60 e 20 Hz, cada uma no
#     seu ritmo (o --estado, saidas=), os retornos de quadro de uma janela no
#     ritmo da tela dela; e os monitores que chegam e saem com a moldura
#     aberta (o controle "telas mais" e "telas menos", pelo
#     tests/telas-cliente.c e o tests/camadas-cliente.c --hotplug): o
#     wl_output novo e o que sai, a janela da que saiu na primeira tela, o
#     closed das camadas e o bloqueio que continua nas outras.
#
# As seções 1 a 16 rodam sem tema de cursores (XCURSOR_THEME=nenhum): a
# seta da moldura, que as fotos e a captura conferem.
#
#   sh tests/moldura.sh LUME-MOLDURA PASTA LUME-PAGINAS LUME-SOM [DMABUF-CLIENTE [TELAS-CLIENTE
#       [OCIOSO-CLIENTE [CAMADAS-CLIENTE [CAPTURA-CLIENTE [XCURSOR-CONTAS CURSOR-CLIENTE]]]]]]
set -eu

MOLDURA=$(realpath "$1"); PASTA=$2; PAGINAS=$(realpath "$3"); SOM=$(realpath "$4")
DMABUF=${5:+$(realpath "$5")}
TELAS=${6:+$(realpath "$6")}
OCIOSO=${7:+$(realpath "$7")}
CAMADAS=${8:+$(realpath "$8")}
CAPTURA=${9:+$(realpath "$9")}
XCURSOR=${10:+$(realpath "${10}")}
CURSOR=${11:+$(realpath "${11}")}
mkdir -p "$PASTA"
PASTA=$(realpath "$PASTA")
export XDG_RUNTIME_DIR="$PASTA/rt"
rm -rf "$XDG_RUNTIME_DIR"
mkdir -m 700 "$XDG_RUNTIME_DIR"
export WAYLAND_DISPLAY=lume-teste
export LIBGL_ALWAYS_SOFTWARE=1
# Sem tema de cursores (a seção 17 escolhe o dela).
export XCURSOR_THEME=nenhum
falhas=0

ok()    { echo "  ok    $*"; }
falhou() { echo "  FALHOU $*"; falhas=$((falhas + 1)); }
m()     { "$MOLDURA" "$@"; }
janelas() { m --janelas; }
estado() { m --estado; }
# espera ATÉ SEGUNDOS COMANDO...: até o comando dar certo
espera() {
	t=$1; shift
	i=0
	while [ $i -lt $((t * 4)) ]; do
		if "$@" >/dev/null 2>&1; then return 0; fi
		sleep 0.25; i=$((i + 1))
	done
	return 1
}
tem_janela() { janelas | grep -q "$1"; }
campo_estado() { estado | tr ' ' '\n' | sed -n "s/^$1=//p"; }

"$MOLDURA" --sem-tela 1280x800 --socket lume-teste > "$PASTA/moldura.log" 2>&1 &
PID=$!
trap 'kill $PID 2>/dev/null || true' EXIT
espera 20 test -S "$XDG_RUNTIME_DIR/lume-teste.lume" || { cat "$PASTA/moldura.log"; exit 1; }
echo "moldura: $(estado)"

# 1. Uma janela, com a moldura nossa.
m --abrir "$PAGINAS"
if espera 30 tem_janela "Páginas"; then ok "o Páginas abriu"; else falhou "o Páginas não abriu"; fi
sleep 2
janelas
m --foto "$PASTA/moldura-1-paginas.png"
python3 - "$PASTA/moldura-1-paginas.png" <<'E' && ok "a barra de título (texto escuro sobre o papel)" || falhou "sem a barra de título"
import sys, zlib, struct
d = open(sys.argv[1], "rb").read()
w, h = struct.unpack(">II", d[16:24])
# PNG RGBA de 8 bits: junta os IDAT e desfaz os filtros.
idat = b"".join(d[i + 8:i + 8 + struct.unpack(">I", d[i:i + 4])[0]]
                for i in range(8, len(d)) if d[i + 4:i + 8] == b"IDAT")
raw = zlib.decompress(idat)
bpp, stride = 4, w * 4
linhas, ant = [], bytearray(stride)
for y in range(h):
    f = raw[y * (stride + 1)]
    ln = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
    for x in range(stride):
        a = ln[x - bpp] if x >= bpp else 0
        b = ant[x]
        c = ant[x - bpp] if x >= bpp else 0
        if f == 1: ln[x] = (ln[x] + a) & 255
        elif f == 2: ln[x] = (ln[x] + b) & 255
        elif f == 3: ln[x] = (ln[x] + (a + b) // 2) & 255
        elif f == 4:
            p = a + b - c; pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
            ln[x] = (ln[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
    linhas.append(ln); ant = ln
# A barra da janela maximizada: de y=30 a 60. Texto escuro à esquerda (o
# título) e os botões à direita.
escuros = sum(1 for y in range(32, 58) for x in range(4, 300) if linhas[y][4 * x] < 90)
botoes = sum(1 for y in range(32, 58) for x in range(w - 90, w - 4) if linhas[y][4 * x] < 90)
print(f"    pixels escuros: título {escuros}, botões {botoes}")
sys.exit(0 if escuros > 40 and botoes > 30 else 1)
E

# 2. A segunda janela e a pilha de abas.
m --abrir "$SOM"
if espera 30 tem_janela "Som"; then ok "o Som abriu"; else falhou "o Som não abriu"; fi
sleep 2
m --tecla ctrl+super+e
sleep 1
janelas
if [ "$(janelas | grep -c 'pilha=2')" = 2 ]; then ok "Ctrl+Super+E empilhou as duas"; else falhou "não empilhou"; fi
m --foto "$PASTA/moldura-2-abas.png"
# A aba do Páginas: a primeira, na barra (y = 45).
m --mover 100 45; m --clicar
sleep 1
if janelas | grep "Páginas" | grep -q "ativa,.*visivel"; then ok "o clique na aba trouxe o Páginas"; else falhou "a aba não trocou"; janelas; fi

# 3. O teclado: um documento em branco e um texto.
m --mover 140 300; m --clicar
sleep 3
m --texto "Ola do Wayland"
sleep 1
if espera 10 tem_janela "Sem título\*"; then ok "o texto chegou (documento modificado)"; else falhou "o teclado não chegou"; janelas; fi
m --foto "$PASTA/moldura-3-texto.png"

# 3b. Arrastar e soltar: a palavra "Ola" para a linha de baixo (o Qt
# arrasta pelo wl_data_device, mesmo dentro do mesmo programa).
for i in 1 2 3 4; do m --tecla enter; done
m --texto "Fim"
m --mover 195 226; m --clicar; m --clicar
sleep 0.5
m --apertar
for p in "200 230" "215 240" "250 260" "290 280" "320 300" "330 305"; do m --mover $p; sleep 0.2; done
sleep 0.5
m --foto "$PASTA/moldura-3b-arrastando.png"
m --soltar
sleep 1
if [ "$(campo_estado soltos)" = 1 ]; then ok "arrastar e soltar: o texto foi solto no alvo"; else falhou "o arrasto não terminou ($(estado))"; fi
m --foto "$PASTA/moldura-3c-solto.png"

# 4. Um menu do app (xdg_popup): Inserir.
m --mover 133 77; m --clicar
sleep 1
if [ "$(campo_estado menus)" = 1 ]; then ok "o menu Inserir abriu"; else falhou "o menu não abriu ($(estado))"; fi
m --mover 160 135
sleep 0.5
m --foto "$PASTA/moldura-4-menu.png"
m --mover 700 650; m --clicar
sleep 1
if [ "$(campo_estado menus)" = 0 ]; then ok "um clique fora fechou o menu"; else falhou "o menu não fechou"; fi

# 5. O menu de programas.
m --tecla super+espaco
if [ "$(campo_estado menu)" = aberto ]; then ok "Super+Espaço abriu o menu de programas"; else falhou "o menu de programas não abriu"; fi
m --texto pa
m --foto "$PASTA/moldura-5-programas.png"
m --tecla esc
if [ "$(campo_estado menu)" = fechado ]; then ok "Esc fechou o menu"; else falhou "Esc não fechou o menu"; fi

# 6. Minimizar e trazer de volta pelo painel.
m --tecla ctrl+super+shift+e
sleep 1
m --tecla super+baixo
sleep 1
if janelas | grep "Páginas" | grep -q "minimizada"; then ok "Super+Baixo minimizou"; else falhou "não minimizou"; janelas; fi
# A tarefa do Páginas é a primeira do painel.
m --mover 200 15; m --clicar
sleep 1
if janelas | grep "Páginas" | grep -q "ativa,.*visivel"; then ok "o painel trouxe de volta"; else falhou "o painel não trouxe"; janelas; fi

# 7. Super+T: sem a tinta, a foto muda.
m --foto "$PASTA/moldura-6-tinta.png"
m --tecla super+t
sleep 0.5
m --foto "$PASTA/moldura-7-sem-tinta.png"
if [ "$(campo_estado tinta)" = nao ] && ! cmp -s "$PASTA/moldura-6-tinta.png" "$PASTA/moldura-7-sem-tinta.png"; then
	ok "Super+T desligou a tinta"
else
	falhou "Super+T não mudou a tinta"
fi
m --tecla super+t

# 8. Alt+F4 fecha o Som.
m --ativar "$(janelas | awk -F'\t' '$2 == "lume-som" { print $1 }')"
m --tecla alt+f4
if espera 10 sh -c "! \"$MOLDURA\" --janelas | grep -q lume-som"; then ok "Alt+F4 fechou o Som"; else falhou "Alt+F4 não fechou"; fi

# 9. O X11: o xterm pelo Xwayland.
if [ "$(campo_estado x11)" != nao ] && command -v xterm >/dev/null; then
	ok "o Xwayland abriu ($(campo_estado x11))"
	m --abrir "xterm -T Terminal-X11"
	if espera 30 tem_janela "x11,"; then ok "o xterm abriu com a moldura"; else falhou "o xterm não abriu"; janelas; fi
	sleep 2
	rm -f "$PASTA/do-xterm"
	m --texto "touch $PASTA/do-xterm"
	m --tecla enter
	if espera 10 test -e "$PASTA/do-xterm"; then ok "o teclado chegou ao xterm"; else falhou "o teclado não chegou ao xterm"; fi
	X=$(janelas | awk -F'\t' '/x11,/ { print $4 + 100, $5 + 100 }')
	m --mover ${X% *} ${X#* }
	m --segurar ctrl; m --apertar
	sleep 1
	if [ "$(campo_estado menus)" = 1 ]; then ok "o menu solto do xterm (Ctrl+clique) abriu"; else falhou "o menu do xterm não abriu"; fi
	m --foto "$PASTA/moldura-8-x11.png"
	m --mover 1200 780; m --soltar; m --largar ctrl
	sleep 1
	if [ "$(campo_estado menus)" = 0 ]; then ok "soltar fora fechou o menu"; else falhou "o menu do xterm não fechou"; fi
	# A área de transferência entre o X e o Wayland: o xclip copia no X,
	# o Páginas cola (Wayland); o Páginas copia a palavra, o xclip lê.
	if command -v xclip >/dev/null; then
		m --ativar "$(janelas | awk -F'\t' '$2 == "lume-paginas" { print $1 }')"
		m --tecla ctrl+end; m --tecla enter
		printf 'DoX%s' "$$" | DISPLAY=$(campo_estado x11) timeout 20 xclip -selection clipboard -loops 1 &
		XP=$!
		sleep 1
		m --tecla ctrl+v
		wait $XP || true
		m --tecla ctrl+shift+esquerda; m --tecla ctrl+c
		sleep 1
		volta=$(DISPLAY=$(campo_estado x11) timeout 5 xclip -o -selection clipboard 2>/dev/null || true)
		if [ "$volta" = "DoX$$" ]; then ok "copiar e colar: do X ao Wayland e de volta ($volta)"; else falhou "a área de transferência entre o X e o Wayland ('$volta')"; fi
	fi
	m --ativar "$(janelas | awk -F'\t' '$2 == "lume-paginas" { print $1 }')"
	m --tecla ctrl+super+e
	sleep 1
	if janelas | grep "x11," | grep -q "pilha=2"; then ok "o xterm e o Páginas numa pilha"; else falhou "o xterm não empilhou"; janelas; fi
	m --ativar "$(janelas | awk -F'\t' '/x11,/ { print $1 }')"
	m --tecla alt+f4
	if espera 10 sh -c "! \"$MOLDURA\" --janelas | grep -q x11,"; then ok "Alt+F4 fechou o xterm"; else falhou "Alt+F4 não fechou o xterm"; fi
else
	falhou "sem o Xwayland ou o xterm"
fi

# 9b. Um buffer da GPU (dmabuf): faixas vermelha, verde e azul.
if [ -n "$DMABUF" ]; then
	m --abrir "$DMABUF 300 200"
	if espera 20 tem_janela "dmabuf-cliente"; then
		b=$(janelas | awk -F'\t' '$2 == "dmabuf-cliente" { print $11 }')
		case "$b" in
		*,gpu) ok "o dmabuf foi importado ($b)" ;;
		*) falhou "o dmabuf não foi importado ($b)" ;;
		esac
		m --tinta nao
		sleep 0.5
		m --foto "$PASTA/moldura-dmabuf.png"
		m --tinta sim
		set -- $(janelas | awk -F'\t' '$2 == "dmabuf-cliente" { print $4, $5 }')
		cores=$(python3 "$(dirname "$0")/pixel.py" "$PASTA/moldura-dmabuf.png" \
		    $(($1 + 50)) $(($2 + 100)) $(($1 + 150)) $(($2 + 100)) $(($1 + 250)) $(($2 + 100)) | tr '\n' ' ')
		echo "    cores: $cores"
		set -- $cores
		if [ "$1" -gt 150 ] && [ "$2" -lt 80 ] && [ "$5" -gt 120 ] && [ "$4" -lt 80 ] &&
		    [ "$9" -gt 150 ] && [ "$7" -lt 80 ]; then
			ok "as cores do dmabuf chegaram certas"
		else
			falhou "as cores do dmabuf"
		fi
		m --ativar "$(janelas | awk -F'\t' '$2 == "dmabuf-cliente" { print $1 }')"
		m --tecla alt+f4
	else
		falhou "o cliente do dmabuf não abriu"
	fi
fi

# 10. Sair.
m --sair
if espera 10 sh -c "! kill -0 $PID 2>/dev/null"; then ok "--sair encerrou"; else falhou "não saiu"; fi
trap - EXIT

# 11. Uma tela de alta densidade: 2560x1600 com escala 2. A tela lógica é
# 1280x800, e o Qt desenha o Som em buffers 2x (buffer_scale 2).
export WAYLAND_DISPLAY=lume-teste-2x
"$MOLDURA" --sem-tela 2560x1600 --escala 2 --sem-x --socket lume-teste-2x > "$PASTA/moldura-2x.log" 2>&1 &
PID=$!
trap 'kill $PID 2>/dev/null || true' EXIT
espera 20 test -S "$XDG_RUNTIME_DIR/lume-teste-2x.lume" || { cat "$PASTA/moldura-2x.log"; exit 1; }
if [ "$(campo_estado escala)" = 2 ] && [ "$(campo_estado tela)" = 1280x800 ]; then ok "escala 2: a tela lógica é 1280x800"; else falhou "a escala ($(estado))"; fi
m --abrir "$SOM"
if espera 30 tem_janela "Som"; then
	b=$(janelas | awk -F'\t' '$2 == "lume-som" { print $11 }')
	w=$(janelas | awk -F'\t' '$2 == "lume-som" { print $6 }')
	case "$b" in
	buffer=$((w * 2))x*@2) ok "o Som desenha em 2x ($b para $w pixels lógicos)" ;;
	*) falhou "o Som não desenhou em 2x ($b, largura $w)" ;;
	esac
else
	falhou "o Som não abriu na tela 2x"
fi
m --mover 400 300
m --foto "$PASTA/moldura-9-escala-2.png"
m --sair
espera 10 sh -c "! kill -0 $PID 2>/dev/null" || true
trap - EXIT

# 12. A partida automática da sessão (XDG autostart).
P="$PASTA/partida"
rm -rf "$P"
mkdir -p "$P/casa/.config/autostart" "$P/xdg/autostart"
e() { printf '[Desktop Entry]\nType=Application\nName=%s\nExec=sh -c "touch %s/%s"\n%s\n' "$2" "$P" "$2" "$3" > "$1"; }
e "$P/xdg/autostart/um.desktop" um ""
e "$P/xdg/autostart/sobreposto.desktop" sobreposto ""
e "$P/casa/.config/autostart/sobreposto.desktop" sobreposto "Hidden=true"
e "$P/casa/.config/autostart/da-pessoa.desktop" da-pessoa "OnlyShowIn=Lume;KDE;"
e "$P/xdg/autostart/so-kde.desktop" so-kde "OnlyShowIn=KDE;"
e "$P/xdg/autostart/nao-lume.desktop" nao-lume "NotShowIn=Lume;"
e "$P/xdg/autostart/sem-programa.desktop" sem-programa "TryExec=/nao/existe"
e "$P/xdg/autostart/desligado.desktop" desligado "X-GNOME-Autostart-enabled=false"
printf '[Desktop Entry]\nExec=sh -c "touch %s/codigo-%%%%"  %%U\n' "$P" > "$P/xdg/autostart/codigo.desktop"
export WAYLAND_DISPLAY=lume-teste-sessao
HOME="$P/casa" XDG_CONFIG_DIRS="$P/xdg" "$MOLDURA" --sem-tela 1024x768 --sem-x --sessao \
    --socket lume-teste-sessao > "$PASTA/moldura-sessao.log" 2>&1 &
PID=$!
trap 'kill $PID 2>/dev/null || true' EXIT
espera 20 test -S "$XDG_RUNTIME_DIR/lume-teste-sessao.lume" || { cat "$PASTA/moldura-sessao.log"; exit 1; }
espera 10 test -e "$P/um" -a -e "$P/da-pessoa" -a -e "$P/codigo-%" || true
sleep 1
if [ -e "$P/um" ] && [ -e "$P/da-pessoa" ] && [ -e "$P/codigo-%" ]; then
	ok "partida automática: as entradas da sessão rodaram (%U tirado, %% vira %)"
else
	falhou "partida automática: faltou rodar ($(ls "$P"))"
fi
n=""
for x in sobreposto so-kde nao-lume sem-programa desligado; do [ -e "$P/$x" ] && n="$n $x"; done
if [ -z "$n" ]; then ok "partida automática: Hidden (a da pessoa ganha), OnlyShowIn, NotShowIn, TryExec e o desligado não rodam"; else falhou "partida automática: rodaram$n"; fi
m --sair
espera 10 sh -c "! kill -0 $PID 2>/dev/null" || true
trap - EXIT
# 13. Dois monitores: 1280x800 (escala 1) e 1920x1200 (escala 1,5), lado a
# lado. O espaço lógico é 2560x800.
if [ -n "$TELAS" ]; then
	export WAYLAND_DISPLAY=lume-teste-telas
	"$MOLDURA" --sem-tela 1280x800,1920x1200@1.5 --sem-x --socket lume-teste-telas \
	    > "$PASTA/moldura-telas.log" 2>&1 &
	PID=$!
	trap 'kill $PID 2>/dev/null || true' EXIT
	espera 20 test -S "$XDG_RUNTIME_DIR/lume-teste-telas.lume" || { cat "$PASTA/moldura-telas.log"; exit 1; }
	if [ "$(campo_estado telas)" = 2 ] && [ "$(campo_estado tela)" = 2560x800 ] &&
	    m --telas | grep -q "^tela 1 nome=Virtual-2 x=1280 y=0 w=1280 h=800 pixels=1920x1200 escala=1.5"; then
		ok "duas telas lado a lado: 2560x800 lógicos, a segunda em 1,5"
	else
		falhou "as duas telas ($(estado); $(m --telas | tr '\n' ';'))"
	fi
	L="$PASTA/telas-cliente.log"
	rm -f "$L"
	m --mover 1900 400
	m --abrir "$TELAS $L 400 300"
	espera 20 grep -q "^buffer 600x450" "$L" || true
	if grep -q "^saida Virtual-1 0,0 1280x800 escala 1$" "$L" &&
	    grep -q "^saida Virtual-2 1280,0 1280x800 escala 2$" "$L"; then
		ok "um wl_output e um xdg_output por tela (a escala 1,5 arredondada para 2 no wl_output)"
	else
		falhou "as saídas ($(tr '\n' ';' < "$L" 2>/dev/null))"
	fi
	if grep -q "^entrou Virtual-2$" "$L" && grep -q "^escala 180$" "$L" && grep -q "^buffer 600x450$" "$L"; then
		ok "a janela abriu na tela do ponteiro: entrou nela, escala 1,5 (180/120), buffer 600x450"
	else
		falhou "a escala fracionária ($(tr '\n' ';' < "$L" 2>/dev/null))"
	fi
	set -- $(janelas | awk -F'\t' '$2 == "telas-cliente" { print $4, $5, $6, $7 }')
	if [ "${3:-}" = 400 ] && [ "${4:-}" = 300 ] && [ "${1:-0}" -ge 1280 ]; then
		ok "o viewporter: 400x300 lógicos com o buffer de 600x450, na segunda tela ($1,$2)"
	else
		falhou "o tamanho pelo viewporter ($(janelas | grep telas-cliente))"
	fi
	m --tinta nao
	sleep 0.5
	m --foto "$PASTA/moldura-10-duas-telas.png"
	m --tinta sim
	# No quadro: a segunda tela começa no pixel 1280, em 1,5.
	if [ -n "${1:-}" ]; then
		px=$((1280 + ($1 - 1280) * 3 / 2 + 20)); py=$(($2 * 3 / 2 + 100))
		cores=$(python3 "$(dirname "$0")/pixel.py" "$PASTA/moldura-10-duas-telas.png" \
		    $px $py $((px + 1)) $py $((px + 2)) $py $((px + 3)) $py | awk '{ print $1 }' | tr '\n' ' ')
		set -- $cores
		if { [ "$1" -gt 200 ] && [ "$2" -lt 50 ] && [ "$3" -gt 200 ] && [ "$4" -lt 50 ]; } ||
		    { [ "$1" -lt 50 ] && [ "$2" -gt 200 ] && [ "$3" -lt 50 ] && [ "$4" -gt 200 ]; }; then
			ok "nítido em 1,5: as colunas de um pixel chegam pixel a pixel ($cores)"
		else
			falhou "o buffer 1,5x foi esticado ($cores)"
		fi
	fi
	m --tecla super+shift+esquerda
	espera 10 grep -q "^buffer 400x300" "$L" || true
	if grep -q "^saiu Virtual-2$" "$L" && grep -q "^entrou Virtual-1$" "$L" &&
	    grep -q "^escala 120$" "$L" && grep -q "^buffer 400x300$" "$L"; then
		ok "Super+Shift+Esquerda: a janela foi para a primeira tela (leave, enter, escala 1, buffer 400x300)"
	else
		falhou "a troca de tela ($(tr '\n' ';' < "$L"))"
	fi
	m --mover 2000 400
	m --abrir "$PAGINAS"
	if espera 30 tem_janela "lume-paginas"; then
		# O Páginas abre maximizado: na tela do ponteiro, inteira (o painel
		# fica na primeira). Super+Cima volta e maximiza de novo.
		sleep 1
		set -- $(janelas | awk -F'\t' '$2 == "lume-paginas" { print $4, $5, $6, $7 }')
		a="$*"
		m --tecla super+cima
		sleep 1
		b=$(janelas | awk -F'\t' '$2 == "lume-paginas" { print $4 }')
		m --tecla super+cima
		sleep 1
		set -- $(janelas | awk -F'\t' '$2 == "lume-paginas" { print $4, $5, $6, $7 }')
		if [ "$a" = "1280 30 1280 770" ] && [ "$*" = "1280 30 1280 770" ] && [ "${b:-0}" -gt 1280 ]; then
			ok "o Páginas maximizado na segunda tela: 1280x770 a partir de 1280 (o painel fica na primeira)"
		else
			falhou "maximizar na segunda tela ($a; $b; $(janelas | grep lume-paginas))"
		fi
	else
		falhou "o Páginas não abriu na segunda tela"
	fi
	m --sair
	espera 10 sh -c "! kill -0 $PID 2>/dev/null" || true
	trap - EXIT
fi

# 14. O horário dos quadros e a ociosidade (wp_presentation,
# ext_idle_notifier_v1, zwp_idle_inhibit_manager_v1), com "apagar = 3" na
# configuração (sem tela, só conta o tempo: nada apaga).
if [ -n "$OCIOSO" ]; then
	export WAYLAND_DISPLAY=lume-teste-ocioso
	C="$PASTA/ocioso-casa"
	mkdir -p "$C/.config/lume"
	echo "apagar = 3" > "$C/.config/lume/moldura"
	HOME="$C" "$MOLDURA" --sem-tela 1280x800 --sem-x --socket lume-teste-ocioso \
	    > "$PASTA/moldura-ocioso.log" 2>&1 &
	PID=$!
	trap 'kill $PID 2>/dev/null || true' EXIT
	espera 20 test -S "$XDG_RUNTIME_DIR/lume-teste-ocioso.lume" || { cat "$PASTA/moldura-ocioso.log"; exit 1; }
	if [ "$(campo_estado apagar)" = 3 ] && [ "$(campo_estado apagada)" = nao ] &&
	    [ "$(campo_estado ocioso)" -lt 30 ]; then
		ok "a configuração: apagar = 3; o --estado mostra ocioso e apagada"
	else
		falhou "o estado da ociosidade ($(estado))"
	fi
	m --ocioso 400
	if [ "$(campo_estado ocioso)" -ge 400 ] && [ "$(campo_estado apagada)" = nao ]; then
		ok "--ocioso 400: ociosa há $(campo_estado ocioso) s, e sem tela nada apaga"
	else
		falhou "--ocioso ($(estado))"
	fi
	m --mover 10 10
	if [ "$(campo_estado ocioso)" -lt 2 ]; then
		ok "o mouse (de mentira) conta como atividade"
	else
		falhou "a atividade não zerou a ociosidade ($(estado))"
	fi
	if timeout 60 "$OCIOSO" > "$PASTA/ocioso-cliente.log" 2>&1; then
		cat "$PASTA/ocioso-cliente.log"
	else
		cat "$PASTA/ocioso-cliente.log"
		falhou "o ocioso-cliente"
	fi
	m --sair
	espera 10 sh -c "! kill -0 $PID 2>/dev/null" || true
	trap - EXIT
fi

# 15. A tela de bloqueio e as camadas (ext_session_lock_manager_v1,
# zwlr_layer_shell_v1). O cliente tira as fotos; aqui, os pixels: onde
# havia a janela, o painel, a barra e o menu de camada, com a tela
# bloqueada fica o papel (claro), ou a superfície de bloqueio (cinza 128,
# sem a tinta); sem o programa, o aviso no meio.
pixel() { python3 "$(dirname "$0")/pixel.py" "$@"; }
claro() { pixel "$@" | awk '$1 < 200 || $2 < 200 || $3 < 200 { r = 1 } END { exit r }'; }
escuro() { pixel "$@" | awk '$1 > 100 || $2 > 100 || $3 > 100 { r = 1 } END { exit r }'; }
cinza() { pixel "$@" | awk -v c="$CINZA" '$1 != c || $2 != c || $3 != c { r = 1 } END { exit r }'; }
if [ -n "$CAMADAS" ]; then
	export WAYLAND_DISPLAY=lume-teste-camadas
	"$MOLDURA" --sem-tela 1280x800 --sem-x --socket lume-teste-camadas \
	    > "$PASTA/moldura-camadas.log" 2>&1 &
	PID=$!
	trap 'kill $PID 2>/dev/null || true' EXIT
	espera 20 test -S "$XDG_RUNTIME_DIR/lume-teste-camadas.lume" || { cat "$PASTA/moldura-camadas.log"; exit 1; }
	if timeout 180 "$CAMADAS" "$PASTA" > "$PASTA/camadas-cliente.log" 2>&1; then
		grep -v '^janela ' "$PASTA/camadas-cliente.log"
	else
		grep -v '^janela ' "$PASTA/camadas-cliente.log"
		falhou "o camadas-cliente"
	fi
	set -- $(sed -n 's/^janela //p' "$PASTA/camadas-cliente.log")
	if [ $# -eq 4 ]; then
		# A janela, o painel (30 a 70), a barra (70 a 110) e o menu dela.
		PONTOS="$(($1 + 10)) $(($2 + 10)) 640 50 150 90 20 150"
		if escuro "$PASTA/bloqueio-1-antes.png" $PONTOS &&
		    escuro "$PASTA/bloqueio-4-destravada.png" $PONTOS; then
			ok "as fotos sem bloqueio mostram a janela e as camadas"
		else
			falhou "as fotos sem bloqueio ($(pixel "$PASTA/bloqueio-1-antes.png" $PONTOS | tr '\n' ';'))"
		fi
		if claro "$PASTA/bloqueio-2-so-papel.png" $PONTOS; then
			ok "bloqueada, sem a superfície: só o papel (nem a janela, nem o painel, nem o menu)"
		else
			falhou "bloqueada, a foto mostra a sessão ($(pixel "$PASTA/bloqueio-2-so-papel.png" $PONTOS | tr '\n' ';'))"
		fi
		if CINZA=128 cinza "$PASTA/bloqueio-3-superficie.png" $PONTOS; then
			ok "bloqueada, com a superfície: só ela, sem a tinta (128 128 128)"
		else
			falhou "a superfície de bloqueio na foto ($(pixel "$PASTA/bloqueio-3-superficie.png" $PONTOS | tr '\n' ';'))"
		fi
		# O aviso: tinta nas linhas do meio; a janela, não.
		linhas=""
		for y in $(seq 366 3 420); do
			for x in $(seq 160 4 1120); do linhas="$linhas $x $y"; done
		done
		minimo=$(pixel "$PASTA/bloqueio-5-sem-programa.png" $linhas | awk 'NR == 1 || $1 < m { m = $1 } END { print m }')
		if claro "$PASTA/bloqueio-5-sem-programa.png" $(($1 + 10)) $(($2 + 10)) 640 50 150 90 &&
		    [ "${minimo:-255}" -lt 100 ]; then
			ok "sem o programa: o papel com o aviso no meio (a tinta mais escura: $minimo)"
		else
			falhou "a foto sem o programa (aviso: $minimo)"
		fi
	else
		falhou "o camadas-cliente não disse onde estava a janela"
	fi
	m --sair
	espera 10 sh -c "! kill -0 $PID 2>/dev/null" || true
	trap - EXIT

	# Duas telas: 1280x800 e 1920x1200 em 1,5 (lógicos 1280x800).
	export WAYLAND_DISPLAY=lume-teste-camadas2
	"$MOLDURA" --sem-tela 1280x800,1920x1200@1.5 --sem-x --socket lume-teste-camadas2 \
	    > "$PASTA/moldura-camadas2.log" 2>&1 &
	PID=$!
	trap 'kill $PID 2>/dev/null || true' EXIT
	espera 20 test -S "$XDG_RUNTIME_DIR/lume-teste-camadas2.lume" || { cat "$PASTA/moldura-camadas2.log"; exit 1; }
	if timeout 120 "$CAMADAS" --telas "$PASTA" > "$PASTA/camadas-telas.log" 2>&1; then
		grep -v '^janela ' "$PASTA/camadas-telas.log"
	else
		grep -v '^janela ' "$PASTA/camadas-telas.log"
		falhou "o camadas-cliente --telas"
	fi
	set -- $(sed -n 's/^janela //p' "$PASTA/camadas-telas.log")
	if [ $# -eq 4 ]; then
		# A janela está na segunda tela: no quadro, a partir do pixel
		# 1280, em 1,5.
		px=$((1280 + ($1 + 10 - 1280) * 3 / 2)); py=$((($2 + 10) * 3 / 2))
		if CINZA=128 cinza "$PASTA/telas-1-bloqueada.png" 100 100 &&
		    CINZA=96 cinza "$PASTA/telas-1-bloqueada.png" $px $py &&
		    claro "$PASTA/telas-2-sem-a-segunda.png" $px $py 2800 1100; then
			ok "duas telas: cada tela com a sua superfície; sem a da segunda, só o papel nela"
		else
			falhou "as fotos das duas telas ($(pixel "$PASTA/telas-1-bloqueada.png" 100 100 $px $py | tr '\n' ';'))"
		fi
	else
		falhou "o camadas-cliente --telas não disse onde estava a janela"
	fi
	m --sair
	espera 10 sh -c "! kill -0 $PID 2>/dev/null" || true
	trap - EXIT
fi

# 16. A captura de tela e a lista das janelas (ext_image_copy_capture_v1,
# ext_image_capture_source_v1, ext_foreign_toplevel_list_v1) e o filtro da
# caixa. O cliente "da caixa" é um processo que espera: o pid dele vai em
# LUME_MOLDURA_TESTE_CAIXA (a variável só dos testes), e depois ele vira o
# captura-cliente --caixa (o exec guarda o pid).
# compara A.png B.png DX: uma grade de pontos de A (com o painel) igual à
# de B deslocada DX em x, com a folga de 3 (a viscosidade assentando).
compara() {
	pa=""; pb=""
	for y in 8 12 15 18 22 100 300 500 700 790; do
		for x in $(seq 4 31 1276); do pa="$pa $x $y"; pb="$pb $(($x + $3)) $y"; done
	done
	pixel "$1" $pa > "$PASTA/compara-a.txt"
	pixel "$2" $pb > "$PASTA/compara-b.txt"
	paste -d ' ' "$PASTA/compara-a.txt" "$PASTA/compara-b.txt" | awk '
	    function d(a, b) { return a > b ? a - b : b - a }
	    d($1, $4) > 3 || d($2, $5) > 3 || d($3, $6) > 3 { n++ }
	    END { print NR - n, NR; exit n > 0 }'
}
if [ -n "$CAPTURA" ]; then
	export WAYLAND_DISPLAY=lume-teste-captura
	rm -f "$PASTA/captura-vai"
	( while [ ! -e "$PASTA/captura-vai" ]; do sleep 0.1; done
	  exec "$CAPTURA" --caixa "$PASTA" ) > "$PASTA/captura-caixa.log" 2>&1 &
	CAIXA=$!
	LUME_MOLDURA_TESTE_CAIXA="$CAIXA" "$MOLDURA" --sem-tela 1280x800,1920x1200@1.5 --sem-x \
	    --socket lume-teste-captura > "$PASTA/moldura-captura.log" 2>&1 &
	PID=$!
	trap 'kill $PID $CAIXA 2>/dev/null || true' EXIT
	espera 20 test -S "$XDG_RUNTIME_DIR/lume-teste-captura.lume" || { cat "$PASTA/moldura-captura.log"; exit 1; }
	if timeout 180 "$CAPTURA" "$PASTA" > "$PASTA/captura-cliente.log" 2>&1; then
		grep '^  ' "$PASTA/captura-cliente.log"
	else
		grep '^  ' "$PASTA/captura-cliente.log"
		falhou "o captura-cliente"
	fi
	# As cópias das telas contra a foto do controle (o quadro inteiro: a
	# segunda tela começa no pixel 1280).
	if r=$(compara "$PASTA/captura-tela.png" "$PASTA/captura-foto.png" 0); then
		ok "a cópia da primeira tela bate com a foto ($r pontos)"
	else
		falhou "a cópia da primeira tela e a foto ($r pontos iguais)"
	fi
	if r=$(compara "$PASTA/captura-tela2.png" "$PASTA/captura-foto.png" 1280); then
		ok "a cópia da segunda tela bate com a foto ($r pontos)"
	else
		falhou "a cópia da segunda tela e a foto ($r pontos iguais)"
	fi
	# O cliente da caixa (o mesmo pid da variável).
	touch "$PASTA/captura-vai"
	if wait $CAIXA; then
		grep '^  ' "$PASTA/captura-caixa.log"
	else
		grep '^  ' "$PASTA/captura-caixa.log" || cat "$PASTA/captura-caixa.log"
		falhou "o captura-cliente --caixa"
	fi
	m --sair
	espera 10 sh -c "! kill -0 $PID 2>/dev/null" || true
	trap - EXIT
fi

# 17. As formas do cursor e o tema de cursores (wp_cursor_shape_manager_v1,
# o leitor de XCursor): o tema de mentira em $HOME/.icons, escolhido pela
# configuração (tema_cursor, tamanho_cursor).
# cor_em FOTO X Y: "R G B" do ponto.
cor_em() { pixel "$1" "$2" "$3"; }
if [ -n "$CURSOR" ] && [ -n "$XCURSOR" ]; then
	C="$PASTA/casa-cursor"
	rm -rf "$C"
	mkdir -p "$C/.config/lume" "$C/.icons"
	"$XCURSOR" --tema "$C/.icons" > /dev/null
	printf 'tema_cursor = lume-teste\ntamanho_cursor = 24\n' > "$C/.config/lume/moldura"
	export WAYLAND_DISPLAY=lume-teste-cursor
	HOME="$C" "$MOLDURA" --sem-tela 1280x800 --sem-x --socket lume-teste-cursor \
	    > "$PASTA/moldura-cursor.log" 2>&1 &
	PID=$!
	trap 'kill $PID 2>/dev/null || true' EXIT
	espera 20 test -S "$XDG_RUNTIME_DIR/lume-teste-cursor.lume" || { cat "$PASTA/moldura-cursor.log"; exit 1; }
	if timeout 120 "$CURSOR" "$PASTA" > "$PASTA/cursor-cliente.log" 2>&1; then
		grep '^  ' "$PASTA/cursor-cliente.log"
	else
		grep '^  ' "$PASTA/cursor-cliente.log" || cat "$PASTA/cursor-cliente.log"
		falhou "o cursor-cliente"
	fi
	# As cores nas fotos (o ponto quente: default em 1,1; text e wait no
	# meio, 12,12; a seta da moldura em 1,1).
	lugar() { sed -n "s/^$1 //p" "$PASTA/cursor-fotos.txt"; }
	if set -- $(lugar cursor-moldura.png) && [ "$(cor_em "$PASTA/cursor-moldura.png" $(($1 + 5)) $(($2 + 5)))" = "192 48 32" ]; then
		ok "a foto: a seta default do tema (c03020, o tamanho 24)"
	else
		falhou "a foto da seta default do tema ($(cor_em "$PASTA/cursor-moldura.png" $(($1 + 5)) $(($2 + 5))))"
	fi
	if set -- $(lugar cursor-texto.png) && [ "$(cor_em "$PASTA/cursor-texto.png" $(($1 + 3)) $(($2 + 3)))" = "128 64 160" ]; then
		ok "a foto: o text do tema (8040a0) no ponto quente do meio"
	else
		falhou "a foto do text ($(cor_em "$PASTA/cursor-texto.png" $(($1 + 3)) $(($2 + 3))))"
	fi
	set -- $(lugar cursor-seta.png)
	r=$(cor_em "$PASTA/cursor-seta.png" $(($1 + 4)) $(($2 + 8)))
	if [ "$(echo "$r" | awk '{ print ($1 < 80 && $2 < 80 && $3 < 80) }')" = 1 ]; then
		ok "a foto: a forma que falta cai na seta da moldura ($r)"
	else
		falhou "a foto da seta da moldura ($r)"
	fi
	cores=""
	for i in 0 1 2 3 4 5; do
		set -- $(lugar "cursor-anim-$i.png")
		cores="$cores
$(cor_em "$PASTA/cursor-anim-$i.png" $(($1 + 3)) $(($2 + 3)))"
	done
	n=$(echo "$cores" | grep -c -x -e '255 0 0' -e '0 255 0' -e '0 0 255' || true)
	d=$(echo "$cores" | grep -x -e '255 0 0' -e '0 255 0' -e '0 0 255' | sort -u | wc -l)
	if [ "$n" -eq 6 ] && [ "$d" -ge 2 ]; then
		ok "a animação: as 6 fotos mostram quadros do wait, $d cores diferentes"
	else
		falhou "a animação: $n fotos com quadros, $d cores:$(echo "$cores" | tr '\n' ',')"
	fi
	m --sair
	espera 10 sh -c "! kill -0 $PID 2>/dev/null" || true

	# A escala 2: o tamanho nominal mais perto de 24 x 2 é o 48 (verde).
	HOME="$C" "$MOLDURA" --sem-tela 1280x800@2 --sem-x --socket lume-teste-cursor \
	    > "$PASTA/moldura-cursor2.log" 2>&1 &
	PID=$!
	espera 20 test -S "$XDG_RUNTIME_DIR/lume-teste-cursor.lume" || { cat "$PASTA/moldura-cursor2.log"; exit 1; }
	m --mover 300 300 > /dev/null
	sleep 0.3
	m --foto "$PASTA/cursor-escala2.png" > /dev/null
	r=$(cor_em "$PASTA/cursor-escala2.png" 610 610)
	if [ "$r" = "48 160 64" ]; then
		ok "na escala 2, a imagem de 48 do tema (30a040)"
	else
		falhou "na escala 2, a cor do cursor ($r; esperava a de 48, 48 160 64)"
	fi
	m --sair
	espera 10 sh -c "! kill -0 $PID 2>/dev/null" || true

	# Sem as chaves: XCURSOR_THEME e XCURSOR_SIZE (48, na escala 1).
	rm "$C/.config/lume/moldura"
	HOME="$C" XCURSOR_THEME=lume-teste XCURSOR_SIZE=48 "$MOLDURA" --sem-tela 1280x800 --sem-x \
	    --socket lume-teste-cursor > "$PASTA/moldura-cursor3.log" 2>&1 &
	PID=$!
	espera 20 test -S "$XDG_RUNTIME_DIR/lume-teste-cursor.lume" || { cat "$PASTA/moldura-cursor3.log"; exit 1; }
	m --mover 600 500 > /dev/null
	sleep 0.3
	m --foto "$PASTA/cursor-variaveis.png" > /dev/null
	r=$(cor_em "$PASTA/cursor-variaveis.png" 620 520)
	f=$(campo_estado cursor_forma)
	if [ "$r" = "48 160 64" ] && [ "$f" = default ]; then
		ok "sem a configuração, XCURSOR_THEME e XCURSOR_SIZE=48: a imagem de 48"
	else
		falhou "XCURSOR_THEME e XCURSOR_SIZE ($r, cursor_forma=$f)"
	fi
	m --sair
	espera 10 sh -c "! kill -0 $PID 2>/dev/null" || true

	# Um tema que não existe: a seta da moldura, com um aviso.
	printf 'tema_cursor = nao-existe\n' > "$C/.config/lume/moldura"
	HOME="$C" "$MOLDURA" --sem-tela 1280x800 --sem-x --socket lume-teste-cursor \
	    > "$PASTA/moldura-cursor4.log" 2>&1 &
	PID=$!
	espera 20 test -S "$XDG_RUNTIME_DIR/lume-teste-cursor.lume" || { cat "$PASTA/moldura-cursor4.log"; exit 1; }
	if [ "$(campo_estado cursor_forma)" = seta ] && grep -q 'nao-existe' "$PASTA/moldura-cursor4.log"; then
		ok "um tema que não existe: a seta da moldura (cursor_forma=seta) e o aviso"
	else
		falhou "o tema que não existe (cursor_forma=$(campo_estado cursor_forma))"
	fi
	m --sair
	espera 10 sh -c "! kill -0 $PID 2>/dev/null" || true
	trap - EXIT
fi

# 18. Uma troca de quadro por monitor: duas telas de mentira com ritmos
# diferentes (60 e 20 Hz) contam os quadros cada uma no seu (o --estado,
# saidas=), e os retornos de quadro de uma janela vêm no ritmo da tela
# dela; os monitores que chegam e saem com a moldura aberta (o controle
# "telas mais" e "telas menos"): o wl_output novo e o que sai, a posição
# das outras, a janela da que saiu na primeira tela e no ritmo dela; e,
# pelo tests/camadas-cliente --hotplug, o closed das camadas e o bloqueio
# que continua nas outras telas.
if [ -n "$TELAS" ] && [ -n "$CAMADAS" ]; then
	export WAYLAND_DISPLAY=lume-teste-ritmo
	"$MOLDURA" --sem-tela 800x600:60,800x600:20 --sem-x --socket lume-teste-ritmo \
	    > "$PASTA/moldura-ritmo.log" 2>&1 &
	PID=$!
	trap 'kill $PID 2>/dev/null || true' EXIT
	espera 20 test -S "$XDG_RUNTIME_DIR/lume-teste-ritmo.lume" || { cat "$PASTA/moldura-ritmo.log"; exit 1; }
	# Os quadros de uma tela no saidas= (NOME:CAMINHO:HZ:QUADROS).
	quadros_de() { campo_estado saidas | tr ',' '\n' | sed -n "s/^$1:[^:]*:[^:]*://p"; }
	# A média das últimas N linhas "ritmo" do cliente.
	ritmo_medio() { grep '^ritmo ' "$L" | tail -n "$1" | awk '{ s += $2; n++ } END { if (n) printf "%d", s / n; else print 0 }'; }
	L="$PASTA/ritmo-cliente.log"
	rm -f "$L"
	m --mover 1200 300
	m --abrir "$TELAS $L 300 200 ritmo"
	espera 20 grep -q "^ritmo" "$L" || true
	sleep 1
	a1=$(quadros_de Virtual-1); a2=$(quadros_de Virtual-2)
	sleep 3
	b1=$(quadros_de Virtual-1); b2=$(quadros_de Virtual-2)
	r1=$(( (${b1:-0} - ${a1:-0}) / 3 )); r2=$(( (${b2:-0} - ${a2:-0}) / 3 ))
	if [ "$r2" -ge 14 ] && [ "$r2" -le 24 ] && [ "$r1" -ge $((r2 * 2)) ]; then
		ok "cada tela no seu ritmo: ${r1} quadros/s na de 60 Hz, ${r2} na de 20 Hz"
	else
		falhou "os ritmos das telas (${r1}/s e ${r2}/s; $(campo_estado saidas))"
	fi
	lento=$(ritmo_medio 3)
	if grep -q "^entrou Virtual-2$" "$L" && [ "$lento" -ge 14 ] && [ "$lento" -le 24 ]; then
		ok "a janela na tela de 20 Hz: os retornos de quadro no ritmo dela ($lento/s)"
	else
		falhou "o ritmo da janela na tela lenta ($lento/s; $(tr '\n' ';' < "$L" | tail -c 300))"
	fi
	m --foto "$PASTA/moldura-18-ritmo.png"
	# Uma tela nova à direita (640x480 a 30 Hz): o wl_output novo.
	m --telas mais 640x480:30 > /dev/null
	espera 10 grep -q "^nova Virtual-3 1600,0 640x480$" "$L" || true
	if grep -q "^nova Virtual-3 1600,0 640x480$" "$L" && [ "$(campo_estado telas)" = 3 ] &&
	    quadros_de Virtual-3 | grep -q .; then
		ok "telas mais: a tela nova à direita (o wl_output e o xdg_output dela) e telas=3"
	else
		falhou "telas mais ($(campo_estado telas); $(tr '\n' ';' < "$L" | tail -c 300))"
	fi
	# A tela lenta sai, com a janela nela.
	m --telas menos Virtual-2 > /dev/null
	espera 10 grep -q "^entrou Virtual-1$" "$L" || true
	set -- $(janelas | awk -F'\t' '$2 == "telas-cliente" { print $4, $5, $6, $7 }')
	if grep -q "^saiu Virtual-2$" "$L" && grep -q "^removida Virtual-2$" "$L" &&
	    grep -q "^entrou Virtual-1$" "$L" && grep -q "^posicao Virtual-3 800,0$" "$L" &&
	    [ "${1:-9999}" -lt 800 ] && [ "$(campo_estado telas)" = 2 ]; then
		ok "telas menos: leave e global_remove, a janela na primeira tela ($1,$2), a da direita em 800"
	else
		falhou "telas menos (janela ${1:-?},${2:-?}; $(tr '\n' ';' < "$L" | tail -c 300))"
	fi
	sleep 3
	rapido=$(ritmo_medio 2)
	if [ "$rapido" -ge $((lento * 2)) ]; then
		ok "na tela de 60 Hz, os retornos de quadro dela no ritmo dela ($rapido/s)"
	else
		falhou "o ritmo da janela depois da troca ($rapido/s, antes $lento/s)"
	fi
	m --foto "$PASTA/moldura-18-depois.png"
	if m --telas menos Virtual-1 > /dev/null && m --telas menos Virtual-3 2> /dev/null; then
		falhou "a última tela saiu"
	elif [ "$(campo_estado telas)" = 1 ]; then
		ok "a última tela não sai"
	else
		falhou "a última tela ($(campo_estado telas))"
	fi
	m --sair
	espera 10 sh -c "! kill -0 $PID 2>/dev/null" || true
	trap - EXIT

	export WAYLAND_DISPLAY=lume-teste-hotplug
	"$MOLDURA" --sem-tela 1280x800,1280x800 --sem-x --socket lume-teste-hotplug \
	    > "$PASTA/moldura-hotplug.log" 2>&1 &
	PID=$!
	trap 'kill $PID 2>/dev/null || true' EXIT
	espera 20 test -S "$XDG_RUNTIME_DIR/lume-teste-hotplug.lume" || { cat "$PASTA/moldura-hotplug.log"; exit 1; }
	if timeout 120 "$CAMADAS" --hotplug "$PASTA" > "$PASTA/camadas-hotplug.log" 2>&1; then
		cat "$PASTA/camadas-hotplug.log"
	else
		cat "$PASTA/camadas-hotplug.log"
		falhou "o camadas-cliente --hotplug"
	fi
	if grep -q "a tela Virtual-2 saiu" "$PASTA/moldura-hotplug.log" &&
	    grep -q "a tela Virtual-2 chegou" "$PASTA/moldura-hotplug.log"; then
		ok "a moldura diz no stderr a tela que sai e a que chega"
	else
		falhou "as linhas do hotplug no stderr"
	fi
	m --sair
	espera 10 sh -c "! kill -0 $PID 2>/dev/null" || true
	trap - EXIT
fi

echo
if [ $falhas -eq 0 ]; then echo "moldura: tudo certo"; else echo "moldura: $falhas falha(s)"; cat "$PASTA/moldura.log"; exit 1; fi
