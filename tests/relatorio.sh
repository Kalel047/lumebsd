#!/bin/sh
# Testa o lume relatorio fora do FreeBSD, com comandos de mentira: o
# arquivo sai com as seções, sem MAC, IP nem o nome da rede Wi-Fi, e a
# lista de hardware sai com a tabela para marcar.
set -eu
TOPO=$(cd "$(dirname "$0")/.." && pwd)
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
mkdir -p "$T/bin" "$T/home"
falso()
{
	printf '#!/bin/sh\n%s\n' "$2" > "$T/bin/$1"
	chmod +x "$T/bin/$1"
}
falso kenv 'case "$2" in smbios.system.maker) echo "Dell Inc." ;; smbios.system.product) echo "Inspiron 5584" ;; *) echo x ;; esac'
falso sysctl 'case "$*" in *physmem*) echo 17179869184 ;; *ncpu*) echo 8 ;; *hw.model*) echo "Intel Core i7-8565U" ;; *) echo "$*: 0" ;; esac'
falso lume 'case "$1" in versao) echo "LumeBSD 3.1.0 \"Farol\"" ;; hardware) echo "  ✓ Wi-Fi  iwlwifi0 (ssid CasaDoKalel)" ;; *) echo "lume $*" ;; esac'
falso ifconfig 'printf "wlan0: flags=8843<UP>\n\tether a4:5e:60:12:34:56\n\tinet 192.168.0.12 netmask 0xffffff00 broadcast 192.168.0.255\n\tinet6 fe80::1c2:3ff:fe4a:1%%wlan0 prefixlen 64\n\tssid \"Casa do Kalel\" channel 6\n"'
for c in freebsd-version pciconf kldstat acpiconf backlight geom zpool bectl vigia usbconfig dmesg; do
	falso "$c" "echo $c ok"
done
cp "$TOPO/fonte/usr.sbin/lume-configurar/lume-relatorio.sh" "$T/lume-relatorio"
# O script fixa o PATH do FreeBSD; os falsos vêm antes.
sed -i.orig "s|^PATH=.*|PATH=$T/bin:\$PATH|" "$T/lume-relatorio"
HOME=$T/home sh "$T/lume-relatorio" > "$T/saida"
r=$(ls "$T"/home/lumebsd-relatorio-*.txt)
for s in "## A máquina" "## lume hardware" "## Rede (ifconfig)" "Inspiron 5584" "LumeBSD 3.1.0"; do
	grep -qF "$s" "$r" || { echo "falta: $s"; cat "$r"; exit 1; }
done
for s in "a4:5e:60" "192.168" "fe80::1c2" "Casa do Kalel" "CasaDoKalel"; do
	if grep -qF "$s" "$r"; then echo "vazou: $s"; cat "$r"; exit 1; fi
done
grep -q "Relatório gravado em" "$T/saida"
HOME=$T/home sh "$T/lume-relatorio" hardware "$T/h.md" > /dev/null
grep -qF "# Dell Inc. Inspiron 5584" "$T/h.md"
grep -qF "| O touchpad move, clica e rola com dois dedos | [ ] | |" "$T/h.md"
grep -qF "## lume hardware (automático)" "$T/h.md"
echo "relatório ok"
