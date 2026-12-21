# Computadores testados

Cada computador testado tem um arquivo aqui, gerado no próprio computador:

```
lume relatorio hardware
```

Ele grava `lumebsd-hardware-<fabricante>-<modelo>.md` na pasta pessoal,
com a parte automática (o `lume hardware`) já preenchida e uma lista para
marcar à mão: vídeo, Wi-Fi, som, microfone, touchpad, teclas, suspender e
acordar, bateria, pendrive, monitor pela HDMI, impressora, câmera,
atualização e uma hora de uso. Para cada item que falhar, junte o
`doas lume relatorio`.

O critério do meio da beta (docs/ROTEIRO-BETA.md, item 5) pede a lista
inteira aprovada no notebook de referência, com o resultado gravado aqui.

| Computador | Vídeo | Papel | Última versão testada | Resultado |
|---|---|---|---|---|
| [Dell Inspiron 15 5000 (P75F)](dell-inspiron-15-5000.md) | Intel UHD 620 | referência enquanto o P16v não volta | — | a testar na 3.1 |
| [Desktop Core i5-10400F](desktop-i5-10400f.md) | GeForce GTX 1650 e GTX 1080 Ti | a NVIDIA | 1.x (relato) | funcionou (relato, sem a lista) |
| Lenovo ThinkPad P16v | Intel + NVIDIA (híbrido) | o híbrido | — | quando voltar |
