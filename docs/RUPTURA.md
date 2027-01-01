# A Ruptura

![A área de trabalho da Ruptura](capturas/ruptura-area-de-trabalho.png)

A Ruptura é a segunda interface do LumeBSD: um desktop de vidro escuro com
poucos traços do modernismo brasileiro, ao lado da interface Lume (o papel e
a tinta do e-ink). As duas aparecem na tela de login, como sessões a mais, e
quem usa escolhe; o Plasma continua a sessão padrão.

| Sessão no login            | O que abre                                        |
|----------------------------|---------------------------------------------------|
| Plasma (padrão)            | o KDE Plasma 6 com o tema Papel                   |
| LumeBSD (experimental)     | `lume-moldura --sessao` (a Lume)                  |
| Ruptura (experimental)     | `lume-moldura --sessao --interface ruptura`       |

Num console de texto: `lume-moldura --sessao --interface ruptura`. Sem tela,
para testar: `lume-moldura --sem-tela 1440x900 --interface ruptura`.

## Por que não um compositor novo

A `lume-moldura` já é um compositor Wayland feito aqui, sem biblioteca de
compositor por baixo (só a libwayland-server, a libinput, o xkbcommon e o
lume-motor). Os protocolos, o Xwayland, os monitores e a escala fracionária,
o teclado e o mouse, a área de transferência e o arrastar valem para
qualquer interface. A Ruptura divide esse servidor e troca só o que se vê e
o que se clica: o desenho, a barra, a doca, os widgets, o Início e as
molduras das janelas (`app/lume-moldura/ruptura.c`). O que a versão 4.0
trouxer para o servidor (os protocolos novos, a troca por monitor, o
scanout direto) chega às duas.

## De onde vem cada parte

O desenho segue o "Manual de design da Ruptura" (24/12/2026). As medidas e
as cores estão em `ruptura.c`, com os nomes do manual.

| Parte do manual        | Como ficou                                                       |
|------------------------|------------------------------------------------------------------|
| Tokens de cor          | os 12 tokens como constantes; nenhum valor solto                 |
| Tipografia             | Archivo (13 px na interface, 13,5 no título, 50 no relógio); sem ela, a IBM Plex |
| Grade                  | barra 32, coluna 250 a 16 px da borda, doca 74 a 8 px, título 34, borda 6 |
| Vidro                  | cinco camadas: papel desfocado e guardado, tinta, brilho, borda e sombra |
| Janelas e controles    | botões à esquerda (13 px, 8 px de folga, área de clique de 20), título centralizado com o ícone de 18 px, miolo com cantos de 5 px |
| Barra de comando       | marca da Ruptura, programa da frente em negrito, menus, som, rede, cápsula da hora |
| Doca                   | Início, divisor, fixos, abertos, divisor, Lixeira; ponto creme de 5 px |
| Início                 | painel de 620 px com faixa de azulejo, busca ativa, grade de 6 colunas, Bloquear e Desligar |
| Widgets                | relógio, desempenho, rede e bateria (ou calendário, sem bateria); calendário e vidro nos ajustes; a cada 5 s; param em tela cheia |
| Ícones                 | redondos, degradê de três tons, brilho em cima, desenho de nós e linhas |
| Movimento              | Início e menus sobem 8 px em 0,6 s na curva do manual; o resto, direto |
| Acessibilidade         | movimento reduzido, transparência reduzida e contraste alto     |

Onde o manual se contradiz, valeu a regra de contraste: os widgets e o
Início usam vidro de 55% (não 40%), porque têm texto; o vidro de 40% fica
nas bordas das janelas, sem texto.

## O peso (as lições do KNOTEN)

O compositor do KNOTEN (knoten-glas) mostrou onde o vidro pesa. A Ruptura
leva as mesmas ideias, escritas de novo aqui:

- **Desfoque guardado:** o papel de parede é feito na GPU uma vez, desfocado
  uma vez (10 px, saturação 160%, numa cópia de 1/4) e guardado. O vidro
  mostra essa cópia; onde há outra janela embaixo, fica só translúcido.
