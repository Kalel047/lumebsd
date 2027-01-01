# O motor de renderização do LumeBSD

A especificação ("Motor de Renderização Vetorial para LumeBSD", de Kalel)
pede um motor que desenhe direto na placa de vídeo, com geometria vetorial
analítica, a simulação de uma tela de e-ink (papel, tinta que assenta) e
quadros a 180 Hz. Este documento diz o que já existe, como funciona, o que
foi medido e o caminho até o motor desenhar o desktop.

Começou na 1.5 por duas frentes:

1. **No desktop de hoje**: o filtro e-ink do KWin (`app/lume-tinta`)
   ganhou o grão de papel e a viscosidade da tinta. Isso o usuário já vê.
2. **O protótipo `lume-motor`** (`app/lume-motor`): um programa separado,
   que desenha sem X11 nem Wayland, pelo DRM/KMS, com o pipeline da
   especificação inteiro.

## O pipeline do lume-motor

```
Primitiva declarativa da aplicação (caminhos de curvas, texto)
  │  cena.c: tudo vira curva quadrática monótona em y
  ▼
Anel de curvas na GPU (SSBO; escrita sem sincronizar, sem bitmaps)
  ▼
[GPU] Geometria analítica: um retângulo por caminho; o fragment shader
      resolve a equação de cada curva na linha do pixel
  ▼
[GPU] Compute shader: as fibras do papel (uma vez por resolução)
  ▼
[GPU] Fragment shader: papel + tinta (bordas pelas fibras)
  ▼
[GPU] Fragment shader: viscosidade (o quadro novo assenta sobre o anterior)
  ▼
DRM/KMS: page flip no vblank, no modo de maior taxa do painel
```

### 1. Vetorial analítico, sem atlas de fontes

- A aplicação descreve caminhos (`motor_cena_mover`, `motor_cena_linha`,
  `motor_cena_quad`, `motor_cena_cubica`) e texto (`motor_cena_texto`). As letras saem do contorno da
  fonte, pelo FreeType, como curvas: **não há bitmap de letra nem atlas**.
- Tudo vira curva quadrática de Bézier **monótona em y** (linhas com o
  controle no meio; quadráticas divididas no extremo; cúbicas aproximadas
  por 2 a 16 quadráticas). Assim cada curva cruza uma linha de pixels no
  máximo uma vez.
- Na GPU, cada caminho é um retângulo (desenho instanciado). Para cada
  pixel, o fragment shader resolve `y(t) = y` em cada curva do caminho e
  soma os cruzamentos à direita (regra do número de voltas, não-nula), com a
  **cobertura horizontal exata**: a fração do pixel à esquerda do cruzamento.
  Na vertical, quatro sublinhas. É o método das curvas resolvidas por pixel
  (da família do Loop-Blinn e do Slug), sem tesselação.
- Resultado: as letras e os desenhos ficam nítidos em qualquer zoom e em
  qualquer densidade de tela; o mesmo desenho de um documento impresso.
- Memória: a página da demonstração tem 8.035 curvas em 266 caminhos, 251 KB
  na GPU. Um bitmap da tela em 1280×720 teria 3,6 MB; em 4K, 32 MB.

### 2. Papel

Um **compute shader** gera, uma vez por resolução, as fibras de celulose:
ruído de valor alongado nas duas direções e um grão fino, presos ao pixel
da tela. O papel varia de tom com elas, e as bordas da tinta (os meios-tons)
avançam ou recuam por elas: bordas orgânicas, sem a rigidez do pixel.

### 3. Viscosidade da tinta

Dois históricos (pingue-pongue). A cada quadro:
`novo = antes + (agora − antes) × (1 − e^(−Δt/τ))`, com τ = 35 ms por padrão.
Uma mudança assenta em cerca de 100 ms, sem piscar (o e-ink de verdade
pisca preto e branco para limpar). Depois de 6τ sem mudança, um quadro
entra inteiro e o motor para de redesenhar. O histórico é lido pelo pixel
(`texelFetch` em `gl_FragCoord`), sem depender da orientação das texturas.

### 4. DRM/KMS

`saida.c` abre as placas `/dev/dri/cardN` e, em cada monitor ligado, escolhe
na resolução preferida dele **o modo de maior taxa de atualização** (180 Hz
num painel de 180 Hz). Cada monitor é uma saída sua (`saida_tela`): o seu
CRTC, o seu buffer do tamanho do modo, o seu buffer pendente e a sua troca
de página (`drmModePageFlip`, no vblank), com o evento dela; um de 60 Hz ao
lado de um de 144 Hz troca 60 e 144 vezes por segundo. Um contexto EGL só,
com OpenGL ES 3.1, na placa principal (a que desenha):

- os monitores dela têm a sua superfície GBM e a sua EGLSurface (o mesmo
  contexto, trocando com `eglMakeCurrent`);
- os de outra placa (o HDMI na NVIDIA de um notebook híbrido) recebem o
  quadro **importando** (PRIME: os buffers são da placa do monitor,
  exportados como dmabuf e importados na principal pelo
  `EGL_EXT_image_dma_buf_import`, conferido antes com um buffer de teste)
  ou **copiando** (buffers burros na placa do monitor, `glReadPixels`), o
  primeiro que funcionar.

A principal é a de boot (`hw.pci.default_vgapci_unit` no FreeBSD, casado
com o PCI da placa; `boot_vga` no Linux), ou a que quem usa escolhe. Sem X11,
sem Wayland, sem compositor no meio. Ao sair, devolve o modo que estava em
cada tela.

