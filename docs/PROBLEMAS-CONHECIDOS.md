# Problemas conhecidos

O que já se sabe que não funciona, ou funciona pela metade, no LumeBSD 3.
**Crítico** é o que perde dados, não dá boot, não instala, não atualiza ou
trava a sessão padrão (o Plasma com o tema Papel): a beta só chega ao meio
sem nenhum aberto (docs/ROTEIRO-BETA.md).

Achou outro? Rode `doas lume relatorio`, escreva no começo do arquivo o que
aconteceu e abra um relato em
[github.com/Kalel047/lumebsd/issues](https://github.com/Kalel047/lumebsd/issues).

## Críticos

Nenhum conhecido. (Atualizado a cada versão; a 3.1 é a primeira testada no
Dell Inspiron 15 5000.)

## Os outros

| Onde | O problema | O que fazer | Desde |
|---|---|---|---|
| Boot | O Secure Boot precisa estar desligado: o carregador do LumeBSD não é assinado | desligar o Secure Boot no BIOS | 1.0 |
| Vídeo | Notebook híbrido (Intel + NVIDIA, Ryzen + NVIDIA): só o vídeo integrado funciona; um monitor ligado só na NVIDIA não liga | usar as saídas ligadas no integrado | 1.0 |
| Vídeo | A Intel integrada e as placas AMD ainda não tinham sido testadas em hardware real até a 3.1 | o Dell (Intel UHD 620) entra na 3.1; AMD ainda falta | 1.0 |
| Vídeo | Sem aceleração (modo scfb), o filtro e-ink e as animações deixam a tela lenta | Ctrl+Meta+T desliga o filtro | 1.2 |
| Desktop | Se o KWin for atualizado à parte pelo `pkg`, o filtro e-ink fica desligado até a próxima versão do LumeBSD | atualizar pelo `lume atualizar` | 1.3 |
| Notebook | Suspender ao fechar a tampa só funciona em computadores com S3; os que só têm Modern Standby (s2idle) não suspendem | `lume hardware` diz qual é o caso | 1.1 |
| Notebook | O touchpad I2C depende do ig4 e do iichid; a 3.1 os carrega no boot quando o devmatch não carrega | se não funcionar: `doas kldload ig4 iichid hmt` e mande o `lume relatorio` | 3.1 |
| Notebook | Microfone embutido e câmeras MIPI (as que não são USB) costumam não funcionar no FreeBSD | um microfone ou câmera USB | 1.0 |
| Notebook | Leitor de digital e Bluetooth: sem suporte, ou suporte limitado, no FreeBSD | — | 1.0 |
| Caixa | Programas que desenham a própria janela de abrir arquivos (como o GIMP) não usam o seletor do sistema: continuam vendo só as pastas do manifesto | abrir o arquivo pelo Dolphin, com "Abrir com" | 2.13 |
| Loja | O Chromium e o qBittorrent vêm do repositório "latest" do FreeBSD quando somem do trimestral; esse caminho ainda não foi testado num computador de verdade | instalar uma vez pela loja e relatar | 2.12 |
| Windows | Programas com proteção anticópia, drivers e programas grandes (MATLAB, SolidWorks) costumam não rodar no Wine; os de 32 bits são limitados no FreeBSD 15 | a Ajuda mostra os substitutos | 1.3 |
| Mac | Programas do Mac comuns não rodam: o `lume-macho` é experimental e não tem as bibliotecas do macOS | docs/MACOS.md | 2.0 |
| Mercados | As cotações dependem de fontes de fora, que podem mudar ou bloquear sem aviso | relatar quando uma fonte parar | 2.2 |

## Experimental (não bloqueia a beta)

| O quê | Por quê |
|---|---|
| A sessão **LumeBSD (experimental)** (o compositor `lume-moldura`) | ainda pouco testada em hardware de verdade; vários monitores só numa placa e só lado a lado; arrastar e soltar entre um programa do X11 e um do Wayland não funciona |
| O **Recado** | a criptografia é um protocolo próprio que ninguém de fora revisou; para sigilo de verdade, use um mensageiro auditado |
| As **chamadas de voz** e o **rádio LoRa** do Recado | as chamadas só foram testadas entre programas na mesma máquina; o LoRa, só com o rádio simulado |
| O **brilho pela luz ambiente** | testado com sensores simulados; o Dell e muitos notebooks não têm sensor |
| O **`lume-macho`** | um estudo; veja docs/MACOS.md |
