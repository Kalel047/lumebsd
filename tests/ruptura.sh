#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# A interface Ruptura (lume-moldura --interface ruptura) sem tela, com apps Qt
# de verdade pelo Wayland, conferida pelo socket de controle e por fotos:
#   - a sessão diz interface=ruptura; a barra de comando é vidro escuro com
#     a linha azul de 1 px embaixo, e a doca e os widgets aparecem;
#   - o Páginas abre dentro da área das janelas: abaixo da barra, acima da
#     doca e sem cobrir a coluna de widgets; a moldura tem o botão de fechar
#     vermelho à esquerda, e o ícone do Páginas entra na doca com o ponto;
#   - o botão amarelo minimiza; o ícone da doca traz de volta; um clique no
#     ícone do programa da frente minimiza;
#   - o botão verde maximiza dentro da área (sem passar da coluna);
#   - o menu Janela da barra abre e minimiza; Ajuda abre;
#   - o Início abre pela marca da barra e pela doca, procura pelo teclado e
#     abre o Som com Enter; Esc fecha; "Desligar" pede confirmação;
#   - o botão vermelho fecha (o app sai);
#   - a coluna padrão traz a bateria; o botão direito abre os ajustes, que
#     ligam, desligam e mudam a ordem, guardam em ruptura-widgets e valem
#     na sessão seguinte; sem bateria, o widget diz que não há;
#   - a configuração movimento = reduzido, transparencia = reduzida e
#     contraste = alto é lida (o estado mostra);
#   - sem --interface, a moldura continua a Lume;
#   - o cursor na Ruptura (com o XCURSOR-CONTAS, o tema de mentira dele): o
#     mesmo tema e as mesmas formas da Lume, a seta no vidro e no vazio, a
#     mão no que se clica (a marca da barra, a doca, um programa do Início,
#     os botões da barra de título) e as cores nas fotos.
#
# As seções 1 a 8 rodam sem tema de cursores (XCURSOR_THEME=nenhum): a seta
# da moldura, como no tests/moldura.sh.
#
#   sh tests/ruptura.sh LUME-MOLDURA PASTA LUME-PAGINAS LUME-SOM [XCURSOR-CONTAS]
set -eu

MOLDURA=$(realpath "$1"); PASTA=$2; PAGINAS=$(realpath "$3"); SOM=$(realpath "$4")
XCURSOR=${5:+$(realpath "$5")}
mkdir -p "$PASTA"
PASTA=$(realpath "$PASTA")
export XDG_RUNTIME_DIR="$PASTA/rt"
rm -rf "$XDG_RUNTIME_DIR"
mkdir -m 700 "$XDG_RUNTIME_DIR"
export WAYLAND_DISPLAY=ruptura-teste
export LIBGL_ALWAYS_SOFTWARE=1
# Sem tema de cursores (a seção 9 escolhe o dela).
export XCURSOR_THEME=nenhum
export HOME="$PASTA/casa"
# A configuração fica na casa do teste, mesmo onde o sistema já define
# XDG_CONFIG_HOME (os runners do GitHub definem).
unset XDG_CONFIG_HOME
mkdir -p "$HOME/.config/lume"
rm -f "$HOME/.config/lume/ruptura-widgets"
# Uma bateria de mentira (o sysctl do FreeBSD, num arquivo), para a coluna
# padrão ter o widget da bateria em qualquer máquina.
export LUME_MOLDURA_SYSCTL="$PASTA/sysctl"
printf 'hw.acpi.battery.life=64\nhw.acpi.battery.state=1\nhw.acpi.acline=0\nhw.acpi.battery.time=150\nhw.acpi.battery.units=1\n' \
    > "$LUME_MOLDURA_SYSCTL"
# Os programas, pelos .desktop (a doca e o Início leem daqui).
export XDG_DATA_DIRS="$PASTA/dados"
mkdir -p "$PASTA/dados/applications"
printf '[Desktop Entry]\nType=Application\nName=Pages\nName[pt_BR]=Páginas\nExec=%s\n' \
    "$PAGINAS" > "$PASTA/dados/applications/lume-paginas.desktop"
printf '[Desktop Entry]\nType=Application\nName=Sound\nName[pt_BR]=Som\nExec=%s\n' \
    "$SOM" > "$PASTA/dados/applications/lume-som.desktop"
