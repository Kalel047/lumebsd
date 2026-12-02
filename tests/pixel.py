#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""A cor de pontos de um PNG RGBA de 8 bits (as fotos do lume-moldura), sem
bibliotecas: uma linha "R G B" para cada ponto.

    python3 tests/pixel.py FOTO.png X Y [X Y ...]
"""
import struct
import sys
import zlib


def linhas(caminho, ate):
    d = open(caminho, "rb").read()
    w, h = struct.unpack(">II", d[16:24])
    idat = b""
    i = 8
    while i < len(d):
        n = struct.unpack(">I", d[i:i + 4])[0]
        if d[i + 4:i + 8] == b"IDAT":
            idat += d[i + 8:i + 8 + n]
        i += 12 + n
    raw = zlib.decompress(idat)
    passo = w * 4
    ant = bytearray(passo)
    saida = []
    for y in range(min(ate + 1, h)):
        f = raw[y * (passo + 1)]
        ln = bytearray(raw[y * (passo + 1) + 1:(y + 1) * (passo + 1)])
        for x in range(passo):
            a = ln[x - 4] if x >= 4 else 0
            b = ant[x]
            c = ant[x - 4] if x >= 4 else 0
            if f == 1:
                ln[x] = (ln[x] + a) & 255
            elif f == 2:
                ln[x] = (ln[x] + b) & 255
            elif f == 3:
                ln[x] = (ln[x] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                ln[x] = (ln[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        saida.append(ln)
        ant = ln
    return saida


def main():
    pontos = [(int(sys.argv[i]), int(sys.argv[i + 1])) for i in range(2, len(sys.argv) - 1, 2)]
    ls = linhas(sys.argv[1], max(y for _, y in pontos))
    for x, y in pontos:
        print(*ls[y][4 * x:4 * x + 3])


if __name__ == "__main__":
    main()
