#!/bin/sh
#
# SPDX-License-Identifier: BSD-2-Clause
#
# lume-relatorio - junta num arquivo de texto o que é preciso para entender
# um problema no LumeBSD, ou a lista de teste de um computador.
#
#   lume relatorio [ARQUIVO]           o relatório de um problema: versões,
#                                      máquina, lume hardware, drivers, discos,
#                                      atualizações e o fim dos registros
#   lume relatorio hardware [ARQUIVO]  a lista de teste deste computador
#                                      (docs/hardware/ no repositório), com a
#                                      parte automática já preenchida
#
# Roda como usuário comum; como root (doas lume relatorio) entram também os
# registros do sistema e a lista de USB. Não leva senhas nem arquivos
# pessoais; os endereços de rede (MAC, IP) e o nome da rede Wi-Fi saem
# trocados por x.
#

PATH=/sbin:/bin:/usr/sbin:/usr/bin:/usr/local/sbin:/usr/local/bin
export PATH
export NO_COLOR=1

modo=problema
if [ "${1:-}" = hardware ]; then
	modo=hardware; shift
fi
case "${1:-}" in
-h|--help|ajuda)
	sed -n '/^#   lume/,/^#$/p' "$0" | sed 's/^# \{0,1\}//'
	exit 0 ;;
esac

agora=$(date +%Y%m%d-%H%M)
fabricante=$(kenv -q smbios.system.maker 2>/dev/null)
produto=$(kenv -q smbios.system.product 2>/dev/null)
modelo=$(kenv -q smbios.system.version 2>/dev/null)
versao=$(cat /usr/share/lume/versao 2>/dev/null || echo "?")
pasta=${HOME:-/tmp}
[ -d "$pasta" ] && [ -w "$pasta" ] || pasta=/tmp

# Troca o que identifica a máquina na rede: MAC, IPv4, IPv6 e o SSID.
limpar()
{
	sed -E \
	    -e 's/([0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}/xx:xx:xx:xx:xx:xx/g' \
	    -e 's/(inet6 )[0-9a-fA-F:]+(%[a-z0-9]+)?/\1x::x/g' \
	    -e 's/([^0-9.]|^)([0-9]{1,3}\.){3}[0-9]{1,3}([^0-9.]|$)/\1x.x.x.x\3/g' \
	    -e 's/(ssid )("[^"]*"|[^ ]+)/\1(oculto)/g' \
	    -e 's/(ssid=)("[^"]*"|[^ ]+)/\1(oculto)/g'
}

# secao TÍTULO COMANDO...: o comando, com tempo máximo, limpo, num bloco.
secao()
{
	titulo=$1; shift
	printf '\n## %s\n\n```\n' "$titulo"
	case "$(type "$1" 2>/dev/null)" in
	*function*) "$@" 2>&1 | limpar | head -400 ;;
	*) timeout 30 "$@" 2>&1 | limpar | head -400 ;;
	esac
	printf '```\n'
}

# fim_de ARQUIVO LINHAS: o fim de um registro, se der para ler.
fim_de()
{
	if [ -r "$1" ]; then
		tail -n "$2" "$1"
	elif [ -e "$1" ]; then
		echo "(precisa de root: doas lume relatorio)"
	else
		echo "(não existe)"
	fi
}

maquina()
{
	echo "- LumeBSD: $versao ($(lume versao 2>/dev/null))"
	echo "- FreeBSD: $(freebsd-version -ku 2>/dev/null | tr '\n' ' ')"
	echo "- Computador: ${fabricante:-?} ${produto:-?} ${modelo:+($modelo)}"
	echo "- BIOS: $(kenv -q smbios.bios.vendor) $(kenv -q smbios.bios.version) ($(kenv -q smbios.bios.reldate))"
	echo "- Boot: $(sysctl -n machdep.bootmethod 2>/dev/null)"
	echo "- Processador: $(sysctl -n hw.model) ($(sysctl -n hw.ncpu) núcleos)"
	echo "- Memória: $(($(sysctl -n hw.physmem) / 1048576)) MB"
	echo "- Sessão: ${XDG_SESSION_DESKTOP:-${DESKTOP_SESSION:-console}}"
	echo "- Data: $(date '+%F %T %Z')"
}

