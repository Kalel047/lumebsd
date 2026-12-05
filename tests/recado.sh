#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# O Recado (lume-recado) com quatro máquinas de mentira na mesma máquina:
# Ana, Bia e Caio (cada uma com a sua pasta e as suas portas) e um correio.
# Quem ouve o anúncio de quem é a "rede local": Ana e Caio só ouvem a Bia
# (não se veem), a Bia ouve os dois.
#
#   - Ana e Bia se adicionam por perto (o modo visível) e conferem o número
#     de segurança; o Caio entra pelo cartão.
#   - Ana -> Bia pela rede local, com ✓✓ (entregue).
#   - Ana -> Caio de mão em mão: a Bia leva (sem conseguir ler) e entrega;
#     o ✓✓ volta pelo mesmo caminho.
#   - Sem a Bia, Ana -> Caio pelo correio; o correio guarda o envelope sem
#     o texto, e avisa o Caio na hora (a conexão dele fica aberta).
#   - Quem não é contato não conversa com a máquina pela rede local nem leva
#     envelopes dos outros; um recado dele chega como pedido. Um envelope
#     mexido não abre (o autoteste confere a criptografia contra os RFCs).
#
#   sh tests/recado.sh ./lume-recado PASTA
set -eu

BIN=$(realpath "$1")
T=$2
rm -rf "$T"
mkdir -p "$T"
# (Os comandos não sobem o serviço sozinhos: quem sobe é o teste.)
export QT_QPA_PLATFORM=offscreen LUME_RECADO_INTERVALO=700 LUME_RECADO_SEM_AVISO=1 LUME_RECADO_NAO_SUBIR=1
PIDS=""
falhou() { echo "FALHOU: $*"; for d in ana bia caio correio estranho; do echo "--- $d"; tail -20 "$T/$d.log" 2>/dev/null; done; kill $PIDS 2>/dev/null; exit 1; }
trap 'kill $PIDS 2>/dev/null || :' EXIT

"$BIN" --autoteste | tail -1 | grep -q "tudo certo" || falhou "o autoteste"
echo "ok: o autoteste (RFC 8439, 5869, 7748, 8032; envelope, cartão, canal)"

