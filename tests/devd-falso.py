#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Um devd de mentira (para os testes do lume-eventos no Linux): um socket
Unix de fluxo, como o /var/run/devd.pipe, que manda a todos os conectados
cada linha nova escrita no arquivo ENTRADA.

    python3 tests/devd-falso.py SOCKET ENTRADA
"""
import os
import select
import socket
import sys
import time

caminho, entrada = sys.argv[1], sys.argv[2]
if os.path.exists(caminho):
    os.unlink(caminho)
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
s.bind(caminho)
s.listen(8)
open(entrada, "a").close()
f = open(entrada, "rb")
f.seek(0, 2)
clientes = []
while True:
    r, _, _ = select.select([s] + clientes, [], [], 0.1)
    for x in r:
        if x is s:
            c, _ = s.accept()
            clientes.append(c)
        elif not x.recv(64):
            clientes.remove(x)
            x.close()
    linhas = f.read()
    if linhas:
        for c in list(clientes):
            try:
                c.sendall(linhas)
            except OSError:
                clientes.remove(c)
    time.sleep(0.05)
