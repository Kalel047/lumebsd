# Arquitetura do LumeBSD

Este documento explica como o LumeBSD é montado: de onde vem cada parte,
como o build funciona, o que o kernel `LUME` tem, como o vídeo NVIDIA e
Intel é escolhido e como o pendrive, o instalador, a forja e o tema se
encaixam. O README fala do uso; aqui é o "como funciona por dentro".

## Visão geral

```
 FreeBSD releng/15.1  (commit fixado em build-lumebsd.sh)
        │
        │  patches/0001..00NN  (git apply, em ordem)
        ▼
 árvore do LumeBSD ──► buildworld + buildkernel LUME   (LLVM 19)
        │                     │
        │                     ▼
        │       installworld/distribution/installkernel -DNO_ROOT
        │                     │   (diretório "stage" + METALOG, sem root)
        │                     ▼
        │       ferramentas/montar pacotes   pacotes essenciais do FreeBSD
        │                     │   (pkg, drm, nvidia-kmod, firmwares,
        │                     │    microcódigo — hash BLAKE2b conferido)
        │                     ▼
        │       ferramentas/montar pendrive
        │                     │   makefs (UFS) + FAT EFI + mkimg (GPT)
        ▼                     ▼
 fonte/ (cópia legível)   LumeBSD-1.2-Farol-pendrive.img
```

O LumeBSD **não é um fork**: é o FreeBSD 15.1 com uma série de patches. Os
patches são a fonte de verdade; `fonte/` é a cópia legível dos arquivos que
eles criam, gerada por `ferramentas/montar fonte` e conferida no CI.

## Onde está cada coisa

| Caminho (árvore do FreeBSD) | O que é |
|---|---|
| `usr.bin/lume/` | `lume(1)`, em C: painel, emblema, dicas, e o despachante dos subcomandos `lume configurar/hardware/video/wifi/desktop/instalar/tema/atualizar/tempo/loja/compat/ajuda` |
| `usr.sbin/lume-configurar/` | os scripts `lume-*` (sh, inclusive `lume-atualizar`, `lume-tempo`, `lume-loja` e `lume-compat`), o tema Papel (`tema/`, com o menu "Versões anteriores" do Dolphin), o catálogo da loja (`loja/`), a Ajuda em HTML (`ajuda/`) e o `cron` da máquina do tempo |
| `usr.sbin/vigia/` | o gerenciador de serviços, em C (`vigiad` e o cliente `vigia`) |
| `usr.sbin/forja/` | a forja (sh), `forja.conf` e `forja(8)` |
| `libexec/rc/rc.d/lume_*`, `vigia` | serviços de boot: assistente, vídeo, notebook, emblema, checagem de saúde das atualizações (`lume_saude`), pacotes da base nova (`lume_pacotes`), vigia |
| `app/lume-atualizacoes/`, `app/lume-programas/` (fora da árvore do FreeBSD) | os apps Atualizações e Programas do LumeBSD (Qt 6), os ícones, os atalhos e as políticas do polkit |
| `app/lume-tinta/`, `app/lume-animacoes/` | os efeitos do KWin: o filtro e-ink (C++) e as animações de abrir e fechar (JavaScript); `ferramentas/montar efeitos` os compila e empacota |
| `app/lume-rede/` | o ícone de rede (C++/Qt): cabo e Wi-Fi pelo socket de controle do wpa_supplicant |
| `app/lume-janelas/` | as abas de janelas (o efeito `lume_abas`) e a decoração Papel (`org.lumebsd.papel`), para o KWin |
| `app/lume-atributos/`, `usr.bin/lume-atributo/` | os atributos dos arquivos: a janela e a procura (Qt) e o `lume atributo` (C) |
| `app/lume-paginas/` | o Páginas (C++/Qt): o editor de texto, com leitores e gravadores de `.odt` e `.docx` e o PDF; também na linha de comando |
| `app/lume-numeros/` | os Números (C++/Qt): a planilha, com o cálculo das fórmulas, os gráficos, leitores e gravadores de `.xlsx` e `.ods`, CSV e PDF; também na linha de comando |
| `app/lume-palco/` | o Palco (C++/Qt): as apresentações, com temas, leiautes, gráficos, tabelas, animações, vídeo, transições, o modo de apresentação e a tela do apresentador, leitores e gravadores de `.pptx` e `.odp`, e PDF; também na linha de comando |
| `app/comum/` | o que os apps dividem: `grafico.h` (os dados de um gráfico, o formato da área de transferência e o desenho), `grafico-arquivos.h` (o gráfico de verdade do Office, com a planilha embutida, e o do ODF, para gravar e ler), `replicante.h` (a mesa e a janela dos replicantes), `vinculo.h` (o gráfico vinculado à planilha) e `midia.h` (o anel, o protocolo e a biblioteca do servidor de mídia, sem Qt) |
| `app/lume-midia/` | o servidor de mídia (o MediaKit): a thread de tempo real e o grafo de nós sobre o OSS |
| `app/lume-som/` | a mesa de som: as faixas, o grafo (como o Cortex) e gravar |
| `app/lume-moldura/` | o compositor Wayland (C): o protocolo, a libinput, o desenho com a tinta e a viscosidade, as molduras e as abas pelo lume-motor, o horário dos quadros, a ociosidade, a tela de bloqueio, os painéis de outros programas, a captura de tela e o filtro dos protocolos sensíveis para a caixa |
| `app/lume-mesa/` | a mesa dos replicantes: um processo por replicante, que volta se cair |
| `app/lume-financas/` | as Finanças do LumeBSD (C++/Qt): juros, financiamento, projetos, inflação (SGS do Banco Central), regressão e o orçamento do mês; também na linha de comando |
| `app/lume-mercados/` | os Mercados do LumeBSD (C++/Qt, com o QtNetwork): o terminal de mercados; `main.cpp` e as partes ao lado (`base.h` a rede, o gráfico e a configuração, `ws.h` um cliente de WebSocket, `dados.h` as cotações e as contas, `relcvm.h` o Formulário de Referência, `sec.h` a SEC, `telas1.h` a `telas6.h` as funções), o mapa (Natural Earth) e as relações entre empresas (`lume-mercados-relacoes.tsv`) |
| `app/lume-motor/` | o motor de renderização: `liblume-motor`, os cabeçalhos e o `papel.glsl` comum ao filtro do KWin |
| `usr.sbin/lume-configurar/marca/` | a identidade: o farol (ícones, logotipo, splash) |
| `ferramentas/lume-montar/` | as ferramentas de construção, em Rust (`ferramentas/montar SUBCOMANDO`) |
| `stand/lua/gfx-lume*.lua` | marca e emblema do menu do loader |
| `sys/amd64/conf/LUME` | configuração do kernel |
| `sys/conf/newvers.sh` | identidade: `TYPE=LumeBSD`, `REVISION=2.2`, `BRANCH=FAROL`, e `FREEBSD_REVISION=15.1` |

Os arquivos do FreeBSD que os patches *alteram* (Makefiles, `newvers.sh`,
`os-release`, `motd.template`, `drawer.lua`, `pkg/Makefile`...) estão
listados em [`fonte/LEIAME.md`](../fonte/LEIAME.md).

## Build

`build-lumebsd.sh` faz tudo, em Linux (cross-build) ou FreeBSD:

1. **Fonte**: busca o commit fixado do `releng/15.1` (`FREEBSD_COMMIT`) e
   aplica `patches/*.patch`.
2. **world e kernel**: `buildworld` e `buildkernel KERNCONF=LUME`. No Linux,
   pelo `tools/build/make.py` do FreeBSD, com o LLVM 19 do sistema como
   compilador cruzado.
3. **stage**: `installworld distribution installkernel -DNO_ROOT` num
   diretório comum. Sem root, as permissões e donos ficam no `METALOG`.
4. **pacotes**: `ferramentas/montar pacotes` lê o catálogo do repositório
   trimestral do FreeBSD, resolve dependências, baixa e confere o hash
   (BLAKE2b) de cada pacote.
5. **imagem**: `ferramentas/montar pendrive` acrescenta ao stage a lista
   do sistema para o instalador (`/usr/share/lume/sistema.mtree`), os
   pacotes (para instalar) e os mesmos pacotes já extraídos (para testar
   ao vivo), e a configuração do modo ao vivo; depois gera o UFS
   (`makefs`), a partição EFI e a imagem GPT (`mkimg`), que dá boot por
   UEFI e BIOS.

### Detalhes que importam

- **LLVM 19, não 18.** O clang 18 acessa `__stack_chk_guard` pela GOT nos
  módulos do kernel (`R_X86_64_REX_GOTPCRELX`), e o linker de módulos do
  kernel não aceita essa relocação: `zfs.ko`, `geom_eli.ko` e outros 396
  módulos não carregariam. O LLVM 19 é o mesmo do FreeBSD 15.1.
- **Triplo do compilador.** O FreeBSD monta o alvo do compilador com a
  versão do `newvers.sh`; com `REVISION=1.1` ele virava
  `x86_64-unknown-freebsd1.1`. Por isso existe `FREEBSD_REVISION=15.1`, que
  é o que `share/mk/src.sys.env.mk` usa.
- **src.conf** (`conf/src.conf`): tira testes, lib32, LLDB, arquivos de
  depuração, jogos, OFED e sendmail; mantém clang, ZFS e DTrace.

## Kernel LUME

`sys/amd64/conf/LUME` é o `GENERIC` inteiro (todos os drivers e módulos,
ZFS, DTrace) com uma mudança: `nooptions RACCT_DEFAULT_TO_DISABLED`. A
contabilidade de recursos fica ligada desde o boot, para o vigia medir e
limitar memória, CPU e processos de cada serviço pelo RCTL. Os símbolos de
depuração são gerados (o CTF do DTrace precisa deles), mas não instalados.

## Vídeo: NVIDIA e Intel

Nada de vídeo é compilado no kernel; tudo vem de pacotes oficiais do
FreeBSD:

| Peça | De onde vem |
|---|---|
| Intel (i915/xe) | `drm-612-kmod` + `gpu-firmware-intel-kmod-*` |
| NVIDIA (Turing em diante) | `nvidia-kmod` no pendrive; `nvidia-driver` no sistema |
| NVIDIA mais antigas | `nvidia-driver-580` (Maxwell, Pascal, Volta), `-470` (Kepler), `-390` (Fermi) |
| Sem aceleração | `xf86-video-scfb` (framebuffer UEFI) |

`lume video detectar` lê `pciconf -lv`: fornecedor `0x10de` é NVIDIA,
`0x8086` é Intel, e a geração da NVIDIA sai do prefixo do chip (`TU`, `GA`,
`AD`... → atual; `GP`/`GM`/`GV` → 580; `GK` → 470; `GF` → 390). A escolha:

- NVIDIA sem Intel, ou num desktop (sem bateria) → NVIDIA;
- Intel, inclusive notebook híbrido (a tela interna liga na Intel) → Intel;
- o resto → scfb.

O `rc.d/lume_video` roda antes do SDDM a cada boot: grava
`/var/db/lume/video-tentando`, carrega o driver e apaga a marca. Se o
computador travar, a marca sobra; no boot seguinte o modo cai para scfb e
o estado fica "travou". O X recebe um `10-lume-video.conf` com o driver
escolhido. No pendrive, `lume video testar` faz o mesmo na hora.

`lume desktop` instala o pacote do driver certo para a placa detectada.

## Pendrive e instalador

O pendrive é um sistema completo em UFS (rótulo `gpt/lumeroot`), que sobe
como root sem senha e não monta nada do disco do computador.

`lume instalar` (`lume-instalar.sh`):

1. confere que `zfs.ko` e `geom_eli.ko` carregam, **antes** de mexer no disco;
2. GPT: EFI (260 MB, FAT32), freebsd-boot (512 KB, o `gptzfsboot` para
   BIOS, com o `pmbr` no setor 0), swap (8 GB, criptografada com chave
   descartável a cada boot) e o resto para o ZFS: o "GPT (BIOS+UEFI)" do
   instalador do FreeBSD, para o disco ligar nos dois tipos de firmware;
3. GELI AES-256-XTS na partição do ZFS, com `-b` (o loader pede a senha e
   repassa a chave ao kernel — uma pergunta só);
4. pool `zroot` com o esquema de ambientes de boot (`zroot/ROOT/default`,
   `home`, `tmp`, `usr/ports`, `var/*`...);
5. copia o sistema pela lista `sistema.mtree` (os arquivos do build, sem o
   que é só do modo ao vivo);
6. loader no caminho padrão `EFI/BOOT/BOOTX64.EFI` e, se o boot foi em
   UEFI, uma entrada "LumeBSD" no `efibootmgr`;
7. `loader.conf`, `rc.conf`, `sysctl.conf` e `/etc/make.conf` do sistema
   instalado; pacotes do pendrive; com internet, o desktop.

**O console é a tela.** Numa máquina virtual com porta serial (o
virt-manager cria uma), o firmware UEFI põe a serial na frente no `ConOut`,
e o `loader.efi` passa isso ao kernel (`boot_serial`): o rc e o assistente
iam para a serial. O `loader.conf` do sistema instalado e o do pendrive
levam `boot_serial="NO"`. Em BIOS, o loader faz da serial o console
principal sempre que `comconsole` está na lista; o pendrive tem um
`/boot/lua/local.lua` que, só em BIOS, deixa `console="vidconsole"` (a
serial continua de segunda, por `boot_multicons`). E o assistente do
primeiro boot vai para o `ttyv0` se mesmo assim cair na serial. Numa máquina
virtual em BIOS, o `vt` escolheria o modo texto do VGA (`vt_vga.c`, quando
`vm_guest` está definido), cuja fonte não tem ã nem õ; `hw.vga.textmode="0"`
nos dois `loader.conf` deixa o modo gráfico. Testado por
`tests/teste-virt-manager.py` (SeaBIOS e UEFI, disco SATA, porta serial).

Variáveis para instalação sem perguntas (usadas nos testes):
`LUME_DISCO`, `LUME_CONFIRMA=APAGAR`, `LUME_SENHA_DISCO`, `LUME_DESKTOP`,
`LUME_SWAP`, `LUME_CONSOLE_SERIAL`, `LUME_REPO_URL`.

### Primeiro boot

`rc.d/lume_configurar` roda o assistente antes do login enquanto não
existir `/var/db/lume/configurado`. Com o desktop instalado ele espera o
tempo que for (sem usuário não há como entrar pela tela de login); sem
desktop, pula em 120 s. Além de senha, usuário, máquina, fuso e idioma, ele
leva o teclado para o console, para o Xorg (`00-lume-teclado.conf`), para a
tela de login (`sddm_xkb_layout`) e para o KDE (`kxkbrc`).

## Atualizações (`lume atualizar`)

### O pacote

`ferramentas/montar atualizacao` gera, a partir do mesmo stage do
pendrive, o `LumeBSD-<versão>-sistema.tar.zst`: o sistema base inteiro,
lido do `METALOG` original (donos, permissões e flags `schg` vão no tar), mais
`/usr/share/lume/versao` e `/usr/share/lume/sistema.mtree`. Ao lado vai o
índice `atualizacao.txt` (`versao=`, `base=`, `abi=`, `osversion=`,
`arquivo=`, `sha256=`, `tamanho=`, `notas=` e, quando preciso,
`minimo=`/`intermediario=`). A base sai do `__FreeBSD_version` do próprio
stage (`1501000` → `15.1`, `FreeBSD:15:amd64`); as notas são
`docs/novidades.md`, que o app mostra.
O CI publica os dois na Release; o padrão do sistema é
`releases/latest/download/atualizacao.txt` (`lume_atualizar_url` no
`rc.conf` muda isso). O índice é lido como dados (`chave=valor`), nunca
executado, e cada campo é validado.

### Aplicar

1. segue o índice (se a versão instalada é mais velha que `minimo=`, vai
   para o índice `intermediario=` antes, até 5 saltos), baixa o pacote
   (com `fetch -r`, continua de onde parou) e confere o SHA256; a versão
   tem que ser mais nova e a base não pode ser mais velha;
2. garante `canmount=noauto` em todos os ambientes de `ROOT/` (o
   instalador da 1.1.0 criava o `default` com `on`, e o `zfs mount -a` do
   boot montava o ambiente antigo por cima do novo);
3. `bectl create` a partir do ambiente em uso e `bectl mount`;
4. extrai o pacote no ambiente novo, menos:
   - **configurações**: arquivos com a tag `config` no METALOG, fora
     `etc/rc.d`, `etc/periodic` e `etc/defaults` (que têm a tag mas são
     do sistema). Se já existem, ficam; a versão nova vai para
     `<arquivo>.lume-novo` quando é diferente;
   - **bancos derivados**: `pwd.db`, `spwd.db`, `passwd`, `login.conf.db`,
     `services.db` nunca vêm do pacote (são gerados das configurações que
     ficaram; trocá-los desencontraria usuários e senhas);
5. apaga o que estava na lista antiga e saiu da nova; tira o
   `vfs.root.mountfrom` fixo do `loader.conf`; `kldxref`;