falhas=0

ok()    { echo "  ok    $*"; }
falhou() { echo "  FALHOU $*"; falhas=$((falhas + 1)); }
m()     { "$MOLDURA" "$@"; }
janelas() { m --janelas; }
estado() { m --estado; }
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
sem_janela() { ! janelas | grep -q "$1"; }
campo_estado() { estado | tr ' ' '\n' | sed -n "s/^$1=//p"; }
# Os números da linha de uma janela: id x y w h
# A posição de uma peça da Ruptura no estado: "doca" -> x,y,w,h
peca() { campo_estado "$1" | tr ',' ' '; }
# O canto esquerdo da moldura (sem a borda de vidro de 6 px se maximizada)
borda() { case "$(estado_de "$1")" in *max*) echo 0 ;; *) echo 6 ;; esac; }
geo() { janelas | grep "$1" | head -1 | awk -F'\t' '{print $1, $4, $5, $6, $7}'; }
estado_de() { janelas | grep "$1" | head -1 | awk -F'\t' '{print $8}'; }

# Lê um PNG e responde perguntas sobre os pixels (sem bibliotecas).
cat > "$PASTA/pixels.py" <<'E'
import sys, zlib, struct
def ler(c):
    d = open(c, "rb").read()
    w, h = struct.unpack(">II", d[16:24])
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
    return w, h, linhas
def px(l, x, y):
    return l[y][4 * x], l[y][4 * x + 1], l[y][4 * x + 2]
E
py() { python3 -c "import sys; sys.path.insert(0, '$PASTA'); from pixels import *; $1" "$2"; }

"$MOLDURA" --sem-tela 1440x900 --socket ruptura-teste --sem-x --interface ruptura \
    > "$PASTA/moldura.log" 2>&1 &
PID=$!
trap 'kill $PID 2>/dev/null || true' EXIT
espera 20 test -S "$XDG_RUNTIME_DIR/ruptura-teste.lume" || { cat "$PASTA/moldura.log"; exit 1; }
sleep 1
echo "moldura: $(estado)"

