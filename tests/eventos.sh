#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# O lume-eventos com um devd e um sysctl de mentira: a tampa, o carregador,
# a bateria (fraca, crítica, carregada), o pendrive, o disco cheio e a
# temperatura viram eventos no barramento, avisos (num arquivo, no lugar da
# tela) e o gancho da pessoa roda; um gancho que outros podem escrever não
# roda; no Plasma, os avisos que ele já dá ficam com ele.
#
#   sh tests/eventos.sh ./lume-eventos PASTA
set -eu

BIN=$(realpath "$1")
T=$(realpath -m "$2")
rm -rf "$T"
mkdir -p "$T/casa/.config/lume/eventos"
AQUI=$(dirname "$(realpath "$0")")
PIDS=""
trap 'kill $PIDS 2>/dev/null || :' EXIT
falhou() { echo "FALHOU: $*"; echo "--- serviço"; tail -30 "$T/servico.log"; echo "--- avisos"; cat "$T/avisos" 2>/dev/null; kill $PIDS 2>/dev/null; exit 1; }
esperar() {
	s=$1; shift
	i=0
	while [ $i -lt $((s * 10)) ]; do
		if "$@" >/dev/null 2>&1; then return 0; fi
		sleep 0.1
		i=$((i + 1))
	done
	return 1
}
export HOME=$T/casa QT_QPA_PLATFORM=offscreen LUME_EVENTOS_DIR=$T/ev LUME_EVENTOS_SYSCTL=$T/sysctl \
	LUME_EVENTOS_DEVD=$T/devd.pipe LUME_EVENTOS_AVISOS=$T/avisos LUME_EVENTOS_INTERVALO=300 \
	LUME_EVENTOS_DISCOS=$T LUME_EVENTOS_DEPURAR=1
unset XDG_CURRENT_DESKTOP DBUS_SESSION_BUS_ADDRESS
printf 'hw.acpi.battery.life=80\nhw.acpi.battery.state=1\nhw.acpi.acline=0\nhw.acpi.battery.time=200\nhw.acpi.thermal.tz0.temperature=45.0C\n' >"$T/sysctl"
python3 "$AQUI/devd-falso.py" "$T/devd.pipe" "$T/devd.in" &
PIDS="$PIDS $!"
esperar 5 test -S "$T/devd.pipe" || falhou "o devd de mentira não subiu"

# (O disco de verdade pode estar cheio: o limite fica em 99%.)
echo "disco = 99" >"$HOME/.config/lume/eventos.conf"

# O gancho da pessoa (o da tampa) e um que qualquer um escreve (não roda).
printf '#!/bin/sh\necho "$LUME_EVENTO $LUME_BATERIA" >>"%s/gancho.log"\n' "$T" >"$HOME/.config/lume/eventos/bateria-fraca"
chmod 755 "$HOME/.config/lume/eventos/bateria-fraca"
printf '#!/bin/sh\necho "$LUME_EVENTO" >>"%s/gancho.log"\n' "$T" >"$HOME/.config/lume/eventos/tampa-fechada"
chmod 757 "$HOME/.config/lume/eventos/tampa-fechada"

"$BIN" --servir >"$T/servico.log" 2>&1 &
PIDS="$PIDS $!"
esperar 10 test -S "$T/ev/barramento" || falhou "o serviço não subiu"
"$BIN" ouvir >"$T/ouvir.log" &
PIDS="$PIDS $!"
esperar 10 sh -c "'$BIN' estado | grep -q 'devd: ouvindo'" || falhou "o serviço não ouve o devd"
"$BIN" estado | grep -q "bateria: 80% (descarregando)" || falhou "o estado da bateria"
echo "ok: o estado (bateria 80%, descarregando, devd ouvindo)"

# A tampa e o pendrive, pelo devd.
echo '!system=ACPI subsystem=Lid type=\_SB_.LID0 notify=0x00' >>"$T/devd.in"
echo '!system=DEVFS subsystem=CDEV type=CREATE cdev=da0' >>"$T/devd.in"
echo '!system=DEVFS subsystem=CDEV type=CREATE cdev=da0p1' >>"$T/devd.in"
echo '!system=DEVFS subsystem=CDEV type=CREATE cdev=nda0' >>"$T/devd.in"
esperar 5 grep -q '"evento":"tampa-fechada"' "$T/ouvir.log" || falhou "a tampa não virou evento"
esperar 5 grep -q '"dispositivo":"da0","evento":"pendrive-ligado"' "$T/ouvir.log" || falhou "o pendrive não virou evento"
[ "$(grep -c pendrive-ligado "$T/ouvir.log")" = 1 ] || falhou "a partição (ou o NVMe) também virou pendrive"
esperar 5 grep -q '"titulo":"Pendrive ligado"' "$T/avisos" || falhou "o aviso do pendrive"
sleep 0.5
[ -f "$T/gancho.log" ] && grep -q tampa "$T/gancho.log" && falhou "rodou um gancho que qualquer um escreve"
echo "ok: a tampa e o pendrive (só o disco inteiro) pelo devd; o gancho que outros escrevem não roda"