6. grava `/var/db/lume/atualizacao-pendente` **dentro** do ambiente novo e
   o ativa com `bectl activate -t` (só o próximo boot).

Se qualquer passo falha, o ambiente novo é destruído e nada mudou.

### Correção, versão nova, versão principal

O número do LumeBSD diz o tipo (correção `x.y.Z`, versão nova `x.Y.0`,
versão principal `X.0.0`), que o app mostra; o trabalho quem decide é a
base FreeBSD (`uname -U` no sistema em uso contra `base=` do índice):

| Base | O que acontece |
|---|---|
| a mesma | só o sistema troca |
| outra da mesma série (15.1 → 15.2) | `drivers`: os pacotes donos de `/boot/modules/*.ko` (drm, nvidia, firmwares), feitos para um kernel exato |
| outra série (15 → 16) | `programas`: todos os pacotes; os travados pelo forja são destravados e listados em `/var/db/lume/recompilar` |

Os pacotes são **baixados antes**, ainda no sistema em uso e com o `pkg`
dele (nada da base nova roda no kernel velho): `pkg -o ABI=<nova> -o
OSVERSION=<nova> -o PKG_DBDIR=<novo>/var/db/pkg -o
PKG_CACHEDIR=<novo>/var/cache/pkg -o REPOS_DIR=<novo>/etc/pkg/,...` faz o
`update` (o catálogo da base nova fica no ambiente novo) e o `install -F`
ou `upgrade -F -f` (só baixa). A marca `/var/db/lume/pacotes-pendentes`
vai no ambiente novo. No primeiro boot dele, já com o kernel novo e antes
do vídeo e da tela de login, `rc.d/lume_pacotes` instala do cache, sem
internet (`pkg-static install|upgrade -U -f`). Se falhar, fica
`pacotes-falharam`, o `lume_saude` não confirma e o boot seguinte volta.

### O app

`app/lume-atualizacoes/main.cpp`, Qt 6 Widgets **sem moc** (só sinais do
Qt ligados a lambdas), para compilar fora do FreeBSD: o
`ferramentas/montar app` usa o clang 19 com `--target
x86_64-unknown-freebsd15.1`, a libc/libc++ do stage e os cabeçalhos e
bibliotecas do pacote `qt6-base` (baixado só para isso; no sistema o Qt
vem com o desktop). O binário vai para `/usr/bin/lume-atualizacoes`, com
`rpath` para `/usr/local/lib/qt6`, e entra no `METALOG.build`, logo no
pendrive e no pacote de atualização.

Todo o trabalho é do `lume-atualizar --maquina`, que troca as mensagens
por linhas `@chave a=b c=d` (`@estado`, `@nova`, `@em_dia`, `@passo n
total texto`, `@progresso pct` durante o download, `@pronto`, `@falhou`,
`@erro`). O que precisa de root vai pelo `pkexec` com a ação polkit
`org.lumebsd.atualizar` (`auth_admin_keep`; no FreeBSD, administrador é o
grupo `wheel`). Reiniciar é pelo `pkexec lume-atualizar reiniciar`, depois
de uma confirmação (o `org.kde.Shutdown` da sessão não reinicia no
FreeBSD).

`lume-atualizacoes --bandeja` entra com a sessão (autostart): procura 90 s
depois e a cada 6 h e só põe um ícone na bandeja, com um aviso, quando há
versão nova ou quando a última atualização falhou. "Falhou" sai do
`/var/log/lume-atualizar.log` (em `zroot/var/log`, o mesmo para todos os
ambientes): o último `pronto: <ambiente>` sem `confirmado` nem
`descartado` depois, num ambiente que existe e não é o atual; o motivo é
a linha `não confirmado` do `lume_saude`.

O menu, o autostart e a política do polkit ficam em `/usr/share/lume/app`
e vão para `/usr/local` pelo `lume tema integrar`, que o `lume tema
papel`, o `lume_saude` (depois de confirmar uma atualização) e o `lume
tempo automatico` chamam.

### Confirmar ou voltar

O loader usa o `bootonce` do pool uma vez e o apaga. No boot do ambiente
novo, `rc.d/lume_saude` vê a marca e, solto do rc por `daemon(8)`, confere:
raiz vinda do ambiente certo, `/var/db` gravável, `sh`, `init`, `login`,
`sshd` e `lume` presentes, vigia respondendo pelo socket e, com desktop, o
SDDM de pé (espera até 2 min). Passou: `bectl activate` (permanente) e a
marca some. Não passou: avisa no console, no syslog e em
`/var/log/lume-atualizar.log`, e não confirma.

Em todos os casos de falha — checagem reprovada, pânico, travamento, falta
de energia no meio do boot — o padrão do pool ainda é o ambiente anterior,
e o próximo boot volta para ele sozinho. `lume atualizar voltar` faz o
mesmo depois de uma atualização já confirmada.

Testado no QEMU, num sistema instalado pela 1.1.0 (veja o README para os
testes da 1.2): atualização 1.1.0 →
1.1.1 confirmada no boot; uma 1.1.2 com o `vigiad` quebrado (checagem
reprovada, motivo registrado, reboot de volta à 1.1.1); uma 1.1.2 com o
`init` quebrado (pânico, reboot automático, volta à 1.1.1); e um boot
interrompido no meio (volta ao anterior).

## Máquina do tempo (`lume tempo`)

`usr.sbin/lume-configurar/lume-tempo.sh`, um script `sh` sobre o ZFS e o
`bectl`. Sem daemon: o `cron` roda `lume-tempo automatico` a cada 15
minutos (`/etc/cron.d/lume-tempo`, um arquivo novo, que o `lume atualizar`
instala mesmo em quem tem a 1.1.x).

### O que entra

Os sistemas de arquivos com a propriedade de usuário `lume:tempo=on`. O
instalador a liga em `zroot/home` e em `zroot/ROOT` (herdada por todos os
ambientes de boot; dos ambientes, só o que está em uso entra). Num sistema
sem a propriedade em lugar nenhum — atualizado da 1.1 — o padrão vale
igual e a primeira execução grava a propriedade. `usr/src`, `usr/ports`,
`tmp`, `var/log`, `var/tmp` e `var/crash` ficam de fora.

### As fotos

- Nome `lume-AAAA-MM-DD_HH.MM.SS`, uma foto **atômica** de todos os
  sistemas de arquivos que mudaram (`zfs snapshot a@n b@n` num só
  comando), com as propriedades `lume:tipo` (`auto`, `manual`, `antes`) e
  `lume:descricao`.
- Automática: só se já passou uma hora da última automática **e** o
  `written` do sistema de arquivos (o que mudou desde a foto anterior) não
  é zero. A conferência a cada 15 minutos faz um notebook que estava
  desligado na hora cheia não perder a vez.
- `antes`: o `forja` (instalar, remover, atualizar), o `lume atualizar` e o
  `recuperar --substituir` (como root) tiram uma antes de mexer.

### Limpeza

Por sistema de arquivos, das mais velhas para as mais novas: automáticas
das últimas 24 h ficam todas; até 30 dias, a primeira de cada dia; até 26
semanas, a primeira de cada semana (semana começando na segunda, no fuso
local). `antes` ficam 30 dias; manuais, até alguém apagar. Tudo
configurável no `rc.conf` (`lume_tempo_horas`, `_dias`, `_semanas`,
`_antes_dias`). Com o pool acima de `lume_tempo_limite` (85%), as
automáticas mais velhas saem até baixar. O espaço mostrado é o que
`zfs destroy -nvp ds@a,b,c` diz que voltaria apagando todas as fotos.

### De volta

- **Versões de um arquivo**: o caminho vira (sistema de arquivos,
  montagem, caminho relativo) pela montagem mais longa que o contém; cada
  foto é lida em `<montagem>/.zfs/snapshot/<foto>/<relativo>`, das mais
  novas para as mais velhas, e só entram as versões diferentes da
  seguinte (`cmp`; pastas por data e tamanho). Funciona sem root: o
  usuário só lê nas fotos o que já podia ler.
- **Recuperar** copia (`cp -Rp`) para o lugar se o arquivo sumiu, ou ao
  lado, `nome (de 03-11 14.00).ext`, se ele existe. `--substituir` guarda o
  atual antes (numa foto, como root; ao lado, como usuário).
- **Mudou**: `zfs diff -FH` da foto ao estado atual, sem o que todo boot
  recria (`/var/run`, entropia) e com os nomes `\0NNN` decodificados.
- **Voltar o sistema**: acha a foto do sistema mais nova até o momento
  pedido, em qualquer ambiente de boot (depois de uma atualização, as
  fotos de antes dela estão no ambiente anterior), e faz
  `bectl create -e <ambiente>@<foto> volta-<data>`, com `canmount=noauto`
  e sem raiz fixa no `loader.conf`, como o `lume atualizar`. Ativa de vez
  (`bectl activate`); `/home` não muda. O ambiente de antes continua lá.

### No KDE

`/usr/local/share/kio/servicemenus/lume-tempo.desktop` põe "Versões
anteriores" no botão direito do Dolphin (arquivos e pastas). Ele chama
`lume-tempo gui ARQUIVO`, que monta as janelas com o `kdialog` (no tema
do Plasma, portanto no Papel): a lista das versões, depois abrir (só
leitura, `xdg-open` direto da foto), recuperar ao lado ou substituir; no
fim abre o Dolphin com o arquivo recuperado selecionado. O `lume tema`
instala o menu, e o `automatico` também, para quem atualizou com o KDE já
instalado. O painel do `lume` lê `/var/db/lume/tempo-estado` (gravado pelo
script) e mostra a idade da última foto, em vermelho com mais de 2 dias.

## Programas (`lume loja`)

O público do LumeBSD (estudantes e professores de exatas e de sociais
aplicadas, e quem só quer um computador que funcione) chega procurando o
programa que já conhece. Por isso a loja é um **catálogo curado**, não a
lista crua de 30 mil pacotes: `usr.sbin/lume-configurar/loja/catalogo`,
uma linha por programa:

```
id|categoria|nome|pacotes|kits|parecido com|descrição|ícone|abrir
octave|ciencia|GNU Octave|octave octave-forge-signal ...|exatas|MATLAB, Simulink|...|octave|
office365|web|Microsoft 365|web:https://www.office.com/|geral|Word, Excel, PowerPoint|...|x-office-document|
```

- **pacotes**: os oficiais do FreeBSD. `+linux` liga antes a camada Linux;
  `web:URL` é um app da web (um `.desktop` que abre o site no Chromium ou
  no Chrome com `--app=`, em janela própria, ou no Firefox).
- **parecido com**: a busca acha por eles; é o que faz "matlab" achar o
  Octave.
- **kits**: `@kit id|Nome|descrição|kits incluídos`. Exatas e Sociais
  aplicadas incluem o Uso geral. O instalador pergunta o kit e roda
  `lume-loja kit` no chroot depois do desktop.
- **abrir**: um atalho de menu que o LumeBSD põe junto (`loja/atalhos`),
  para pacotes que não trazem um (o JupyterLab).

O CI (`ferramentas/montar catalogo`, toda semana) confere que cada
pacote existe no quarterly do FreeBSD 15 e mostra quanto cada kit baixa,
descontando o que já vem com o desktop.

`lume-loja` faz o trabalho; o app `app/lume-programas` (Qt 6, mesmo
esquema do app de atualizações) lê o catálogo direto e chama `lume-loja
--maquina` para `estado` (`@instalado id`), `tamanho` (o que ocupa a
mais, pelo `pkg rquery` sem root, com as dependências que faltam),
`instalar`, `remover` e `kit` (`@passo`, `@pacote`, `@progresso`,
`@pronto`, `@erro`). O progresso vem das linhas `[i/n] Fetching` e
`[i/n] Installing` do `pkg`: baixar é a primeira metade da barra,
instalar a segunda. Root pelo `pkexec` com a ação `org.lumebsd.programas`;
apps da web não pedem senha (vão para o menu do usuário).

Antes de instalar ou remover, `lume-tempo antes` tira uma foto do sistema.
**Remover** não usa `pkg delete` (que levaria junto o que depende do
pacote): marca os pacotes do programa como automáticos (`pkg set -A 1`) e
roda `pkg autoremove`, que só tira o que nada mais usa; os do desktop e os
de outros programas instalados do catálogo nem são marcados.

### Compatibilidade (`lume compat`)

- **Windows**: o Wine (programa `windows` do catálogo). O
  `loja/lume-windows.desktop` é o app padrão dos tipos `.exe`/`.msi`/`.bat`
  (no `mimeapps.list` do sistema) e chama `lume-compat abrir`: sem o Wine,
  pergunta (kdialog) e abre `lume-programas --instalar windows`, que
  instala com a senha e o progresso e fecha; depois `wine start /unix`.
- **Linux**: `lume compat linux ligar` liga `linux_enable` e roda
  `service linux start` (o módulo e as montagens de `/compat/linux`).

### Ajuda (`lume ajuda`)

Páginas HTML em `/usr/share/lume/ajuda`, com o visual do tema Papel (e modo
escuro), abertas no navegador pelo `lume-ajuda` (com atalhos: `lume ajuda
windows`, `lume ajuda wifi`...). O CI confere os links entre elas.

## A tela de papel (efeitos do KWin)

O LumeBSD desenha as janelas em tons de papel e tinta. A ideia vem dos
leitores de e-ink e de um *shader* de leitura que circula no r/unixporn:
numa tela LCD, conteúdo claro e sem cores fortes se lê melhor sob luz forte,
porque o reflexo some contra o fundo claro, sem precisar aumentar o brilho.

**`lume_tinta`** (`app/lume-tinta/tinta.cpp`) é um efeito do KWin em C++, um
`OffscreenEffect` como o "Inverter" do próprio KWin: cada janela é
desenhada numa textura e passa por um *fragment shader* que tira a
luminância (Rec. 709, na escala de gama 2.2 que a gestão de cor do KWin
entrega), aplica uma curva de contraste (pretos de tinta, brancos de papel)
e mistura entre a cor da tinta (`#1c1b19`) e a do papel (`#f0ece2`), na
intensidade escolhida.

- **Exceções**: janelas cuja classe contém o nome de um visualizador de
  fotos, player de vídeo, editor de imagem ou vídeo, ou jogo (`gwenview`,
  `vlc`, `mpv`, `gimp`, `krita`, `kdenlive`, `steam`...), e qualquer janela
  em **tela cheia** (o sinal `windowFullScreenChanged` tira e devolve), não
  passam pelo filtro. Mais classes em `kwinrc`, `[Effect-lume_tinta]
  Excecoes=`.
- **Atalhos** (KGlobalAccel): Ctrl+Meta+T inverte o filtro na tela;
  Ctrl+Meta+Y, só na janela ativa.
- **Sem moc**: a classe do efeito e a fábrica não declaram sinais nem slots
  (as conexões são lambdas). Os metadados do plugin, que o
  `Q_PLUGIN_METADATA` geraria, saem do `montar-efeitos.py`: o
  `metadata.json` convertido em CBOR no formato do moc do Qt 6 (mapa com
  IID, nome da classe e metadados), exportado com `QT_MOC_EXPORT_PLUGIN_V2`.
  Assim o efeito compila com o clang de fora do FreeBSD, como os apps.
- **Duas versões**: contra o KWin do X11 (`kwin-x11`, a sessão padrão) e o
  do Wayland. O KWin só carrega um plugin da mesma versão (está no IID);
  o `lume tema integrar` instala o plugin em
  `/usr/local/lib/qt6/plugins/kwin*/effects/plugins` só se a versão do
  pacote `plasma6-kwin*` bate com a que o build usou.

**`lume_refresh`** e **`lume_esmaecer`** (`app/lume-animacoes/`) são efeitos
em JavaScript, da categoria exclusiva `toplevel-open-close-animation`. O
refresh anima o brilho de 0 a 1 com curva exponencial (a janela fica
escura, na cor da tinta pelo filtro, e o conteúdo surge no fim, como a
troca de página de um e-ink); o esmaecer anima opacidade e saturação. Nada
desliza nem cresce.

O tema Papel liga o compositor OpenGL no `kwinrc` do sistema, que antes
ficava desligado; `lume tema tinta` e `lume tema animacao` mudam o
`kwinrc` do usuário e pedem `reconfigure` ao KWin.

## A loja por dentro (aparência)

O app Programas do LumeBSD usa o estilo Fusion do Qt, uma paleta de papel e
tinta e uma folha de estilo própria: serifa (IBM Plex Serif) nos títulos,
mono (IBM Plex Mono) no índice e nos rótulos, fios de 1 px no lugar de
sombras, botões retos de tinta cheia (a ação principal) ou contorno. Os
ícones são convertidos para tons de cinza. Assim a loja tem a mesma cara
com qualquer tema do KDE.

## Windows de 32 bits

O FreeBSD 15 não publica mais pacotes i386. O Wine do FreeBSD roda
programas de 32 bits com uma cópia i386 do Wine na pasta do usuário
(`~/.i386-wine-pkg`), instalada pelo `pkg32.sh` do próprio pacote, sobre as
bibliotecas de 32 bits do sistema base. Por isso:

