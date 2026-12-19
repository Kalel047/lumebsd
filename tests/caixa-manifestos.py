#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Confere os manifestos de permissões dos apps da loja (lume caixa): só as
chaves que o lume-caixa conhece, com os tipos certos, no formato simples que
ele lê (uma chave por linha); cada app existe no catálogo da loja e não é um
atalho da web.

    python3 tests/caixa-manifestos.py fonte/usr.sbin/lume-configurar/loja
"""
import os
import re
import sys
import tomllib

PASTAS = {"documentos", "imagens", "musica", "videos", "downloads",
          "area-de-trabalho", "modelos", "publico"}
TEXTO = {"nome", "comando", "desktop", "memoria"}
SIMNAO = {"rede", "gpu", "som", "camera", "x11", "dbus"}
NUMERO = {"cpu", "processos"}


def conferir(caminho, catalogo):
    erros = []
    app = os.path.basename(caminho)[:-5]
    if not re.fullmatch(r"[A-Za-z0-9_-][A-Za-z0-9_.-]{0,59}", app):
        erros.append("nome de arquivo inválido")
    with open(caminho, "rb") as f:
        bruto = f.read().decode()
    # O lume-caixa corta no primeiro '#' e lê "chave = valor" por linha.
    for n, linha in enumerate(bruto.splitlines(), 1):
        linha = linha.split("#", 1)[0].strip()
        if linha and not re.fullmatch(r"[a-z0-9_]+ = .+", linha):
            erros.append(f"linha {n}: uma chave por linha, 'chave = valor'")
    m = tomllib.loads(bruto)
    for k, v in m.items():
        if k in TEXTO:
            ok = isinstance(v, str) and v != ""
        elif k in SIMNAO:
            ok = isinstance(v, bool)
        elif k in NUMERO:
            ok = isinstance(v, int) and v > 0
        elif k == "pastas":
            ok = isinstance(v, list) and all(
                isinstance(p, str) and p.split(":")[0] in PASTAS and
                (":" not in p or p.endswith(":leitura")) for p in v)
        else:
            ok = False
        if not ok:
            erros.append(f"chave '{k}' desconhecida ou com valor errado: {v!r}")
    for k in ("nome", "comando", "desktop"):
        if k not in m:
            erros.append(f"falta '{k}'")
    if "memoria" in m and not re.fullmatch(r"[0-9]+(\.[0-9]+)?[KMG]?", m["memoria"]):
        erros.append(f"memoria: {m['memoria']!r} (use \"2G\", \"512M\")")
    if "desktop" in m and ("/" in m["desktop"] or not m["desktop"].endswith(".desktop")):
        erros.append(f"desktop: {m['desktop']!r}")
    if app not in catalogo:
        erros.append("o app não está no catálogo da loja")
    elif catalogo[app].startswith("web:"):
        erros.append("atalhos da web não usam a caixa")
    return erros


def main():
    loja = sys.argv[1]
    catalogo = {}
    with open(os.path.join(loja, "catalogo")) as f:
        for linha in f:
            if linha.startswith(("#", "@")) or "|" not in linha:
                continue
            c = linha.split("|")
            catalogo[c[0]] = c[3]
    pasta = os.path.join(loja, "permissoes")
    falhou = False
    nomes = sorted(n for n in os.listdir(pasta) if n.endswith(".toml"))
    for nome in nomes:
        for e in conferir(os.path.join(pasta, nome), catalogo):
            print(f"{nome}: {e}")
            falhou = True
    print(f"{len(nomes)} manifestos")
    sys.exit(1 if falhou else 0)


if __name__ == "__main__":
    main()