# porta TCP, porta UDP, para quem anuncia
subir() {
	nome=$1; tcp=$2; udp=$3; ouvintes=$4
	LUME_RECADO_DIR=$T/$nome LUME_RECADO_PORTA=$tcp LUME_RECADO_UDP=$udp \
	LUME_RECADO_ANUNCIO=$ouvintes LUME_RECADO_DEPURAR=1 "$BIN" --servir >"$T/$nome.log" 2>&1 &
	eval "PID_$nome=$!"
	PIDS="$PIDS $!"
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

subir ana 47311 47310 127.0.0.1:47320
subir bia 47321 47320 127.0.0.1:47310,127.0.0.1:47330
subir caio 47331 47330 127.0.0.1:47320
esperar 10 test -S "$T/ana/controle" || falhou "o serviço da Ana não subiu"
esperar 10 test -S "$T/bia/controle" || falhou "o serviço da Bia não subiu"
esperar 10 test -S "$T/caio/controle" || falhou "o serviço do Caio não subiu"
r ana nome Ana; r bia nome Bia; r caio nome Caio
PA=$(r ana pin); PB=$(r bia pin); PC=$(r caio pin)
echo "ok: os PINs: Ana $PA, Bia $PB, Caio $PC"

# Por perto: as duas visíveis, cada uma adiciona a outra.
r ana perto 20 >"$T/ana-perto.txt" &
PIDS="$PIDS $!"
r bia perto 20 >"$T/bia-perto.txt" &
PIDS="$PIDS $!"
esperar 15 grep -q "$PB" "$T/ana-perto.txt" || falhou "a Ana não viu a Bia por perto"
esperar 15 grep -q "$PA" "$T/bia-perto.txt" || falhou "a Bia não viu a Ana por perto"
NA=$(r ana adicionar-perto "$PB" | sed -n 's/número de segurança: //p')
NB=$(r bia adicionar-perto "$PA" | sed -n 's/número de segurança: //p')
[ -n "$NA" ] && [ "$NA" = "$NB" ] || falhou "o número de segurança difere ($NA / $NB)"
echo "ok: Ana e Bia se adicionaram por perto; o número de segurança é o mesmo: $NA"

# O Caio pelo cartão (com a Bia e com a Ana).
r bia adicionar "$(r caio cartao)" >/dev/null
r caio adicionar "$(r bia cartao)" >/dev/null
r ana adicionar "$(r caio cartao)" >/dev/null
r caio adicionar "$(r ana cartao)" >/dev/null
r ana contatos | grep -q Caio || falhou "o Caio não entrou pelo cartão"
echo "ok: o Caio entrou pelo cartão"

# Ana -> Bia, pela rede local.
r ana enviar "$PB" "Oi, Bia! Prova de amanhã às 8h."
esperar 20 sh -c "LUME_RECADO_DIR=$T/bia '$BIN' conversa $PA | grep -q 'Prova de amanhã'" ||
	falhou "a Bia não recebeu"
esperar 20 sh -c "LUME_RECADO_DIR=$T/ana '$BIN' conversa $PB | grep -q '✓✓'" ||
	falhou "a Ana não viu o ✓✓"
echo "ok: Ana -> Bia pela rede local, entregue (✓✓)"

# Ana -> Caio de mão em mão (a Ana não vê o Caio; a Bia leva).
r ana contatos | grep "$PC" | grep -q perto && falhou "a Ana não devia ver o Caio"
r ana enviar "$PC" "Caio, a reunião mudou para quinta."
esperar 30 sh -c "LUME_RECADO_DIR=$T/caio '$BIN' conversa $PA | grep -q 'reunião mudou'" ||
	falhou "o Caio não recebeu pela Bia"
grep -q "carregando um envelope para $PC" "$T/bia.log" || falhou "a Bia não levou o envelope"
grep -rq "reunião" "$T/bia" && falhou "o texto aparece nos arquivos da Bia"
r bia conversa "$PC" | grep -q "reunião" && falhou "a Bia leu a mensagem do Caio"
esperar 30 sh -c "LUME_RECADO_DIR=$T/ana '$BIN' conversa $PC | grep -q '✓✓'" ||
	falhou "o ✓✓ do Caio não voltou à Ana"
echo "ok: Ana -> Caio de mão em mão (a Bia levou sem ler), entregue (✓✓)"

# O correio.
LUME_RECADO_CORREIO_DIR=$T/correio LUME_RECADO_DEPURAR=1 "$BIN" --correio 47400 >"$T/correio.log" 2>&1 &
PIDS="$PIDS $!"
esperar 10 grep -q LUME-CORREIO "$T/correio.log" || falhou "o correio não subiu"
CC=$(grep LUME-CORREIO "$T/correio.log")
r ana correio 127.0.0.1:47400 "$CC" >/dev/null
r caio correio 127.0.0.1:47400 "$CC" >/dev/null
r ana correio | grep -q 47400 || falhou "a Ana sem correio"
# O perfil novo do Caio (com o correio) chega à Ana pela Bia.
esperar 30 sh -c "grep -q 47400 $T/ana/contatos.json" || falhou "a Ana não soube do correio do Caio"
# Sem a Bia: só o correio liga a Ana ao Caio.
kill "$PID_bia"
r ana enviar "$PC" "Pelo correio: o trabalho é para sexta."
esperar 30 sh -c "LUME_RECADO_DIR=$T/caio '$BIN' conversa $PA | grep -q 'trabalho é para sexta'" ||
	falhou "o Caio não recebeu pelo correio"
grep -q "correio: um envelope para $PC" "$T/correio.log" || falhou "não passou pelo correio"
grep -rq "trabalho" "$T/correio" && falhou "o texto aparece nos arquivos do correio"
esperar 30 sh -c "LUME_RECADO_DIR=$T/ana '$BIN' conversa $PC | grep 'trabalho' | grep -q '✓✓'" ||
	falhou "o ✓✓ não voltou pelo correio"
echo "ok: Ana -> Caio pelo correio (que guardou sem o texto), entregue (✓✓)"

# Quem não é contato não conversa com a máquina da Ana.
# (A Ana passa a anunciar também para a porta do estranho.)
kill "$PID_ana"
sleep 1
subir ana 47311 47310 127.0.0.1:47320,127.0.0.1:47340
subir estranho 47341 47340 127.0.0.1:47310
esperar 10 sh -c "LUME_RECADO_DIR=$T/ana '$BIN' pin" || falhou "a Ana não voltou"
esperar 10 test -S "$T/estranho/controle" || falhou "o estranho não subiu"
r estranho adicionar "$(r ana cartao)" >/dev/null
r estranho enviar "$PA" "me deixa entrar" >/dev/null
esperar 20 grep -q "não é um contato" "$T/ana.log" || falhou "a Ana aceitou conversa de quem não é contato"
grep -q "carregando" "$T/estranho.log" && falhou "a Ana deu envelopes ao estranho"
# Pelo correio, o recado dele chega como pedido (a Ana decide).
esperar 40 sh -c "LUME_RECADO_DIR=$T/ana '$BIN' contatos | grep -q 'pedido novo'" ||
	falhou "o pedido do estranho não chegou pelo correio"
echo "ok: quem não é contato não conversa pela rede local nem leva envelopes; o recado dele chega como pedido"

# Os segredos ficam só para o dono.
[ "$(stat -c %a "$T/ana/identidade")" = 600 ] || falhou "a identidade não é 600"
[ "$(stat -c %a "$T/ana")" = 700 ] || falhou "a pasta não é 700"
echo "ok: a identidade e a pasta só do dono (600 e 700)"
echo "recado: tudo certo"
