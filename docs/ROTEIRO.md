# Roteiro: LumeBSD 2.0, 2.x e 3.0

A lista de Kalel para o primeiro update grande, e as decisões tomadas
(novembro de 2026).

Depois da 3.0, os recursos estão congelados até a 4.0: a 3.x é a beta, e o
caminho até o meio dela está em [ROTEIRO-BETA.md](ROTEIRO-BETA.md). O que
aparece em "3.x" abaixo volta na 4.0.

## 2.0

| Item | Como |
|---|---|
| **Identidade visual própria** | o farol do LumeBSD no carregador de boot, no splash, no SDDM, na tela de bloqueio, no botão do menu e em "Sobre o sistema"; nenhum logo do KDE à vista |
| **Wi-Fi sem Python** | um app nosso em C++/Qt na bandeja, no lugar do networkmgr (a única peça visível em Python ao nosso alcance) |
| **Abas e empilhamento de janelas** | como no BeOS e no Haiku (lá ficam no servidor de janelas, o app_server, não no kernel); aqui, fase 1, como plugin do KWin |
| **Atributos de arquivo na interface** | como no BFS: atributos estendidos no ZFS e no UFS (`extattr`), com os nomes do KDE (o painel de informações do Dolphin, F11, mostra e edita as etiquetas, a nota e o comentário; na lista, as colunas); `lume atributo` em C para ler, gravar e procurar; a janela de atributos no botão direito do Dolphin; consultas salvas em arquivos `.consulta`, que procuram de novo com dois cliques |
| **lume-motor e lume-tinta juntos** | o motor vira biblioteca (`liblume-motor`, `/usr/include/lume`); as contas do papel (`papel.glsl`) e as cores (`papel.h`) são uma fonte só para o motor e o filtro do KWin |
| **Ferramentas de build sem Python** | `ferramentas/*.py` reescritas em Rust: um programa, `lume-montar`, com subcomandos (`ferramentas/montar`) |

Situação: os seis itens saíram na 2.0 (13 de novembro de 2026).

## 2.1: o que a 2.0 deixou pela metade

| Pendência da 2.0 | Como ficou |
|---|---|
| Trocar o tema desfazia as pilhas de janelas | no X11 o KWin recria todos os efeitos a cada `reconfigure`; o `lume_abas` que sai guarda os grupos numa propriedade do processo do KWin, e o que entra os retoma |
| As colunas Etiquetas e Comentário do Dolphin ficavam vazias | o Dolphin só lê os atributos de cada arquivo com a indexação do Baloo "ligada": fica ligada, sem pasta nenhuma para indexar |
| A procura não se atualizava | consultas ao vivo, como no BeOS: `lume atributo procurar -v` vigia as pastas com o inotify do kernel (que avisa quando um atributo muda) e diz o que entra e o que sai; a janela de procura usa esse modo |

Sobre o Python: o sistema do LumeBSD (os comandos `lume`, o rc, os apps) não
usa Python. Ele chega à máquina como dependência de pacotes de terceiros (o
KWin, o plasma-workspace, o glib, o LibreOffice) e do networkmgr; tirá-lo de
vez pediria recompilar o KDE, e ele voltaria com os kits de ciências.

## 2.2: o editor de texto

O **Páginas** (`app/lume-paginas`, C++/Qt sem moc): a folha na tela, com a
paginação do próprio `QTextDocument`; o painel Formatar e Folha; os modelos
(ABNT, plano de aula, relatório, carta, currículo); leitores e gravadores
próprios de `.odt` e `.docx` (o zip pelo zlib da base, o XML pelo
`QXmlStreamReader`), testados contra o LibreOffice nos dois sentidos; PDF
com os números de página.

## 2.3: a planilha

Os **Números** (`app/lume-numeros`, C++/Qt sem moc): o analisador e o
cálculo das fórmulas próprios (com os nomes do Excel em português e em
inglês, e o dialeto do ODF), a grade sobre um `QTableView` com os gráficos
por cima, os modelos (orçamento, notas, juros, fluxo de caixa,
indicadores), leitores e gravadores próprios de `.xlsx` e `.ods` (com os
gráficos), testados contra o LibreOffice nos dois sentidos; CSV e PDF.

## 2.4: as apresentações

