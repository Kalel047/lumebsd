# Os apps que abrem na caixa (lume caixa ligar): os atalhos deles ficam em
# /var/db/lume/caixas/applications e vêm antes dos originais no menu.
case ":${XDG_DATA_DIRS:-}:" in
*:/var/db/lume/caixas:*) ;;
*)	XDG_DATA_DIRS="/var/db/lume/caixas:${XDG_DATA_DIRS:-/usr/local/share:/usr/share}"
	export XDG_DATA_DIRS ;;
esac
