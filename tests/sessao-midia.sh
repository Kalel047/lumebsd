# Comandos (AJUSTES) da fase "sessao" do teste-pendrive.py para a 2.7, com
# LUME_SOM=1 (uma placa HDA cujo som o monitor do QEMU grava): o servidor de
# mídia (lume-midia) no OSS de verdade, rodando como o usuário da sessão;
# a thread de tempo real pelo grupo realtime (mac_priority); um tom, a
# latência, dois servidores ao mesmo tempo no /dev/dsp (o kernel mistura,
# como faz com os outros programas) e um .wav de 44,1 kHz. O som gravado
# pelo QEMU é conferido fora (tests/midia-som.py).
n=0; until pgrep -u kalel plasmashell >/dev/null || [ $n -ge 120 ]; do sleep 10; n=$((n+1)); done; echo espera=$n; sleep 60
S='for n in plasmashell kwin_x11 ksmserver kded6; do pid=$(pgrep -n -u kalel $n); E=$(procstat -e $pid 2>/dev/null | tr " " "\n" | grep -E "^(DISPLAY|XAUTHORITY|DBUS_SESSION_BUS_ADDRESS|XDG_[A-Z_]*|KDE_[A-Z_]*|LANG)="); [ -n "$E" ] && break; done; eval $(echo "$E" | sed "s/^/export /")'
R=http://10.0.2.2:8000/teste; fetch -qo /tmp/lume-midia $R/lume-midia; install -m 555 /tmp/lume-midia /usr/bin/lume-midia; ldd /usr/bin/lume-midia | grep -c "not found"; fetch -qo /tmp/acorde.wav $R/acorde.wav; chmod 644 /tmp/acorde.wav
cat /dev/sndstat; sysctl hw.snd.latency hw.snd.latency_profile hw.snd.default_unit
kldload mac_priority 2>&1; kldstat -q -m mac_priority && echo mac_priority=sim; pw groupmod realtime -m kalel; id kalel
MONITOR wavcapture /home/claude/teste-pendrive/som.wav som 48000 16 2
eval "$S"; su -m kalel -c 'cd /tmp; env HOME=/home/kalel daemon -f -o /tmp/midia.log lume-midia'; sleep 3; su -m kalel -c 'lume-midia --estado'
su -m kalel -c 'lume-midia --tom 1000 1.5'; sleep 0.5
su -m kalel -c 'lume-midia --latencia 40'; su -m kalel -c 'lume-midia --impulso'
su -m kalel -c 'cd /tmp; env LUME_MIDIA=/tmp/outro.sock daemon -f -o /tmp/outro.log lume-midia'; sleep 2; su -m kalel -c 'lume-midia --tom 500 1.5 & env LUME_MIDIA=/tmp/outro.sock lume-midia --tom 1500 1.5; wait'; sleep 0.5
su -m kalel -c 'lume-midia --tocar /tmp/acorde.wav'; sleep 0.5
su -m kalel -c 'lume-midia --estado; lume-midia --nos'; cat /tmp/midia.log /tmp/outro.log
MONITOR stopcapture 0
fetch -qo /tmp/lume-som $R/lume-som; install -m 555 /tmp/lume-som /usr/bin/lume-som; ldd /usr/bin/lume-som | grep -c "not found"
eval "$S"; su -m kalel -c 'cd /tmp; lume-midia --tom 440 40 >/dev/null 2>&1 & lume-midia --tocar /tmp/acorde.wav >/dev/null 2>&1 & daemon -f lume-midia --gerador 660 0.1; daemon -f -o /tmp/grav.log lume-midia --gravador /tmp/teste-gravador.wav; sleep 0.5; env HOME=/home/kalel daemon -f lume-som'; sleep 12
FOTO som-1-mesa
eval "$S"; w=$(xdotool search --classname lume-som | head -1); xdotool windowactivate --sync $w key ctrl+2; sleep 2
FOTO som-2-grafo
su -m kalel -c 'lume-midia --nos; lume-som --resumo'; pkill -u kalel lume-som