# 1. A área de trabalho vazia.
if [ "$(campo_estado interface)" = ruptura ]; then ok "a sessão é a Ruptura"; else falhou "não é a Ruptura"; fi
m --foto "$PASTA/ruptura-1-vazia.png"
py '
w, h, l = ler(sys.argv[1])
azul = sum(1 for x in range(0, w, 7) if (lambda p: p[2] > 150 and p[2] > p[0] + 60)(px(l, x, 31)))
escura = sum(sum(px(l, x, 12)) for x in range(300, 900)) / 600 / 3
print(f"    linha azul: {azul} pontos; barra: brilho {escura:.0f}")
sys.exit(0 if azul > w // 7 * 0.9 and escura < 90 else 1)
' "$PASTA/ruptura-1-vazia.png" && ok "a barra de vidro escuro com a linha azul" || falhou "a barra não está certa"
py '
w, h, l = ler(sys.argv[1])
# a doca: a moldura clara do vidro em volta, embaixo no meio; os widgets à direita
doca = sum(1 for x in range(w // 2 - 60, w // 2 + 60) for y in range(h - 82, h - 8) if sum(px(l, x, y)) > 360)
widgets = sum(1 for x in range(w - 266, w - 16) for y in range(60, 160) if sum(px(l, x, y)) > 450)
print(f"    doca: {doca} pixels claros; relógio: {widgets}")
sys.exit(0 if doca > 40 and widgets > 300 else 1)
' "$PASTA/ruptura-1-vazia.png" && ok "a doca e o relógio dos widgets" || falhou "sem a doca ou os widgets"

# 2. Uma janela: na área certa, com a moldura de vidro e os botões à esquerda.
m --abrir "$PAGINAS"
if espera 30 tem_janela "Páginas"; then ok "o Páginas abriu"; else falhou "o Páginas não abriu"; fi
sleep 2
janelas
set -- $(geo "Páginas")
ID=$1; X=$2; Y=$3; W=$4; H=$5
if [ "$Y" -ge $((32 + 34)) ] && [ $((Y + H)) -le $((900 - 82 - 8)) ] && [ $((X + W)) -le $((1440 - 282)) ]; then
	ok "a janela fica entre a barra, a doca e os widgets ($X,$Y ${W}x$H)"
else
	falhou "a janela saiu da área ($X,$Y ${W}x$H)"
fi
m --foto "$PASTA/ruptura-2-janela.png"
B=$(borda Páginas)
BX=$((X - B + 8 + 6)); BY=$((Y - 17))
py "
w, h, l = ler(sys.argv[1])
r, g, b = px(l, $BX, $BY)
o = px(l, $BX + 21, $BY)
v = px(l, $BX + 42, $BY)
print(f'    fechar {r},{g},{b}; minimizar {o}; maximizar {v}')
sys.exit(0 if r > 120 and g < 100 and o[0] > 150 and 100 < o[1] < 200 and o[2] < 110 and v[1] > 100 and v[0] < 120 else 1)
" "$PASTA/ruptura-2-janela.png" && ok "os botões vermelho, ocre e verde à esquerda" || falhou "os botões não estão lá"
py '
w, h, l = ler(sys.argv[1])
# o ponto creme sob um ícone da doca (o programa aberto)
pontos = sum(1 for x in range(w // 2 - 200, w // 2 + 200) for y in range(h - 22, h - 14)
             if min(px(l, x, y)) > 190)
print(f"    pontos de aberto na doca: {pontos} pixels")
sys.exit(0 if pontos >= 6 else 1)
' "$PASTA/ruptura-2-janela.png" && ok "o Páginas na doca com o ponto de aberto" || falhou "sem o ponto na doca"

# 3. Minimizar pelo botão ocre; trazer pela doca; minimizar pela doca.
m --mover $((BX + 21)) $BY; m --clicar
sleep 1
case "$(estado_de Páginas)" in *minimizada*) ok "o botão ocre minimizou" ;; *) falhou "não minimizou: $(estado_de Páginas)" ;; esac
# O ícone do Páginas é o primeiro programa da doca (depois do Início e do
# divisor): procura pelo ponto creme.
# O Páginas é o primeiro programa da doca: depois do Início (48 + 14) e do
# divisor (1 + 14), a 13 px da borda.
set -- $(peca doca); DX=$(($1 + 13 + 62 + 15 + 24)); DY=$(($2 + 33))
m --mover "$DX" "$DY"; m --clicar
sleep 1
case "$(estado_de Páginas)" in *minimizada*) falhou "a doca não trouxe de volta" ;; *ativa*) ok "a doca trouxe a janela" ;; *) falhou "estado: $(estado_de Páginas)" ;; esac
m --clicar
sleep 1
case "$(estado_de Páginas)" in *minimizada*) ok "um clique no programa da frente minimiza" ;; *) falhou "não minimizou pela doca" ;; esac
m --clicar
sleep 1

# 4. O botão verde: o Páginas abre maximizado (é grande); o verde restaura
# e maximiza de novo, dentro da área.
verde() {
	set -- $(geo "Páginas"); B=$(borda Páginas)
	m --mover $(($2 - B + 8 + 6 + 42)) $(($3 - 17)); m --clicar
	sleep 2
}
case "$(estado_de Páginas)" in *max*) verde ;; esac
case "$(estado_de Páginas)" in *max*) falhou "o verde não restaurou" ;; *) ok "o verde restaura" ;; esac
verde
set -- $(geo "Páginas"); X=$2; Y=$3; W=$4; H=$5
case "$(estado_de Páginas)" in
*max*)
	if [ $((X + W)) -le $((1440 - 282)) ] && [ "$Y" -ge 66 ]; then ok "maximizou dentro da área ($X,$Y ${W}x$H)"
	else falhou "maximizou fora da área ($X,$Y ${W}x$H)"; fi ;;
*) falhou "não maximizou: $(estado_de Páginas)" ;;
esac
m --foto "$PASTA/ruptura-3-maximizada.png"

