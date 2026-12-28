#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Duas fotos do lume-moldura (PNG RGBA de 8 bits) são iguais, até TOL por
canal (1, se não disser)? Sem bibliotecas. Sai com 0 se são; senão diz
quantos pixels diferem, a maior diferença e a caixa deles.

    python3 tests/fotos-iguais.py A.png B.png [TOL]
"""
import struct
import sys
import zlib


def ler(caminho):
    d = open(caminho, "rb").read()
    w, h = struct.unpack(">II", d[16:24])
    idat = b""
    i = 8
    while i < len(d):
        n = struct.unpack(">I", d[i:i + 4])[0]
        if d[i + 4:i + 8] == b"IDAT":
            idat += d[i + 8:i + 8 + n]
        i += 12 + n
    return w, h, zlib.decompress(idat)


def linhas(w, h, raw):
    passo = w * 4
    ant = bytearray(passo)
    for y in range(h):
        f = raw[y * (passo + 1)]
        ln = bytearray(raw[y * (passo + 1) + 1:(y + 1) * (passo + 1)])
        if f == 1:
            for x in range(4, passo):
                ln[x] = (ln[x] + ln[x - 4]) & 255
        elif f == 2:
            for x in range(passo):
                ln[x] = (ln[x] + ant[x]) & 255
        elif f == 3:
            for x in range(passo):
                a = ln[x - 4] if x >= 4 else 0
                ln[x] = (ln[x] + (a + ant[x]) // 2) & 255
        elif f == 4:
            for x in range(passo):
                a = ln[x - 4] if x >= 4 else 0
                b = ant[x]
                c = ant[x - 4] if x >= 4 else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                ln[x] = (ln[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        yield bytes(ln)
        ant = ln


def main():
    tol = int(sys.argv[3]) if len(sys.argv) > 3 else 1
    wa, ha, ra = ler(sys.argv[1])
    wb, hb, rb = ler(sys.argv[2])
    if (wa, ha) != (wb, hb):
        print(f"tamanhos diferentes: {wa}x{ha} e {wb}x{hb}")
        return 1
    # Iguais byte a byte (o mesmo codificador, as mesmas linhas): pronto.
    if ra == rb:
        return 0
    n, maior, caixa = 0, 0, None
    for y, (la, lb) in enumerate(zip(linhas(wa, ha, ra), linhas(wb, hb, rb))):
        if la == lb:
            continue
        for x in range(0, wa * 4, 4):
            dif = max(abs(la[x + k] - lb[x + k]) for k in range(3))
            if dif > tol:
                n += 1
                maior = max(maior, dif)
                px = x // 4
                caixa = (px, y, px, y) if caixa is None else (min(caixa[0], px), min(caixa[1], y),
                                                             max(caixa[2], px), max(caixa[3], y))
    if n == 0:
        return 0
    print(f"{n} pixels diferem (até {maior}/255), de {caixa[0]},{caixa[1]} a {caixa[2]},{caixa[3]}")
    return 1


if __name__ == "__main__":
    sys.exit(main())
