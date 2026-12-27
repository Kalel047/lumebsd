# LumeBSD 3.2 "Farol" (beta)

**A beta 2.** Correções e testes, sem recurso novo; o que falta para o meio da beta (a lista do notebook de referência) está em `docs/ROTEIRO-BETA.md`.

- **O cursor pela placa de vídeo na sessão LumeBSD (experimental):** mover o mouse não redesenha mais a tela inteira; só a posição do cursor muda. Sem tela, ou se a placa recusar, volta sozinho ao cursor desenhado. `lume-moldura --estado` mostra qual está em uso (`cursor=hardware` ou `software`).
- **Corrigido:** na sessão LumeBSD, os programas do X11 às vezes não abriam (o Xwayland saía com "Cannot write display number" e as janelas X não apareciam).
- **O teste antes de publicar entra no Plasma:** além de instalar e atualizar, o Build completo agora digita a senha na tela de login e confere que o Plasma e o KWin sobem.

# LumeBSD 3.1 "Farol" (beta)

**O começo da beta.** Nada de recurso novo até a 4.0: daqui até lá, correções e testes. O caminho até o meio da beta, em 31/12, está em `docs/ROTEIRO-BETA.md`.

- **Cada versão testada antes de sair:** o Build completo instala o pendrive novo num disco (com a cifra e o desktop) e atualiza a versão anterior publicada para a nova, confirma e volta, tudo no QEMU. A Release só é publicada se as duas provas passarem.
- **`lume relatorio`:** junta num arquivo o que é preciso para entender um problema (as versões, o computador, os drivers, a rede, a energia, os discos, as atualizações e o fim dos registros). Não leva senhas nem arquivos seus, e os endereços de rede saem trocados por x. Com `doas`, entram também os registros do sistema.
- **`lume relatorio hardware`:** a lista de teste do seu computador, com a parte automática já preenchida e os itens para marcar à mão (vídeo, Wi-Fi, som, touchpad, suspender, monitor externo, impressora, atualização). Os computadores testados ficam em `docs/hardware/`.
- **O touchpad I2C** dos notebooks novos (como os Dell Inspiron): se o driver não carregar sozinho, o LumeBSD carrega no boot, e o `lume hardware` avisa quando ele falta.
- **O experimental diz que é:** o Recado (a criptografia dele ainda não foi revisada por ninguém de fora) mostra "experimental" na janela e no menu, e a Ajuda explica. A sessão LumeBSD e o `lume-macho` continuam experimentais.
- **Corrigido:** ao trocar para o Papel noite, os programas da caixa podiam piscar o tema claro antes de escurecer (o aviso de tema lia o arquivo no meio da gravação).
- **Os problemas conhecidos** numa lista só (`docs/PROBLEMAS-CONHECIDOS.md`), e o README e o guia do pendrive com a versão certa.

# LumeBSD 3.0 "Farol"

**Os cinco que faltavam do roteiro.** Os diálogos do sistema para os programas na caixa, a luz ambiente, chamadas de voz e rádio no Recado, vários monitores na sessão do LumeBSD, e mais contas nas Finanças e nos Mercados.

- **Imprimir, escolher a cor e abrir um link pelo sistema:** um programa na caixa imprime sem ver as suas impressoras (a janela é do sistema, e dá para salvar em PDF), escolhe uma cor na paleta do sistema e abre um link no seu navegador, depois de perguntar. Um arquivo que ele manda abrir sai como uma cópia só de leitura, e os que rodam código (atalhos, scripts, programas) ficam de fora. O tema (Papel ou Papel noite) chega aos programas da caixa.
- **Brilho automático pela luz ambiente:** com um sensor de luz, o `lume-eventos` acerta o brilho da tela devagar, sem piscar, e para por 10 minutos se você mexer no brilho. O evento `luz-mudou` (escuro, meia-luz, interno, claro, sol) roda os seus ganchos, por exemplo para trocar para o Papel noite. Sem sensor, um comando seu pode dizer a luz (`luz_comando` em `~/.config/lume/eventos.conf`).
- **Chamadas de voz no Recado, na rede local:** "Ligar" na conversa, com os contatos que estão na mesma rede; a voz vai cifrada de ponta a ponta, direto de um computador ao outro. Atender, recusar, mudo e desligar, e a chamada fica na conversa ("Você ligou · 3:12").
- **Recado pelo rádio LoRa:** com um módulo LoRa no USB (os de 915 MHz, sem licença), os recados de texto vão longe sem internet nem rede, cifrados, com o ✓✓ voltando pelo rádio. `lume-recado lora /dev/cuaU0` liga. Arquivos não vão pelo rádio.
- **Vários monitores na sessão LumeBSD (experimental):** os monitores da mesma placa ficam lado a lado (a tela do notebook primeiro), o painel fica na principal, as janelas abrem na tela do ponteiro, e **Super+Shift+Esquerda/Direita** leva uma janela para o outro monitor.
- **A escala fracionária:** 1,25, 1,5, 1,75, para cada monitor (`escala = 1.5` ou `escala.HDMI-A-1 = 1.25` em `~/.config/lume/moldura`). Os programas que conhecem a escala fracionária (Qt 6.5 ou mais novo, GTK 4, Firefox) ficam nítidos pixel a pixel.
- **Finanças: os investimentos.** Um capítulo novo compara a poupança, um CDB, uma LCI ou LCA e o Tesouro (Selic, Prefixado e IPCA+) pelo mesmo prazo, com o IR, o IOF e a custódia, e mostra quanto sobra e quanto isso dá do CDI. E a história dos indicadores (Selic, IPCA, IGP-M, CDI, poupança, dólar) em gráficos de 1 a 20 anos.
- **Mercados: a carteira de verdade.** Compras, vendas e proventos (digitados ou importados do extrato de negociação da Área do Investidor da B3) dão o preço médio, o resultado de cada venda e o **imposto do mês das ações**, com a isenção de R$ 20 mil e o prejuízo de antes descontado. E os gráficos de onde está o dinheiro e da evolução da carteira contra o mesmo dinheiro no Ibovespa. `lume-mercados --carteira` mostra no terminal.
- O Plasma 6 com o tema Papel continua a sessão padrão; a sessão LumeBSD segue experimental até ser testada em mais hardware.
- Ainda não: monitores em placas diferentes (num notebook com NVIDIA, o monitor ligado só nela), chamadas pela internet e arquivos pelo rádio.

