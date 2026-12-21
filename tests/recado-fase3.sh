#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# O Recado, fase 3, com máquinas de mentira na mesma máquina:
#
#   - Chamadas de voz pela rede local: a Ana liga, a Bia vê tocando e
#     atende; o "microfone" de cada uma é um .wav (um tom de 440 Hz na Ana,
#     de 660 Hz na Bia) e a saída é outro .wav: cada uma ouve o tom da outra
#     (conferido pela frequência), nos dois sentidos, com quase nada perdido;
#     o mudo cala; desligar acaba dos dois lados e fica na conversa
#     ("Você ligou · 0:04", "Chamada recebida"); uma chamada recusada, e uma
#     para quem não está na rede local, não completam.
#   - O rádio LoRa: Ana e Caio não se veem na rede nem têm internet; cada um
#     tem um rádio (um pty, num "ar" de mentira, tests/lora-ar.py, que perde
#     um quadro em cada cinco). A Ana manda um recado ao Caio, que chega
#     pelo rádio, e o ✓✓ volta pelo rádio (com o "recebi" assinado e as
#     repetições cobrindo o que o ar perdeu). Pelo ar não passa nada
#     legível; um terceiro rádio (o Davi, que não é contato) ouve tudo e não
#     recebe nada; um arquivo grande não vai pelo rádio.
#
#   sh tests/recado-fase3.sh ./lume-recado PASTA
set -eu

BIN=$(realpath "$1")
T=$(realpath -m "$2")
rm -rf "$T"
mkdir -p "$T"
AQUI=$(dirname "$(realpath "$0")")
export QT_QPA_PLATFORM=offscreen LUME_RECADO_INTERVALO=700 LUME_RECADO_SEM_AVISO=1 LUME_RECADO_NAO_SUBIR=1 \
	LUME_RECADO_LORA_REPETIR=1500
PIDS=""
falhou() {
	echo "FALHOU: $*"
	for d in ana bia caio davi; do
		echo "--- $d"
		grep -v "Connection refused\|remote host closed" "$T/$d.log" 2>/dev/null | tail -30
	done
	cat "$T/ar-quadros" 2>/dev/null
	kill $PIDS 2>/dev/null
	exit 1
}
trap 'kill $PIDS 2>/dev/null || :' EXIT

subir() {
	nome=$1; tcp=$2; udp=$3; ouvintes=$4; shift 4
	env LUME_RECADO_DIR="$T/$nome" LUME_RECADO_PORTA="$tcp" LUME_RECADO_UDP="$udp" \
		LUME_RECADO_ANUNCIO="$ouvintes" LUME_RECADO_DOWNLOADS="$T/$nome-recebidos" \
		LUME_RECADO_DEPURAR=1 "$@" "$BIN" --servir >>"$T/$nome.log" 2>&1 &
	PIDS="$PIDS $!"
	eval "PID_$nome=$!"
}
r() { nome=$1; shift; LUME_RECADO_DIR=$T/$nome "$BIN" "$@"; }
esperar() { # SEGUNDOS COMANDO...
	s=$1; shift
	i=0
	while [ $i -lt $((s * 5)) ]; do
		if "$@" >/dev/null 2>&1; then return 0; fi
		sleep 0.2
		i=$((i + 1))
	done
	return 1
}

# Os "microfones": 6 s de um tom (440 Hz na Ana, 660 Hz na Bia).
python3 - "$T" <<'PY'
import math, struct, sys, wave
for nome, f in (("ana", 440), ("bia", 660)):
    w = wave.open(sys.argv[1] + "/mic-%s.wav" % nome, "wb")
    w.setnchannels(1); w.setsampwidth(2); w.setframerate(48000)
    w.writeframes(b"".join(struct.pack("<h", int(9000 * math.sin(2 * math.pi * f * i / 48000)))
                           for i in range(48000 * 6)))
    w.close()
PY

# --- as chamadas de voz -------------------------------------------------------

subir ana 47411 47410 127.0.0.1:47420 LUME_RECADO_VOZ_ENTRADA="$T/mic-ana.wav" LUME_RECADO_VOZ_SAIDA="$T/ouviu-ana.wav"
subir bia 47421 47420 127.0.0.1:47410 LUME_RECADO_VOZ_ENTRADA="$T/mic-bia.wav" LUME_RECADO_VOZ_SAIDA="$T/ouviu-bia.wav"
esperar 10 test -S "$T/ana/controle" || falhou "o serviço da Ana não subiu"
esperar 10 test -S "$T/bia/controle" || falhou "o serviço da Bia não subiu"
r ana nome Ana; r bia nome Bia
PA=$(r ana pin); PB=$(r bia pin)
r ana adicionar "$(r bia cartao)" >/dev/null
r bia adicionar "$(r ana cartao)" >/dev/null
esperar 15 sh -c "LUME_RECADO_DIR=$T/ana '$BIN' contatos | grep '$PB' | grep -q perto" || falhou "a Ana não vê a Bia na rede"