- o build deixou de ter `WITHOUT_LIB32` (o sistema tem `/usr/lib32`);
- `lume-compat` lê o cabeçalho PE do `.exe`; um de 32 bits, sem a parte de
  32 bits, pergunta e roda `pkg32.sh --old install -r FreeBSD-ports wine
  mesa-dri` como o usuário (pacotes do FreeBSD 14, que rodam no 15), com
  uma barra do kdialog; depois abre pelo script `wine` do pacote, que junta
  o Wine de 32 e o de 64 bits. Quando o Wine do sistema muda de versão, o
  `pkg32.sh --old upgrade` acompanha;
- os de 64 bits continuam pelo `wine64.bin` com `WINELOADER` (os scripts
  `wine` e `wine64` exigem a parte de 32 bits).

## Programas do Mac

O `loja/lume-mac.desktop` é o app padrão de `.dmg`: `lume-compat abrir` tira
o nome do programa do arquivo (sem versão, arquitetura e "installer"),
explica e abre `lume-programas --procurar NOME`. O catálogo tem os
programas da Apple no campo "parecido com".

Desde a 1.5, o `/usr/libexec/lume-macho` (em `mac/`) carrega executáveis
Mach-O e traduz as chamadas BSD do XNU para as do FreeBSD pelo `ptrace`;
`lume-compat abrir` reconhece um executável do Mac pelos primeiros bytes e
o abre num terminal, e `lume compat mac testar` roda o programa de teste
(`/usr/share/lume/mac/ola-mac`). O estudo e o caminho (a ABI no kernel,
como o Linuxulator, e o dyld do Darling) estão em [MACOS.md](MACOS.md).

## O motor de renderização

O `lume-motor` (`app/lume-motor`; a biblioteca `/usr/lib/liblume-motor.so.1`,
os cabeçalhos em `/usr/include/lume` e a demonstração `/usr/bin/lume-motor`)
é o protótipo do motor da especificação: DRM/KMS com page flip, curvas resolvidas por pixel
na GPU (OpenGL ES 3.1), papel num compute shader e a viscosidade da tinta.
A arquitetura, o que foi medido e o caminho até ele desenhar o desktop
estão em [MOTOR.md](MOTOR.md). O filtro do KWin (`lume_tinta`) usa o mesmo
papel (as mesmas contas, de `papel.glsl`, e as mesmas cores, de `papel.h`) e
a mesma viscosidade no desktop de hoje: as fibras no shader de cada
janela, e a viscosidade num passo da tela inteira (`paintScreen`), com dois
históricos e as janelas sem filtro entrando na hora (recorte por
`glScissor`).

No X11, cada `reconfigure` do KWin recomeça o compositor e recria o efeito.
O `OffscreenEffect` copia cada janela para uma textura no primeiro quadro,
às vezes antes de a imagem da janela chegar, e só copia de novo quando a
janela muda: a área de trabalho e as janelas paradas ficavam pretas depois
de trocar o tema. O `lume_tinta` refaz as texturas de todas as janelas
algumas vezes nos primeiros segundos de vida (0,4 s, 1,5 s, 4 s e 8 s).

## Abas de janelas

Como no BeOS (onde as abas são do app_server, o servidor de janelas), aqui
elas são do KWin, em duas peças que se falam por uma interface comum
(`Lume::ControleAbas`, publicada numa propriedade do `qApp`):

- o efeito `lume_abas` guarda as pilhas: empilhar, separar, a próxima e a
  anterior (atalhos do kglobalaccel). Só a janela da aba ativa fica
  visível; as outras ficam minimizadas, e a que aparece toma a geometria
  (e a maximização) da anterior. Uma janela fechada sai da pilha.
- a decoração `org.lumebsd.papel` (KDecoration3) desenha a barra de
  título, com uma aba por janela da pilha; clicar numa aba pede ao efeito
  a troca. No X11 o KWin entrega os cliques da barra à decoração, por isso
  as abas são dela e não do efeito.

As duas compilam sem moc pelo `ferramentas/montar efeitos`, para o KWin do
X11 e o do Wayland.

No X11, todo `reconfigure` do KWin (trocar o tema, mudar uma opção) recomeça
o compositor, e com ele destrói e recria todos os efeitos. O `lume_abas` que
sai guarda os grupos na propriedade `lume.abas.estado` do `qApp` (o
`internalId` de cada janela e a que aparece); o que entra os retoma. Se
nenhum retomar em 3 segundos (o efeito foi desligado), as janelas escondidas
voltam à tela. O KWin não descarrega a biblioteca de um efeito, então o
temporizador pode chamar o código dela.

## Atributos dos arquivos

Os atributos são os atributos estendidos do sistema de arquivos (`extattr`,
espaço `user`), no ZFS e no UFS2: vão com o arquivo no `cp -p`, no `mv`,
nos snapshots e no `zfs send`. Os nomes conhecidos são os do KDE
(KFileMetaData), para o Dolphin mostrar os mesmos valores: `xdg.tags`
(as etiquetas, separadas por vírgula), `xdg.comment`, `baloo.rating` (de 0
a 10; o `lume atributo` mostra em estrelas) e `xdg.origin.url`. Os outros
ficam como `lume.<nome>`. O painel de informações do Dolphin (F11) lê e
edita as etiquetas, a nota e o comentário direto do arquivo. Na lista, o
Dolphin só lê os atributos de cada arquivo (as colunas Etiquetas, Nota e
Comentário, pelo `KFileMetaData::UserMetaData`, sem índice) quando a
indexação do Baloo está "ligada" (`Baloo::IndexerConfig::fileIndexingEnabled`).
O `/usr/local/etc/xdg/baloofilerc` do LumeBSD deixa ligada, mas sem pasta
nenhuma para indexar (`folders=`, vazio): o indexador não tem o que fazer (no
FreeBSD ele entra em loop no extrator), e quem quiser o índice inclui as
pastas nas Configurações do Sistema › Pesquisa.

- `lume atributo` (`usr.bin/lume-atributo`, C) lê, grava e procura. A
  procura percorre a pasta com o `fts`, sem entrar nas ocultas, e lê os
  atributos de cada arquivo, sem índice.
- Ao vivo (`procurar -v`, como as consultas do BeOS), ela continua de olho:
  uma vigia do inotify por pasta (o inotify do kernel do FreeBSD 15, não o
  kqueue, que pediria um descritor aberto por arquivo). Gravar ou apagar um
  atributo gera `IN_ATTRIB` para a pasta (`vop_setextattr_post`); criar,
  apagar e mover geram os outros. Cada aviso reavalia só aquele arquivo (ou
  percorre a pasta nova) e escreve `+`, `~` ou `-` com o caminho; `*`
  quando o kernel perdeu avisos (`IN_Q_OVERFLOW`), e aí tudo recomeça.
- `lume-atributos` (Qt) é a janela de atributos (o botão direito do
  Dolphin, por um service menu) e a procura, que roda o `lume atributo
  procurar -v` e atualiza a lista a cada linha. Uma consulta salva é um arquivo
  `.consulta` (tipo `application/x-lume-consulta`, com `pasta=` e
  `condicoes=`), que abre o `lume-atributos` com dois cliques.

## O Páginas (editor de texto)

`app/lume-paginas/main.cpp`, um arquivo só, Qt 6 sem moc, como os outros
apps. As peças:

- **A folha.** O documento é um `QTextDocument` com o tamanho da página em
  pixels de 96 por polegada e as margens na moldura raiz: com a altura da
  página, o próprio Qt pagina (as margens valem em cada página, e
  `PageBreak_AlwaysBefore` é a quebra de página). Na tela, um `QTextEdit`
  com a largura da folha e a altura de todas as páginas, sem rolagem
  própria (quem rola é a mesa em volta); por baixo do texto ele desenha as
  folhas, uma faixa da mesa no meio das margens entre uma e outra, e os
  números. O QTextEdit põe a altura da página em -1 quando a largura muda:
  o `resizeEvent` devolve. O PDF desenha cada página com o mesmo
  documento (`QPdfWriter` a 96 ppp), então sai igual à tela.
- **Os estilos.** O nome do estilo fica numa propriedade do bloco
  (`UserProperty + 1`); os tamanhos são proporção da fonte do corpo. O
  esquema "abnt" muda os estilos para a NBR 14724. No `.odt` e no `.docx`
  os estilos vão com os nomes de lá (Heading 1, Title, Quote...), e na
  leitura voltam pelo nome (do LibreOffice, do Word, ou em português).
- **Os formatos.** `.odt` e `.docx` são zips: o `ZipLeitor` e o
  `ZipEscritor` usam o zlib da base. O XML é lido numa árvore pequena
  (`No`) com os prefixos de costume, qualquer que seja o do arquivo. Os
  gravadores escrevem o XML à mão; o ODF com as listas aninhadas como o
  padrão pede, o OOXML com a numeração (`numbering.xml`), o rodapé com o
  campo PAGE e as imagens em `word/media`. Na leitura do Word: as fontes
  do tema, o espaçamento contextual, a numeração "sem número" dos títulos
  do LibreOffice e as imagens ligadas fora do pacote.
- **Os testes.** `lume-paginas --resumo` imprime a estrutura;
  `tests/paginas.sh` grava cada modelo em `.odt` e `.docx`, converte de um
  para o outro e compara, e roda o `--autoteste`, que digita com eventos
  de teclado de verdade (estilos, listas com Tab, quebra de página, Tab
  na tabela). No CI ele compila para o Linux e roda os testes; a
  interoperabilidade com o LibreOffice foi conferida à mão (o LibreOffice
  abre o `.docx` e devolve o `.odt` com a mesma estrutura, e o contrário).

## Os Números (planilha)

`app/lume-numeros/`, Qt 6 sem moc. Um `main.cpp` (a janela) e as partes em
cabeçalhos, que os testes também usam:

- **`formulas.h`: as fórmulas.** Um analisador descendente (comparação, `&`,
  soma, produto, potência, sinal e `%`) para uma árvore (`Expr`) com as
  referências guardadas como linha e coluna, absolutas ou não, e o nome da
  folha. Três dialetos de escrita e de leitura: o do Excel em português
  (`=SOMA(A1;B2)`, vírgula decimal, o que a pessoa vê e digita), o do
  arquivo `.xlsx` (`SUM(A1,B2)`, com o prefixo `_xlfn.` nas funções novas) e
  o do ODF (`of:=SUM([.A1];[.B2])`). O catálogo traduz os cem nomes nos dois
  sentidos (e aceita sem acento). Copiar, preencher, inserir ou apagar
  linhas e renomear uma folha são transformações da árvore (`deslocada`,
  `comLinhas`, `comFolhaRenomeada`), que viram `#REF!` quando a célula some.
  O cálculo é preguiçoso e com memória: cada célula é calculada quando
  alguém precisa dela, e uma que volta a si mesma dá `#CICLO!`. Os erros
  ficam com o nome do Excel (`#VALUE!`) e aparecem em português (`#VALOR!`).
  As datas são o número de série do Excel (dias desde 30/12/1899).
- **`planilha.h`: o modelo.** A pasta (`Pasta`) com as folhas; cada folha
  guarda só as células que existem, num `QHash` de `linha << 20 | coluna`,
  as larguras e alturas que fogem do padrão, os painéis congelados e os
  gráficos. Um gráfico é um intervalo (a 1ª linha com os nomes das séries,
  a 1ª coluna com as categorias, quando é texto, anos ou períodos) e,
  opcionalmente, a lista das colunas que são séries. O que se digita passa
  por `interpretar`, que reconhece número, moeda, porcentagem, data e
  fórmula como o Excel em português.
- **`desenho.h`: o papel.** As células e os gráficos desenhados com
  `QPainter`; é o mesmo desenho nas miniaturas da galeria, no PDF e nos
  gráficos da janela.
- **`arquivos.h`: os formatos.** Os zips pelo zlib da base (como no Páginas)
  e o XML numa árvore pequena (`No`). O `.xlsx` vai com os estilos
  (fontes, preenchimentos, bordas e os códigos de número; a moeda como
  `[$R$-416]`, que o Excel e o LibreOffice reconhecem), as fórmulas com o
  valor calculado, os textos compartilhados, as larguras, os painéis e os
  gráficos em DrawingML (`xl/charts`). O `.ods`, com os estilos automáticos
  de número e de célula e os gráficos como objetos (`Object N/content.xml`)
  ligados à folha. Na leitura, os gráficos do LibreOffice vêm presos a uma
  célula, e a largura padrão das colunas (a do Excel é menor, 64 px)
  vale para a folha toda.
- **A janela.** Um `QTableView` sobre um modelo que lê a pasta; o delegado
  (`Pincel`) desenha cada célula inteira (fundo, grade, bordas e o texto,
  que transborda para as vizinhas vazias, e `###` num número que não
  cabe). Os gráficos são widgets por cima da área da tabela, que andam
  com a rolagem. Os painéis congelados são três vistas por cima (o mesmo
  modelo, a mesma seleção). Desfazer guarda cópias das folhas.
- **Os testes.** `lume-numeros --resumo` imprime o conteúdo (fórmulas,
  valores, formatos, larguras e gráficos); `tests/numeros.sh` grava cada
  modelo em `.xlsx` e `.ods`, converte de um para o outro e compara,
  confere as contas dos modelos (VPL, TIR, VF, SOMASE) e roda o
  `--autoteste`, que edita pelos caminhos da janela (digitar, preencher,
  formatar, copiar e colar, inserir linha, ordenar, gráfico, desfazer, outra
  folha). A interoperabilidade com o LibreOffice foi conferida à mão (ele
  abre os dois formatos, com os gráficos, e devolve as mesmas fórmulas e
  valores) e com um `.xlsx` do openpyxl.

## O Palco (apresentações)

`app/lume-palco/`, Qt 6 sem moc. Um `main.cpp` (a janela, a apresentação e
a tela do apresentador) e as partes em cabeçalhos, que os testes também
usam:

- **`palco.h`: o documento.** Uma lista de slides; cada slide tem objetos
  (texto, formas, linhas, imagens, gráficos, tabelas, vídeos) com a posição em pontos sobre
  um palco de 960 x 540 (16:9) ou 720 x 540 (4:3), as medidas do
  PowerPoint. O texto é uma lista de parágrafos (nível, marcador ou número,
  alinhamento) com trechos (negrito, itálico, sublinhado, cor, tamanho,
  fonte). Uma cor ou fonte vazia quer dizer "a do tema", e por isso trocar o
  tema repinta tudo. Os leiautes dizem onde ficam o título, o subtítulo e
  os tópicos (os "papéis"); trocar o leiaute leva o texto para os lugares
  novos, e o que não cabe vira um objeto livre. Uma tabela é uma grade de
  células, cada uma uma caixa de texto, com as larguras das colunas e as
  alturas mínimas das linhas (a linha cresce com o texto). Cada objeto tem
  uma animação de entrada e uma de saída (o efeito, a direção, a duração,
  por parágrafo, e se começa ao clicar, com a anterior ou depois dela) e um
  número de ordem no slide; `sequencia` junta tudo em grupos (o grupo 0
  roda sozinho quando o slide aparece, cada clique roda o seguinte) e
  `estadoDoSlide` diz como cada objeto (ou parágrafo) está num instante.
- **`desenho.h`: o slide no papel.** O mesmo desenho no editor, na
  apresentação, nas miniaturas e no PDF. O texto vai por um
  `QTextDocument` montado dez vezes maior, em pixels inteiros, e desenhado
  na escala de 1/10: o tamanho da letra não depende da resolução de quem
  desenha, e meio ponto ainda conta. A letra diminui para caber quando a
  caixa pede (o `normAutofit` do PowerPoint). Os gráficos são desenhados à
  mão (eixos com passos redondos, rótulos em português). O estado das
  animações entra no desenho como opacidade, deslocamento, escala ou
  recorte, do objeto ou de cada parágrafo.
- **`pptx.h` e `odp.h`: os formatos.** Os zips e o XML como no Páginas e
  nos Números. Os gravadores escrevem cada caixa por extenso (posição,
  letra, cor), para o slide sair igual em qualquer programa, e um pacote
  completo: no `.pptx`, o mestre e os oito leiautes com os lugares, o tema
  (com as cores e as fontes do tema do Palco), as notas e o mestre das
  notas; no `.odp`, os estilos automáticos, as listas aninhadas, o mestre
  com o fundo e os estilos de apresentação (`-title`, `-outline1`...), com o
  leiaute e o tema guardados no `meta.xml`. O gráfico vai como gráfico de
  verdade: no `.pptx`, um `c:chartSpace` com os valores guardados e uma
  planilha `.xlsx` embutida (a do "Editar dados"); no `.odp`, um objeto de
  gráfico (`Object N/`) com a tabela de dados e uma imagem de substituição.
  A tabela vai como `a:tbl` (com cor e fio em cada célula) e `table:table`
  dentro de um `draw:frame`; as animações como a árvore `p:timing` do
  PowerPoint (um `par` por clique, um por instante, um por efeito, com os
  `presetID` dele) e como o `anim:par`/`anim:seq` do Impress (com os
  `preset-id` dele e os parágrafos marcados com `xml:id`); o vídeo como
  `p:pic` com `a:videoFile` e `p14:media` (e o `p:cMediaNode` para repetir e
  sem som) e como `draw:plugin` em `Media/`. Os gráficos antigos, gravados
  como imagem com os dados no texto alternativo (`lume-grafico:...`),
  ainda são lidos. O leitor do `.pptx` segue a herança do PowerPoint (a
  caixa do slide, o lugar no leiaute, o lugar no mestre, os estilos do
  mestre e o `p:style` das formas) para a posição, a letra, as cores (do
  esquema do tema, com `lumMod`, `lumOff`, `tint` e `shade`) e os
  marcadores; traz as faixas e os logotipos do mestre e do leiaute para
  cada slide, desfaz os grupos e lê os gráficos do PowerPoint (os valores
  guardados no gráfico). O do `.odp` resolve os estilos com
  `parent-style-name`, as fontes declaradas, as formas `ooxml-*` que o
  LibreOffice escreve ao converter do PowerPoint e os gráficos embutidos
  (a tabela de dados do objeto). Depois de ler, o que é igual ao do tema
  volta a ser "o do tema"; num arquivo de fora, o tema é deduzido do que
  os slides mais usam.