# LumeBSD 2.13 "Farol"

**Os avisos do sistema e o seletor de arquivos dos programas na caixa.** Mais duas ideias do sistema do Nintendo 3DS.

- **Os eventos do sistema** (`lume-eventos`): a bateria fraca, crítica ou carregada, o carregador, a tampa, o pendrive, o disco quase cheio e o computador quente viram um aviso na tela. No Plasma, o que ele já avisa sozinho continua com ele.
- **Os seus ganchos:** um programa em `~/.config/lume/eventos/tampa-fechada` (ou `bateria-fraca`, `pendrive-ligado`...) roda quando o evento acontece, com os dados no ambiente. `lume-eventos ouvir` mostra os eventos no terminal, e os programas ouvem pelo barramento.
- **O seletor de arquivos na caixa:** um programa da loja só vê as pastas do manifesto dele, mas "Abrir" e "Salvar" agora mostram todas as suas. Só o que você escolhe entra na caixa. A janela é do sistema, não do programa.
- **Salvar funciona como sempre:** o documento entra como uma cópia, e cada vez que o programa salva, a mudança volta para o seu arquivo. Os arquivos grandes (vídeos, imagens de disco) entram direto.
- **"Abrir com" também:** um arquivo aberto pelo Dolphin num programa da caixa entra do mesmo jeito.
- **A sessão LumeBSD (experimental) abre os programas da partida automática**, como o Plasma: o Recado, os eventos, os Replicants e o que você puser em `~/.config/autostart`.
- Ainda não: os diálogos padrão (imprimir, escolher a cor) pelo sistema, e a luz ambiente nos eventos.

# LumeBSD 2.12 "Farol"

**O Recado, fase 2: fotos e arquivos, grupos e o cartão em QR.** E a base passa para o FreeBSD 15.1 com as correções de segurança de dezembro.

- **Fotos e arquivos no Recado:** até 20 MB, pelos mesmos caminhos dos recados (a rede local, de mão em mão e o correio), em pedaços cifrados, e chegam iguaizinhos (o Recado confere). As fotos aparecem na conversa; o que chega fica em `Downloads/Recado`.
- **Grupos:** até 50 pessoas numa conversa, como uma turma. Quem cria põe e tira; qualquer um sai. Os membros não precisam ser contatos uns dos outros, e o ✓✓ aparece quando todos receberam ("✓ 2 de 3" antes disso).
- **O cartão em QR:** em "Meu PIN", para imprimir ou mostrar na tela; `lume-recado qr` mostra no terminal. Para ler um QR pela câmera ou de uma foto, o Recado usa o zbar (`doas pkg install zbar`).
- **FreeBSD 15.1-RELEASE-p8:** as correções de segurança de dezembro (os soquetes Unix e o SCM_RIGHTS, o ptrace, o pam_xdg, o krb5 1.22.3, o bsnmp, a camada Linux). E o LumeBSD não quebra mais a cada correção de segurança do FreeBSD.

# LumeBSD 2.11 "Farol"

**O Recado, o mensageiro do LumeBSD.** Como o BBM do BlackBerry: cada pessoa tem um PIN e conversa sem número de telefone nem cadastro. Diferente dele, ninguém no meio lê.

- **Pela rede local, sem internet:** na mesma rede (o Wi-Fi da escola, de casa, um cabo), os computadores se acham e entregam direto, mesmo com a internet caída, sem gastar o pacote de dados.
- **De mão em mão:** os contatos levam os recados dos outros, fechados, e entregam quando encontram quem deve receber. O colega que vai para a outra sala leva junto, sem conseguir ler.
- **Pelo correio:** um computador que a internet alcança guarda os recados até a pessoa buscar (`lume-recado ser-correio 47212`). Ele avisa na hora e gasta poucos megabytes por mês; não sabe o que dizem nem quem mandou.
- **Seguro:** criptografia de ponta a ponta com as peças padrão do OpenSSL da base (Ed25519, X25519, ChaCha20-Poly1305); a chave que abre os recados troca toda semana e as velhas são apagadas; cada recado vai assinado; quem escuta a rede não vê quem fala com quem.
- **Adicionar por perto:** os dois abrem "Adicionar" na mesma rede e conferem o número de segurança, igual nas duas telas. De longe, pelo cartão (um texto `LUME-RECADO:...`).
- **◷, ✓ e ✓✓:** ainda no computador, saiu, entregue. Recados de quem não está nos contatos chegam como pedido.
- Ainda não: arquivos, grupos e o rádio (LoRa) para longe sem internet.