O **Palco** (`app/lume-palco`, C++/Qt sem moc): o slide num
`QGraphicsView` (o texto se escreve direto nele, com o mesmo
`QTextDocument` que desenha), os temas do LumeBSD, os leiautes, as formas,
as imagens, os gráficos (gravados como gráficos de verdade, com a planilha
embutida no `.pptx` e o objeto de gráfico no `.odp`), as tabelas, as
animações de entrada e saída (por parágrafo, em ordem, um passo por
clique), o vídeo (Qt Multimedia), as transições, o modo de apresentação e a
tela do apresentador com as notas e o próximo clique, os modelos (aula,
seminário, conjuntura econômica, reunião), leitores e gravadores próprios
de `.pptx` e `.odp` (com a herança do mestre e do leiaute do PowerPoint),
testados contra o LibreOffice e o python-pptx; PDF.

## 2.5: o escritório junto

O gráfico copiado nos Números cola no Páginas e no Palco com os dados (um
formato próprio na área de transferência, `application/x-lume-grafico`, e
uma imagem para os outros programas). O desenho e os gráficos de verdade
do Office e do ODF ficam em `app/comum`, comuns aos três apps; o Páginas
grava o gráfico no `.docx` (com a planilha embutida) e no `.odt` (o objeto
de gráfico) e o lê dos dois. E o que arquivos de verdade do Word, do Excel e
do PowerPoint mostraram: listas numeradas que continuam, a linha de
cabeçalho que repete, os formatos de data do Excel, as margens internas das
caixas de texto.

## 2.6: os Replicants

Como no BeOS: pedaços vivos dos apps na área de trabalho e dentro de outros
apps. A mesa (`app/lume-mesa`) entra com a sessão e roda um processo por
replicante (o próprio app no modo `--replicante ID`), que guarda o lugar e
volta se cair; os primeiros são o gráfico dos Números (que se redesenha
quando a planilha é gravada), os indicadores das Finanças e as cotações do
Mercados. Dentro de outro app, o gráfico dos Números colado no Páginas e
no Palco fica vinculado à planilha (o vínculo vai no nome do gráfico no
`.docx`, `.odt`, `.pptx` e `.odp`) e se atualiza com ela.

## 2.7: o MediaKit

Um servidor de mídia nosso sobre o OSS (`app/lume-midia`), como o Media
Kit do BeOS: uma thread de tempo real (pelo grupo `realtime` do
`mac_priority`) processa a cada 2,7 ms um grafo de nós (os apps, geradores,
a mesa, a saída e gravadores); os apps entregam o som por anéis de memória
compartilhada sem trava. A mesa de som (`app/lume-som`) mostra as faixas e
o grafo, como o Cortex, e grava o que toca. A latência de um app fica em
uns 5 ms mais o que a placa guarda (no FreeBSD, `hw.snd.latency`).

## 3.0: os cinco do roteiro

Os diálogos padrão pelo portal para os apps na caixa (`app/lume-portal`:
imprimir pelo CUPS ou em PDF, escolher a cor, abrir um link com a
confirmação, abrir um arquivo como uma cópia só de leitura, e o tema pelo
Settings), a luz ambiente no `lume-eventos` (o sensor pelo sysctl ou por um
comando, o brilho pelo `backlight` e o evento `luz-mudou`), o Recado fase 3
(chamadas de voz na rede local, ADPCM num UDP cifrado com as chaves do
canal; e o rádio LoRa por um módulo serial transparente, com quadros SLIP,
o ✓✓ assinado e o tempo no ar contado), o compositor fase 3 (o `lume-motor`
liga todos os monitores da placa num quadro largo, um CRTC por monitor; o
`lume-moldura` arranja as telas, cada uma na sua escala, com o xdg_output,
o viewporter e o wp_fractional_scale) e mais contas nas Finanças (a renda
fixa com o IR, o IOF e a custódia; a história dos indicadores) e nos
Mercados (as operações da carteira, o preço médio, o imposto do mês das
ações e a evolução contra o Ibovespa).

## 2.13: os eventos e o seletor de arquivos

Do clean room do 3DS, o barramento de eventos (`app/lume-eventos`, um
serviço por sessão sobre o devd e o sysctl: avisos pelo servidor de
notificações, ganchos da pessoa e um socket com uma linha JSON por evento)
e o seletor de arquivos para os apps na caixa (`app/lume-portal`, o portal
FileChooser do freedesktop num barramento D-Bus só da caixa; o serviço da
caixa põe lá dentro só o que a pessoa escolhe, como uma cópia que volta ou
montado). A sessão do `lume-moldura` roda a partida automática do XDG.

