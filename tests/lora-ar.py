#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
#
# O ar entre rádios LoRa de mentira (para o tests/recado-fase3.sh): um pty
# por rádio (PASTA/radio-NOME, como o /dev/cuaU0 de um módulo transparente);
# cada quadro (SLIP) que um escreve chega a todos os outros, menos uma parte,
# perdida ao acaso (PERDA, de 0 a 1). Tudo o que passa pelo ar fica em
# PASTA/ar.log (para conferir que não vai nada legível).
#
#   python3 tests/lora-ar.py PASTA ana,caio,davi PERDA

import os
import random
import select
import sys
import tty

T, nomes, perda = sys.argv[1], sys.argv[2].split(","), float(sys.argv[3])
random.seed(1234)
radios = {}
for n in nomes:
    m, s = os.openpty()
    tty.setraw(s)
    link = os.path.join(T, "radio-" + n)
    if os.path.lexists(link):
        os.unlink(link)
    os.symlink(os.ttyname(s), link)
    radios[m] = {"nome": n, "escravo": s, "buf": b""}
ar = open(os.path.join(T, "ar.log"), "ab")
contagem = open(os.path.join(T, "ar-quadros"), "w")
total = perdidos = 0
print("pronto", flush=True)
while True:
    prontos, _, _ = select.select(list(radios), [], [], 1)
    for m in prontos:
        try:
            d = os.read(m, 4096)
        except OSError:
            continue
        r = radios[m]
        r["buf"] += d
        partes = r["buf"].split(b"\xc0")
        r["buf"] = partes.pop()
        for q in partes:
            if not q:
                continue
            total += 1
            ar.write(q + b"\n")
            ar.flush()
            if random.random() < perda:
                perdidos += 1
                continue
            for outro in radios:
                if outro != m:
                    os.write(outro, b"\xc0" + q + b"\xc0")
        contagem.seek(0)
        contagem.write("%d %d\n" % (total, perdidos))
        contagem.flush()