- **Sombra como conta:** a sombra é uma conta de distância no shader, não um
  desfoque.
- **Só o que muda:** cada peça de letras tem uma chave; a cápsula da hora se
  refaz a cada minuto, a barra só quando o programa da frente muda, os
  widgets no máximo a cada 5 segundos.
- **Tela cheia:** com um jogo ou vídeo em tela cheia, a barra, a doca e os
  widgets saem, e os widgets param de ler o sistema.

![O Início](capturas/ruptura-inicio.png)

## Configuração

Em `~/.config/lume/moldura` (ou `/etc/lume/moldura`):

```
interface = ruptura          # a Ruptura mesmo sem --interface
fixos = org.kde.dolphin org.kde.konsole firefox lume-paginas
bloquear = swaylock -f -c 101218
movimento = reduzido         # sem animações
transparencia = reduzida     # o vidro vira o fundo a 92%
contraste = alto             # texto de apoio cheio, bordas a 70%
```

## Licença

Tudo em `ruptura.c` foi escrito aqui, sob a BSD-2-Clause, a partir das
medidas do manual. Do KNOTEN (MIT, do mesmo autor) vieram ideias e medidas,
não código. Nada foi copiado de outros compositores.

## Testes

`tests/ruptura.sh` roda a Ruptura sem tela, com o Páginas e o Som de
verdade, e confere pelo socket de controle e por fotos: a barra com a linha
azul, a doca e os widgets, a janela na área certa com os botões à esquerda,
minimizar e trazer pela doca, maximizar dentro da área, os menus da barra, o
Início (busca, Enter, Esc, a confirmação de Desligar), fechar, a
transparência reduzida e a Lume como padrão; com o tema de mentira do
`tests/xcursor-contas`, as formas do cursor sobre as peças da Ruptura. As
fotos vão como artefato (`moldura-fotos`) no CI.

## O cursor

A Ruptura não tem cursor próprio: é o mesmo da Lume, o do tema de cursores
(`tema_cursor`, `XCURSOR_THEME`) ou a seta da moldura, no plano da placa
quando dá (o cursor por hardware) ou pintado por cima da cena. O que muda é
a forma sobre as peças dela: a mão no que um clique faz alguma coisa (a
marca e os menus da barra, o som e a rede, os ícones da doca, os programas
e os botões do Início, os itens dos menus, os controles dos ajustes, os
widgets de desempenho e de rede e os três botões da barra de título) e a
seta comum no resto do vidro. Com o cursor no plano, mexer o mouse sobre
essas peças ainda pede um quadro, porque os botões da barra de título
mostram os símbolos e o item do menu acende sob o ponteiro.

## Os ajustes dos widgets

O botão direito na coluna abre um painel de vidro no meio da tela, com
cada widget numa linha: as setas mudam a ordem e o interruptor liga e
desliga. A escolha fica em `~/.config/lume/ruptura-widgets` e vale nas
próximas sessões; Restaurar padrão volta à coluna de fábrica.

A bateria entrou no lugar do vidro porque é o que se olha de relance num
notebook, e o dado é do próprio sistema (`hw.acpi.battery.*`), sem rede.
Num computador sem bateria, a coluna de fábrica traz o calendário no lugar
dela; se a pessoa ligar a bateria mesmo assim, o widget diz que não há,
sem número.

## O que falta

- Os menus Arquivo, Editar e Ver dos programas: os programas não mandam os
  menus ao servidor (precisa de um protocolo de menu global).
- Os avisos no fim da coluna de widgets (precisa de um serviço de avisos na
  sessão).
- Escolher outro papel de parede.
- Embutir a Archivo (licença OFL) na imagem, para não cair na IBM Plex.
- A animação de minimizar em direção à doca.
- Um programa de bloqueio do LumeBSD: o servidor já tem a tela de bloqueio
  (ext-session-lock, na 4.0), mas Bloquear precisa de um programa que a
  desenhe (o swaylock serve; sem ele, o botão fica apagado).
- Um quadro direto para a tela em tela cheia (scanout direto, na 4.0).