- **A janela.** O slide num `QGraphicsView`: um item para o fundo, um para
  cada objeto e um para as alças, as guias e a caixa de seleção. Os cliques
  e o arrasto são tratados na janela (mover com guias, mudar o tamanho
  também girado, girar de 15 em 15 com Shift, as pontas da linha). Para
  escrever, um `QGraphicsTextItem` com o mesmo `QTextDocument` do desenho
  fica por cima do objeto; ao terminar, o documento volta a ser parágrafos
  e trechos. Desfazer guarda cópias do documento.
- **A apresentação.** Um widget em tela cheia que desenha o slide numa
  imagem do tamanho da tela (com a seguinte já pronta) e a transição num
  `QVariantAnimation`. Cada clique roda o próximo grupo de animações,
  desenhado ao vivo a 60 quadros por segundo enquanto anda; os vídeos tocam
  pelo Qt Multimedia (um `QMediaPlayer` lendo de um arquivo temporário e um
  `QVideoSink` entregando os quadros ao desenho). O Qt Multimedia vem com o
  KWin, então já está em todo desktop; para compilar, o `ferramentas/montar
  app` também abre o pacote `qt6-multimedia`. A tela do apresentador
  divide a mesma sessão, mostra o próximo clique e vai para o outro
  monitor.
- **Os testes.** `lume-palco --resumo` imprime o conteúdo (leiautes,
  posições, texto com a letra, formas, gráficos, tabelas célula a célula,
  vídeos, animações, transições, notas); `tests/palco.sh` grava cada
  modelo em `.pptx` e `.odp`, converte de um para o outro e compara,
  confere os gráficos de verdade e a planilha embutida, as páginas do PDF,
  roda o `--autoteste` (escreve no slide, formata um pedaço, muda de
  nível, põe forma e gráfico, escreve uma tabela com Tab, anima pelo painel
  Animar, põe um vídeo, duplica, apaga, desfaz) e lê um `.pptx` do
  python-pptx (com tabela e vídeo). A
  interoperabilidade com o LibreOffice foi conferida à mão nos dois
  sentidos (ele abre os dois formatos com o mesmo desenho, e o que ele
  grava volta com a mesma estrutura).

## O gráfico entre os apps (2.5)

Os Números, o Páginas e o Palco falam do mesmo gráfico. `app/comum/grafico.h`
tem os dados (`DadosGrafico`: tipo, título, legenda, categorias e séries), o
formato da área de transferência e o desenho (`desenharGrafico`, com as
cores e a letra de quem desenha). Copiar um gráfico nos Números põe na área
de transferência o tipo `application/x-lume-grafico`, um texto
(`lume-grafico:tipo;título|categorias|série;valores|...`) com os números de
verdade da planilha, e uma imagem para os outros programas; área e
dispersão vão como linhas, que é o que o Páginas e o Palco desenham.

`app/comum/grafico-arquivos.h` grava e lê o gráfico de verdade: o
`c:chartSpace` do Office com a planilha embutida (o mesmo no `.pptx` e no
`.docx`) e o objeto de gráfico do ODF (o mesmo no `.odp` e no `.odt`). Ele
usa o `No`, o `ZipEscritor`, o `esc` e o `lerXml` de cada app, que o incluem
depois de declarar os seus.

No Páginas, o gráfico é um caractere de imagem do `QTextDocument` com os
dados numa propriedade do formato; a imagem é desenhada de novo quando os
dados ou o tamanho mudam. No `.docx` vai como `w:drawing` com `c:chart`
(`word/charts/chartN.xml`, as relações e a planilha em `word/embeddings`); no
`.odt`, como `draw:frame` com `draw:object` e a imagem de substituição. Os
testes colam o gráfico dos indicadores no autoteste do Páginas e do Palco,
levam o do Páginas por `.odt` -> `.docx` -> `.odt` e conferem o
`lume-numeros --copiar-grafico`; o LibreOffice abre os dois formatos com o
gráfico como gráfico, e o que ele grava volta igual.

## O compositor (2.8)

O `lume-moldura` (`app/lume-moldura`, C) é a fase 2 das janelas do
roteiro: um servidor Wayland feito aqui, sem wlroots nem outra biblioteca
de compositor. Só a `libwayland-server` (o protocolo), a `libinput` (o
teclado e o mouse, pelo caminho, sem udev), o `xkbcommon` (o mapa do
teclado, o mesmo do `lume configurar`) e o `lume-motor` (a tela).

**A tela.** Pelo `lume-motor`: o DRM/KMS no modo de maior taxa do monitor,
com a troca de quadros sem esperar (`motor_saida_trocar`, nova na
biblioteca: o page flip volta como evento no laço do Wayland, e o quadro
seguinte sai quando ele chega), ou sem tela (EGL surfaceless), para os
testes. Num console, o compositor põe o terminal em modo gráfico e troca de
terminal (Ctrl+Alt+Fn) pelo `VT_PROCESS`: ao sair, solta a placa; ao
voltar, liga o modo de novo.

**O desenho** (GLES 3). Os buffers dos clientes (`wl_shm`) viram texturas
no commit (o buffer é devolvido na hora). Por quadro: o fundo de papel; o
painel; para cada janela de baixo para cima, a barra, o fio da moldura e o
conteúdo, com a tinta do e-ink no shader (as contas de `papel.glsl`, as
mesmas do filtro do KWin; os apps de fotos e vídeo, pelo `app_id`, ficam
com cor); os menus dos apps; o menu de programas. O quadro assenta sobre o
anterior (a viscosidade, τ = 35 ms; depois de 6τ sem mudança, para de
redesenhar). O cursor vai por cima, já na tela, sem assentar (sem tela;
com tela, no plano do cursor da placa: abaixo).

**O dano** (`dano.c`, as contas em `dano-contas.h`). Cada tela redesenha
só o que mudou: até 16 retângulos (passou disso, a caixa que cobre todos).
O dano vem dos commits (`damage` e `damage_buffer`, levados à posição da
superfície) e da diferença entre a lista do que vai na tela no quadro
anterior e no de agora (janelas que andam, mudam de ordem, de foco ou de
tinta, barras, painel, menus, camadas, popups). A cena só roda com o
recorte (`glScissor`) no dano, sobre o quadro anterior, que o buffer dela
guarda. A viscosidade usa dois buffers alternados; a mistura de cada quadro
roda no dano deste quadro unido ao do anterior, e assim os dois ficam
iguais fora dela. Na saída, a idade do buffer de trás
(`EGL_EXT_buffer_age`) diz quantos quadros de dano somar; idade 0, ou sem a
extensão, a tela inteira. A troca passa o dano à placa
(`eglSwapBuffersWithDamage`), e as telas de outra placa copiam só a parte
que mudou. As capturas recebem no `damage` o que mudou desde o último
quadro de cada uma. A Ruptura ainda redesenha a tela inteira.
`LUME_MOLDURA_SEM_DANO` volta ao quadro inteiro.

**A tela cheia direto** (`direto.c`, as contas em `direto-contas.h`). Um
vídeo ou um jogo em tela cheia passaria por três cópias por quadro (a
cena, a mistura da viscosidade, a saída). A cada quadro de cada tela da
placa que desenha, a moldura decide se ela vai direto: a janela de cima em
tela cheia com um buffer dmabuf que cobre a tela pixel a pixel (o tamanho
do modo, a escala da tela, sem girar, sem o viewporter cortar ou esticar,
no canto, opaco pelo formato ou pela região opaca), nada por cima
(subsuperfícies, menus, janelas soltas do X11, camadas top e overlay, o
menu de programas, o ícone do arrasto, o cursor pintado), sem a tinta
(a viscosidade não impede: um vídeo vai direto enquanto toca, sem o rastro
da tinta), sem a tela bloqueada, a Ruptura animando, uma foto ou uma
captura dela ou da janela, e o par formato + modificador do buffer no que o
plano primário do CRTC aceita (a `IN_FORMATS`) e não recusado. Indo, o
buffer ganha na primeira vez um framebuffer do KMS (`gbm_bo_import` e
`drmModeAddFB2WithModifiers`, guardado nele) e a troca de página vai com
ele, sem desenhar nada (`motor_saida_trocar_fb`); o release do buffer só
sai quando a troca seguinte termina, e o `presented` leva `zero_copy`. A
placa recusou: o par fica recusado na tela e o mesmo quadro compõe. Saindo
de direto, a cena, o histórico da viscosidade e a saída vão inteiros. O
`--telas` diz `direto:sim(JANELA)` ou `direto:nao(MOTIVO)`, a primeira
condição que falhou; `LUME_MOLDURA_SEM_DIRETO` desliga. O
`zwp_linux_dmabuf_v1` 4 manda o feedback: a tabela dos pares num memfd
selado, a placa que desenha e, para a superfície em tela cheia que só não
vai pelo formato, uma tranche de scanout com o que o plano aceita.
Testes: `tests/direto-contas.c` (a decisão, a IN_FORMATS, a tabela, quando
cada buffer volta), `tests/direto.sh` (sem tela: o motivo de cada passo e
o feedback) e `tests/vkms.sh` (no DRM: a troca direta, o CRTC, os release e
a volta sem tela preta). Só o plano primário (os de overlay não) e só as
telas da placa que desenha.

**As peças do motor.** A barra de cada janela (as abas, os botões), o
painel (o menu de programas, uma tarefa por janela, o relógio) e o menu de
programas são cenas do `lume-motor`: letras em curvas e o papel, desenhadas
numa textura só quando mudam (o título, a pilha, o foco).

**O protocolo.** `wl_compositor` 4, `wl_subcompositor`, `wl_shm`,
`wl_output`, `wl_seat` 7 (teclado e ponteiro, com o "grab" implícito do
botão apertado), `wl_data_device_manager` (copiar e colar entre os apps),
`xdg_wm_base` 3 (janelas e menus, com o `xdg_positioner`: âncora,
gravidade, deslocamento, virar e escorregar para caber na tela; um clique
fora dos menus que pegaram o teclado fecha todos) e `zxdg_decoration_manager_v1`
(a moldura é sempre do servidor: o Qt não desenha a dele).

**As janelas.** Lugar (no meio, em cascata; os diálogos sobre o pai),
foco, mover e redimensionar pela moldura (ou Super+arrastar), maximizar,
tela cheia, minimizar (o painel traz de volta) e as **pilhas de abas**,
como no BeOS e no plugin do KWin da 2.0: as janelas de uma pilha dividem o
lugar e o tamanho, uma aparece, e a barra mostra uma aba para cada.

**O assento.** Quem não é root pede ao vigia o serviço `assento` (o
registro de serviços, abaixo), que entrega um socket ligado ao
`lume-assento`: ele abre a placa (`/dev/dri/card*`, já como "master") e os
`/dev/input/event*` e manda os descritores; solta e pega o "master" na
troca de terminal; e revoga os dispositivos de entrada (`EVIOCREVOKE`)
quando a sessão sai.

**O controle.** Um socket ao lado do do Wayland
(`$XDG_RUNTIME_DIR/<socket>.lume`): fotos da tela, a lista das janelas, o
estado, o ponteiro e as teclas de mentira. É por ele que `tests/moldura.sh`
(no CI, com o Páginas e o Som pelo Wayland) e `tests/sessao-moldura.sh` (na
máquina virtual, com o teclado e o mouse USB pela libinput) conferem tudo.

**A fase 2 (2.9).**

- *O Xwayland* (`xwm.c`): a moldura abre o Xwayland (`-rootless -wm
  -displayfd`) e é o gerente de janelas X dele, pelo xcb. Cada janela X
  ganha uma wl_surface do Xwayland (a ligação chega no `WL_SURFACE_ID`) e
  vira uma janela da moldura como as outras: barra, abas, foco
  (`WM_TAKE_FOCUS`), Alt+F4 (`WM_DELETE_WINDOW`), `_NET_WM_STATE`,
  `_NET_WM_MOVERESIZE`. As soltas (override-redirect e os tipos de menu)
  ficam onde o app disse. A área de transferência passa texto entre os dois
  mundos: o XFixes avisa quem copiou no X, e a moldura vira a dona do
  `CLIPBOARD` quando um app Wayland copia.
- *Arrastar e soltar* (`wl_data_device.start_drag`): a oferta vai à
  superfície debaixo do ponteiro, o alvo aceita e escolhe a ação, e soltar
  manda `drop`; o ícone segue o ponteiro.
- *A escala* (1 ou 2): a tela lógica é a de verdade dividida pela escala;
  o `wl_output` anuncia a escala, os apps desenham em buffers 2x, e o motor
  desenha as molduras e o painel no tamanho de verdade.
- *Os buffers da GPU* (`dmabuf.c`, `zwp_linux_dmabuf_v1` 3; 4 desde a
  tela cheia direto, com o feedback): cada buffer vira uma EGLImage, sem
  cópia, e volta ao app quando o próximo chega (ou, indo direto na placa,
  quando sai da tela). No CI, `tests/dmabuf-cliente.c` manda um memfd como
  dmabuf (o llvmpipe importa).

**O que falta:** mais de um monitor, a escala fracionária e arrastar e
soltar entre o X11 e o Wayland.

**A fase 3 (3.0): vários monitores e a escala fracionária.**

- *O motor* (`motor_saida_drm_varias`): os conectores ligados da placa,
  até quatro, cada um com o modo preferido na maior taxa e um CRTC livre
  (o atual, se ninguém pegou). A ordem: a do `ordem =` da configuração, a
  tela do notebook (eDP, LVDS, DSI), a dos conectores. Uma superfície GBM
  só, larga (as larguras somadas, a maior altura, dentro do `max_width` da
  placa); cada CRTC mostra a partir do seu x. O `drmModeSetCrtc` e o
  `drmModePageFlip` vão para todos, e o quadro termina quando a última
  troca chega. O nome vem do tipo do conector (`HDMI-A-1`), o modelo do
  EDID.
- *As telas* (`telas.c`): lado a lado, da esquerda para a direita,
  alinhadas no alto, no espaço lógico; cada uma com a sua escala (a da
  opção, `escala.NOME`, `escala`, ou 2 a partir de 3200 pixels), em
  1/120. O quadro é desenhado uma vez por tela, cada passo com o viewport
  na parte dela e o shader levando a parte lógica aos pixels (os cantos no
  pixel de verdade mais perto, para um buffer na escala da tela cair
  pixel a pixel). A foto é do quadro inteiro. O painel e
  o menu ficam na primeira; as peças do motor vão na maior escala.
- *Os protocolos:* um `wl_output` (v4, com o nome e a escala inteira de
  cima) por tela; `zxdg_output_manager_v1` (v3) com a posição e o tamanho
  lógicos; `wl_surface.enter`/`leave` pela tela com mais área da janela
  (as filhas e os menus acompanham); `wp_viewporter` (o destino e a fonte);
  `wp_fractional_scale_v1` (a escala da tela em 1/120, de novo quando a
  janela muda de tela). As janelas abrem na tela do ponteiro, maximizam e
  vão para a tela cheia na delas, os menus se ajustam à tela da âncora, e
  o ponteiro passa pela borda.
- *O teste* (`tests/telas-cliente.c`, na seção 13 do `tests/moldura.sh`):
  duas telas virtuais (`--sem-tela 1280x800,1920x1200@1.5`); o cliente
  confere as saídas, entra na segunda, recebe 180/120, desenha 600x450
  para 400x300 lógicos, e a foto mostra as colunas de um pixel intactas;
  Super+Shift+Esquerda o leva à primeira (leave, enter, 120 e um buffer
  400x300); o Páginas maximiza na segunda.
- *O que falta:* em cima e embaixo, e girados. (Os monitores em placas
  diferentes, o PRIME num híbrido com NVIDIA, e a tela que liga com a
  sessão aberta vieram na 4.0, parte 5; o quadro largo saiu.)

**O cursor por hardware** (`cursor.c`, as contas em `cursor-contas.h`).
Com a tela, o cursor vai no plano do cursor de cada CRTC, e mover o mouse
vira uma chamada de posição ao driver, sem desenhar o quadro:

- *O plano:* o tamanho que a placa aceita (`DRM_CAP_CURSOR_WIDTH` e
  `HEIGHT`, ou 64 x 64), dois buffers GBM (`GBM_BO_USE_CURSOR |
  GBM_BO_USE_WRITE`) por tela, alternados a cada imagem nova, com a imagem
  no canto e o resto transparente; `drmModeSetCursor2` com o ponto quente
  (ou `drmModeSetCursor`), `drmModeMoveCursor` com o canto da imagem.
- *A imagem:* a seta da moldura (as mesmas contas da textura, rasterizada
  na escala de cada tela) ou a do programa, copiada no commit da
  superfície (entre `wl_shm_buffer_begin_access` e `end_access`: o buffer
  volta ao programa logo depois). ARGB8888 vai igual (o Wayland já usa o
  alfa pré-multiplicado); XRGB8888 ganha o alfa 255. Na escala de cada
  tela (a dela / a do buffer), redimensionada na CPU (bilinear) se
  preciso, com o ponto quente junto. Só vai de novo quando muda.
- *Vários monitores:* cada tela mostra o cursor se a imagem a cruza (na
  divisa, nas duas), na escala e na posição dela; senão, esconde.
- *Quando redesenha:* com o plano, o movimento só pede quadro se o desenho
  depende do ponteiro (`janelas_ponteiro_redesenha`: mover ou redimensionar,
  arrastar e soltar, o menu de programas, o painel, a moldura de uma
  janela), e um a mais quando deixa de depender. O foco, o enter e o
  leave dos clientes não mudam.
- *A queda:* sem tela, com `cursor = software` ou
  `LUME_MOLDURA_CURSOR=software` (a variável vence; para drivers que
  piscam ou travam com o plano), o cursor é pintado no quadro, como antes.
  Volta a ser pintado sozinho, com uma linha no stderr: até o fim da
  sessão se a placa recusar a imagem ou a posição; e enquanto durar uma
  imagem que não serve (um dmabuf, outro formato do `wl_shm`, ou maior que
  o plano na escala de uma tela). Nunca os dois: o plano some antes do
  quadro pintado, e só aparece depois de um quadro sem o pintado.
- *A tela:* na volta do terminal, a imagem e a posição vão de novo depois
  do modeset; ao sair, o cursor sai de todos os CRTCs antes de a tela
  voltar. As fotos (`--foto`, Print) saem sem o cursor. `--estado` mostra
  `cursor=hardware`, `software` ou `queda`.
- *O teste* (`tests/cursor-contas.c`, no CI antes do `tests/moldura.sh`):
  as contas sem placa (os formatos, a seta, a escala 2x e 1,5x, o limite
  do plano, a divisa de duas telas). O `tests/moldura.sh` roda sem tela,
  com o cursor pintado.

**A 4.0, parte 1: o horário dos quadros, a ociosidade e o descanso.**

- *O horário dos quadros* (`apresentacao.c`, `wp_presentation` v2): o
  relógio é o `CLOCK_MONOTONIC`. Um `feedback` fica no estado pendente da
  superfície e passa ao conteúdo atual no commit; o do conteúdo anterior,
  que nenhum quadro desenhou, recebe `discarded`. Quando um quadro desenha
  a superfície numa tela (dentro dela, não só na lista), o pedido vai para
  a lista dos que esperam a troca de página. Com o DRM, o evento de flip
  do `lume-motor` agora guarda a sequência, os segundos e os
  microssegundos do vblank na `struct saida` (com vários monitores, os do
  último CRTC que virou, quando o quadro termina); a moldura manda o
  `sync_output` de cada `wl_output` do cliente na tela principal da
  superfície (a do `enter`, ou a de maior área) e o `presented` com esse
  horário, o refresh (1e9 / Hz da tela), a sequência e `vsync |
  hw_clock | hw_completion` (sem `hw_clock` se o DRM não dá o horário no
  relógio monotônico). Sem tela, e no primeiro quadro (que liga o modo),
  o horário é o do relógio na hora do quadro, a sequência 0 e as flags 0.
  Uma janela minimizada, outra aba ou fora das telas segura o pedido até
  aparecer, receber outro commit ou morrer. Na troca de terminal, os que
  esperavam a troca são descartados.
- *A ociosidade* (`ocioso.c`): um relógio só, monotônico, desde a última
  atividade (todo evento da libinput menos ligar e tirar um aparelho, e o
  mouse e as teclas de mentira do controle). Um temporizador do laço só,
  para o próximo vencimento. Com o DRM, depois de `apagar = N` minutos
  (10 por padrão; 0 desliga) sem atividade e sem inibidor, os monitores
  desligam pela propriedade `DPMS` do conector
  (`drmModeConnectorSetProperty`); apagada, a moldura não desenha nem pede
  troca de página (se uma troca está pendente, espera ela terminar). A
  primeira atividade liga (`DPMS_ON`, o modo de novo e a tela inteira). Ao
  sair para outro terminal, liga para ele; a volta conta como atividade.
  Sem tela, só conta o tempo.
- *As notificações* (`ext_idle_notifier_v1` v2): `idled` depois de
  `timeout` ms sem atividade, contados da criação ou da última atividade;
  `resumed` na primeira atividade depois. As comuns respeitam os
  inibidores (enquanto um vale, não chega `idled`; um que aparece depois
  do `idled` não muda nada); as de entrada (`get_input_idle_notification`)
  os ignoram.
- *Os inibidores* (`zwp_idle_inhibit_manager_v1` v1): um vale enquanto a
  superfície está mapeada numa janela que aparece numa tela (não
  minimizada, a aba da frente, dentro de alguma tela); as subsuperfícies e
  os menus seguem a janela. A moldura confere a cada quadro (e quando um
  inibidor nasce ou morre). Quando o último deixa de valer, a contagem das
  notificações comuns e do apagar recomeça dali.
- *O controle:* o `--estado` mostra `ocioso=<segundos>`, `apagada=sim|nao`
  e `apagar=<minutos>`; `--ocioso S` (o pedido `ocioso S`) faz como se a
  última atividade tivesse sido há S segundos (0: uma atividade agora).
- *O teste* (`tests/ocioso-cliente.c`, na seção 14 do `tests/moldura.sh`):
  o relógio, `presented` com o horário entre o commit e a chegada e o
  refresh de 60 Hz, dois pedidos no mesmo commit com o mesmo horário,
  `discarded` em dois commits seguidos; `idled` com `ocioso 61` e
  `resumed` com `mover`; com o inibidor, a comum não fica ociosa e a de
  entrada fica; sem ele, ou com a janela minimizada, a comum fica; a janela
  minimizada segura o pedido, e o commit seguinte e a superfície destruída
  o descartam. O DPMS de verdade só dá para conferir num monitor.

**A 4.0, parte 2: a tela de bloqueio e os painéis de outros programas.**

- *A tela de bloqueio* (`bloqueio.c`, `ext_session_lock_manager_v1` v1):
  a moldura não traz programa de bloqueio; qualquer um que fale o
  protocolo serve. O `lock` deixa a moldura `bloqueada` na hora, e esse
  estado é conferido em cada caminho, não só no desenho:
  - *o desenho* (`cena_tela`): com a tela bloqueada, cada tela tem o papel
    e a superfície de bloqueio dela (sem a tinta), ou, sem o programa, o
    aviso desenhado pelo motor; nada de janelas (Wayland e X11), menus,
    janelas soltas do X11, painel, menu de programas, camadas e ícone de
    arrastar. O quadro do lock não assenta sobre o anterior (a
    viscosidade recomeça), e uma tela apagada que acende com o bloqueio
    só liga o DPMS depois do primeiro quadro novo (o que ficou no buffer
    da tela pode ser de antes);
  - *a entrada* (`assento.c`): `bloqueio_aceita` diz se uma superfície
    (pela raiz das subsuperfícies) é de bloqueio do programa que segura;
    o foco do ponteiro, o do teclado (pedido ou o padrão), o `motion`, os
    botões, a rolagem, as teclas, os modificadores e o cursor passam por
    ela. O `janelas_sup_em` só devolve a superfície de bloqueio da tela
    do ponto; o clique não chega à moldura (barras, painel, menus) e passa
    o teclado para a superfície da tela clicada; mover e redimensionar
    (também os pedidos dos clientes e o `_NET_WM_MOVERESIZE` do X11) e o
    menu de programas são recusados; os atalhos param, menos Ctrl+Alt+Fn
    (nem Ctrl+Alt+Backspace, que voltaria ao console de quem entrou);
  - *os dados*: no lock, o arrasto é cancelado; `start_drag` e
    `set_selection` são recusados, nenhuma oferta é mandada, um `receive`
    de uma oferta antiga fecha o fd, e o X11 não lê a seleção
    (`SelectionRequest` respondido vazio);
  - *o `locked`*: só depois que um quadro bloqueado chegou à tela (o flip
    do DRM, com todos os monitores; sem tela, o quadro feito; com a tela
    apagada ou noutro terminal, na hora, porque nada está à mostra e a
    volta desenha um quadro bloqueado antes de tudo);
  - *o fim*: só `unlock_and_destroy` destrava (o teclado volta à janela
    ativa de antes, se ainda existe, e a tela inteira é redesenhada). Se o
    programa morre ou destrói o objeto sem ele, fica `sem-programa`: o
    aviso de como destravar no meio de cada tela; um `lock` novo assume, e
    o comando `destravar` do controle solta (só para o mesmo usuário:
    `SO_PEERCRED` no Linux, `getpeereid` no FreeBSD). Um segundo `lock`
    com o primeiro segurando recebe `finished`; o `destravar` manda
    `finished` ao que ainda segura.
  - *as superfícies*: uma por `wl_output` e pedido (`duplicate_output`),
    `configure` com o tamanho lógico da tela, os erros `role`,
    `already_constructed`, `commit_before_first_ack`, `null_buffer`,
    `dimensions_mismatch` e `invalid_serial`, `invalid_destroy` e
    `invalid_unlock` como o XML diz.
  - *o controle*: a pasta do socket tem de ser do dono e fechada (0700; a
    moldura fecha uma aberta e recusa uma de outro usuário), o socket nasce
    0600 (o `umask` no `bind`), e sem `XDG_RUNTIME_DIR` uma pasta de outro
    usuário em `/tmp` não serve (uma nova, sorteada). O `--estado` diz
    `bloqueada=sim|nao` e `bloqueio=cliente|sem-programa|nenhum`.
- *As camadas* (`camadas.c`, `zwlr_layer_shell_v1` v4): a ordem do
  desenho e do ponteiro é background, bottom, as janelas, o painel da
  moldura e top, os menus (das janelas e das camadas), as janelas soltas
  do X11, o menu de programas, overlay e os menus dela, o ícone de
  arrastar e o cursor; o ponteiro procura de cima para baixo. Cada camada
  fica na sua tela (a do `wl_output`, ou a do ponteiro). O estado é
  aplicado no commit; o primeiro commit (sem buffer) recebe o `configure`,
  e o buffer só depois do `ack`. `set_size` com 0 pede a área inteira
  naquela direção e só vale com as duas âncoras dela (`invalid_size`).
  As zonas positivas (uma borda, ou uma borda e as duas vizinhas)
  reservam a faixa da zona mais a margem, pela ordem de criação, depois do
  painel da moldura; zona 0 fica no que sobra, -1 na tela inteira. A área
  útil (`telas_area`) é o que sobra, para abrir, maximizar e arrastar; as
  maximizadas acompanham quando ela muda. O teclado: `exclusive` em top e
  overlay segura (a de cima; empatadas, a mais nova; só os menus dela
  recebem o teclado), `on_demand` com um clique (e perde com um clique
  noutra coisa ou com uma janela ativada), `none` nunca, e os menus
  herdam. Os menus (`get_popup`) usam o `xdg_positioner` em relação ao
  canto da camada e cabem na tela. Uma janela em tela cheia esconde as top
  da tela dela (e o painel). A tinta vale como para as janelas.
- *O teste* (`tests/camadas-cliente.c`, na seção 15 do `tests/moldura.sh`):
  o painel com a zona de 40 (a maximizada em 0,70 com 1280x730, e de volta
  a 770 quando ele sai), o `invalid_size`, a overlay `exclusive` com o
  teclado, o menu de uma camada (no lugar, com o ponteiro, e escorregando
  para dentro da tela); o `lock` (o `locked`, o teclado e o ponteiro, as
  teclas, os atalhos, a seleção recusada, o segundo `lock`, o unlock), o
  programa que morre (`sem-programa`), o `lock` que assume, o
  `destravar` e o `dimensions_mismatch`; as fotos conferem que nada da
  sessão aparece bloqueada, que a superfície sai sem a tinta (128) e o
  aviso. Com duas telas: uma superfície por tela com o tamanho lógico de
  cada, o teclado que fica onde estava e passa com um clique, e o papel na
  tela sem superfície.
- *O que falta:* um monitor que liga ou some com a sessão aberta (as
  superfícies de bloqueio e as camadas ficam nas telas do começo); o toque
  e a mesa digitalizadora (a moldura ainda não os entrega a ninguém).

**A 4.0, parte 3: a captura de tela e quem usa os protocolos sensíveis.**

- *A lista das janelas* (`captura.c`, `ext_foreign_toplevel_list_v1` v1):
  `janelas_mapeou` dá a cada janela (Wayland e Xwayland) um identifier
  novo (`lume-` e um contador que nunca volta, então a mesma janela que
  some e volta ganha outro) e cria uma alça em cada lista que não parou,
  com o identifier, o title, o app_id e o done; `set_title`, `set_app_id`
  e as propriedades do X11 mandam o title, o app_id e o done de novo;
  `janelas_saiu` manda `closed` e solta a janela de tudo o que a segura.
  O `stop` manda `finished`.
- *As fontes* (`ext_image_capture_source_v1`): a de uma tela guarda o
  índice dela; a de uma janela (pela alça) guarda a janela, e fica morta
  quando ela some (uma sessão criada dela já nasce `stopped`).
- *A cópia* (`ext_image_copy_capture_manager_v1` v1): a sessão anuncia o
  tamanho em pixels de verdade (a tela: `pw` x `ph`; a janela: o buffer,
  com a escala e a parte do viewporter), ARGB8888 e XRGB8888 em wl_shm e o
  done; dmabuf não, por enquanto. O `capture` confere o buffer (wl_shm,
  um dos formatos, o tamanho e o passo; senão `buffer_constraints`), e os
  erros do XML (`already_captured`, `no_buffer`, `invalid_buffer_damage`,
  `duplicate_frame`, `invalid_option`, `duplicate_session`) são do
  protocolo. A cópia acontece no `desenho_quadro`, depois do cursor e
  antes da troca de página (`captura_quadro`), só se algum frame espera:
  - *a tela*: qualquer quadro novo serve (o primeiro da sessão pede um
    quadro). Com `paint_cursors`, o `glReadPixels` lê a tela de verdade,
    com o cursor já nela; sem, o quadro assentado de antes do cursor
    (`fb_hist[lido]`): o mesmo quadro, com a tinta e a viscosidade. A
    parte da tela no quadro largo é a do desenho (`fx`, alinhada no alto);
  - *a janela*: espera um commit novo dela (cada commit de uma superfície
    da árvore dela conta em `janela.commits`) e é desenhada à parte, num
    alvo do tamanho do buffer: a superfície e as subsuperfícies com a
    tinta da janela, sem a barra e o fio, com o fundo transparente (o alfa
    pré-multiplicado, como o ARGB8888 do wl_shm), mesmo coberta, noutra
    aba ou minimizada (a textura guarda o último buffer). Esse desenho
    não conta como visto para o horário dos quadros. Com `paint_cursors`,
    o cursor por cima, se está sobre ela;
  - *a conversão*: o GL lê de baixo para cima e em RGBA; a cópia vira as
    linhas e monta cada pixel como 0xAARRGGBB (o alfa 255 na tela);
  - *depois*: `transform` normal, o `damage` do retângulo inteiro, o
    `presentation_time` no relógio monotônico e `ready`. O tamanho que
    muda (um buffer novo da janela, outra imagem do cursor) manda as
    restrições de novo, e o frame que esperava falha com
    `buffer_constraints`; a janela que some para a sessão (`stopped`) e o
    frame (`stopped`); um buffer destruído no meio falha com `unknown`.
  - *bloqueada*: a captura da tela copia o quadro bloqueado (só o papel e
    as superfícies de bloqueio; o quadro do lock não assenta sobre o de
    antes), e a da janela falha com `unknown` sem desenhar nada, no
    `capture` e no quadro. Apagada ou noutro terminal, não há quadro: os
    frames esperam.
  - *o cursor* (`create_pointer_cursor_session`): a cada quadro com alguém
    olhando, a imagem do cursor de agora (`desenho_cursor_imagem`, a mesma
    que o desenho usa: a seta da moldura ou a do programa) e a área da
    fonte dão o `enter` (quando a imagem cruza a fonte), o `position` (a
    ponta, em pixels da fonte), o `hotspot` (em pixels da imagem) e o
    `leave`. A sessão de cópia dele tem o tamanho da textura do cursor e
    copia quando a imagem muda (outro buffer, outro programa, a seta).