# LumeBSD 2.10 "Farol"

**Os programas da loja numa caixa.** Mais uma ideia do sistema do Nintendo 3DS: cada programa diz o que usa, e o sistema só deixa isso.

- **Um manifesto por programa:** as pastas que ele vê (Documentos, Imagens, Downloads...), se usa a internet, o som, a câmera e a placa de vídeo, e quanto de memória e de processador pode gastar. Vem com o sistema, para o Telegram, o GIMP, o calibre, o Anki, o qBittorrent, o Xournal++, o Stellarium, o Qalculate!, o KmPlot e o DB Browser for SQLite.
- **A caixa:** o programa abre do menu numa jail montada na hora, só com o que o manifesto libera. As outras pastas, as senhas do sistema e os arquivos de outras pessoas não aparecem lá dentro; cada programa guarda as configurações numa pasta só dele.
- **Você aperta mais:** `lume caixa apertar telegram camera false` tira a câmera; `lume caixa mostrar gimp` mostra o que o programa pode. O manifesto do sistema é o teto: dá para tirar, não para dar.
- **Na loja:** instalar um programa com manifesto já liga a caixa; `lume loja info` diz quais abrem nela.
- **Quem monta a caixa é um serviço do vigia** (`caixa`), pedido pelo nome; o programa roda com o seu usuário, sem os grupos de administração.
- Ainda não: um seletor de arquivos que entregue ao programa um arquivo de fora das pastas dele, e manifestos para mais programas.

# LumeBSD 2.9 "Farol"

A sessão **LumeBSD (experimental)**, com o compositor do LumeBSD, fica pronta para o dia a dia.

- **Os programas do X11 abrem nela.** Pelo Xwayland, com a mesma moldura, as abas, Alt+F4, maximizar e tela cheia. Os menus deles aparecem onde devem.
- **Copiar e colar** passa entre os programas do X11 e os outros (texto).
- **Arrastar e soltar** entre os programas: um texto de um documento para outro, um arquivo para uma janela.
- **Telas de alta densidade:** com a escala 2, os programas desenham em dobro e as molduras, o painel e as letras ficam nítidos. É automática a partir de 3200 pixels de largura; para escolher, ponha `escala = 2` (ou `1`) em `~/.config/lume/moldura`.
- **A placa de vídeo para quem desenha por ela:** o Firefox, os jogos e os programas com animação mandam o quadro direto da placa, sem cópia.
- Ainda não: mais de um monitor, a escala de 1,5, e arrastar e soltar entre um programa do X11 e um dos outros.

# LumeBSD 2.8 "Farol"

O compositor do LumeBSD, uma sessão nova na tela de login, e duas ideias do sistema do Nintendo 3DS: pedir serviços pelo nome e um modo de recuperação.

## O compositor (`lume-moldura`), a sessão "LumeBSD (experimental)"

- **Um servidor Wayland feito para o LumeBSD**, sem biblioteca de compositor por baixo: desenha direto na placa de vídeo, pelo motor de renderização do LumeBSD.
- **Papel e tinta em cada janela:** a tinta do e-ink e o quadro assentando sobre o anterior, sem piscar. As fotos e os vídeos ficam com cor. **Super+T** liga e desliga.
- **As molduras, as abas, o painel e o menu de programas** são desenhados pelo motor, com as letras em curvas, nítidas em qualquer tamanho.
- **Abas, como no BeOS:** **Ctrl+Super+E** empilha a janela sobre a anterior, ou arraste a barra com Ctrl e solte sobre a barra de outra. Clique numa aba para trazê-la; o botão do meio a tira da pilha.
- **O painel:** o botão **Programas** (ou **Super+Espaço**: digite para procurar), uma tarefa por janela (um clique traz ou minimiza) e o relógio.
- **Atalhos:** Alt+Tab, Alt+F4, Super+Cima e Super+Baixo (maximizar e minimizar), Super+Enter (o terminal), Super+arrastar (mover por qualquer ponto), Print (uma foto da tela em Imagens), Ctrl+Alt+F1 a F12 (trocar de terminal) e Ctrl+Alt+Backspace (sair).
- **O Plasma continua a sessão padrão.** Esta é a primeira fase: os programas que só falam X11 ainda não abrem nela (os do Qt, do GTK e o Firefox abrem), e o 3D dos programas roda pelo processador.
- **Não precisa de root:** a placa de vídeo, o teclado e o mouse chegam pelo serviço **assento** do vigia, liberado para os grupos `video` e `wheel`.

## Pedir um serviço pelo nome (o vigia)