# 5. Os menus da barra: Ajuda abre e fecha; Janela › Minimizar.
set -- $(peca ajuda)
m --mover $(($1 + $2 / 2)) 16; m --clicar
sleep 1
if [ "$(campo_estado menu_barra)" = ajuda ]; then ok "o menu Ajuda abre"; else falhou "o menu Ajuda não abriu"; fi
m --foto "$PASTA/ruptura-4-menu-ajuda.png"
m --clicar
sleep 0.3
if [ "$(campo_estado menu_barra)" = nenhum ]; then ok "outro clique fecha o menu"; else falhou "o menu ficou aberto"; fi
# Esc também fecha um menu da barra (e não vai à janela da frente).
m --mover $(($1 + $2 / 2)) 16; m --clicar
sleep 0.5
m --tecla esc
sleep 0.3
if [ "$(campo_estado menu_barra)" = nenhum ]; then ok "Esc fecha o menu da barra"; else falhou "Esc não fechou o menu da barra"; fi
set -- $(peca janela); JX=$1
m --mover $(($1 + $2 / 2)) 16; m --clicar
sleep 1
if [ "$(campo_estado menu_barra)" = janela ]; then ok "o menu Janela abre"; else falhou "o menu Janela não abriu"; fi
m --foto "$PASTA/ruptura-4-menu-janela.png"
# O primeiro item, Minimizar: 32 + 4 de folga + 8 + metade de 30.
m --mover $((JX + 40)) 59; m --clicar
sleep 1
case "$(estado_de Páginas)" in *minimizada*) ok "Janela › Minimizar" ;; *) falhou "o menu não minimizou" ;; esac

# 6. O Início: pela marca, a busca, Enter abre o Som.
m --mover 18 16; m --clicar
sleep 1
if [ "$(campo_estado menu)" = aberto ]; then ok "a marca da barra abre o Início"; else falhou "o Início não abriu"; fi
sleep 1
m --foto "$PASTA/ruptura-5-inicio.png"
m --texto "som"
sleep 0.5
m --tecla enter
if espera 30 tem_janela "Som"; then ok "a busca do Início e o Enter abriram o Som"; else falhou "o Som não abriu pelo Início"; fi
if [ "$(campo_estado menu)" = fechado ]; then ok "o Início fecha depois de abrir"; else falhou "o Início ficou aberto"; fi
sleep 1
m --menu sim
sleep 0.3
m --tecla esc
sleep 0.3
if [ "$(campo_estado menu)" = fechado ]; then ok "Esc fecha o Início"; else falhou "Esc não fechou"; fi
# Desligar pede confirmação (e Cancelar volta).
m --menu sim
sleep 1
m --foto "$PASTA/ruptura-6-inicio.png"
set -- $(peca inicio); IX=$1; IY=$2; IW=$3; IH=$4
echo "    o Início: $IX,$IY ${IW}x$IH"
# Desligar: o último botão, embaixo à direita (96 x 28, a 20 px das bordas).
m --mover $((IX + IW - 20 - 48)) $((IY + IH - 20 - 14)); m --clicar
sleep 1
m --foto "$PASTA/ruptura-7-desligar.png"
set -- $(peca inicio); IX=$1; IY=$2
# o botão principal (Desligar), creme: x = 620 - 20 - 120, y = 116 + 92
py "
w, h, l = ler(sys.argv[1])
creme = sum(1 for x in range($IX + 482, $IX + 598) for y in range($IY + 210, $IY + 234)
            if (lambda p: p[0] > 200 and p[1] > 190 and p[2] > 160)(px(l, x, y)))
print(f'    botão principal: {creme} pixels creme')
sys.exit(0 if creme > 1500 else 1)
" "$PASTA/ruptura-7-desligar.png" && ok "Desligar pede confirmação (o botão principal)" || falhou "sem a confirmação"
m --tecla esc
m --tecla esc
sleep 0.5

# 7. O botão vermelho fecha o Som.
set -- $(geo "Som"); B=$(borda Som)
m --mover $(($2 - B + 8 + 6)) $(($3 - 17)); m --clicar
if espera 15 sem_janela "Som"; then ok "o botão vermelho fechou o Som"; else falhou "o Som não fechou"; fi

# 7b. A coluna de widgets: a bateria no lugar do vidro e os ajustes.
if [ "$(campo_estado widgets)" = relogio,desempenho,rede,bateria ] && [ "$(campo_estado bateria)" = sim ]; then
	ok "a coluna padrão: relógio, desempenho, rede e bateria"
else
	falhou "a coluna padrão: $(campo_estado widgets) (bateria=$(campo_estado bateria))"