- *O filtro da caixa* (`permissoes.c`, `wl_display_set_global_filter`):
  para um cliente da caixa, os globais `ext_image_copy_capture_manager_v1`,
  as duas fábricas de fonte, `ext_foreign_toplevel_list_v1`,
  `ext_session_lock_manager_v1`, `zwlr_layer_shell_v1` e
  `ext_idle_notifier_v1` não aparecem, e a libwayland recusa o bind pelo
  número. `cliente_na_caixa`: o pid das credenciais do socket
  (`wl_client_get_credentials`; no FreeBSD, se faltar, o
  `LOCAL_PEERCRED`), e a jail do processo pelo `sysctl` `KERN_PROC_PID`
  (`ki_jid`, diferente de 0 é jail); sem o pid ou sem a resposta, conta
  como da caixa. A resposta fica guardada até o cliente sair. Fora do
  FreeBSD, ninguém é da caixa, a não ser os pids de
  `LUME_MOLDURA_TESTE_CAIXA` (só para os testes). O manifesto ainda não
  tem uma permissão que libere estes protocolos.
- *O teste* (`tests/captura-cliente.c`, na seção 16 do `tests/moldura.sh`,
  com duas telas, a segunda em 1,5, e a tinta desligada): a lista (o
  identifier, o title, o app_id, o título novo, uma segunda janela e o
  `closed`, o `stop`); a tela (as restrições, o ready com o transform, o
  damage e o horário, a cor da janela; a cópia das duas telas bate com uma
  foto do controle numa grade de pontos com o painel; 1920x1200 na
  segunda; a seta com `paint_cursors` e não sem); a janela (o tamanho, a
  cor exata em todos os pixels coberta e minimizada, o buffer de outro
  tamanho, o segundo frame que espera o commit, o tamanho novo, o
  bloqueio, o fechar); o cursor (enter, position, hotspot, a imagem e o
  leave, na tela e na janela); os erros do protocolo; e um cliente da
  caixa (o pid dele na variável) que não vê os sete globais e tem o bind
  de cada um recusado. O ramo do FreeBSD do `cliente_na_caixa` só compila
  no CI (o `ferramentas/montar moldura` contra o base.txz).

**A 4.0 com o cursor por hardware.** O cursor do plano (acima) entrou na
4.0 por um merge, e cada parte nova o respeita:

- *A tela de bloqueio:* o `lock` volta à seta e o plano troca na hora
  (`assento_bloquear` chama `cursor_atualizar`); depois, só o programa de
  bloqueio (o foco do ponteiro passa por `bloqueio_aceita`) muda a imagem.
  Uma janela de antes do bloqueio nunca fica no plano.
- *A captura:* com o plano, o cursor não está no quadro. A cópia de uma
  tela com `paint_cursors` lê o quadro assentado (`fb_hist`) para um alvo
  à parte e pinta o cursor por cima, na posição e na escala daquela tela
  (`desenho_captura_tela`); sem `paint_cursors`, lê o quadro direto, como
  antes. A de janela e a imagem da sessão do cursor já eram desenhadas à
  parte.
- *Apagar a tela:* ao apagar, o plano some de todos os CRTCs
  (`cursor_apagar`); ao acender, a imagem e a posição vão de novo depois
  do primeiro quadro (`cursor_religar`, como na volta do terminal), e com
  a tela apagada o plano não é tocado.
- *Quando redesenha:* além do que já pedia quadro, uma sessão de cursor
  da captura ou uma cópia com `paint_cursors` (`captura_segue_ponteiro`):
  elas só ficam sabendo do ponteiro num quadro. Bloqueada, a moldura não
  desenha nada que dependa do ponteiro (só a captura conta). As camadas
  são dos programas: o ponteiro sobre elas não muda o desenho da moldura.

**A 4.0, parte 4: o tema de cursores e as formas do cursor.**

- *O leitor de XCursor* (`xcursor-contas.h`, escrito a partir do formato
  da página de manual Xcursor(3), sem a libXcursor): o arquivo inteiro na
  memória; o cabeçalho (`Xcur`, o tamanho do cabeçalho, a versão, `ntoc`),
  a tabela (tipo, subtipo, posição) e os pedaços de imagem (cabeçalho de
  36 bytes, largura, altura, ponto quente, atraso, pixels ARGB em
  little-endian). Escolhe o tamanho nominal mais perto do pedido (no
  empate, o maior) e junta as imagens dele na ordem da tabela (a
  animação). Tudo é conferido antes de alocar: o arquivo até 32 MiB, a
  tabela até 4096 entradas e dentro do arquivo, o pedaço batendo com a
  tabela, o lado de 1 a 1024, o ponto quente no máximo igual ao lado
  (igual vira o último pixel), os pixels dentro do arquivo, as contas em
  64 bits; no máximo 256 quadros. Os pixels saem em B, G, R, A
  pré-multiplicado (a cor maior que o alfa, que só um arquivo estragado
  tem, é cortada).
- *Os temas* (`xcursor.c`): o tema é `tema_cursor` da configuração,
  `XCURSOR_THEME` ou `default` (`nenhum`: sem tema); o tamanho,
  `tamanho_cursor`, `XCURSOR_SIZE` ou 24 (de 8 a 256). As pastas:
  `~/.local/share/icons`, `~/.icons`, `/usr/local/share/icons` e
  `/usr/share/icons`. A cadeia: o tema e, em largura, os do `Inherits=` da
  seção `[Icon Theme]` do primeiro `index.theme` achado (vírgula ou ponto
  e vírgula), sem repetir e no máximo 8; um nome com `/`, `.` ou `..` é
  recusado. Cada nome de cursor é procurado em cada tema da cadeia, em
  cada pasta, em `cursors/` (um arquivo comum; o link é seguido); um
  arquivo que não serve é pulado com um aviso (uma vez) e a procura segue.
  O que foi lido, e o que faltou, fica guardado por nome e tamanho
  pedido (o tamanho vezes a maior escala das telas).
- *As formas* (`formas.c`, `wp_cursor_shape_manager_v1` v2): um
  `wp_cursor_shape_device_v1` por `wl_pointer`, inerte quando ele some;
  `get_tablet_tool_v2` dá um inerte (a moldura não tem mesa; o XML cita o
  `zwp_tablet_tool_v2`, e só o nome da interface é definido, para ligar).
  `set_shape`: fora do enum, ou 35 e 36 num objeto da versão 1,
  `invalid_shape`; vale só com o serial do último `enter` (agora um serial
  só para todos os `wl_pointer` do cliente, guardado em
  `formas_enter`), com o ponteiro numa superfície do cliente e aceita pelo
  bloqueio. A forma toma o lugar do cursor de superfície, e um
  `set_cursor` depois toma o dela; quando a moldura volta à seta dela, a
  forma sai. Cada forma tem os nomes do tema: o do CSS (o do XML com
  hífen) e os nomes antigos dos temas do X (`left_ptr`, `xterm`, `hand2`,
  `watch`, `right_side`, `bd_double_arrow`...); sem nenhum, a seta.
- *Qual imagem* (`formas_revisar`, a única regra, que o desenho, o plano e
  a captura usam): a forma do cliente, a superfície do cliente (ou nada,
  com o cursor nulo ou sem buffer), ou a da moldura: `janelas_forma` dá a
  seta comum, a mão no botão do menu e nos itens do painel, e a seta de
  redimensionar das bordas (também durante o redimensionar); com o tema,
  a imagem dele, senão a seta. A imagem do tema tem `nominal /
  tamanho_cursor` pixels por lógico: pintada, uma textura (`ct_tex`,
  enviada só quando muda); no plano, redimensionada para a escala de cada
  tela como a de um programa.
- *A animação:* um temporizador do laço com o atraso de cada quadro (de
  20 ms a 10 s; 0 vira 50), só com a tela acesa e neste terminal; cada
  quadro novo muda a série (o plano manda a imagem, o pintado pede um
  quadro, a sessão do cursor da captura copia de novo). Parada, volta na
  revisão seguinte (o movimento, o acender, a volta do terminal).
- *O controle:* `--estado` mostra `cursor_forma=<nome no tema>`,
  `superficie`, `seta` ou `nenhum` (o cursor nulo; um quarto valor que a
  especificação não listava).
- *O teste:* `tests/xcursor-contas.c` (no CI, antes do
  `tests/moldura.sh`): o arquivo válido, a escolha do tamanho, a animação,
  cada corte do arquivo, a tabela fora, os tamanhos absurdos, o ponto
  quente, a cor acima do alfa e 20000 arquivos estragados ao acaso. O
  mesmo programa escreve o tema de mentira (dois temas que se herdam em
  laço, um que falta, dois tamanhos, um animado, um arquivo cortado, um
  nome antigo); a seção 17 do `tests/moldura.sh` e o
  `tests/cursor-cliente.c` conferem o tema na moldura, o serial, a forma,
  o nome antigo, o estragado e o que falta caindo na seta, a animação nas
  fotos, o `set_cursor` depois, o aparelho inerte, os dois
  `invalid_shape`, a borda da janela, a escala 2 e `XCURSOR_SIZE`
  pegando a imagem de 48 e o tema que não existe. As seções 1 a 16 rodam
  com `XCURSOR_THEME=nenhum` (a seta, que as fotos conferem).

**A 4.0, parte 5: uma troca de quadro por monitor, várias placas e os
monitores que chegam e saem.**

- *Uma saída por monitor* (`app/lume-motor/saida.c`, `saida.h`): o quadro
  largo da fase 3 saiu. Cada monitor é uma `saida_tela` com o seu id (o
  mesmo enquanto ela existir), o seu modo, o seu CRTC e o seu caminho
  (abaixo). Um contexto EGL só, na placa principal; uma tela dela tem a
  sua superfície GBM do tamanho do modo e a sua EGLSurface, e
  `motor_saida_alvo` faz dela a corrente (`eglMakeCurrent`; sem
  `EGL_KHR_surfaceless_context`, uma superfície pequena de reserva segura
  o contexto quando nenhuma tela dela está). `motor_saida_trocar_tela`
  manda o quadro de uma tela só: o primeiro liga o modo
  (`drmModeSetCrtc`), os outros vão com `drmModePageFlip` e o evento, cujos
  dados são o id da tela e uma geração. `motor_saida_eventos_placa` lê o fd
  de uma placa e devolve as telas cuja troca terminou, com a sequência e o
  horário do vblank de cada uma. Cada tela guarda o buffer na tela e o
  pendente: o anterior só é solto quando o seguinte chega. Uma troca que
  ficou no ar quando a sessão saiu para outro terminal (ou a tela apagou)
  é esquecida por `motor_saida_religar` (a geração muda e o evento dela,
  se ainda vier, não conta); o modeset seguinte espera ela terminar e
  solta o buffer dela. Sem tela, um framebuffer comum por tela.
- *O ritmo de cada tela* (`desenho.c`): a cena continua num espaço lógico
  só, mas cada tela tem o seu quadro, o histórico da viscosidade (os dois
  framebuffers do pingue-pongue, do tamanho dela) e o dt entre os quadros
  dela. Uma mudança agenda todas; cada uma desenha assim que a troca
  anterior dela termina (`desenho_virou`), sem esperar as outras; sem
  tela, o relógio de 1/hz da tela faz o papel da troca
  (`saida_ritmo_falta`). O que é de qualquer quadro (em que tela está cada
  janela, as peças do motor) roda uma vez, no primeiro quadro depois da
  mudança, seja de que tela for.
- *O que espera a troca da tela certa:* o `wl_surface.frame` sai depois do
  quadro da tela principal da superfície (a de maior área dela; sem tela
  ainda, a do ponteiro); o `presented`, no horário da troca daquela tela,
  com o refresh dela; o `locked`, quando todas as telas já trocaram um
  quadro bloqueado; a captura de uma tela, do histórico dela; o plano do
  cursor, por CRTC, na placa da tela.
- *As placas* (`main.c`, `saida-contas.h`): na partida, `/dev/dri/card0` a
  `card7` pelo `assento_abrir` (as que não são KMS ficam de fora). A
  principal (`saida_placa_principal`): a da chave `placa = cardN`, se
  abriu; senão a de boot; senão a primeira com monitor; senão a primeira.
  A de boot, no FreeBSD: `hw.pci.default_vgapci_unit` dá a unidade do
  `vgapci`, `dev.vgapci.N.%location` dá o `dbsf=pciD:B:S:F` dela, e
  `saida_dbsf_casar` o compara com o PCI da placa DRM (`drmGetDevice2`);
  no Linux, `/sys/class/drm/cardN/device/boot_vga`. `--dispositivo` abre
  uma placa só, como antes. Se as várias não abrem, cada placa sozinha.
- *O caminho de cada tela* (`saida_caminho_escolher`, no `--estado` em
  `saidas=NOME@cardN:CAMINHO:HZ:QUADROS`): `propria` na principal;
  noutra placa, a própria placa desenharia se o mesmo contexto servisse
  nela (um EGLContext não passa de um EGLDisplay a outro: o motor não
  tenta); senão `importar`, se o teste de importação da placa passou
  (uma vez por placa: um buffer de 16x16 da placa da tela,
  `gbm_bo_create` com `SCANOUT | LINEAR` ou só `LINEAR`, exportado com
  `gbm_bo_get_fd`, importado na principal como EGLImage pelo
  `EGL_EXT_image_dma_buf_import`, com o modificador linear se houver
  `EGL_EXT_image_dma_buf_import_modifiers`, pintado de vermelho por ela e
  lido de volta pela placa com `gbm_bo_map`); senão `copiar`. Importar: os
  dois buffers da tela são da placa dela, cada um importado como
  renderbuffer (`glEGLImageTargetRenderbufferStorageOES`) e com o
  framebuffer do KMS na placa dela (`drmModeAddFB2`); a tela desenha num
  framebuffer da principal, e na troca uma cópia pela GPU
  (`glBlitFramebuffer`, virada: no buffer da tela a primeira linha é a de
  cima) leva o quadro ao buffer importado, com `glFinish` antes da troca
  (entre placas, a cerca implícita do dmabuf nem sempre existe). Se a
  placa da tela recusar mostrar o buffer importado (o modeset ou a troca;
  o teste não liga o modo), a tela passa a copiar, e a placa também.
  Copiar: dois buffers burros (`DRM_IOCTL_MODE_CREATE_DUMB`, `mmap`) na
  placa da tela; `glReadPixels` lê o quadro e a CPU o vira e troca o R
  com o B (XRGB8888). Funciona também numa placa sem GBM (o cursor dela
  então é pintado). Os buffers dos programas (`dmabuf.c`) continuam
  importados só na principal.
- *A falha de uma placa:* uma troca que falha (fora a falta do "master"
  na troca de terminal) marca a tela, que sai da moldura no laço logo
  depois, como um monitor tirado, com uma linha no stderr; a última tela
  nunca sai.
- *Monitores que chegam e saem* (`telas.c`): o aviso vem do devd no
  FreeBSD (o mesmo socket de fluxo que o lume-eventos lê,
  `/var/run/devd.pipe` ou `LUME_MOLDURA_DEVD`, as linhas `!system=DRM`;
  uma linha cortada entre duas leituras espera o resto), do uevent do
  kernel no Linux (o netlink, `SUBSYSTEM=drm` e `HOTPLUG=1`, sem o udev),
  ou de `lume-moldura --telas reler`. Uns 300 ms depois do aviso, a moldura
  relê os conectores de todas as placas (`motor_saida_conectores`) e
  compara com as telas (`saida_diferenca`: a placa, o conector, o modo e o
  modelo; outro monitor no mesmo conector é outra tela). As que saíram
  saem primeiro (o CRTC delas fica livre para o monitor novo; a última
  espera a nova entrar); as novas entram à direita. Uma tela nova: a saída
  no motor, o quadro e o histórico dela, o `wl_output` e o `xdg_output`.
  Uma que sai: as janelas dela vão para a primeira tela no mesmo lugar
  proporcional (maximizadas e em tela cheia de novo), as das telas à
  direita andam com a tela delas, as superfícies recebem `leave`, as
  camadas dela recebem `closed`, a superfície de bloqueio dela é
  descartada e o bloqueio continua nas outras, as capturas dela param, o
  plano do cursor dela fica vazio, o global do `wl_output` é retirado
  (`wl_global_remove`, destruído 5 s depois) e os recursos dos clientes
  ficam inertes; as outras telas mandam a posição nova. O motor desliga o
  CRTC dela (o modeset espera uma troca no ar terminar) sem ler os
  eventos da placa, para os das outras telas chegarem a quem os espera.
- *O teste:* `tests/telas-contas.c` (as contas puras de `saida-contas.h`:
  a placa principal, o `dbsf`, o caminho, o ritmo, a diferença entre duas
  leituras); a seção 18 do `tests/moldura.sh`: duas telas de 60 e 20 Hz
  (`--sem-tela LxA:HZ`) contam os quadros cada uma no seu ritmo, os
  retornos de quadro de uma janela vêm no ritmo da tela dela, e
  `--telas mais` e `--telas menos` (telas de mentira) põem e tiram telas
  com os eventos certos (`tests/telas-cliente.c` no modo `ritmo`,
  `tests/camadas-cliente.c --hotplug`); `tests/vkms.sh` liga a moldura no
  DRM de verdade se o runner tiver o vkms (os quadros, a troca de página,
  o plano do cursor, a foto, `telas reler`), e pula e passa sem ele.