r ana ligar "$PB" | grep -q "chamando Bia" || falhou "a Ana não começou a ligar"
esperar 10 sh -c "LUME_RECADO_DIR=$T/bia '$BIN' chamada | grep -q 'Ana está ligando'" || falhou "não tocou na Bia"
esperar 5 sh -c "LUME_RECADO_DIR=$T/ana '$BIN' chamada | grep -q 'tocando lá'" || falhou "a Ana não soube que tocou"
echo "ok: a Ana liga, toca na Bia, e a Ana sabe que está tocando"
r bia atender | grep -q "em chamada com Ana" || falhou "a Bia não atendeu"
esperar 5 sh -c "LUME_RECADO_DIR=$T/ana '$BIN' chamada | grep -q 'em chamada com Bia'" || falhou "a Ana não viu a chamada atendida"
sleep 4
r ana chamada >"$T/chamada-ana.txt"
r bia chamada >"$T/chamada-bia.txt"
grep -q "arquivo $T/mic-ana.wav -> arquivo $T/ouviu-ana.wav" "$T/chamada-ana.txt" || falhou "o som da Ana: $(cat "$T/chamada-ana.txt")"
# Uns 4 s: uns 200 pacotes para cada lado; quase nada perdido.
for q in ana bia; do
	rec=$(sed -n 's/.* \([0-9]*\) recebidos.*/\1/p' "$T/chamada-$q.txt")
	per=$(sed -n 's/.* \([0-9]*\) perdidos.*/\1/p' "$T/chamada-$q.txt")
	[ "${rec:-0}" -gt 150 ] || falhou "poucos pacotes na $q: $(cat "$T/chamada-$q.txt")"
	[ "${per:-99}" -lt 10 ] || falhou "pacotes perdidos demais na $q: $(cat "$T/chamada-$q.txt")"
done
echo "ok: em chamada: uns 200 pacotes de 20 ms para cada lado, quase nada perdido"
r ana mudo sim | grep -q "(mudo)" || falhou "o mudo"
sleep 1.5
r ana mudo nao >/dev/null
r ana desligar >/dev/null
esperar 5 sh -c "LUME_RECADO_DIR=$T/bia '$BIN' chamada | grep -q 'nenhuma chamada'" || falhou "a Bia continuou na chamada"
r ana chamada | grep -q "nenhuma chamada" || falhou "a Ana continuou na chamada"
echo "ok: o mudo, e desligar acaba dos dois lados"