fi
m --foto "$PASTA/ruptura-9-coluna.png"
# O botão direito no relógio abre os ajustes.
m --mover $((1440 - 16 - 125)) 88; m --clicar dir
sleep 1
if [ "$(campo_estado ajustes)" != fechado ]; then ok "o botão direito na coluna abre os ajustes"; else falhou "os ajustes não abriram"; fi
m --foto "$PASTA/ruptura-10-ajustes.png"
set -- $(peca ajustes); AX=$1; AY=$2
linha() { echo $((AY + 96 + $1 * 44 + 22)); }
# Vidro (a 6.ª linha): liga, e sobe duas vezes; Rede (a 3.ª) desliga.
m --mover $((AX + 620 - 40)) "$(linha 5)"; m --clicar; sleep 0.3
m --mover $((AX + 496)) "$(linha 5)"; m --clicar; sleep 0.3
m --mover $((AX + 496)) "$(linha 4)"; m --clicar; sleep 0.3
m --mover $((AX + 620 - 40)) "$(linha 2)"; m --clicar; sleep 0.5
if [ "$(campo_estado widgets)" = relogio,desempenho,vidro,bateria ]; then
	ok "ligar, desligar e mudar a ordem (relogio,desempenho,vidro,bateria)"
else
	falhou "a coluna depois dos ajustes: $(campo_estado widgets)"
fi
if grep -q '^rede desligado$' "$HOME/.config/lume/ruptura-widgets" &&
    [ "$(grep -v '^#' "$HOME/.config/lume/ruptura-widgets" | sed -n 4p)" = "vidro ligado" ]; then
	ok "a escolha fica no arquivo ruptura-widgets"
else
	falhou "o arquivo dos widgets: $(cat "$HOME/.config/lume/ruptura-widgets" 2>&1)"
fi
m --foto "$PASTA/ruptura-11-ajustes-mudados.png"
m --tecla esc
sleep 0.3
if [ "$(campo_estado ajustes)" = fechado ]; then ok "Esc fecha os ajustes"; else falhou "Esc não fechou os ajustes"; fi

m --sair
wait $PID 2>/dev/null || true
trap - EXIT

# 8. A configuração de acessibilidade e a Lume como padrão.
printf 'movimento = reduzido\ntransparencia = reduzida\ncontraste = alto\n' > "$HOME/.config/lume/moldura"
: > "$LUME_MOLDURA_SYSCTL"	# agora sem bateria
"$MOLDURA" --sem-tela 1280x800 --socket ruptura-teste --sem-x --interface ruptura \
    > "$PASTA/moldura-2.log" 2>&1 &
PID=$!
trap 'kill $PID 2>/dev/null || true' EXIT
espera 20 test -S "$XDG_RUNTIME_DIR/ruptura-teste.lume" || { cat "$PASTA/moldura-2.log"; exit 1; }
sleep 1
if [ "$(campo_estado widgets)" = relogio,desempenho,vidro,bateria ]; then
	ok "a coluna escolhida volta na sessão seguinte"
else
	falhou "a coluna não foi guardada: $(campo_estado widgets)"
fi
if [ "$(campo_estado bateria)" = nao ]; then ok "sem bateria, o widget diz que não há (nada inventado)"; else falhou "inventou uma bateria"; fi
m --menu sim
sleep 0.3
m --foto "$PASTA/ruptura-8-acessivel.png"
py '
w, h, l = ler(sys.argv[1])
# sem transparência: a barra é o fundo a 92%, quase lisa
v = [sum(px(l, x, 12)) for x in range(300, 900)]
print(f"    barra: de {min(v)} a {max(v)}")
sys.exit(0 if max(v) - min(v) < 40 else 1)
' "$PASTA/ruptura-8-acessivel.png" && ok "transparência reduzida: a barra fica lisa" || falhou "a transparência não reduziu"
m --sair
wait $PID 2>/dev/null || true
trap - EXIT
rm -f "$HOME/.config/lume/moldura"
"$MOLDURA" --sem-tela 1280x800 --socket ruptura-teste --sem-x > "$PASTA/moldura-3.log" 2>&1 &
PID=$!
trap 'kill $PID 2>/dev/null || true' EXIT
espera 20 test -S "$XDG_RUNTIME_DIR/ruptura-teste.lume" || { cat "$PASTA/moldura-3.log"; exit 1; }
sleep 1
if [ "$(campo_estado interface)" = lume ]; then ok "sem --interface, a moldura é a Lume"; else falhou "o padrão mudou"; fi
m --sair
wait $PID 2>/dev/null || true
trap - EXIT