A API (`saida.h`): `motor_saida_drm` (uma placa, o primeiro monitor) e
`motor_saida_drm_placas` (várias placas, todos os monitores) abrem;
`motor_saida_alvo(s, i)` dá o framebuffer onde desenhar a tela `i`;
`motor_saida_trocar_tela(s, i)` manda o quadro dela sem esperar o vblank e
`motor_saida_eventos_placa(s, p)` lê os eventos de uma placa (as telas cuja
troca terminou, com o horário do vblank); `motor_saida_mostrar` manda todas
e espera (o demonstrador); `motor_saida_religar` liga o modo de novo (a
volta de outro terminal); `motor_saida_conectores`, `motor_saida_por` e
`motor_saida_tirar` leem os monitores de novo e põem e tiram telas (os
monitores ligados e tirados); `motor_saida_trocar_fb(s, i, fb)` troca uma
tela da placa que desenha para o framebuffer do KMS de um buffer de fora,
sem desenhar (a tela cheia direto da lume-moldura: o buffer do programa no
plano primário), e o buffer GBM que estava na tela sai quando essa troca
terminar, como o de um quadro desenhado. As contas que não precisam de placa (a placa
principal, o caminho de cada tela, o ritmo, a diferença entre duas
leituras dos conectores) ficam em `saida-contas.h`, com o teste
`tests/telas-contas.c`.

O mesmo motor roda sem tela (EGL surfaceless, um framebuffer comum por
tela), para testes e para gerar imagens: `lume-motor --png PASTA`.

## O que foi medido

| | |
|---|---|
| Página, zoom de 8×, troca de parágrafo | funcionam (quadros em `docs/motor/`) |
| Tinta assentando | some em ~110 ms, sem piscar |
| Memória da cena | 251 KB de curvas (contra 3,6 MB de um bitmap em 720p) |
| Tempo de quadro | **não medido em placa de vídeo**: os testes rodam no llvmpipe (a GPU emulada pela CPU), 42 ms por quadro em 1280×720, o que não diz nada sobre uma placa de verdade |

A meta da especificação (quadro em 5,5 ms, 180 Hz) depende da placa e do
painel; o `lume-motor` mostra a taxa do modo escolhido e o tempo médio e
máximo de cada quadro, para medir num computador de verdade:

```
lume video testar        # o driver de vídeo carregado
# num console de texto (Ctrl+Alt+F2), sem o X naquele terminal:
lume-motor
```

## O que ainda não é

- **O desktop de todo dia ainda não usa o motor.** O caminho:
  1. o motor como **compositor Wayland**: feito na 2.8, sem wlroots, o
     `lume-moldura` (`app/lume-moldura`, a sessão "LumeBSD (experimental)";
     veja docs/ARQUITETURA.md): as janelas dos programas viram texturas, e o
     motor desenha a moldura, as abas, o painel e o menu de programas, com o
     papel e a tinta;
  2. os programas do próprio LumeBSD (a loja, as atualizações, a ajuda)
     desenhando pelo motor, pela primitiva declarativa;
  3. só então tirar o X11 da sessão.
- **Latência de entrada**: o motor ainda não lê teclado nem mouse (sai com
  Enter). Medir a latência de ponta a ponta precisa da entrada pelo evdev e
  de um painel de verdade.
- **Viscosidade por região**: na lume-moldura (4.0), só a área que mudou
  assenta e é redesenhada (o dano, veja ARQUITETURA.md); no motor sozinho
  (o demonstrador), o quadro inteiro ainda assenta junto.
- **Desempenho**: cada pixel percorre todas as curvas do caminho. Para
  caminhos grandes, dividir o caminho em faixas (como o Slug faz) deixa isso
  proporcional às curvas daquela faixa.
- **Wayland no filtro do KDE**: a viscosidade do filtro existe só no KWin do
  X11 (a sessão do LumeBSD); o KWin do Wayland 6.7 mudou a API de desenhar
  a tela.

## A biblioteca

Desde a 2.0 o motor é uma biblioteca do sistema, para outros programas
desenharem com ele:

- `/usr/lib/liblume-motor.so.1` (e o `liblume-motor.so` para ligar);
- os cabeçalhos em `/usr/include/lume`: `motor.h` (a cena, a fonte, o
  motor), `saida.h` e `saida-contas.h` (as telas pelo DRM/KMS, ou PNG sem
  tela) e `papel.h` (as
  cores do papel e da tinta, de dia e à noite);
- todas as funções públicas começam com `motor_`.

```sh
cc -I/usr/include/lume -o meu meu.c -llume-motor -lGLESv2 -lm
```

As contas do papel (as fibras, o grão da tinta) ficam num arquivo só,
`app/lume-motor/papel.glsl`, embutido na construção nos shaders do motor e no
filtro e-ink do KWin (lume-tinta): o papel da tela e o do filtro são o mesmo.

## Arquivos

| Arquivo | O quê |
|---|---|
| `app/lume-motor/motor.h` | a API: cena, fonte, motor |
| `app/lume-motor/saida.h` | as saídas: uma por monitor (DRM/KMS, várias placas) ou PNG |
| `app/lume-motor/saida-contas.h` | as contas das saídas sem placa (a principal, o caminho, o ritmo) |
| `app/lume-motor/papel.h` | as cores do papel e da tinta |
| `app/lume-motor/papel.glsl` | as contas do papel, comuns com o lume-tinta |
| `app/lume-motor/cena.c` | caminhos, curvas monótonas, texto pelo FreeType |
| `app/lume-motor/motor.c` | os shaders e o pipeline (GLES 3.1) |
| `app/lume-motor/saida.c` | DRM/KMS (GBM, EGL, page flip por monitor, importar e copiar) e sem tela (PNG) |
| `app/lume-motor/demo.c` | a demonstração (`lume-motor`) |
| `ferramentas/montar motor` | compila para o FreeBSD e põe no sistema |
| `app/lume-tinta/tinta.cpp` | o filtro do KWin, com grão e viscosidade |