- **Um programa pede um serviço pelo nome** ao vigia, que confere quem pode pedi-lo, sobe o serviço se preciso e entrega a conexão pronta. Se o serviço ainda não subiu, o pedido espera: acaba a corrida da ordem do boot.
- No arquivo do serviço: `registro` (onde ele atende), `acesso` (`todos`, `grupo:video`, `usuario:kalel`) e `sob_pedido = sim` (sobe no primeiro pedido).
- No terminal: `vigia registro` mostra esses serviços, e `vigia pedir assento` faz um pedido.

## O modo de recuperação

- **No menu do boot, aperte L: Recuperar o sistema.** Antes de tudo subir, um menu só com o que conserta:
  - voltar para a versão anterior;
  - voltar o sistema para uma foto da máquina do tempo;
  - conferir o disco;
  - atualizar;
  - um terminal de root.
- **Continuar o boot** segue normal, e nada ali apaga as suas pastas pessoais. Com o sistema de pé, `lume recuperar` (como root) abre o mesmo menu.

# LumeBSD 2.7 "Farol"

O MediaKit, como o do BeOS: um servidor de mídia próprio, de baixa latência, e a mesa de som.

## O servidor de mídia (`lume-midia`)

- **Entra com a sessão** e mistura o som dos apps num **grafo de nós**: os apps que tocam e que gravam, geradores de tom, a mesa, a placa e gravadores em .wav. Os nós se ligam e desligam ao vivo.
- **Tempo real:** uma linha de tempo real toca a cada **2,7 ms** (128 quadros a 48 kHz). O seu usuário entra no grupo `realtime` do FreeBSD, então isso funciona sem ser root.
- **Os apps entregam o som** por memória compartilhada, num anel sem trava: a linha de tempo real nunca espera por um app.
- **Os outros programas continuam tocando** (o navegador, os de vídeo): o FreeBSD mistura tudo na placa.
- **No terminal:** `lume-midia --estado`, `--nos`, `--tom 440`, `--tocar musica.wav`, `--gravar saida.wav 10` e `--latencia`, que mede quanto tempo o som de um app leva até a placa.

## A mesa de som (`lume-som`)

- **Mesa:** uma faixa por app, com o medidor, o volume (de 0 a 200%) e o mudo; à direita, o volume de tudo.
- **Grafo:** os nós e as ligações, como o Cortex do BeOS. Arraste da saída de um nó até outro para ligar; botão direito numa ligação para desligar.
- **Gravar:** grava o que está tocando num .wav na pasta Música.

# LumeBSD 2.6 "Farol"

Os Replicants, como no BeOS: pedaços vivos dos apps na área de trabalho e dentro de outros apps.

## Na mesa (a área de trabalho)

- **Um gráfico dos Números na mesa:** botão direito no gráfico › **Pôr na mesa**. Ele fica na área de trabalho e se redesenha sozinho quando você grava a planilha.
- **Os indicadores do dia** (Selic, IPCA em 12 meses, CDI e dólar): Finanças › Inflação e índices › **Pôr na mesa**. Atualizam a cada hora.
- **Cotações:** no Mercados, `MESA PETR4 VALE3 DOLAR` (sem ativos: Ibovespa, dólar, PETR4 e VALE3). O preço, a variação do dia e os últimos pregões, a cada minuto.
- Cada replicante é uma folha de papel sem borda, atrás das janelas, em todas as áreas de trabalho e fora da barra de tarefas. Arraste para mudar de lugar; a alça do canto muda o tamanho; dois cliques abrem o app; o botão direito tem **Atualizar** e **Tirar da mesa**.
- **A mesa (`lume-mesa`)** entra com a sessão e traz cada replicante de volta no lugar em que estava; se um cair, ele volta sozinho. No terminal: `lume-mesa --listar` e `lume-mesa --tirar r1`.

## Dentro de outro app: o gráfico vinculado

- **Um gráfico copiado nos Números** (de uma planilha gravada) e colado no **Páginas** ou no **Palco** continua ligado à planilha: se atualiza ao abrir o documento e quando a planilha é gravada.
- **O vínculo vai junto no arquivo** (.docx, .odt, .pptx e .odp), no nome do gráfico, que o Word, o PowerPoint e o LibreOffice guardam.
- Mudar os números do gráfico à mão solta o vínculo; se a planilha sumir, o gráfico fica como estava.
- No terminal: `lume-paginas --atualizar relatorio.docx` (e o mesmo no `lume-palco`) traz os dados novos.

# LumeBSD 2.5 "Farol"

O escritório do LumeBSD trabalhando junto, e testado contra arquivos de verdade do Word, do Excel e do PowerPoint.

## Um gráfico dos Números no Páginas e no Palco, com os dados

- **Copie um gráfico nos Números** (escolha o gráfico e Ctrl+C, ou "Copiar o gráfico" no botão direito) e **cole no Páginas ou no Palco**: ele chega como gráfico, com as séries, as categorias, o tipo e o título, e não como uma foto. Nos outros programas, cola como imagem.
- **No Páginas**, o gráfico fica no texto, como uma imagem que anda com as linhas. Dois cliques nele abrem os dados: o tipo (colunas, barras, linhas, pizza), o título, a legenda e a tabela dos números, com linhas e colunas a mais ou a menos. **Inserir > Gráfico** (ou Gráfico, na barra) começa um do zero.
- **Vai como gráfico de verdade para o Word e o LibreOffice**: no .docx, o gráfico do Word com a planilha dos dados embutida (a do "Editar dados"); no .odt, o objeto de gráfico do Writer. O LibreOffice abre e desenha os dois como gráficos, e o que ele grava volta para o Páginas como gráfico.
- **No Palco**, o gráfico colado aparece no meio do slide, com as cores do tema; os dados se mudam no painel, como nos gráficos feitos no Palco.
- No terminal: `lume-numeros --copiar-grafico indicadores.xlsx 1` mostra o que vai para a área de transferência.

