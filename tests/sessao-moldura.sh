# Comandos (AJUSTES) da fase "ajustar" do teste-pendrive.py para a 2.8, com
# LUME_ENTRADA=1 (teclado e mouse USB: /dev/input/event*):
#   - o registro de serviços do vigia: "vigia pedir assento" como kalel
#     (grupo video) entrega o socket; como nobody, negado; o lume-assento
#     não abre o que não é placa nem entrada, e ninguém conecta direto;
#   - o lume-moldura sem tela (a máquina virtual não tem placa com KMS),
#     como kalel, lendo o teclado e o mouse pela libinput, que pede os
#     dispositivos ao assento; dois apps Qt pelo Wayland; Ctrl+Super+E do
#     teclado USB (o monitor do QEMU aperta) empilha as duas janelas; o
#     mouse USB (tablet) clica na aba da outra;
#   - o modo de recuperação (lume-recuperar), entrando e saindo pelo serial.
# As fotos do compositor saem pela rede: tests/receber-fotos.py, no host,
# escuta a porta 8002 (o nome na primeira linha, depois o arquivo).
R=http://10.0.2.2:8000/teste; for f in vigia lume-assento assento.conf lume-moldura liblume-motor.so.1 lume-recuperar.sh lume_recuperacao; do fetch -qo /tmp/$f $R/$f || echo FALTOU $f; done
install -m 555 /tmp/vigia /usr/sbin/vigia; ln -f /usr/sbin/vigia /usr/sbin/vigiad; install -m 555 /tmp/lume-assento /usr/libexec/lume-assento; install -m 644 /tmp/assento.conf /etc/vigia/servicos/assento.conf; install -m 444 /tmp/liblume-motor.so.1 /usr/lib/liblume-motor.so.1; install -m 555 /tmp/lume-moldura /usr/bin/lume-moldura; install -m 555 /tmp/lume-recuperar.sh /usr/sbin/lume-recuperar; install -m 555 /tmp/lume_recuperacao /etc/rc.d/lume_recuperacao
for p in wayland libinput libxkbcommon libudev-devd qt6-wayland; do pkg info -q $p >/dev/null 2>&1 || pkg add -q http://10.0.2.2:8000/All/$(fetch -qo - http://10.0.2.2:8000/All/ | grep -o "\"$p-[0-9][^\"]*\.pkg\"" | head -1 | tr -d '"'); done; pkg info -q qt6-wayland libinput && ldd /usr/bin/lume-moldura | grep -c "not found"
service vigia restart; sleep 3; vigia registro; vigia info assento | grep -E "registro|acesso|no boot|estado"
id kalel; ls /dev/input; ls -l /dev/dri 2>&1 | head -3
echo "abrir /dev/input/event0" | su -m kalel -c 'vigia pedir assento 10'; echo kalel=$?
echo "abrir /dev/input/event0" | su -m nobody -c 'vigia pedir assento 10'; echo nobody=$?
echo "abrir /etc/master.passwd" | su -m kalel -c 'vigia pedir assento 10'; su -m kalel -c 'echo abrir /dev/input/event0 | nc -N -U /var/run/lume-assento.sock'; echo direto=$?
vigia info assento | grep -E "estado|pid"; grep -h lume-assento /var/log/messages | tail -4
rm -rf /tmp/rt-kalel; mkdir -m 700 /tmp/rt-kalel; chown kalel /tmp/rt-kalel; M='env HOME=/home/kalel XDG_RUNTIME_DIR=/tmp/rt-kalel WAYLAND_DISPLAY=lume-teste LANG=pt_BR.UTF-8 lume-moldura'
su -m kalel -c 'cd /tmp; env HOME=/home/kalel XDG_RUNTIME_DIR=/tmp/rt-kalel LANG=pt_BR.UTF-8 daemon -f -o /tmp/moldura.log lume-moldura --sem-tela 1280x800 --entrada --socket lume-teste'; sleep 20; cat /tmp/moldura.log; su -m kalel -c "$M --estado"; grep -h lume-assento /var/log/messages | tail -6
su -m kalel -c "$M --abrir lume-paginas"; sleep 70; su -m kalel -c "$M --abrir lume-som"; sleep 70; su -m kalel -c "$M --janelas"
MONITOR sendkey ctrl-meta_l-e
sleep 8; su -m kalel -c "$M --janelas"; su -m kalel -c "$M --foto /tmp/moldura-1.png"; ls -l /tmp/moldura-1.png
MONITOR mouse_move -4000 -4000
MONITOR mouse_move 134 60
sleep 3; su -m kalel -c "$M --estado"
MONITOR mouse_button 1
MONITOR mouse_button 0
sleep 8; su -m kalel -c "$M --janelas"; su -m kalel -c "$M --foto /tmp/moldura-2.png"
for f in moldura-1 moldura-2; do (echo $f.png; cat /tmp/$f.png) | nc -N 10.0.2.2 8002 && echo enviada=$f; done
su -m kalel -c "$M --sair"; sleep 3; pgrep -u kalel lume-moldura || echo moldura-saiu; tail -3 /tmp/moldura.log; grep -h lume-assento /var/log/messages | tail -3
ENVIAR lume-recuperar\r
ESPERAR Continuar o boot
ENVIAR 6\r
echo recuperar=$?; kenv lume.recuperacao=1; service lume_recuperacao start </dev/null >/dev/null 2>&1 & sleep 20; pgrep -f lume-recuperar && echo rc-abriu; pkill -f lume-recuperar; pkill bsddialog; kenv -q lume.recuperacao || echo sem-kenv