# A bateria baixando: fraca (o gancho roda), crítica.
sed -i 's/battery.life=80/battery.life=18/' "$T/sysctl"
esperar 5 grep -q '"evento":"bateria-fraca"' "$T/ouvir.log" || falhou "a bateria fraca"
esperar 5 grep -q "bateria-fraca 18" "$T/gancho.log" || falhou "o gancho da bateria fraca não rodou"
esperar 5 grep -q '"titulo":"Bateria em 18%"' "$T/avisos" || falhou "o aviso da bateria fraca"
sed -i 's/battery.life=18/battery.life=5/' "$T/sysctl"
esperar 5 grep -q '"evento":"bateria-critica"' "$T/ouvir.log" || falhou "a bateria crítica"
grep -q '"titulo":"Bateria acabando: 5%".*"urgente":true' "$T/avisos" || falhou "o aviso crítico não é urgente"
[ "$(grep -c bateria-fraca "$T/ouvir.log")" = 1 ] || falhou "a bateria fraca repetiu"
echo "ok: a bateria fraca (com o gancho) e a crítica (urgente), sem repetir"

# O carregador, e a bateria cheia.
sed -i 's/acline=0/acline=1/; s/battery.state=1/battery.state=2/' "$T/sysctl"
echo '!system=ACPI subsystem=ACAD type=\_SB_.AC notify=0x01' >>"$T/devd.in"
esperar 5 grep -q '"evento":"carregador-ligado"' "$T/ouvir.log" || falhou "o carregador ligado"
sed -i 's/battery.life=5/battery.life=100/; s/battery.state=2/battery.state=0/' "$T/sysctl"
esperar 5 grep -q '"evento":"bateria-carregada"' "$T/ouvir.log" || falhou "a bateria carregada"
echo "ok: o carregador ligado e a bateria carregada"

# A temperatura e o disco.
sed -i 's/tz0.temperature=45.0C/tz0.temperature=93.5C/' "$T/sysctl"
esperar 5 grep -q '"evento":"quente".*"temperatura":93' "$T/ouvir.log" || falhou "a temperatura"
kill "$(echo $PIDS | awk '{print $2}')"
sleep 0.5
LUME_EVENTOS_USO=99 "$BIN" --servir >>"$T/servico.log" 2>&1 &
PIDS="$PIDS $!"
esperar 10 sh -c "grep -q '\"evento\":\"disco-cheio\"' '$T/avisos'" || falhou "o disco cheio"
echo "ok: a temperatura alta e o disco quase cheio"

# No Plasma, o que ele já avisa fica com ele (o evento continua).
kill "$(echo $PIDS | awk '{print $NF}')"
sleep 0.5
: >"$T/avisos"
XDG_CURRENT_DESKTOP=KDE "$BIN" --servir >>"$T/servico.log" 2>&1 &
PIDS="$PIDS $!"
esperar 10 sh -c "'$BIN' estado | grep -q 'devd: ouvindo'" || falhou "o serviço não voltou"
"$BIN" ouvir >"$T/ouvir2.log" &
PIDS="$PIDS $!"
sleep 0.5
echo '!system=DEVFS subsystem=CDEV type=CREATE cdev=da1' >>"$T/devd.in"
"$BIN" emitir quente temperatura=95
esperar 5 grep -q '"evento":"pendrive-ligado"' "$T/ouvir2.log" || falhou "no Plasma, o evento sumiu"
esperar 5 grep -q '"evento":"quente"' "$T/avisos" || falhou "no Plasma, o aviso de temperatura sumiu"
grep -q pendrive "$T/avisos" && falhou "no Plasma, o aviso do pendrive repetiu o dele"
echo "ok: no Plasma, o evento vai para o barramento, e o aviso só do que ele não dá"
echo "eventos: tudo certo"