## Arquivos do Office de verdade

- **Páginas**: listas numeradas que continuam de uma para a outra, com texto no meio (como o Word e o Google Docs gravam), saem com os números certos e vão e voltam pelo .docx e pelo .odt; a linha de cabeçalho de uma tabela se repete em cada página.
- **Números**: as datas com o formato do arquivo (`d.m`, `mmm/aa` e outros) aparecem como no Excel, e não como um número; o formato vai e volta pelo .xlsx e pelo .ods.
- **Palco**: as margens internas das caixas de texto (as do PowerPoint e do Google Slides) são lidas e gravadas, e o texto fica no mesmo lugar que no PowerPoint e no LibreOffice.

# LumeBSD 2.4 "Farol"

As apresentações do LumeBSD: o **Palco**, com a cara do Keynote. Com o Páginas (2.2) e os Números (2.3), fecha o escritório próprio: texto, planilha e apresentação, que abrem e salvam os formatos do Office e do LibreOffice.

## Palco, as apresentações

- **O slide no meio, os slides à esquerda e o painel à direita**, como no Keynote. O texto se escreve direto no slide (dois cliques), com negrito, itálico, cores, tamanhos, fontes, tópicos e níveis (Tab e Shift+Tab). As formas, as imagens e os gráficos se arrastam, mudam de tamanho e giram com o mouse, e guias aparecem quando algo se alinha com o meio ou a borda do slide ou de outro objeto. Os slides mudam de ordem arrastando na coluna da esquerda.
- **Cinco temas** (Papel, Noite, Lousa, Mar e Terracota) e **oito leiautes** (título, título e tópicos, seção, duas colunas, só o título, citação, um número grande, em branco). Trocar o tema repinta a apresentação inteira.
- **Gráficos** de colunas, barras, linhas e pizza, com os dados numa tabelinha no painel. Vão para o .pptx e o .odp como **gráficos de verdade**: o PowerPoint e o LibreOffice abrem e editam (no .pptx, com a planilha dos dados embutida, a do "Editar dados").
- **Tabelas**: Tabela, na barra, com o tamanho. Dois cliques numa célula para escrever; Tab passa para a próxima (na última, cria uma linha); os fios entre as colunas e as linhas se arrastam. O cabeçalho e as linhas em faixas pegam as cores do tema; no painel, linhas e colunas a mais ou a menos e o fundo de cada célula. Os modelos de conjuntura e de reunião já vêm com uma.
- **Animações**, no painel **Animar**: cada objeto entra e sai do slide (aparecer, dissolver, voar, ampliar, revelar), ao clicar, junto com a anterior ou depois dela, e um texto pode entrar um tópico por vez. A ordem se muda no painel, com uma prévia; com o painel aberto, o número de cada animação aparece no objeto.
- **Vídeo**: Vídeo, na barra (ou arraste o arquivo para o slide). Toca no próprio slide com dois cliques; na apresentação, com um clique nele, ou sozinho quando o slide aparece, repetindo e sem som, se você quiser. A capa é o primeiro quadro (ou o quadro em que você pausar).
- **Apresentar** (F5): em tela cheia, com as transições (dissolver, empurrar, cobrir, descobrir, ampliar, pelo preto); cada clique roda a próxima animação do slide. Com dois monitores, a **tela do apresentador** fica no seu: o slide, o que vem no próximo clique (ou o slide seguinte), as notas, o tempo e a hora. Número e Enter vão direto a um slide; B escurece a tela.
- **Modelos para quem ensina, estuda e trabalha**: uma aula (na lousa, com exercícios numerados), um seminário (roteiro, duas colunas, citação, referências), a conjuntura econômica (PIB, IPCA e Selic de 2015 a 2024 em gráficos, e o juro real) e uma reunião (pauta, as contas numa pizza, os pontos para votar).
- **Abre e salva .pptx e .odp**, os formatos do PowerPoint e do Impress, sem precisar de nenhum dos dois: o texto com a letra, as formas, as imagens, os gráficos, as tabelas, as animações, os vídeos, o fundo, as transições, os slides pulados e as notas vão e voltam. Lê os arquivos do PowerPoint com tudo que vem do mestre e do leiaute (posições, letras, cores do tema, faixas e logotipos), e os gráficos, as tabelas, as animações e os vídeos do PowerPoint e do LibreOffice. Exporta **PDF** (Ctrl+P).
- No terminal: `lume-palco --converter aula.pptx aula.pdf`.

# LumeBSD 2.3 "Farol"

A planilha do LumeBSD: os **Números**, com a cara do Numbers do iWork e as fórmulas do Excel em português. Com o Páginas (2.2), é a segunda parte do escritório próprio.

