#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Recebe as fotos que a máquina virtual manda pela rede (o QEMU leva
10.0.2.2 ao host): cada conexão traz o nome do arquivo na primeira linha e
depois o arquivo. Grava em PASTA.

    python3 tests/receber-fotos.py PASTA [PORTA]
"""
import os
import socketserver
import sys

PASTA = sys.argv[1]
os.makedirs(PASTA, exist_ok=True)


class Receber(socketserver.StreamRequestHandler):
    def handle(self):
        nome = os.path.basename(self.rfile.readline().decode().strip())
        if not nome:
            return
        dados = self.rfile.read()
        with open(os.path.join(PASTA, nome), "wb") as f:
            f.write(dados)
        print(f"foto: {nome} ({len(dados)} bytes)", flush=True)


socketserver.TCPServer.allow_reuse_address = True
with socketserver.TCPServer(("0.0.0.0", int(sys.argv[2]) if len(sys.argv) > 2 else 8002), Receber) as s:
    s.serve_forever()