## 2.12: o Recado, fase 2

Arquivos em pedaços de 48 KB (cada um no seu envelope, com o SHA-256 do
arquivo inteiro), grupos (um envelope para cada membro; a informação do
grupo só vale do administrador e leva a chave de entrega de cada membro,
assinada por ele), o cartão em QR (um gerador próprio em
`app/comum/qr.h`, conferido módulo a módulo contra outro gerador) e a base
no FreeBSD 15.1-p8, com o `newvers.sh` que não quebra a cada correção.

## 2.11: o Recado

O mensageiro do LumeBSD (`app/lume-recado`, Qt sem moc, a criptografia em
`app/comum/recado.h` sobre a libcrypto da base): um PIN por pessoa, como o
BBM; envelopes selados de ponta a ponta para uma chave de entrega que troca
toda semana; um canal SIGMA-I entre as máquinas; três caminhos (a rede
local, que se acha sozinha; um correio na internet, com a conexão aberta e
o aviso na hora; e de mão em mão, os contatos levando os envelopes dos
outros), com o ✓✓ voltando pelo caminho que houver.

## 2.10: as permissões dos apps

Do clean room do 3DS, o manifesto de permissões: cada app da loja com um
`APP.toml` (as pastas, a rede, a placa de vídeo, o som, a câmera e os
tetos de memória, processador e processos) abre pelo `lume-caixa`, numa
jail montada na hora pelo serviço `caixa` do vigia (nullfs, tmpfs, regras
do devfs e rctl), com uma pasta pessoal própria. A pessoa aperta mais, nunca
afrouxa. A loja liga a caixa ao instalar.

## 2.9: o compositor, fase 2

O `lume-moldura` fica pronto para o dia a dia: os programas do X11 pelo
Xwayland (com um gerente de janelas X da própria moldura e copiar e colar
entre o X e o Wayland), arrastar e soltar entre os programas, a escala 2
das telas de alta densidade e os buffers da GPU (dmabuf), sem cópia.

## 2.8: o compositor e o clean room do 3DS

O **lume-moldura** (`app/lume-moldura`, C): a fase 2 das janelas, um
servidor Wayland feito aqui (sem wlroots), sobre o `lume-motor` (o DRM/KMS
com a troca de quadros sem esperar), a libinput e o xkbcommon. A tinta do
e-ink em cada janela e a viscosidade no quadro inteiro; as molduras, as
abas (as pilhas, como no BeOS), o painel e o menu de programas desenhados
pelo motor. Entra como a sessão opcional "LumeBSD (experimental)"; o Plasma
continua o padrão.

Do clean room do sistema do Nintendo 3DS (só a documentação pública), duas
ideias: o **registro de serviços** no vigia (pedir um serviço pelo nome,
com a lista de acesso e a espera; o primeiro é o `assento`, que entrega a
placa de vídeo, o teclado e o mouse ao compositor sem root) e o **modo de
recuperação** no menu do boot. A atualização atômica (num ambiente de
boot novo, que volta sozinho se falhar) já existia.

## 3.1: o começo da beta

O congelamento dos recursos; o Build completo instala a imagem num disco e atualiza a versão anterior publicada antes de publicar; `lume relatorio` e a lista de teste do hardware; o touchpad I2C; o experimental marcado. Veja [ROTEIRO-BETA.md](ROTEIRO-BETA.md).

## 4.0 (o que era 3.x)


- **Office com a estética do iWork**: o editor de texto saiu na 2.2 (o
  Páginas, `app/lume-paginas`), a planilha na 2.3 (os Números,
  `app/lume-numeros`) e as apresentações na 2.4 (o Palco,
  `app/lume-palco`); na 2.5, o gráfico dos Números colado no Páginas e no
  Palco com os dados.
- **O compositor, fase 4** (a 3 saiu na 3.0: vários monitores e a escala
  fracionária): monitores em placas diferentes (o híbrido com NVIDIA),
  arrastar e soltar entre o X11 e o Wayland, os Replicants nele e, quando
  ele estiver maduro no hardware de verdade, virar a sessão padrão.
- **Mais do clean room do 3DS:** manifestos para mais apps da loja.
- **O Recado, fase 4:** chamadas pela internet (pelo correio) e arquivos
  pequenos pelo rádio.
- **lume-macho**: um módulo de kernel para o Mach-O (como o Linuxulator) e o
  dyld e a libSystem do Darling, para rodar programas do Mac de verdade.
