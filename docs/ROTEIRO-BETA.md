# Roteiro da beta: o LumeBSD no meio da beta até 31/12/2026

A meta de Kalel: o LumeBSD **no meio da fase beta até a virada do ano**
(31 de dezembro de 2026, horário de Brasília).

Na escala da avaliação de dezembro (fundação, alpha, beta, estável), a
3.0 é um **alpha amplo**: entrega imagens e tem muita coisa, mas boa parte
só foi testada no QEMU. **Beta** quer dizer uso diário possível, com
arestas. **Meio da beta** é a beta já sem surpresas grandes: o que existe
está congelado e testado, e o que sobra são correções.

## O critério do meio da beta

Os oito itens abaixo, todos atendidos, contam como o meio da beta.
Cada um diz como se confere.

| # | Item | Como se confere | Situação |
|---|---|---|---|
| 1 | **Recursos congelados** | nenhum recurso novo entra até a 4.0; só correções, testes e documentação | a partir da 3.1 |
| 2 | **Instalação testada a cada versão** | o Build completo instala o pendrive novo num disco (ZFS com GELI) e dá boot nele no QEMU, com conferências que falham de verdade; uma vez por versão, no notebook de referência | 3.1 (CI); Dell na 3.1 e na 3.2 |
| 3 | **Atualização testada a cada versão** | o Build completo instala a versão anterior publicada, atualiza para a nova pelo `lume atualizar`, confere a versão, a confirmação e a volta (`lume atualizar voltar`) | 3.1 |
| 4 | **Sem publicar no escuro** | a Release só sai se a instalação e a atualização passarem | 3.1 |
| 5 | **Hardware de referência aprovado** | a lista de `docs/hardware/` (vídeo, Wi-Fi, som, touchpad, teclas, brilho, suspender e acordar, USB, impressora, monitor externo) passa no notebook de referência, com o resultado gravado no repositório; nenhum travamento conhecido na sessão padrão (Plasma com o tema Papel) | Dell na 3.2 |
| 6 | **Nenhum problema crítico aberto** | nada em `docs/PROBLEMAS-CONHECIDOS.md` marcado como crítico (perde dados, não dá boot, não instala, não atualiza, trava a sessão padrão) | 3.2 |
| 7 | **Documentação de usuário em dia** | README, notas da versão e guia do pendrive com a versão certa (o README ainda dizia 2.0), problemas conhecidos, como relatar um problema (`lume relatorio`) | 3.1 |
| 8 | **O experimental marcado como tal** | o que não está pronto para o dia a dia diz isso na tela e na documentação, e não bloqueia a beta | 3.1 |

### O que entra na beta e o que fica experimental

**Na beta (o núcleo):** o pendrive e a .iso, o instalador, as atualizações
com volta, a máquina do tempo, o Plasma 6 com o tema Papel e o filtro
e-ink, a detecção de vídeo (Intel, AMD, NVIDIA), o Wi-Fi, a loja e a caixa
dos programas, os eventos e os diálogos do sistema, o Páginas, os Números,
o Palco, as Finanças e os Mercados, a forja, o vigia e a Ajuda.

**Experimental (vai junto, mas não bloqueia a beta):**

- a sessão **LumeBSD (experimental)**, com o compositor `lume-moldura`;
- o **Recado**: funciona, mas usa um protocolo de criptografia próprio que
  ninguém de fora revisou; para assuntos sérios, use um mensageiro auditado;
- as **chamadas de voz** e o **rádio LoRa** do Recado (o LoRa só foi testado
  com o rádio simulado);
- o **`lume-macho`** (programas do Mac).

### O hardware de referência

Enquanto o ThinkPad P16v (Intel + NVIDIA) não volta, a referência é o
**Dell Inspiron 15 5000** (P75F, Core i7-8565U, só a Intel UHD 620, 16 GB,
NVMe de 256 GB e HD de 1 TB, Wi-Fi Intel AC 9462, touchpad I2C, sem
sensor de luz). Ele cobre a Intel integrada, que ainda não tinha sido
testada em hardware real. O desktop (Core i5-10400F com GTX 1650 ou
1080 Ti) cobre a NVIDIA. O P16v entra quando voltar, para o híbrido.

## As versões até 31/12

Cada versão sai num PR com o CI verde; Kalel mescla e roda o Build
completo com "Publicar como Release".

| Versão | Quando (meta) | O que traz | Kalel |
|---|---|---|---|
| **3.0** | 21-22/12 | os cinco itens do roteiro (PR 21); o último com recursos novos | mesclar o PR 21; Build completo, Release v3.0.0 |
| **3.1, beta 1** | 22-23/12 | o congelamento; o Build completo instala, atualiza da 3.0 e volta, e só publica se passar; `lume relatorio` e `lume hardware relatorio`; a lista de hardware; os problemas conhecidos; o README, as notas e o guia na versão certa; o experimental marcado | mesclar; Build completo, Release v3.1.0; testar no Dell pela lista e mandar o `lume relatorio` |
| **3.2, beta 2 (o meio da beta)** | 27-28/12 | o cursor pela placa na sessão LumeBSD (PR 24, a pedido de Kalel); a correção do Xwayland que às vezes não abria (do ramo da 4.0); o teste antes de publicar entra no Plasma; as correções do que o Dell e o desktop mostrarem; nada crítico aberto; a atualização 3.1 → 3.2 testada no CI | mesclar; Build completo, Release v3.2.0; repetir a lista no Dell |
| **3.2.x** | 29-31/12 | só se o teste da 3.2 achar algo | mesclar e publicar |

Depois da virada (a caminho da beta 3 e da versão estável): o pkgbase e um
repositório próprio feito com o poudriere, o Secure Boot com um carregador
assinado, a revisão da criptografia do Recado (ou a troca pela libsignal) e
o P16v com o híbrido. Os recursos novos do roteiro 3.x (o compositor fase 4,
o Recado fase 4, o `lume-macho`) voltam na 4.0.

## Andamento

| Data | O que aconteceu |
|---|---|
| 21/12 | critério e roteiro escritos; a 3.0 no PR 21, verde, esperando o merge |
| 21/12 | 3.1 (beta 1) no PR 22, por cima do PR 21 |
| 21/12 | a 3.0 publicada (v3.0.0) |
| 27/12 | o cursor por hardware (PR 24) no main; a 3.1 ainda no PR 23; a 3.2 aberta por cima dela, sem a lista do Dell ainda |