## Números, a planilha

- **A folha de papel e os gráficos soltos sobre ela**, como no Numbers: colunas, barras, linhas, área, pizza e dispersão, que se arrastam e mudam de tamanho com o mouse e acompanham os dados. À direita, o painel **Formatar** (moeda, porcentagem, data, casas decimais, negrito, itálico, cores, preenchimento, alinhamento e bordas) ou o do gráfico escolhido. Várias folhas, em abas embaixo.
- **As fórmulas como no Excel em português**: `=SOMA(A1:A10)`, `=SE(B2>=6;"Aprovado";"Recuperação")`, `=PROCV(...)`, `=VPL(10%;B2:B6)`, com ponto e vírgula e vírgula decimal (os nomes em inglês também valem). Cem funções: contas, condições (SOMASE, CONT.SES), procura (PROCV, ÍNDICE, CORRESP), estatística (DESVPAD, CORREL, INCLINAÇÃO, PREVISÃO), finanças (VPL, TIR, PGTO, VP, VF, TAXA, NPER), datas e texto. As referências andam ao copiar, colar, preencher (Ctrl+D, Ctrl+R), inserir e apagar linhas e colunas.
- **Modelos para quem estuda, ensina e cuida das contas**: orçamento pessoal (com a regra 50/30/20), notas da turma (médias e situação de cada aluno), juros compostos (o saldo mês a mês, conferido com o VF), fluxo de caixa (VPL, TIR e payback) e indicadores econômicos do Brasil (PIB, IPCA, Selic e o juro real, de 2015 a 2024).
- **Abre e salva .xlsx e .ods**, os formatos do Excel e do LibreOffice, sem precisar de nenhum dos dois: as fórmulas (com os valores), as folhas, os formatos, as larguras, os painéis congelados e os gráficos vão e voltam. Abre e exporta **CSV** (com ponto e vírgula) e exporta **PDF** (Ctrl+P).
- A **soma, a média e a contagem** do que está selecionado no rodapé; **Alt+=** soma a coluna de cima; ordenar do menor para o maior e o contrário; congelar as primeiras linhas e colunas (botão direito).
- No terminal: `lume-numeros --converter notas.xlsx notas.pdf`.

# LumeBSD 2.2 "Farol"

Sobre o FreeBSD 15.1, com as correções de segurança de novembro (15.1-RELEASE-p7: OpenSSL 3.5.9, TCP, tmpfs, fdescfs, memória virtual e bsnmp). Três apps novos, feitos para o LumeBSD: o **Páginas** (editor de texto), as **Finanças** (economia e finanças pessoais) e os **Mercados** (um terminal de mercados). E o que a 2.0 deixou pela metade nas abas e nos atributos.

## Páginas, o editor de texto

- **A folha na tela**: o documento aparece como vai sair na impressão, página por página, com as margens, as quebras de página e os números de página. À direita, o painel **Formatar** (estilo do parágrafo, fonte, tamanho, negrito, itálico, sublinhado, riscado, cor, sobrescrito, alinhamento, espaçamento, recuos e listas) e o painel **Folha** (papel, orientação, margens, números de página e a fonte do corpo).
- **Modelos para quem estuda e ensina**: trabalho acadêmico nas normas da ABNT (margens de 3 e 2 cm, fonte 12, entrelinha de 1,5, recuo de 1,25 cm, citação longa com recuo de 4 cm, capa e referências), plano de aula, relatório com tabela, carta e currículo. Num documento qualquer, **Folha > Pôr as margens e a fonte da ABNT** acerta tudo de uma vez.
- **Abre e salva .docx e .odt**, os formatos do Word e do LibreOffice, sem precisar de nenhum dos dois: estilos, listas com níveis, tabelas com células mescladas, imagens, quebras de página, o papel e as margens vão e voltam. Exporta **PDF** (Ctrl+P), Markdown e texto puro.
- **Tabelas e imagens**: Tab passa de célula em célula (e cria a linha nova no fim); o botão direito acrescenta e apaga linhas e colunas, mescla células e muda o tamanho das imagens.
- **Procurar e substituir** (Ctrl+F), a contagem de palavras e de páginas no rodapé, e os documentos recentes na galeria.
- No terminal: `lume-paginas --converter trabalho.docx trabalho.pdf`.

## Finanças do LumeBSD

- **O orçamento do mês**: planejado × realizado, a regra 50/30/20, a reserva de emergência e as metas.
- **Juros e taxas** como na HP 12C, **financiamento** Price × SAC com o CET, **VPL e TIR** de projetos.
- **Correção** pelo IPCA, IGP-M, Selic e CDI com os dados do Banco Central, e **regressão** por MQO com a estatística descritiva.

## Mercados do LumeBSD

- Um **terminal de mercados** com uma linha de comando (`PETR4 G`, `VALE3 REL`, `MUNDO`) e uma tela por função, com dados públicos e oficiais.
- **Cotações** (cripto e ações dos EUA em tempo real), gráficos, ficha da companhia, **balanços** da CVM e da SEC, **triagem** de todas as companhias da B3, **opções** com volatilidade implícita.
- **Economia** (Banco Central e Focus), câmbio, correlações e o ativo oposto, **Tesouro Direto** e a calculadora de títulos.
- **As relações entre empresas** com os valores que elas mesmas declaram (contratos com partes relacionadas na CVM, clientes no relatório anual da SEC).
- Aviões e navios no mapa, notícias, carteira, alertas, ordens (simulador e a corretora Alpaca) e conversa.