problema()
{
	printf '# LumeBSD: relatório de um problema\n\n'
	printf 'Gerado por `lume relatorio`%s. Leia antes de mandar: não tem senhas\n' \
	    "$([ "$(id -u)" -eq 0 ] && echo " como root")"
	printf 'nem arquivos seus, e os endereços de rede saem trocados por x.\n\n'
	printf '## O que aconteceu\n\n(Escreva aqui o que você fez, o que esperava e o que aconteceu.)\n\n'
	printf '## A máquina\n\n'
	maquina
	secao "lume hardware" lume hardware
	secao "lume video" lume video
	secao "Placas (pciconf)" sh -c "pciconf -lv | grep -E '^[a-z]|device|class'"
	secao "Módulos carregados (kldstat)" kldstat
	secao "Rede (ifconfig)" ifconfig
	secao "Energia e tela" sh -c '
		sysctl hw.acpi.supported_sleep_state hw.acpi.lid_switch_state \
		    hw.acpi.acline 2>/dev/null
		acpiconf -i 0 2>/dev/null | grep -E "State|Remaining|Present rate"
		backlight -i 2>/dev/null; backlight 2>/dev/null'
	secao "Som (/dev/sndstat)" cat /dev/sndstat
	secao "Discos" sh -c 'geom disk list | grep -E "Name|descr|Mediasize"
		zpool status 2>/dev/null; zpool list 2>/dev/null; bectl list 2>/dev/null'
	secao "Atualizações (lume atualizar estado)" lume atualizar estado
	secao "Serviços (vigia)" vigia
	if [ "$(id -u)" -eq 0 ]; then
		secao "USB (usbconfig)" usbconfig list
		secao "Mensagens do kernel (dmesg, o fim)" sh -c 'dmesg -a | tail -250'
		secao "/var/log/messages (o fim)" fim_de /var/log/messages 250
	fi
	secao "Registro do vídeo (Xorg.0.log, erros e avisos)" sh -c \
	    'grep -E "\((EE|WW)\)" /var/log/Xorg.0.log 2>/dev/null | tail -80 || echo "(sem Xorg.0.log)"'
	secao "Registro das atualizações" fim_de /var/log/lume-atualizar.log 60
	secao "Programas que caíram (/var/crash)" sh -c \
	    'ls -lt /var/crash/*.core 2>/dev/null | head -20 || echo "(nenhum)"'
	if [ -r "$HOME/.local/share/sddm/xorg-session.log" ]; then
		secao "A sessão gráfica (o fim)" fim_de "$HOME/.local/share/sddm/xorg-session.log" 120
	fi
	if [ -r "$HOME/.local/share/sddm/wayland-session.log" ]; then
		secao "A sessão LumeBSD (o fim)" fim_de "$HOME/.local/share/sddm/wayland-session.log" 120
	fi
}

hardware()
{
	nome="${fabricante:-?} ${produto:-?}"
	printf '# %s\n\n' "$nome"
	printf 'Lista de teste do LumeBSD %s neste computador (docs/hardware/).\n' "$versao"
	printf 'Marque cada item com [x] se funcionou, [ ] se não, e escreva o que viu.\n\n'
	printf '## A máquina\n\n'
	maquina
	secao "lume hardware (automático)" lume hardware
	cat <<'EOF'

## A lista (à mão)

| Item | Funcionou? | O que você viu |
|---|---|---|
| O pendrive dá boot e o `lume hardware` não mostra ✗ | [ ] | |
| A instalação termina; o boot pede a senha do disco e o assistente abre | [ ] | |
| A tela de login e o Plasma aparecem, sem tela preta (`lume video` diz o driver) | [ ] | |
| O Wi-Fi conecta (a bandeja ou `lume wifi`) e um site abre | [ ] | |
| O som sai nos alto-falantes; o fone de ouvido troca sozinho | [ ] | |
| O microfone grava (a mesa de som, "Gravar") | [ ] | |
| O touchpad move, clica e rola com dois dedos | [ ] | |
| As teclas de brilho e de volume funcionam | [ ] | |
| Fechar a tampa suspende; abrir volta com a tela, o Wi-Fi e o som | [ ] | |
| A bateria aparece; tirar o carregador mostra o aviso | [ ] | |
| Um pendrive aparece no Dolphin e abre | [ ] | |
| Um monitor pela HDMI liga (no Plasma: estender e espelhar) | [ ] | |
| Uma impressora imprime a página de teste (pelo Plasma ou pelo CUPS) | [ ] | |
| Um programa da caixa (ex.: o Telegram) imprime pelo sistema | [ ] | |
| A câmera aparece (se o computador tiver) | [ ] | |
| `lume atualizar` instala a versão nova; `lume atualizar voltar` volta | [ ] | |
| Uma hora de uso (navegador, Páginas, um vídeo) sem travar | [ ] | |

## Problemas

(O que deu errado; para cada um, rode `doas lume relatorio` e junte o arquivo.)
EOF
}

if [ "$modo" = hardware ]; then
	slug=$(printf '%s-%s' "$fabricante" "$produto" | tr 'A-Z ' 'a-z-' |
	    tr -cd 'a-z0-9-' | cut -c1-60)
	saida=${1:-$pasta/lumebsd-hardware-${slug:-computador}.md}
	hardware > "$saida" || exit 1
else
	saida=${1:-$pasta/lumebsd-relatorio-$agora.txt}
	problema > "$saida" || exit 1
fi
echo "Relatório gravado em: $saida"
if [ "$modo" = problema ] && [ "$(id -u)" -ne 0 ]; then
	echo "Para incluir os registros do sistema: doas lume relatorio"
fi
echo "Leia antes de mandar a alguém; ele não leva senhas nem arquivos seus."
