# Dell Inspiron 15 5000 (P75F, 5584/5580)

O notebook de referência da beta enquanto o ThinkPad P16v não volta.
Substitua este arquivo pelo que `lume relatorio hardware` gravar nele.

- Processador: Intel Core i7-8565U (Whiskey Lake)
- Vídeo: só a Intel UHD 620 (driver i915 do drm-612-kmod)
- Memória: 16 GB
- Discos: NVMe de 256 GB e HD de 1 TB
- Wi-Fi: Intel Wireless-AC 9462 (iwlwifi)
- Touchpad: I2C (HID sobre I2C: ig4 + iichid + hmt)
- Sensor de luz: não tem
- Saídas: HDMI

## O que olhar com mais cuidado

- **O touchpad** (I2C): a 3.1 carrega o ig4 e o iichid no boot se o devmatch não carregar.
- **Suspender e acordar** com a Intel UHD 620: a tela, o Wi-Fi e o som voltando.
- **O brilho**: as teclas e a bandeja (o `backlight` pelo i915).
- **A HDMI** no Plasma: estender e espelhar.
- **A impressora**, pelo Plasma e pelo portal num programa da caixa.

## Resultado

A testar na 3.1.