## Abas e atributos (o que a 2.0 deixou pela metade)

- **Consultas ao vivo**, como no BeOS: a janela de procura por atributos se atualiza sozinha. Um arquivo que ganha a etiqueta aparece na hora, um que a perde (ou é apagado, ou sai da pasta) some, e as colunas acompanham as mudanças. Vale também para as consultas salvas (`.consulta`). No terminal: `lume atributo procurar -v etiquetas=trabalho`.
- **Etiquetas e comentário nas colunas do Dolphin**: na lista em Detalhes, as colunas Etiquetas, Nota e Comentário mostram os atributos de cada arquivo (botão direito no cabeçalho da lista para ligar). Antes, só a nota aparecia.
- **As pilhas de janelas sobrevivem à troca de tema**: `lume tema escuro`, `lume tema claro` ou mudar uma opção do KWin não desfazem mais as abas.
- **Os atributos vão junto na cópia**: `cp -p`, `cp -Rp` e `mv` entre discos levam as etiquetas, a nota e o comentário (sem `-p`, a cópia sai sem eles, como as outras propriedades do arquivo).
- **A tela não fica mais preta depois de trocar o tema**: com o filtro e-ink, a área de trabalho e as janelas paradas podiam ficar pretas depois de `lume tema escuro` ou `lume tema claro`, até que se mexesse nelas.

# LumeBSD 2.0 "Farol"

Sobre o FreeBSD 15.1. O primeiro update grande: uma cara própria, janelas em abas como no BeOS, atributos nos arquivos, o Wi-Fi sem Python e as ferramentas de construção em Rust.

## A cara do LumeBSD

- **O farol em todo lugar**: no carregador de boot, na tela de abertura da sessão, na tela de login, no botão do menu, em Configurações › Sobre este sistema e no menu de ajuda. Nenhum logo do KDE à vista.
- **Decoração de janelas Papel**: a barra de título fina, de papel e tinta, com o fechar à esquerda.
- O papel de parede novo, da 2.0.

## Abas e janelas empilhadas, como no BeOS

- **Ctrl+Meta+E** empilha a janela ativa com a anterior: as duas ficam no mesmo lugar, com uma aba para cada uma na barra de título. Clicar na aba troca de janela.
- **Ctrl+Meta+PgDn** e **Ctrl+Meta+PgUp** passam de aba em aba; **Ctrl+Meta+Shift+E** separa a janela da pilha.
- Ao trocar de aba, a janela aparece no lugar e no tamanho da anterior (maximizada, se ela estava); as outras da pilha ficam guardadas.

## Atributos nos arquivos

- Como no BeOS, um arquivo carrega atributos gravados nele mesmo: **etiquetas**, **nota** (de 0 a 5 estrelas), **comentário**, **origem** e os seus (autor, cliente, projeto...). Vão junto quando o arquivo é copiado, movido ou guardado na máquina do tempo.
- No Dolphin, botão direito › **Atributos…** mostra e edita, também em vários arquivos de uma vez. O Dolphin mostra as mesmas etiquetas, nota e comentário no painel de informações (F11).
- **Procurar por atributos** (no menu, ou botão direito numa pasta): `etiquetas=trabalho nota>=4 cliente~acme`. A procura salva vira um arquivo `.consulta`, como no BeOS: dois cliques nele procuram de novo.
- No terminal: `lume atributo contrato.pdf etiquetas+=trabalho nota=4` e `lume atributo procurar etiquetas=trabalho`.

## Wi-Fi sem Python

- Um ícone de rede nosso, na bandeja, no lugar do networkmgr: o cabo e o Wi-Fi, as redes por perto com o sinal, conectar com a senha (também WPA3) e esquecer uma rede. Não pede a senha do administrador para conectar.

## Por dentro

- **O lume-motor é uma biblioteca** (`liblume-motor`, com os cabeçalhos em `/usr/include/lume`), para outros programas desenharem com ele. O papel do motor e o do filtro e-ink saem das mesmas contas: são o mesmo papel.
- **As ferramentas de construção em Rust**: o pendrive, a .iso, o pacote de atualização e a compilação dos apps saem de um programa só, `lume-montar`, no lugar dos scripts em Python.

# LumeBSD 1.5.1 "Farol"

Sobre o FreeBSD 15.1. O tema escuro, e máquinas virtuais e computadores com BIOS.

## Papel noite: o tema escuro

- O Papel visto à noite: o fundo é a tinta (um preto quente, não o preto puro) e as letras são o papel, um pouco apagado para não ofuscar. Os ícones, o terminal, os apps do LumeBSD, o papel de parede com o farol à noite e o filtro e-ink acompanham.
- `lume tema escuro` troca na hora, só para você e sem senha; `lume tema claro` volta. Também em Configurações do Sistema › Aparência › Tema global: **Papel noite (LumeBSD)**.
- No tema escuro, o filtro e-ink usa uma tinta mais funda e um papel menos claro, sozinho.