# 9. O cursor na Ruptura: o tema de mentira em $HOME/.icons, escolhido pela
# configuração, como na seção 17 do tests/moldura.sh. A Ruptura não tem
# cursor próprio: o passo 5 do desenho pinta o do tema por cima da cena
# dela (ou o plano da placa o mostra), e ela só diz a forma sobre as peças.
if [ -n "$XCURSOR" ]; then
	unset XCURSOR_THEME
	rm -rf "$HOME/.icons"
	"$XCURSOR" --tema "$HOME/.icons" > /dev/null
	printf 'tema_cursor = lume-teste\ntamanho_cursor = 24\n' > "$HOME/.config/lume/moldura"
	"$MOLDURA" --sem-tela 1440x900 --socket ruptura-teste --sem-x --interface ruptura \
	    > "$PASTA/moldura-4.log" 2>&1 &
	PID=$!
	trap 'kill $PID 2>/dev/null || true' EXIT
	espera 20 test -S "$XDG_RUNTIME_DIR/ruptura-teste.lume" || { cat "$PASTA/moldura-4.log"; exit 1; }
	sleep 1
	# forma X Y NOME [FOTO R G B]: o ponteiro em X,Y mostra a forma NOME do
	# tema; com FOTO, a cor do cursor a 5 px da ponta (o default tem a ponta
	# em 1,1 e o pointer em 3,2: os dois cobrem esse ponto).
	forma() {
		m --mover "$1" "$2"
		sleep 0.3
		f=$(campo_estado cursor_forma)
		if [ -z "${4:-}" ]; then
			if [ "$f" = "$3" ]; then ok "em $1,$2: $3"; else falhou "em $1,$2: cursor_forma=$f (esperava $3)"; fi
			return
		fi
		m --foto "$PASTA/$4" > /dev/null
		c=$(py "
w, h, l = ler(sys.argv[1])
print(*px(l, $1 + 5, $2 + 5))
" "$PASTA/$4")
		if [ "$f" = "$3" ] && [ "$c" = "$5 $6 $7" ]; then
			ok "em $1,$2: $3, e a foto tem a cor dele ($c)"
		else
			falhou "em $1,$2: cursor_forma=$f, cor $c (esperava $3, $5 $6 $7)"
		fi
	}
	if [ "$(campo_estado cursor)" != "" ]; then ok "o cursor da Ruptura: $(campo_estado cursor)"; else falhou "sem o modo do cursor no estado"; fi
	echo "    a área de trabalho vazia, a marca da barra, o vidro da barra, a doca, o relógio:"
	forma 600 450 default ruptura-12-cursor-seta.png 192 48 32
	forma 18 16 pointer ruptura-13-cursor-mao.png 32 96 192
	forma 700 16 default
	set -- $(peca doca)
	forma $(($1 + 13 + 24)) $(($2 + 33)) pointer
	forma $(($1 + 4)) $(($2 + 4)) default
	forma $((1440 - 16 - 125)) 88 default
	echo "    o Início: um programa e o alto do vidro:"
	m --menu sim
	sleep 1
	set -- $(peca inicio)
	forma $(($1 + 20 + 10)) $(($2 + 116 + 10)) pointer
	forma $(($1 + $3 / 2)) $(($2 + 30)) default
	m --tecla esc
	sleep 0.3
	echo "    uma janela: os botões da barra de título e o meio dela:"
	m --abrir "$PAGINAS"
	if espera 30 tem_janela "Páginas"; then
		sleep 2
		set -- $(geo "Páginas"); B=$(borda Páginas)
		forma $(($2 - B + 8 + 6)) $(($3 - 17)) pointer
		forma $(($2 + $4 / 2)) $(($3 - 17)) default
	else
		falhou "o Páginas não abriu (seção 9)"
	fi
	m --sair
	wait $PID 2>/dev/null || true
	trap - EXIT
	rm -f "$HOME/.config/lume/moldura"
fi

echo
if [ $falhas -eq 0 ]; then echo "ruptura: tudo certo"; else echo "ruptura: $falhas falha(s)"; fi
exit $falhas