- *O que falta:* a própria placa de outra tela nunca desenha (um contexto
  por placa); importar ainda copia pela GPU em vez de desenhar direto no
  buffer importado (o quadro sairia de cabeça para baixo sem virar a
  vista da tela); o dano por tela (qualquer mudança redesenha todas, cada
  uma no seu ritmo); os buffers dos programas importados só na principal
  (o feedback do linux-dmabuf diz só ela como a placa que desenha, e a
  tela cheia direto só vai nos monitores dela). O caminho do DRM com duas placas
  não rodou numa máquina de verdade.

## O registro de serviços e a recuperação (2.8)

Duas ideias do sistema do Nintendo 3DS, tiradas só da documentação pública
(o clean room do projeto; nenhum código, formato ou nome de lá):

- **Serviços pedidos pelo nome.** No 3DS, um programa pede um serviço ao
  gerente de serviços e só recebe os da lista dele; se o serviço ainda não
  subiu, o pedido espera. No LumeBSD, o vigia faz isso: um serviço com
  `registro` (o socket onde ele atende), `acesso` (todos, `grupo:` ou
  `usuario:`) e `sob_pedido` atende `pedir NOME SEGUNDOS` no
  `/var/run/vigia.sock`. O vigia confere o usuário e os grupos do processo
  (`LOCAL_PEERCRED`), sobe o serviço se preciso, espera ele atender,
  conecta, diz ao serviço quem é o cliente (a primeira linha; só o root
  conecta ali) e entrega o socket ligado (`SCM_RIGHTS`). Acaba a corrida
  da ordem do boot. `vigia registro` e `vigia pedir` no terminal.