## Máquinas virtuais e computadores com BIOS

- **O disco instalado dá boot em BIOS**: computadores antigos e máquinas virtuais com SeaBIOS, o padrão do virt-manager e do GNOME Boxes. Antes, a instalação terminava sem erro e o disco não ligava.
- **A tela é o console principal**: numa máquina virtual com porta serial, o boot e o assistente do primeiro boot iam para a serial, e a tela ficava só com um cursor. Agora vão para a tela, em BIOS e em UEFI, e com acentos: em BIOS, a máquina virtual mostrava "não" como "n?o".

Para quem já instalou: a correção do boot vale para instalações novas (a partição do BIOS é criada pelo instalador).

# LumeBSD 1.5 "Farol"

Sobre o FreeBSD 15.1. Papel e tinta de verdade, um motor de renderização próprio, AMD, a .iso e o começo dos programas do Mac.

## Papel e tinta de verdade

- **Grão do papel**: o filtro e-ink desenha as fibras do papel. O tom varia de leve e as bordas das letras seguem as fibras, como tinta em papel. As fibras ficam paradas na tela, como num leitor de e-ink.
- **A tinta assenta**: quando a tela muda, o conteúdo novo aparece sobre o anterior numa fração de segundo, sem o piscar de uma tela de e-ink de verdade. Fotos, vídeos e tela cheia mudam na hora. Precisa de placa de vídeo.
- `lume tema tinta grao 0-100` e `lume tema tinta viscosidade MS` ajustam os dois.

## O motor de renderização

- **lume-motor**: o protótipo do motor de renderização vetorial do LumeBSD. Desenha direto na placa de vídeo, sem X11 nem Wayland, no modo de maior taxa do monitor (180 Hz, se o painel tiver). As letras e os desenhos são calculados pelas equações das curvas em cada pixel: nítidos em qualquer zoom, sem bitmaps de fonte. Tem o papel e a tinta que assenta. Para ver, num console de texto: `lume-motor`.

## Hardware e instalação

- **Placas AMD**: Radeon e o vídeo dos processadores Ryzen, com o driver certo para cada geração. Notebooks Ryzen + NVIDIA usam o vídeo do Ryzen.
- **Processadores AMD**: o microcódigo e o sensor de temperatura certos.
- **.iso**: além do pendrive (`.img`), uma `.iso` para DVD, máquina virtual ou pendrive.

## Programas do Mac, o começo

- O LumeBSD já carrega programas do macOS e traduz as chamadas que eles fazem ao sistema: por enquanto, só os mais simples, que não usam as bibliotecas da Apple. Para ver um rodando: `lume compat mac testar`. Os programas comuns ainda não rodam; o caminho está na Ajuda.

## Da 1.4

### A tela de papel

- **Filtro e-ink**: todas as janelas em tons de papel e tinta. Numa tela comum, conteúdo claro e sem cores fortes se lê melhor sob luz forte ou ao sol, sem aumentar o brilho.
- **Fotos e vídeos ficam com cor**: o filtro sai sozinho de visualizadores de fotos, players de vídeo, editores de imagem e de qualquer janela em tela cheia.
- **Ctrl+Meta+T** liga e desliga o filtro; **Ctrl+Meta+Y** tira ou põe só na janela ativa; `lume tema tinta 60` deixa mais leve.
- **Atalhos de teclado do KDE funcionando**: Alt+Tab, Alt+F4, Meta+W (visão geral) e os outros atalhos das janelas ficavam sem tecla, porque o KWin começava antes do serviço de atalhos. Agora o serviço sobe quando o KWin pede.
- **Animações das janelas** sem movimento, como no papel: o **refresh de e-ink** (a janela aparece escura por um instante e o conteúdo surge de uma vez) ou o **esmaecer** em tons de cinza (`lume tema animacao esmaecer`).

### Programas do LumeBSD, de cara nova

- A loja tem uma aparência própria, de papel e tinta: títulos com serifa, um índice como o sumário de um livro e os kits como capítulos. Não depende mais do tema do KDE.
- A busca acha por todas as palavras, em qualquer ordem ("microsoft excel").

### Mais programas de outros sistemas

- **Programas do Windows de 32 bits**: muitos instaladores e programas antigos. Na primeira vez, o LumeBSD baixa a parte de 32 bits do Wine para a sua pasta (sem senha); depois, dois cliques bastam.
- **Programas do Mac**: ainda não rodam no FreeBSD, mas dois cliques num `.dmg` mostram o que usar no lugar, com a loja procurando pelo nome. A loja conhece os programas da Apple: Pages, Numbers, Keynote, iMovie, Final Cut, GarageBand, Logic, Fotos, Xcode e outros.
- Novos no catálogo: Okular, digiKam, darktable, Ardour, MuseScore e KDevelop.

### Também desde a 1.3

- **Programas do LumeBSD**: mais de 100 programas em português, com kits por área (Uso geral, Exatas e engenharia, Sociais aplicadas) e a busca pelo programa que você usava ("matlab" mostra o Octave).
- **Ajuda do LumeBSD** no menu (`lume ajuda`), agora com a tela de papel e os programas do Mac.
