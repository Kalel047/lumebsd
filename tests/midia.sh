#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# O servidor de mídia (lume-midia), com a saída num .wav no ritmo do
# relógio: um por sessão; um tom pelo caminho de um app; a mesa misturando
# dois apps; o gerador, o volume, o mudo, ligar e desligar, tirar; o
# gravador do servidor e o "gravar" de um app; um .wav de outra taxa; o nó
# sai com o app; o impulso: o instante em que ele toca de verdade (achado
# no .wav da saída) bate com o que o servidor diz ao app, e a latência
# fica perto de dois períodos.
#
# Com o LUME-SOM, a mesa de som também: o resumo dos nós, e as duas vistas.
#
#   sh tests/midia.sh LUME-MIDIA PASTA [LUME-SOM]
set -u
M=$(realpath "$1"); T=$2; SOM=${3:+$(realpath "$3")}
rm -rf "$T"; mkdir -p "$T"; T=$(realpath "$T")
export LUME_MIDIA="$T/sock"
falhou=0
erro() { echo "FALHOU: $*"; falhou=1; }

# O pico e a frequência (pelos cruzamentos do zero) de um trecho de um .wav,
# contado (em segundos) a partir do começo do som; e quanto som há.
cat > "$T/wav.py" <<'PY'
import struct, sys, wave
w = wave.open(sys.argv[1]); taxa = w.getframerate(); n = w.getnframes()
d = w.readframes(n); a = struct.unpack('<%dh' % (len(d) // 2), d)[::w.getnchannels()]
som = [i for i, v in enumerate(a) if abs(v) > 300]
zero = som[0] if som else 0
ini = zero + int(float(sys.argv[2]) * taxa) if len(sys.argv) > 2 else 0
fim = zero + int(float(sys.argv[3]) * taxa) if len(sys.argv) > 3 else len(a)
x = a[ini:fim]
n = (som[-1] - som[0] + 1) if som else 0
pico = max((abs(v) for v in x), default=0) / 32767
cruz = sum(1 for i in range(1, len(x)) if (x[i - 1] < 0) != (x[i] < 0))
print("%.2f %d %.2f" % (pico, round(cruz * taxa / 2 / max(1, len(x))), n / taxa))
PY
wav() { python3 "$T/wav.py" "$@"; }

servidor() {
	LUME_MIDIA_SAIDA="$T/$1" "$M" 2>>"$T/servidor.log" &
	S=$!
	n=0; until "$M" --estado >/dev/null 2>&1 || [ $n -ge 50 ]; do sleep 0.1; n=$((n + 1)); done
}
parar() { kill "$S"; wait "$S" 2>/dev/null; }

servidor saida.wav
"$M" --estado | grep -q "OK taxa=48000 periodo=128" || erro "--estado"
LUME_MIDIA_SAIDA="$T/outro.wav" "$M" 2>&1 | grep -q "já está rodando" || erro "um segundo servidor"

# Um tom de 440 Hz pelo caminho de um app.
ini=$(python3 -c "import time; print(time.monotonic())")
"$M" --tom 440 0.6 &
sleep 0.3
"$M" --nos | grep -q "^3 tocar tom-440 .*nivel=0.200,0.200" || { "$M" --nos; erro "o nó do app na lista, com o nível"; }
"$M" --nos | grep -q "^1 mesa mesa .*entradas=3$" || erro "o app entra na mesa"
wait $!
sleep 0.1
"$M" --nos | grep -q "tom-440" && erro "o nó ficou depois do app sair"

# Dois apps juntos: a mesa soma.
# (300 e 310 Hz batem 10 vezes por segundo: o pico chega perto de 0,4.)
"$M" --tom 300 0.5 & a=$!
"$M" --tom 310 0.5 & b=$!
wait $a $b
parar
set -- $(wav "$T/saida.wav" 0.05 0.5)
[ "$1" = "0.20" ] || erro "o pico do tom: $1"
[ "$2" -ge 435 ] && [ "$2" -le 445 ] || erro "a frequência do tom: $2"
p=$(wav "$T/saida.wav" | cut -d' ' -f1)
python3 -c "import sys; sys.exit(not 0.38 <= $p <= 0.40)" || erro "a mesa somando dois apps: pico $p"
# (O som que houve: o tom de 0,6 s e os dois de 0,5 s, com um silêncio entre.)
d=$(wav "$T/saida.wav" | cut -d' ' -f3)
python3 -c "import sys; sys.exit(not 1.1 < $d < 1.6)" || erro "a duração do som: $d s"

# O gerador do servidor, o volume, o mudo, desligar e tirar (pelo medidor
# de cada nó: o pico do último período, depois do volume).
nivel() { "$M" --nos | awk -v id="$1" '$1 == id { sub(/.*nivel=/, ""); sub(/ .*/, ""); print }'; }
servidor gerador.wav
"$M" --gerador 1000 0.5 > "$T/g.txt" & G=$!
sleep 0.4
id=$(cut -d' ' -f2 "$T/g.txt")
[ "$id" = 3 ] || erro "o id do gerador: $(cat "$T/g.txt")"
[ "$(nivel "$id")" = "0.500,0.500" ] || erro "o gerador: $(nivel "$id")"
"$M" --volume "$id" 0.5 >/dev/null; sleep 0.1
[ "$(nivel "$id")" = "0.250,0.250" ] && [ "$(nivel 1)" = "0.250,0.250" ] || erro "o volume: $(nivel "$id") $(nivel 1)"
"$M" --mudo "$id" 1 >/dev/null; sleep 0.1
[ "$(nivel 1)" = "0.000,0.000" ] || erro "o mudo: $(nivel 1)"
"$M" --mudo "$id" 0 >/dev/null
"$M" --desligar "$id" 1 >/dev/null; sleep 0.1
[ "$(nivel 1)" = "0.000,0.000" ] || erro "desligar: $(nivel 1)"
"$M" --ligar "$id" 1 >/dev/null; sleep 0.1
[ "$(nivel 1)" = "0.250,0.250" ] || erro "ligar de novo: $(nivel 1)"
"$M" --volume 1 2 >/dev/null; sleep 0.1
[ "$(nivel 1)" = "0.500,0.500" ] || erro "o volume da mesa: $(nivel 1)"
"$M" --ligar 1 "$id" | grep -q "ERRO mesa não liga em gerador" || erro "ligar na entrada de um gerador"
"$M" --ligar 1 1 | grep -q ERRO || erro "ligar um nó nele mesmo"
"$M" --remover 1 | grep -q "ERRO" || erro "tirar a mesa"
if [ -n "$SOM" ]; then
	"$SOM" --resumo > "$T/som.txt"
	cat > "$T/som-esperado.txt" <<'E'
1 mesa "Mesa" 200% tocando
2 saida "Saída" 100%
3 gerador "Tom 1000 Hz" 50% tocando
E
	diff -u "$T/som-esperado.txt" "$T/som.txt" || erro "lume-som --resumo"
	"$SOM" --foto "$T/mesa.png" && "$SOM" --foto "$T/grafo.png" --grafo && [ -s "$T/mesa.png" ] && [ -s "$T/grafo.png" ] || erro "lume-som --foto"
	# O botão Gravar: um .wav na pasta Música, com o que a mesa toca; e o
	# gravador sai do servidor quando para.
	mkdir -p "$T/casa"
	g=$(HOME="$T/casa" XDG_CONFIG_HOME="$T/casa/.config" "$SOM" --gravar 0.5)
	case $g in "$T"/casa/*/Gravação_*.wav) ;; *) erro "lume-som --gravar: $g" ;; esac
	set -- $(wav "$g")
	[ "$1" = "0.50" ] && [ "$2" -ge 990 ] && [ "$2" -le 1010 ] || erro "a gravação da mesa: $*"
	"$M" --nos | grep -q gravador && erro "o gravador ficou depois de parar"
fi
"$M" --remover "$id" >/dev/null; sleep 0.1
"$M" --nos | grep -q gerador && erro "--remover"
kill $G
parar
f=$(wav "$T/gerador.wav" 0.02 0.3 | cut -d' ' -f2)
[ "$f" -ge 990 ] && [ "$f" -le 1010 ] || erro "a frequência do gerador: $f"

# Gravar: o gravador do servidor e o "gravar" de um app; um .wav de 44,1 kHz
# em mono (vira 48 kHz em estéreo).
python3 - "$T/mono.wav" <<'PY'
import math, struct, sys, wave
w = wave.open(sys.argv[1], 'wb'); w.setnchannels(1); w.setsampwidth(2); w.setframerate(44100)
w.writeframes(b''.join(struct.pack('<h', int(0.5 * 32767 * math.sin(2 * math.pi * 500 * i / 44100))) for i in range(44100 // 2)))
PY
servidor gravar.wav
"$M" --gravador "$T/gravador.wav" > "$T/gr.txt" & GR=$!
"$M" --gravar "$T/app.wav" 1.0 & AP=$!
sleep 0.2
"$M" --tocar "$T/mono.wav" || erro "--tocar um .wav"
wait $AP
kill $GR; sleep 0.2
"$M" --tocar "$T/servidor.log" 2>&1 | grep -q "não é um .wav" || erro "--tocar o que não é .wav"
parar
set -- $(wav "$T/gravador.wav" 0.05 0.45)
[ "$1" = "0.50" ] && [ "$2" -ge 495 ] && [ "$2" -le 505 ] || erro "o gravador do servidor: $*"
set -- $(wav "$T/app.wav" 0.05 0.45)
[ "$1" = "0.50" ] && [ "$2" -ge 495 ] && [ "$2" -le 505 ] || erro "o gravar de um app: $*"
[ "$(wav "$T/gravador.wav" | cut -d' ' -f3)" = "0.50" ] || erro "o .wav de 44,1 kHz durou $(wav "$T/gravador.wav" | cut -d' ' -f3) s"

# O impulso: tocou de verdade (achado no .wav da saída, que começou no
# instante "inicio") quando o servidor disse ao app; e a latência.
servidor impulso.wav
inicio=$("$M" --estado | sed 's/.*inicio=\([0-9]*\).*/\1/')
"$M" --impulso > "$T/impulso.txt" || erro "--impulso"
"$M" --latencia 30 > "$T/latencia.txt" || erro "--latencia"
parar
python3 - "$T/impulso.wav" "$inicio" "$T/impulso.txt" <<'PY' || falhou=1
import re, struct, sys, wave
w = wave.open(sys.argv[1]); d = w.readframes(w.getnframes())
a = struct.unpack('<%dh' % (len(d) // 2), d)
i = next(k for k in range(0, len(a), 2) if abs(a[k]) > 20000) // 2
escrito, toca = map(int, re.findall(r'=(\d+)', open(sys.argv[3]).read()))
real = int(sys.argv[2]) + i * 1e9 / 48000
lat, err = (real - escrito) / 1e6, (real - toca) / 1e6
print("impulso: tocou %.2f ms depois de escrito (o servidor disse %.2f ms)" % (lat, (toca - escrito) / 1e6))
if abs(err) > 0.1: print("FALHOU: o relógio da saída errou %.3f ms" % err); sys.exit(1)
if not 2.6 <= lat <= 12: print("FALHOU: latência de %.2f ms" % lat); sys.exit(1)
PY
cat "$T/latencia.txt"

grep -q "lume-midia: arquivo" "$T/servidor.log" || erro "o servidor diz a saída"
if [ -n "$SOM" ]; then
	[ "$("$SOM" --resumo)" = "sem o servidor" ] || erro "lume-som sem o servidor"
	"$SOM" --foto "$T/sem.png" || erro "lume-som --foto sem o servidor"
fi
[ -e "$T/sock" ] && erro "o socket ficou depois do servidor sair"
[ $falhou -eq 0 ] && echo "mídia: tudo certo"
exit $falhou
