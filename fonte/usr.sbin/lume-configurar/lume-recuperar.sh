#!/bin/sh
#
# SPDX-License-Identifier: BSD-2-Clause
#
# lume-recuperar - o modo de recuperação do LumeBSD.
#
# Entra pelo menu do boot ("Recuperar o sistema"): antes do resto do
# sistema subir (rc.d/lume_recuperacao), um menu só com o que conserta:
# voltar para a versão anterior, voltar o sistema para uma foto da máquina
# do tempo, conferir o disco, atualizar, um terminal de root. Continuar sai
# do menu e o boot segue normal.
#
#   lume recuperar          o mesmo menu, de dentro do sistema (root)
#
# A ideia vem do modo de segurança do sistema do Nintendo 3DS (documentação
# pública): um caminho de boot separado que só atualiza e conserta.
#

PATH=/sbin:/bin:/usr/sbin:/usr/bin:/usr/local/sbin:/usr/local/bin
export PATH
NO_COLOR=1
export NO_COLOR
VERSAO=$(cat /usr/share/lume/versao 2>/dev/null)
TITULO="LumeBSD $VERSAO - Recuperação"

# A tela é a saída de quando o script começou (o console, no boot): o fd 4.
# Dentro de $(...) a saída é o pipe, e o bsddialog desenharia nele.
exec 4>&1

caixa()
{
	# caixa ARGS...: desenha no fd 4; a escolha vai para a saída
	bsddialog --backtitle "$TITULO" "$@" 2>&1 1>&4
}

aviso()
{
	bsddialog --backtitle "$TITULO" --title "$1" --msgbox "$2" 0 0 1>&4
}

pausa()
{
	printf '\n  Enter para voltar ao menu. '
	read -r _
}

com_zfs()
{
	command -v bectl >/dev/null && bectl list >/dev/null 2>&1
}

versao_anterior()
{
	if ! com_zfs; then
		aviso "Versão anterior" "O sistema não está em ambientes de boot (ZFS): não há versão anterior guardada."
		return
	fi
	agora=$(bectl list -H | awk '$2 ~ /N/ { print $1 }')
	itens=
	n=0
	# nome, ativo, ponto de montagem, espaço, criado
	while IFS="$(printf '\t')" read -r nome ativo _ _ criado; do
		[ "$nome" = "$agora" ] && continue
		itens="$itens \"$nome\" \"$criado\""
		n=$((n + 1))
	done <<-EOF
	$(bectl list -H -c creation | sort -r -t "$(printf '\t')" -k5)
	EOF
	if [ "$n" -eq 0 ]; then
		aviso "Versão anterior" "Só existe o sistema de agora ($agora)."
		return
	fi
	esc=$(eval caixa --title \"Voltar para a versão anterior\" --menu \
	    \"O sistema de agora: $agora. Escolha o que usar a partir do próximo boot \(as pastas pessoais não mudam\):\" \
	    0 0 0 $itens) || return
	if bectl activate "$esc" >/dev/null 2>&1; then
		echo "$(date '+%F %T') recuperação: $esc ativado (era $agora)" >> /var/log/lume-atualizar.log
		bsddialog --backtitle "$TITULO" --title "Pronto" --yes-label "Reiniciar" \
		    --no-label "Menu" --yesno "O próximo boot usa $esc. Para desfazer, volte aqui e escolha $agora." 0 0 &&
		    reboot
	else
		aviso "Não deu" "O bectl não ativou $esc."
	fi
}

foto()
{
	if ! com_zfs; then
		aviso "Máquina do tempo" "O sistema não está no ZFS: não há fotos do sistema."
		return
	fi
	linha=$(lume-tempo linha 15 2>&1 | sed 's/\x1b\[[0-9;]*m//g')
	n=$(caixa --title "Voltar o sistema para uma foto" --inputbox \
	    "$linha

Qual foto (o número da esquerda, ou uma data como 2026-11-03 14:00)? O sistema volta a ser como estava; as pastas pessoais não mudam." \
	    0 0 "") || return
	[ -n "$n" ] || return
	clear
	LUME_SIM=1 lume-tempo voltar "$n"
	pausa
}

disco()
{
	if command -v zpool >/dev/null && [ -n "$(zpool list -H -o name 2>/dev/null)" ]; then
		estado=$(zpool status 2>&1)
		if bsddialog --backtitle "$TITULO" --title "O disco" --yes-label "Conferir tudo" \
		    --no-label "Menu" --yesno "$estado

\"Conferir tudo\" lê o disco inteiro e conserta o que der (zpool scrub); continua sozinho com o sistema ligado." 0 0; then
			for p in $(zpool list -H -o name); do
				zpool scrub "$p" 2>/dev/null
			done
			aviso "O disco" "A conferência começou. Acompanhe com: zpool status"
		fi
	else
		clear
		echo "Conferindo os sistemas de arquivos (fsck)..."
		fsck -p
		pausa
	fi
}

atualizar()
{
	clear
	echo "Ligando a rede..."
	service netif onestart >/dev/null 2>&1
	service routing onestart >/dev/null 2>&1
	service wpa_supplicant onestart >/dev/null 2>&1
	sleep 3
	lume-atualizar
	pausa
}

terminal()
{
	clear
	echo "Terminal de root. Para voltar ao menu: exit"
	echo
	/bin/sh -i
}

menu()
{
	while :; do
		esc=$(caixa --title "Recuperação" --cancel-label "Continuar" --menu \
		    "O que fazer? Nada aqui apaga as suas pastas pessoais." 0 0 0 \
		    1 "Voltar para a versão anterior do sistema" \
		    2 "Voltar o sistema para uma foto (máquina do tempo)" \
		    3 "Conferir o disco" \
		    4 "Atualizar o sistema" \
		    5 "Terminal (root)" \
		    6 "Continuar o boot" \
		    7 "Reiniciar" \
		    8 "Desligar") || return 0
		case "$esc" in
		1)	versao_anterior ;;
		2)	foto ;;
		3)	disco ;;
		4)	atualizar ;;
		5)	terminal ;;
		6)	return 0 ;;
		7)	reboot ;;
		8)	shutdown -p now ;;
		esac
	done
}

if [ "$(id -u)" -ne 0 ]; then
	echo "lume recuperar: precisa ser root (su -)" >&2
	exit 1
fi
if ! command -v bsddialog >/dev/null; then
	echo "lume recuperar: falta o bsddialog" >&2
	exit 1
fi
menu
clear
