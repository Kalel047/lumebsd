#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Confere o som que a placa da máquina virtual tocou (gravado pelo monitor
do QEMU, wavcapture) no teste da sessão do MediaKit (tests/sessao-midia.sh):
em ordem, o tom de 1000 Hz do lume-midia, os dois servidores ao mesmo tempo
(500 e 1500 Hz: o kernel mistura os dois no /dev/dsp) e o acorde do .wav de
44,1 kHz (dó, mi e sol). Cada trecho: as frequências que dominam (Goertzel),
a duração e se houve buracos (o som faltando no meio).

    python3 tests/midia-som.py SOM.wav
"""
import math
import struct
import sys
import wave


def goertzel(x, taxa, f):
    k = 2 * math.cos(2 * math.pi * f / taxa)
    s1 = s2 = 0.0
    for v in x:
        s1, s2 = v + k * s1 - s2, s1
    return math.sqrt(max(0.0, s1 * s1 + s2 * s2 - k * s1 * s2)) / len(x)


def main():
    w = wave.open(sys.argv[1])
    taxa, canais = w.getframerate(), w.getnchannels()
    d = w.readframes(w.getnframes())
    a = struct.unpack("<%dh" % (len(d) // 2), d)[::canais]
    x = [v / 32768 for v in a]
    print("som: %.1f s a %d Hz" % (len(x) / taxa, taxa))
    # Os trechos com som (blocos de 10 ms com energia; pausas de mais de
    # 150 ms separam).
    bloco = taxa // 100
    tem = [max(abs(v) for v in x[i:i + bloco]) > 0.02 for i in range(0, len(x) - bloco, bloco)]
    trechos, ini, quieto = [], None, 0
    for i, t in enumerate(tem):
        if t:
            if ini is None:
                ini = i
            quieto = 0
        elif ini is not None:
            quieto += 1
            if quieto > 15:
                trechos.append((ini, i - quieto + 1))
                ini, quieto = None, 0
    if ini is not None:
        trechos.append((ini, len(tem)))
    # (Um impulso ou um clique: menos de 50 ms; não conta.)
    trechos = [(i, f) for i, f in trechos if f - i >= 5]
    candidatas = [262, 330, 392, 500, 1000, 1500, 440, 750]
    achados = []
    for i, f in trechos:
        y = x[i * bloco:f * bloco]
        meio = y[len(y) // 4: 3 * len(y) // 4][:taxa // 2]
        e = {c: goertzel(meio, taxa, c) for c in candidatas}
        topo = max(e.values())
        fortes = sorted(c for c in candidatas if e[c] > topo * 0.4)
        # Buracos: blocos de 10 ms sem som no meio do trecho.
        buracos = sum(1 for t in tem[i:f] if not t)
        achados.append((fortes, (f - i) / 100, buracos))
        print("  %.2f s: %.2f s de %s Hz, %d buracos de 10 ms" % (i / 100, (f - i) / 100, "+".join(map(str, fortes)), buracos))
    esperado = [([1000], 1.5), ([500, 1500], 1.5), ([262, 330, 392], 1.5)]
    ok = len(achados) == len(esperado)
    for (fortes, dur, buracos), (quer, qdur) in zip(achados, esperado):
        ok = ok and fortes == quer and abs(dur - qdur) < 0.15 and buracos == 0
    print("som: " + ("tudo certo" if ok else "FALHOU: esperava " + "; ".join("%s Hz por %.1f s" % (q, d) for q, d in esperado)))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
