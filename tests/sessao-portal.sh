# Comandos (AJUSTES) da fase "ajustar" do teste-pendrive.py para a 2.13: o
# seletor de arquivos dos apps na caixa (lume-portal) e os arquivos dados
# como argumento, numa caixa de verdade (jail, nullfs). O lume-portal roda
# por um embrulho que escolhe sozinho (LUME_PORTAL_ESCOLHA, de /tmp/escolha)
# e desenha fora da tela (offscreen). O "app" é o /bin/sh com um roteiro.
# Confere: o documento dado como argumento entra como cópia, o app salva por
# cima (temporário e renomear) e a mudança volta para o arquivo de verdade;
# o arquivo grande entra montado; o que a pessoa não lê não entra; o
# barramento da caixa não ativa serviços; Abrir e Salvar pelo portal; nada
# fica montado nem rodando no fim. E o lume-eventos no FreeBSD.
#
# No servidor (http://10.0.2.2:8000/teste): o lume-caixa, o lume-portal
# (como lume-portal-real) e o lume-eventos compilados para o FreeBSD, e os
# arquivos de tests/portal-vm (o embrulho vai como lume-portal). Numa
# instalação sem o desktop, os pacotes do qt6-base, do dbus e do glib (com
# as dependências: ferramentas/montar pacotes pkgs qt6-base dbus glib) em
# http://10.0.2.2:8000/pkgs/.
R=http://10.0.2.2:8000/teste; for f in lume-caixa lume-portal lume-portal-real lume-eventos teste-portal.toml dentro-args.sh dentro-portal.sh; do fetch -qo /tmp/$f $R/$f || echo FALTOU $f; done
install -m 555 /tmp/lume-caixa /usr/sbin/lume-caixa; install -m 555 /tmp/lume-portal /tmp/lume-portal-real /tmp/lume-eventos /usr/bin/; install -m 644 /tmp/teste-portal.toml /usr/share/lume/loja/permissoes/; which gdbus dbus-daemon; ls /usr/local/lib/qt6/plugins/platforms/ /usr/local/lib/qt6/plugins/platformthemes/
which dbus-daemon >/dev/null || { mkdir -p /var/tmp/p && (cd /var/tmp/p && fetch -qo - http://10.0.2.2:8000/pkgs/ | sed -n 's/.*href="\([^"]*\.pkg\)".*/\1/p' | while read f; do fetch -q "http://10.0.2.2:8000/pkgs/$f"; done; env ASSUME_ALWAYS_YES=yes pkg add -q qt6-base-*.pkg dbus-1*.pkg glib-*.pkg | tail -3); }
service vigia restart; sleep 3; vigia info caixa | grep -E "estado|registro"
su -m kalel -c 'mkdir -p /home/kalel/Imagens; printf "nota de verdade\n" > /home/kalel/Imagens/nota.txt; dd if=/dev/zero of=/home/kalel/Imagens/grande.bin bs=1m count=70 status=none; ls -l /home/kalel/Imagens'
su -m kalel -c 'cd /tmp; env HOME=/home/kalel lume-caixa teste-portal /tmp/dentro-args.sh /home/kalel/Imagens/nota.txt /home/kalel/Imagens/grande.bin /etc/master.passwd'; echo saiu=$?
cat /home/kalel/Imagens/nota.txt; ls -la /home/kalel/Imagens; grep lume-caixa /var/log/messages | tail -6; mount | grep -c lume-caixa
touch /tmp/portal.log; chmod 666 /tmp/portal.log; echo /home/kalel/Imagens/nota.txt > /tmp/escolha; su -m kalel -c 'cd /tmp; env HOME=/home/kalel lume-caixa teste-portal /tmp/dentro-portal.sh OpenFile'; echo saiu=$?
echo /home/kalel/Imagens/salvo.txt > /tmp/escolha; su -m kalel -c 'cd /tmp; env HOME=/home/kalel lume-caixa teste-portal /tmp/dentro-portal.sh SaveFile'; echo saiu=$?; cat /home/kalel/Imagens/salvo.txt; ls -la /home/kalel/Imagens
tail -20 /tmp/portal.log; grep lume-caixa /var/log/messages | tail -10; pgrep -lf "dbus-daemon|lume-portal"; mount | grep -c lume-caixa; jls | wc -l
su -m kalel -c 'env HOME=/home/kalel QT_QPA_PLATFORM=offscreen lume-eventos estado'; su -m kalel -c 'env HOME=/home/kalel QT_QPA_PLATFORM=offscreen LUME_EVENTOS_DEPURAR=1 LUME_EVENTOS_AVISOS=/tmp/av timeout 8 lume-eventos --servir' 2>&1 | tail -6