# Cada uma ouviu o tom da outra (e não o próprio); e o mudo da Ana calou a Bia.
python3 - "$T" <<'PY' || falhou "o som não chegou como devia"
import math, struct, sys, wave
def ler(n):
    w = wave.open(sys.argv[1] + "/ouviu-%s.wav" % n)
    assert w.getframerate() == 16000 and w.getnchannels() == 1
    d = w.readframes(w.getnframes())
    return list(struct.unpack("<%dh" % (len(d) // 2), d))
def goertzel(x, f):
    k = 2 * math.cos(2 * math.pi * f / 16000)
    a = b = 0.0
    for v in x:
        a, b = v + k * a - b, a
    return math.sqrt(max(a * a + b * b - k * a * b, 0)) / len(x)
def rms(x):
    return math.sqrt(sum(v * v for v in x) / max(len(x), 1))
for quem, ouve, nao in (("ana", 660, 440), ("bia", 440, 660)):
    x = ler(quem)
    trecho = x[16000:16000 * 3]          # do 1.º ao 3.º segundo da chamada
    a, b = goertzel(trecho, ouve), goertzel(trecho, nao)
    print("%s ouviu: %d Hz %.0f, %d Hz %.0f, rms %.0f" % (quem, ouve, a, nao, b, rms(trecho)))
    assert rms(trecho) > 2000, "baixo demais"
    assert a > 20 * b, "o tom errado"
# O mudo (uns 1,5 s, depois de uns 4 s de chamada): a Bia ouviu silêncio.
x = ler("bia")
fim = len(x)
silencio = [rms(x[i:i + 1600]) for i in range(0, fim - 1600, 1600)]
assert min(silencio) < 50, "o mudo não calou"
print("mudo: o trecho mais baixo na Bia tem rms %.0f" % min(silencio))
PY
echo "ok: cada uma ouviu o tom da outra (440 e 660 Hz), nítido; o mudo calou"
esperar 5 sh -c "LUME_RECADO_DIR=$T/ana '$BIN' conversa $PB | grep -q 'Você ligou · 0:0'" || falhou "a chamada não ficou na conversa da Ana"
r bia conversa "$PA" | grep -q "Chamada recebida · 0:0" || falhou "a chamada não ficou na conversa da Bia"
echo "ok: a chamada fica nas duas conversas, com a duração"

# Recusada.
r bia ligar "$PA" >/dev/null
esperar 10 sh -c "LUME_RECADO_DIR=$T/ana '$BIN' chamada | grep -q 'Bia está ligando'" || falhou "não tocou na Ana"
r ana recusar >/dev/null
esperar 5 sh -c "LUME_RECADO_DIR=$T/bia '$BIN' chamada | grep -q 'nenhuma chamada'" || falhou "a recusa não chegou"
esperar 5 sh -c "LUME_RECADO_DIR=$T/bia '$BIN' conversa $PA | grep -q 'Você ligou · recusada'" || falhou "a recusa não ficou na conversa"
r ana conversa "$PB" | grep -q "Chamada recusada" || falhou "a recusa não ficou na conversa da Ana"
echo "ok: uma chamada recusada"

# --- o rádio LoRa --------------------------------------------------------------

kill "$PID_ana" "$PID_bia"
sleep 0.5
python3 "$AQUI/lora-ar.py" "$T" ana,caio,davi 0.2 >"$T/ar.saida" 2>&1 &
PIDS="$PIDS $!"
esperar 5 grep -q pronto "$T/ar.saida" || falhou "o ar de mentira não subiu"
# Ninguém se vê pela rede (o anúncio vai para uma porta onde não há ninguém).
subir ana 47411 47410 127.0.0.1:9
subir caio 47431 47430 127.0.0.1:9
subir davi 47441 47440 127.0.0.1:9
for q in ana caio davi; do esperar 10 test -S "$T/$q/controle" || falhou "o serviço de $q não subiu"; done
r caio nome Caio; r davi nome Davi
PC=$(r caio pin)
r ana adicionar "$(r caio cartao)" >/dev/null
r caio adicionar "$(r ana cartao)" >/dev/null
r davi adicionar "$(r ana cartao)" >/dev/null # o Davi conhece a Ana, mas a Ana não o tem
for q in ana caio davi; do
	r $q lora "$T/radio-$q" 9600 19200 100 | grep -q "rádio: $T/radio-$q (aberto)" || falhou "o rádio de $q não abriu"
done
echo "ok: três rádios no ar, a Ana e o Caio sem se ver na rede"

r ana enviar "$PC" "Caio, a ponte caiu: vou pela estrada de baixo."
esperar 40 sh -c "LUME_RECADO_DIR=$T/caio '$BIN' conversa $PA | grep -q 'a ponte caiu'" || falhou "o recado não chegou pelo rádio"
esperar 40 sh -c "LUME_RECADO_DIR=$T/ana '$BIN' conversa $PC | grep 'a ponte caiu' | grep -q '✓✓'" ||
	falhou "o ✓✓ não voltou pelo rádio"
read -r quadros perdidos <"$T/ar-quadros"
echo "ok: Ana -> Caio pelo rádio, entregue (✓✓), com $perdidos de $quadros quadros perdidos no ar"
r caio lora | grep -q "[1-9] chegaram" || falhou "o rádio do Caio não contou o recado: $(r caio lora)"
grep -aq "ponte" "$T/ar.log" && falhou "o texto passou legível pelo ar"
grep -q "a ponte" -r "$T/davi" && falhou "o Davi guardou o recado"
r davi lora | grep -q "0 chegaram" || falhou "o Davi recebeu o que não era dele"
echo "ok: pelo ar não passa nada legível; o Davi ouviu o rádio e não recebeu nada"

# Um arquivo grande não vai pelo rádio (só fica esperando a rede ou o correio).
head -c 20000 /dev/urandom >"$T/foto.bin"
r ana enviar-arquivo "$PC" "$T/foto.bin" >/dev/null
sleep 3
grenvs=$(sed -n 's/.*o rádio: um envelope para .* (\([0-9]*\) bytes.*/\1/p' "$T/ana.log" | sort -n | tail -1)
[ "${grenvs:-0}" -le 2560 ] || falhou "o arquivo foi pelo rádio (um envelope de $grenvs bytes)"
[ -f "$T/caio-recebidos/foto.bin" ] && falhou "o arquivo chegou pelo rádio"
echo "ok: um arquivo não vai pelo rádio"

# A chamada de voz é só na rede local.
r ana ligar "$PC" 2>"$T/ligar-longe.txt" && falhou "ligou para quem não está na rede"
grep -q "não está na rede local" "$T/ligar-longe.txt" || falhou "a mensagem de quem está longe: $(cat "$T/ligar-longe.txt")"
echo "ok: a chamada de voz é só na rede local"
echo "recado (fase 3): tudo certo"
