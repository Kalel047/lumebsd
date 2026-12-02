# Comandos (AJUSTES) da fase "ajustar" do teste-pendrive.py para a 2.10:
# a caixa dos apps (lume-caixa), com kern.racct.enable=1 no loader.conf.
# Dois manifestos de teste, com /bin/sh como "app":
#   - teste-fechado: Documentos só para leitura, sem internet, 64 MB e 12
#     processos no máximo;
#   - teste-aberto: Documentos e Downloads, internet e som.
# Confere, de dentro da caixa: as casas dos outros e o /etc/master.passwd
# não aparecem; Documentos só lê; Downloads não aparece; sem internet;
# poucos dispositivos; o teto de processos; a pasta própria do app fica;
# a pessoa aperta (tira a internet) e não afrouxa; um link plantado na
# pasta própria não leva a montagem para fora da caixa; ninguém fala com o
# serviço direto; ligar troca o atalho do menu; nada fica montado no fim.
R=http://10.0.2.2:8000/teste; for f in lume-caixa lume caixa.conf lume-caixa.sh teste-fechado.toml teste-aberto.toml teste-aberto.desktop; do fetch -qo /tmp/$f $R/$f || echo FALTOU $f; done
install -m 555 /tmp/lume-caixa /usr/sbin/lume-caixa; install -m 555 /tmp/lume /usr/bin/lume; install -m 644 /tmp/caixa.conf /etc/vigia/servicos/caixa.conf; mkdir -p /usr/share/lume/loja/permissoes /etc/profile.d; install -m 644 /tmp/teste-fechado.toml /tmp/teste-aberto.toml /usr/share/lume/loja/permissoes/; install -m 644 /tmp/lume-caixa.sh /etc/profile.d/; mkdir -p /usr/local/share/applications; install -m 644 /tmp/teste-aberto.desktop /usr/local/share/applications/
sysctl kern.racct.enable; service vigia restart; sleep 3; vigia info caixa | grep -E "registro|acesso|estado"
echo segredo > /home/kalel/Documentos/nota.txt; chown kalel /home/kalel/Documentos/nota.txt; echo baixado > /home/kalel/Downloads/b.txt; id outra || pw useradd outra -m; echo dela > /home/outra/dela.txt
su -m kalel -c 'lume caixa lista'; su -m kalel -c 'lume caixa mostrar teste-fechado'
su -m kalel -c 'cd /tmp; env HOME=/home/kalel lume-caixa teste-fechado -c "id; echo caixa=\$LUME_CAIXA; hostname; ls /home /usr/home; ls \$HOME; cat \$HOME/Documentos/nota.txt; touch \$HOME/Documentos/novo && echo ESCREVEU || echo so-leitura; ls \$HOME/Downloads 2>&1 | head -1; cat /etc/master.passwd 2>&1 | head -1; ls /home/outra 2>&1; ls /dev | tr \"\\n\" \" \"; echo; ls /var/run; ls -a /tmp; ifconfig -l; nc -z -w 3 10.0.2.2 8000 && echo REDE || echo sem-rede; echo oi > \$HOME/guardado.txt; exit 7"'; echo saiu=$?
ls -la /home/kalel/.local/share/lume/caixas/teste-fechado/; cat /home/kalel/.local/share/lume/caixas/teste-fechado/guardado.txt; ls /home/kalel/Documentos
su -m kalel -c 'env HOME=/home/kalel lume-caixa teste-fechado -c "i=0; while [ \$i -lt 30 ]; do sleep 20 & i=\$((i+1)); done 2>&1 | tail -1; jobs | wc -l"' 2>&1 | tail -3
su -m kalel -c 'env HOME=/home/kalel lume-caixa teste-fechado -c "sleep 15"' & sleep 8; jls name path; rctl | grep lume; mount | grep -c lume-caixa; wait; jls | wc -l; mount | grep -c lume-caixa
su -m kalel -c 'env HOME=/home/kalel lume-caixa teste-aberto -c "ls \$HOME; cat \$HOME/Downloads/b.txt; echo da-caixa > \$HOME/Documentos/da-caixa.txt; nc -z -w 5 10.0.2.2 8000 && echo REDE || echo sem-rede; ls /dev | grep -c dsp; command -v sh"'; ls -l /home/kalel/Documentos/da-caixa.txt
su -m kalel -c 'lume caixa apertar teste-aberto rede false'; su -m kalel -c 'lume caixa apertar teste-fechado rede true | grep internet'; su -m kalel -c 'env HOME=/home/kalel lume-caixa teste-aberto -c "nc -z -w 3 10.0.2.2 8000 && echo REDE || echo sem-rede"'; su -m kalel -c 'lume caixa apertar teste-aberto esquecer'
su -m kalel -c 'cd /home/kalel/.local/share/lume/caixas/teste-aberto && rmdir Documentos && ln -s /etc Documentos && ls -l Documentos'; su -m kalel -c 'env HOME=/home/kalel lume-caixa teste-aberto -c "ls \$HOME/Documentos; ls /etc | head -3"'; ls /etc | head -3; mount | grep -c " on /etc"; ls -l /home/kalel/.local/share/lume/caixas/teste-aberto/Documentos
su -m kalel -c 'echo "cliente 0 0 1" | nc -N -U /var/run/lume-caixa.sock'; echo direto=$?; su -m kalel -c 'lume-caixa ../../etc/passwd'; su -m kalel -c 'lume-caixa naoexiste'; lume-caixa teste-aberto
lume caixa ligar teste-aberto; cat /var/db/lume/caixas/applications/teste-aberto.desktop; su -m kalel -c 'lume caixa lista'; su - kalel -c 'echo $XDG_DATA_DIRS'
grep lume-caixa /var/log/messages | tail -8; jls | wc -l; mount | grep -c lume-caixa; ls /var/run/lume-caixa