- **O modo de recuperação.** O 3DS tem um modo de boot à parte que só
  configura e atualiza. Aqui, `L` no menu do carregador ("Recuperar o
  sistema") marca `lume.recuperacao=1`, e o `rc.d/lume_recuperacao`, antes
  da rede e do vigia, abre o `lume-recuperar` no console: voltar para outro
  ambiente de boot (a versão anterior), voltar o sistema para uma foto da
  máquina do tempo, conferir o disco, atualizar, um terminal de root;
  "Continuar o boot" segue normal. A atualização atômica (o ambiente de
  boot novo que vale para um boot e volta sozinho se a checagem de saúde
  falhar) o `lume atualizar` já fazia.

## O Recado (2.11)

O mensageiro: `app/lume-recado` (a janela, a linha de comando, o serviço e
o correio, num binário) e `app/comum/recado.h` (a criptografia e os
formatos, só o QtCore e a libcrypto da base). Nenhuma criptografia nova:
Ed25519, X25519, HKDF-SHA256 e ChaCha20-Poly1305 do OpenSSL, montados como
em protocolos conhecidos; `lume-recado --autoteste` confere tudo contra os
vetores dos RFCs 8439, 5869, 7748 e 8032.

**Quem é quem.** A identidade é uma Ed25519; o id, o SHA-256 dela; o PIN,
os 4 primeiros bytes do id (como o PIN do BlackBerry: só para achar e
mostrar). Quem confere a pessoa é o número de segurança (30 algarismos de
um SHA-256 dos dois ids, o mesmo nas duas pontas) ou o cartão inteiro
(`LUME-RECADO:`: a Ed, a chave de entrega, o nome, o correio, assinados).

**O envelope.** Cada mensagem é selada para a **chave de entrega** (X25519)
do destino: uma efêmera, HKDF com o destino e o id da chave, e
ChaCha20-Poly1305 com o cabeçalho como dado associado. Dentro, a Ed de quem
mandou e a assinatura dela sobre o cabeçalho e o corpo: quem carrega não
sabe de quem é, e ninguém manda em nome de outro (nem reaproveita a
assinatura para outro destino). A chave de entrega troca toda semana e
viaja dentro de cada mensagem; as velhas são apagadas depois de 90 dias
(o sigilo das mensagens antigas). Do lado de fora ficam só o destino, a
chave usada e a validade (14 dias).

**O canal.** Entre as máquinas (na rede local e com o correio): as duas
efêmeras, depois as identidades assinadas e cifradas com as chaves do
aperto de mão (o SIGMA-I do IKEv2 e do TLS 1.3); os quadros com
ChaCha20-Poly1305 e um contador por sentido. Quem escuta não vê quem fala
com quem. Dentro do canal, os dois lados fazem o mesmo: TENHO (os ids e
destinos que podem dar), QUERO, os envelopes, RECEBI e FIM.

**Os caminhos.**

- *A rede local.* Um anúncio UDP (broadcast, 47210) com uma marca do dia
  (SHA-256 do id e da data): só os contatos a reconhecem, e ela muda todo
  dia. Quem reconhece conecta na porta TCP (47211) e conversa. No modo
  visível ("Adicionar", 5 minutos), o anúncio leva o cartão, para os dois
  se adicionarem por perto.
- *O correio.* `lume-recado ser-correio PORTA` (ou `--correio`, sozinho):
  uma caixa por id, para quem já conectou; recebe de qualquer identidade
  (até 5000 envelopes por dia por remetente, 50 MB por caixa). O dono fica
  conectado (um TENHO a cada 4 minutos segura o caminho nos roteadores) e
  o correio avisa na hora. Os envelopes para um contato vão para o correio
  que está no cartão dele.
- *De mão em mão.* Os contatos (não os pedidos) dão uns aos outros o que
  carregam, até 50 MB e enquanto valer; o destino responde RECEBI, e quem
  mandou apaga o seu quando o ✓✓ volta.

**Os arquivos (2.12).** Um arquivo de até 20 MB vai em pedaços de 48 KB,
um envelope por pedaço (tipo ARQUIVO: o grupo, o id do arquivo, o índice,
o total, o tamanho, o SHA-256 do arquivo inteiro e o nome). Quem recebe
guarda os pedaços em `chegando/`, junta quando tem todos, confere o tamanho
e o SHA-256, e grava em `~/Downloads/Recado` só com o nome (sem caminho,
sem pontos no começo, sem caracteres de controle; um nome repetido ganha
"(2)"). O ✓ vem quando todos os envelopes saíram, e o ✓✓ quando o arquivo
inteiro chegou.

**Os grupos (2.12).** Um grupo é um id de 16 bytes, um nome, o
administrador (a Ed de quem criou) e os membros. A informação do grupo
(tipo GRUPO, com uma versão que só sobe) só vale se vier do administrador,
e um grupo novo só de quem é contato. Para cada membro ela leva a Ed, a
chave de entrega **assinada pelo próprio membro**, o nome e o correio: o
administrador não inventa chaves, e quem não é contato entra numa lista à
parte (não conversa pela rede local, não leva envelopes, não aparece nos
contatos). Cada mensagem do grupo é um envelope para cada membro (de fora,
ninguém sabe que é um grupo); uma que chega antes da informação do grupo
espera até um dia. O ✓✓ conta quem recebeu.

**O QR (2.12).** `app/comum/qr.h` gera o QR do cartão (o Model 2 da norma,
modo byte, correção M): os blocos com Reed-Solomon em GF(256), os padrões
fixos, o zigue-zague e a máscara de menor penalidade. Foi conferido módulo
a módulo contra o `qrcode` do Python (versões de 1 a 40, níveis L e M,
várias máscaras), e o teste lê o cartão de volta com o `zbarimg`. Para ler
um QR, a janela usa o zbar, se estiver instalado.

**O serviço** (`--servir`, que entra com a sessão) guarda tudo em
`~/.local/share/lume/recado` (700; a identidade e as chaves, 600) e atende
a janela e a linha de comando por um socket local, em JSON. Um recado de
quem não é contato vira um pedido: ele não conversa pela rede local nem
leva envelopes até ser aceito.

### As chamadas e o rádio (3.0)

- *A voz* (`app/lume-recado/voz.h`): só com um contato na rede local, pela
  sessão SIGMA-I que já existe. O convite, o tocar, o atender, o recusar e
  o desligar vão como quadros `Q_VOZ` da sessão; o áudio, num UDP à parte:
  20 ms de IMA ADPCM a 16 kHz (163 bytes), em ChaCha20-Poly1305 com as
  chaves tiradas (HKDF) de 32 bytes aleatórios de cada lado, trocados
  dentro da sessão cifrada, e do número da chamada; o número do pacote vai
  no nonce. Um colchão de 3 a 12 quadros segura a rede;
  um quadro perdido repete o anterior mais baixo. O microfone e a saída
  pelo OSS (`/dev/dsp`), ou pelo MediaKit quando ele está no ar. Ninguém
  atende em 45 segundos: chamada perdida; 15 segundos sem áudio: cai.
- *O rádio* (`app/lume-recado/lora.h`): um módulo LoRa no modo serial
  transparente (o E22 da Ebyte, a 9600 bauds). Cada envelope pequeno
  (até 2,5 KB; arquivos ficam fora) vai em pedaços de 160 bytes num quadro
  SLIP com CRC-16 (`Lr`, a versão, o tipo, os dados). Quem recebe monta,
  confere e devolve o ✓✓ assinado (Ed25519) pelo rádio; o envelope que já
  viu não entra de novo. Só vai pelo rádio o que não achou outro caminho
  (o contato não está perto), com o tempo no ar contado por hora para não
  passar do uso justo, e tenta de novo a cada 5 minutos, até 6 vezes.
- *Os testes* (`tests/recado-fase3.sh`): duas chamadas entre duas pessoas
  na mesma máquina, com tons de 440 e 660 Hz que o outro lado tem que
  ouvir (Goertzel), mudo e desligar; e três pessoas num "ar" simulado
  (`tests/lora-ar.py`, uma pty para cada rádio, 20% dos quadros
  perdidos), conferindo o ✓✓ pelo rádio e que nada passa em claro.

## A caixa dos apps (2.10)

Do 3DS (de novo só a documentação pública): cada programa declara o que
usa, e uma cópia que vem do sistema é o teto. Aqui, o manifesto é
`/usr/share/lume/loja/permissoes/APP.toml` (`nome`, `comando`, `desktop`,
`pastas`, `rede`, `gpu`, `som`, `camera`, `x11`, `dbus`, `memoria`, `cpu`,
`processos`); a pessoa aperta em `~/.config/lume/permissoes/APP.toml`, e
só vale o que fica dentro do teto (o arquivo dela é aberto com
`O_NOFOLLOW` e só se for dela).

O `lume-caixa APP` pede ao vigia o serviço `caixa` (`acesso = todos`,
`sob_pedido`), manda o app, os argumentos, as variáveis da sessão que
podem entrar e a entrada e a saída do terminal (`SCM_RIGHTS`). O serviço
(`lume-caixa --servir`, root; só o vigia conecta, e é ele quem diz o
usuário) monta, num processo por caixa, em
`/var/run/lume-caixa/lume-UID-APP-PID`:

- o `/` por nullfs, só para leitura e `nosuid`;
- um devfs com o conjunto de regras 4700 + 1 (placa de vídeo) + 2 (som) +
  4 (câmera): o mínimo (`null`, `zero`, `random`, `pts`...) e o que o
  manifesto libera;
- tmpfs no `/tmp`, no `/var/tmp` e no `/var/run` (com cópias dos hints do
  `ld-elf.so` e do `os-release`; os sockets do sistema ficam de fora);
- um tmpfs no pai da casa (as outras casas somem) e, na casa, a pasta
  própria do app (`~/.local/share/lume/caixas/APP`, criada pela pessoa);
- as pastas liberadas (pelo `user-dirs.dirs`), com `ro` para
  `:leitura`. O ponto de montagem passa pela pasta do app, que é da
  pessoa: cada pasta é montada antes num lugar só do root e depois, de
  dentro de um `chroot` na raiz da caixa, no lugar dela (um link plantado
  ali só leva para dentro da caixa);
- o `/tmp/.X11-unix` (com uma cópia do `.Xauthority`) e o
  `XDG_RUNTIME_DIR` (o Wayland e o som).

A jail (`jail_setv`): `ip4`/`ip6` `inherit` ou `disable` pela `rede`,
`enforce_statfs=2`, `children.max=0`, SysV compartilhado só com o X11. Os
tetos são regras do rctl (`memoryuse`, `pcpu`, `maxproc`) na jail, com
`kern.racct.enable=1` (o instalador põe no `loader.conf`). O app entra na
jail com o usuário e os grupos dele, menos `wheel` e `operator`, e o
ambiente limpo. Quando ele sai, ou o `lume-caixa` fecha a conexão, o
serviço tira a jail e as regras e desmonta tudo debaixo da raiz pelo fsid.

`lume caixa ligar APP` (a loja chama ao instalar) copia o atalho do app
para `/var/db/lume/caixas/applications` com o `Exec` trocado; o
`/etc/profile.d/lume-caixa.sh` põe essa pasta na frente do
`XDG_DATA_DIRS`, e o menu acha a cópia antes do original.

Ainda não há o Capsicum dentro dos apps. Pelo Wayland, o app na caixa
não vê a captura de tela, a lista das janelas, o bloqueio, as camadas nem
a ociosidade (o `lume-moldura` pergunta a jail de cada cliente).

### O seletor de arquivos (2.13)

O app na caixa só vê as pastas do manifesto, mas "Abrir" e "Salvar"
mostram as da pessoa: a janela é do `lume-portal`, com o usuário, fora da
jail. Se o app desenha na tela (`x11`) e não fala com o D-Bus da sessão
(`dbus = false`), o serviço da caixa, antes de abrir o app:

- escreve a configuração de um barramento só da caixa
  (`/var/run/lume-portal.conf`, no tmpfs da caixa, do root): sem
  `servicedir`, então nada se ativa sozinho fora da jail;
- sobe o `dbus-daemon` com o usuário, ouvindo em
  `/var/run/lume-portal/bus` dentro da caixa (a pasta é do usuário; o pai é
  do root), e espera o endereço;
- sobe o `lume-portal` com o usuário (o ambiente gráfico da sessão, o
  barramento e um socket com o serviço no fd 3) e espera o "pronto": o
  nome `org.freedesktop.portal.Desktop` já é dele quando o app chega;
- abre o app com `DBUS_SESSION_BUS_ADDRESS` no barramento da caixa,
  `QT_QPA_PLATFORMTHEME=xdgdesktopportal` (ou `kde` com
  `PLASMA_INTEGRATION_USE_PORTAL=1`), `GTK_USE_PORTAL=1` e
  `GDK_DEBUG=portals`.

O `lume-portal` (Qt sem moc, um `QDBusVirtualObject`) atende o `OpenFile`
e o `SaveFile` (versão 3, os filtros, `multiple`, `directory`,
`current_name`, `current_folder`): responde o caminho do pedido
(`/org/freedesktop/portal/desktop/request/REMETENTE/TOKEN`), mostra o
`QFileDialog` e, para cada escolhido, pede ao serviço pelo socket
(`abrir CAMINHO` ou `salvar CAMINHO`, uma linha; a resposta `ok DENTRO` ou
`erro MOTIVO`). Depois manda o sinal `Response` com as URIs de dentro.

O serviço confere cada pedido num filho com o usuário da pessoa
(`realpath`, abre para ler e tenta para escrever; no salvar, escreve na
pasta) e põe o arquivo em `/var/run/lume-docs/N/` (o `/var/run` da caixa é
do root, então o app não mexe no caminho):

- um documento em que a pessoa escreve (até 64 MB) ou um arquivo para
  salvar vira uma cópia numa pasta do app (`N/` é do usuário: o Qt e o GTK
  salvam num temporário e renomeiam). A cada volta do laço o serviço olha
  as cópias; uma que mudou e ficou um segundo quieta volta para o arquivo
  de verdade, num filho com o usuário, por um temporário ao lado dele e
  `rename` (abre a cópia com `O_NOFOLLOW`). Quando o app sai, as que
  mudaram voltam na hora;
- uma pasta, um arquivo grande ou um só para ler é montado (nullfs de um
  arquivo só, `nosuid`, `noexec`, `ro` se a pessoa não escreve), e o
  serviço confere que o inode montado é o que o filho abriu. O nullfs ainda
  confere as permissões do arquivo de verdade.

Os argumentos do `lume-caixa APP ARQUIVO...` (o "abrir com" do Dolphin)
que são arquivos ou pastas que existem vão como `doc CAMINHO` e passam pelo
mesmo caminho; o app recebe o de dentro. No fim, o serviço desce o portal e
o barramento e desmonta tudo junto com a caixa. O teste
(`tests/portal.py`) sobe o barramento com a configuração tirada do
`lume-caixa.c` e um app Qt de verdade; numa caixa de verdade, o
`tests/sessao-portal.sh`.

### Os outros diálogos do sistema (3.0)

O mesmo `lume-portal` atende, além do seletor:

- `org.freedesktop.portal.Print` (v2): o `PreparePrint` mostra uma janela
  do sistema com as impressoras do CUPS (`lpstat -e`, a padrão de
  `lpstat -d`) e "Salvar em PDF", e devolve as escolhas no formato do GTK
  com um token; o `Print` recebe o documento por um fd, copia para um
  temporário fora da caixa e chama `lp` (destino, cópias, páginas, frente e
  verso, cor, paisagem), ou copia para o PDF escolhido. O app nunca vê as
  impressoras nem a rede;
- `org.freedesktop.portal.Screenshot.PickColor`: um `QColorDialog` nas
  cores do Papel (a foto da tela fica recusada);
- `org.freedesktop.portal.OpenURI` (v3): só `http`, `https` e `mailto`,
  depois de perguntar (com "sem perguntar" por app, em
  `~/.config/lume/portal.conf`); o `OpenFile` copia o arquivo do fd para
  `~/.cache/lume/portal/APP/`, só para ler, recusa os que rodam código
  (`.desktop`, scripts, executáveis) e abre pelo `xdg-open` de fora;
- `org.freedesktop.portal.Settings` (v2): o `color-scheme` e a cor de
  destaque lidos do `kdeglobals`, com o `SettingChanged` quando o tema
  muda.

Dentro da caixa, o `PATH` começa em `/usr/libexec/lume-caixa`, onde o
`xdg-open` e o `xdg-email` são `lume-portal --abrir`, e `BROWSER` aponta
para ele: um app que só sabe chamar o `xdg-open` também passa pelo portal.

## A luz ambiente (3.0)

O `lume-eventos` lê a luz a cada 5 segundos (`luz_intervalo`): o
`luz_sysctl` da configuração ou o primeiro que existir entre os sensores
que o FreeBSD tem (`dev.asmc.0.light.left`, `hw.acpi.als.lux` e outros),
ou a saída de um `luz_comando`. Uma média móvel tira os picos; o nível
(escuro, meia-luz, interno, claro, sol) muda com 25% de folga, e cada
mudança é o evento `luz-mudou` (sem aviso na tela, só os ganchos e o
barramento). Com `brilho_auto = sim`, o brilho segue a luz numa curva
logarítmica entre `brilho_min` e `brilho_max`, pelo `backlight(8)`, no
máximo 10 pontos por passo; se a pessoa mexe no brilho, o automático para
por 10 minutos. Sem sensor, olha de novo a cada minuto.

## Os eventos do sistema (2.13)

O `lume-eventos --servir` entra com a sessão (a partida automática; um por
pessoa, pelo socket em `~/.cache/lume/eventos/barramento`). Ouve o
`/var/run/devd.pipe` (as linhas `!system=ACPI subsystem=Lid`,
`subsystem=ACAD`, `subsystem=CMBAT` e os `+`/`-` dos discos inteiros `da`,
`mmcsd` e `sdda`) e, a cada 30 segundos, lê pelo `sysctlbyname` a bateria
(`hw.acpi.battery.life`, `state`, `time`, `hw.acpi.acline`), as
temperaturas (`hw.acpi.thermal.tz*.temperature`, `dev.cpu.0.temperature`,
em décimos de kelvin) e o uso dos discos (`QStorageInfo`). Os limites vêm
de `~/.config/lume/eventos.conf`; cada evento só repete quando o estado
volta e cruza de novo.

Cada evento vai como uma linha JSON (as chaves em ordem) para quem disse
`ouvir` no socket, vira um aviso pelo `org.freedesktop.Notifications`
(sem ele, uma janelinha própria) e roda o gancho
`~/.config/lume/eventos/EVENTO` se ele for da pessoa, executável e ninguém
mais escrever nele, com `LUME_EVENTO`, `LUME_EVENTO_JSON` e uma
`LUME_CHAVE` por dado. No Plasma, com `avisos = auto`, a bateria, o
carregador, os pendrives e o disco ficam com os avisos dele (o PowerDevil
e o Device Notifier). O teste (`tests/eventos.sh`) usa um devd de mentira
(`tests/devd-falso.py`) e um sysctl num arquivo.

A sessão do `lume-moldura` (`--sessao`) roda a partida automática do XDG
(`~/.config/autostart`, depois `XDG_CONFIG_DIRS`; o primeiro nome ganha;
`Hidden`, `OnlyShowIn`/`NotShowIn` com `Lume`, `TryExec` e
`X-GNOME-Autostart-enabled`), e é por ela que o MediaKit, o Recado e os
eventos entram.

## O MediaKit (2.7)

Como o Media Kit do BeOS, um servidor (`lume-midia`, um por sessão) que
roda um grafo de nós numa thread de tempo real. No FreeBSD ele é só mais um
programa no `/dev/dsp`: os vchans do kernel misturam o que ele toca com o
resto (o navegador, os vídeos), e nada muda para quem não usa o servidor.

**O período.** A thread pede `SCHED_FIFO` (um usuário comum consegue pelo
grupo `realtime` do `mac_priority(4)`, que o `lume tema integrar` carrega
e onde põe quem é do `wheel`) e, a cada 128 quadros a 48 kHz (2,7 ms),
calcula a saída de cada nó uma vez (recursivo, com proteção contra ciclos),
soma o que entra na saída e escreve na placa: dois fragmentos de um
período no OSS (`SNDCTL_DSP_SETFRAGMENT`), em 32 bits. O `write` que
bloqueia é o relógio. Sem placa (ou com `LUME_MIDIA_SAIDA`), um `.wav` no
ritmo do `clock_nanosleep` absoluto: é como os testes rodam no CI.

**Os nós.** `tocar` (um app, pelo anel), `gravar` (um app recebendo a
mesa), `gerador` (um tom), `mesa` (soma), `saida` (a placa) e `gravador`
(um `.wav`). Cada um tem volume (0 a 4) e mudo na saída e publica o pico do
período (o medidor). `LIGAR A B` põe a saída de A na entrada de B. Os nós
de um app saem quando a conexão dele fecha. O grafo é protegido por um
mutex que os pedidos seguram só o tempo de mudar um campo; os nós tirados
vão para um lixo que a thread de tempo real esvazia no período seguinte
(nenhum anel some no meio de um período).

**O anel** (`app/comum/midia.h`). O app cria a memória (`memfd_create`),
põe o cabeçalho e a passa ao servidor junto do pedido (`SCM_RIGHTS` no
socket Unix de `$XDG_RUNTIME_DIR/lume-midia`). Um produtor e um consumidor,
com contadores de 64 bits que só crescem (`escrito`, `lido`): a thread de
tempo real lê o que há e completa o período com silêncio, sem esperar.

**O relógio.** A cada período, o servidor publica em cada anel o marco
(o quadro `lido` no começo do período e o instante em que ele toca: depois
do `write`, mais o que a placa ainda guarda, `SNDCTL_DSP_GETODELAY`), e
guarda os dos últimos 64 períodos (170 ms), sob um seqlock. Como o período
toca o que o anel tem e completa com silêncio, a conta quadro -> instante
não é uma reta: o app usa o marco do período que leu o quadro. O teste do
CI escreve um impulso, acha-o no `.wav` da saída e confere que ele tocou no
instante que o servidor disse (erro de 0 ms) e uns 5 ms depois de escrito
(dois períodos). Na máquina virtual (o OSS com uma placa HDA emulada), o
QEMU grava o que a placa tocou (`wavcapture`) e `tests/midia-som.py`
confere os tons, dois servidores juntos e um `.wav` de 44,1 kHz, sem
buracos; lá a placa guarda de 8 a 11 ms (o buffer dos vchans, que
`hw.snd.latency` controla).

## Os Replicants (2.6)

No BeOS, um replicante é uma vista de um app (arquivada num `BMessage`)
que outro app, ou a área de trabalho, hospeda viva. Aqui o replicante é o
próprio app rodando num modo pequeno (`lume-numeros --replicante r1`): o
código é o do app, num processo dele, e a mesa só guarda e supervisiona.

A mesa é um arquivo (`~/.config/lume/mesa`, um `QSettings` em INI): um
grupo por replicante, com o app (só `lume-*`), os dados (o que mostra: no
Números, `grafico ARQUIVO N`; nas Finanças, `indicadores`; no Mercados,
`cotacao ATIVO...`) e o lugar. Quem mexe nela (o `lume-mesa`, o replicante
que guarda o lugar, o app que põe um novo) trava com um `QLockFile`.

O `lume-mesa` (uma por sessão, pelo `QLockFile` `mesa.rodando`) roda um
`QProcess` por replicante e vigia o arquivo e a pasta: um replicante novo
começa, um tirado recebe o SIGTERM. Um que sai sem estar fora da mesa caiu
e volta (depois de 1, 2, 3... segundos); mais de cinco quedas num minuto e
ele fica parado. O SIGTERM da mesa (o fim da sessão) passa pelo laço do Qt
(um par de sockets) e leva os replicantes junto.

A janela (`JanelaReplicante`, em `app/comum/replicante.h`) é sem borda e
`WindowStaysOnBottomHint`; no X11, ela pede ao KWin, por mensagens de
cliente ao root, `_NET_WM_STATE_SKIP_TASKBAR`, `_SKIP_PAGER`, `_BELOW` e
`_NET_WM_DESKTOP` = todas. O xcb é aberto na hora (`dlopen` da
`libxcb.so.1`, pela conexão que o `QNativeInterface::QX11Application` do
Qt dá): nada a compilar contra ele, e nada a fazer no Wayland. Arrastar e
mudar de tamanho são do gerenciador de janelas (`startSystemMove` e
`startSystemResize`), e o lugar é gravado 0,6 s depois de parar.

O gráfico vinculado é o replicante dentro de outro app. Os Números põem na
área de transferência, junto do gráfico, de onde ele veio
(`application/x-lume-grafico-vinculo`: `ARQUIVO#N`). O Páginas guarda o
vínculo numa propriedade do formato da imagem; o Palco, no nome do objeto.
Nos arquivos, ele vai no nome do gráfico (`lume-vinculo:ARQUIVO#N`: o
`name` do `wp:docPr` e do `p:cNvPr`, o `draw:name` do ODF), que o Word, o
PowerPoint e o LibreOffice guardam. Os dados de agora vêm do próprio
`lume-numeros --copiar-grafico ARQUIVO N`, num processo (o Páginas e o
Palco não leem planilhas); a `VigiaVinculos` olha as planilhas (e as
pastas: os Números gravam num arquivo novo e trocam).

## Ícone de rede

O `lume-rede` (C++/Qt, na bandeja) fala com o wpa_supplicant pelo socket de
controle, o mesmo protocolo do `wpa_cli`, aberto ao grupo `wheel`
(`ctrl_interface_group`): conectar não pede a senha do administrador. A
senha vira a chave (PBKDF2-HMAC-SHA1, como o `wpa_passphrase`) no próprio
app; redes WPA3 usam o `sae_password`. Preparar a placa (`wlans_*` no
rc.conf) é do `lume wifi preparar`, pelo pkexec, e o serviço `lume_wifi`
cria o `wlan0` no boot.

## Vídeo AMD

`lume video` reconhece as placas pelo fabricante (0x1002) e escolhe o
driver pelo nome do chip: `radeonkms` até a geração Sea Islands (Tahiti,
Hawaii, Kaveri e as TeraScale), `amdgpu` dali em diante. Os firmwares
(`gpu-firmware-amd-kmod-*` e `gpu-firmware-radeon-kmod-*`, uns 36 MB) vão
no pendrive e o instalador só os copia para computadores com AMD. Com
processador AMD, o `loader.conf` carrega o `amd-ucode.bin` e o `rc.conf`, o
`amdtemp`.

## A .iso

`montar pendrive --iso` gera, do mesmo stage, uma `.iso` híbrida: El
Torito para BIOS (`cdboot`) e UEFI (um ESP FAT12 de 2 MB, como o do
FreeBSD), e um GPT na área de sistema (com o `isoboot` e o ESP) para
gravar num pendrive. A raiz é o cd9660, só de leitura (`root_rw_mount=NO`);
o arquivo `/etc/diskless` faz o `rc.initdiskless` do FreeBSD levar `/etc`,
`/var`, `/root`, `/mnt` e `/media` para a memória (`/conf/base/*/remount`
e `md_size`), e o `/tmp` vai para um tmpfs. O instalador deixa de fora o
disco com o rótulo `iso9660/LUMEBSD`.

## Identidade e compatibilidade

`uname -s` diz `LumeBSD` e `uname -r` diz `1.1-FAROL`. O ABI dos binários
continua o do FreeBSD 15.1, então os pacotes oficiais funcionam como estão.

O que olha a versão do sistema precisa saber do FreeBSD por baixo:

- **pkg**: `usr.sbin/pkg` aponta as versões `FAROL` para o repositório
  `quarterly` da release.
- **ports**: o `/etc/make.conf` do sistema instalado e a forja passam
  `OPSYS=FreeBSD`, `_OSRELEASE`/`UNAME_r=15.1-RELEASE` (calculado do
  `kern.osreldate`) e `UNAME_s=FreeBSD`. O `uname(1)` respeita essas
  variáveis, e os ports as repassam a cada compilação, então o `configure`
  dos programas vê `amd64-portbld-freebsd15.1`.
- **compilação à mão** fora dos ports:
  `env UNAME_s=FreeBSD UNAME_r=15.1-RELEASE ./configure`.

## forja

A forja é um script sh sobre `pkg` e a árvore de ports:

- **binário por padrão**: `forja instalar X` usa o pacote oficial;
- **opções por pacote** em `/etc/forja/opcoes` (`editors/nano -NLS`) e
  globais no `forja.conf`, viram `<OPTIONS_NAME>_SET/UNSET` num `make.conf`
  próprio (`/var/db/forja/make.conf`);
- um pacote com opções é **compilado** da árvore; dependências diretas vêm
  em binário (as que também têm opções são compiladas antes); o resultado
  ganha a anotação `forja_opcoes` e um `pkg lock`, para a atualização
  binária não desfazer a escolha;
- **`forja atualizar`**: cria um ambiente de boot (`bectl`), tenta
  atualizar a árvore (git, ou tarball; se falhar, segue com a que tem),
  `pkg upgrade` e recompila o que mudou de versão ou de opções (o
  `--newuse` do Portage);
- **mundo** (`/var/db/forja/mundo`): o que você pediu, como o `@world`.

## vigia

Daemon em C com um laço `kqueue`: é pai de cada serviço, sabe na hora
quando um cai, reinicia com espera crescente e põe em manutenção depois de
5 quedas seguidas. Cada serviço roda numa classe de login `v-<nome>`, que
dá a visão do serviço inteiro (soma de memória/CPU de todos os processos) e
os limites via RCTL. Sockets sob demanda: o vigia abre a porta e cria um
processo por conexão (como o `inetd`). Desde a 2.8, o registro de serviços
(`pedir`, veja "O registro de serviços e a recuperação"). Manuais:
`vigia(8)`, `vigia.conf(5)`, `lume-assento(8)`.

## Tema Papel

`lume tema papel` grava padrões do sistema em `/usr/local/etc/xdg` (vale
para quem não mexeu nas próprias configurações): esquema de cores,
fontes IBM Plex, animações do KDE em zero, o compositor OpenGL com o filtro
e-ink e o refresh de e-ink ligados (veja "A tela de papel"), Look-and-Feel
`org.lumebsd.papel`, tela de login e de bloqueio, perfil do Konsole e GTK.
Os ícones `lume-papel` são gerados na hora a partir do Breeze, trocando
cada cor dos SVG pela sua luminância. `lume tema padrao` desfaz tudo.

## Testes

`tests/teste-pendrive.py` conversa com o sistema pelo console serial do
QEMU (UEFI/OVMF, disco NVMe de destino):

| Fase | O que faz |
|---|---|
| `fumaca` | boota o pendrive sem gravar nada nele e confere os comandos |
| `ajustar` | entra como root no sistema instalado e roda comandos (`AJUSTES`); com `LUME_REINICIAR=1` atravessa reboots e pânicos (usado nos testes de atualização) |
| `aovivo` | `lume hardware`, `lume video`, instalação completa com desktop |
| `instalado` | senha do disco, assistente, ZFS/GELI/bectl, SDDM |
| `desktop` | login gráfico, teclado, fotos da tela (Plasma, Konsole, Dolphin) |
| `forja` | binário, compilação com opções, `forja atualizar` |

Os comandos de `ajustar` de cada recurso ficam em `tests/sessao-*.sh` (a
caixa: `tests/sessao-caixa.sh`).

No CI ([`.github/workflows`](../.github/workflows)):

- **Verificar**, a cada push, em poucos minutos: os patches aplicam no
  commit fixado e no topo do `releng/15.1`, `fonte/` bate com eles,
  `sh -n` + `shellcheck` nos scripts, Python e manuais (`mandoc`).
- **Build completo**, sob demanda e todo dia 1º: compila tudo, boota a
  imagem no QEMU (fase `fumaca`), guarda a imagem como artefato e, se
  pedido, publica a Release.

As fases longas (`aovivo` a `forja`) precisam de um espelho de pacotes
(`LUME_REPO_URL`) e de horas sem KVM; foram rodadas à mão, e as sessões
estão em `docs/`.
