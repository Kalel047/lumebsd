#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
#
# O lume-portal (o seletor de arquivos dos apps na caixa), sem a jail: um
# barramento D-Bus com a mesma configuração que o lume-caixa escreve (tirada
# do lume-caixa.c), e este script no lugar do serviço da caixa, do outro lado
# do socket. Confere:
#   - o barramento da caixa não tem serviços que se ativam sozinhos;
#   - o portal avisa "pronto" e diz a versão 3 do FileChooser;
#   - OpenFile pede "abrir" ao serviço e responde com o caminho de dentro;
#   - SaveFile pede "salvar"; vários arquivos; cancelar dá 1; um erro do
#     serviço dá 2 (o app não recebe nada);
#   - um app Qt de verdade (o tema xdgdesktopportal) recebe o caminho de
#     dentro pelo QFileDialog.
#
#   python3 tests/portal.py ./lume-portal lume-caixa.c PASTA [./cliente-qt]

import os
import re
import shutil
import socket
import subprocess
import sys
import time

BIN = os.path.realpath(sys.argv[1])
FONTE = sys.argv[2]
T = os.path.realpath(sys.argv[3])
CLIENTE = os.path.realpath(sys.argv[4]) if len(sys.argv) > 4 else None
shutil.rmtree(T, ignore_errors=True)
os.makedirs(T)
procs = []


def falhou(msg):
    print("FALHOU:", msg)
    try:
        print("--- portal")
        print(open(T + "/portal.log").read()[-3000:])
    except OSError:
        pass
    for p in procs:
        p.kill()
    sys.exit(1)


def ok(msg):
    print("ok:", msg)


# A configuração do barramento, como o lume-caixa a escreve.
c = open(FONTE).read()
m = re.search(r'CONFIG_BARRAMENTO\[\] =\n((?:\s*".*"\n?)+);', c)
if not m:
    falhou("não achei o CONFIG_BARRAMENTO no lume-caixa.c")
xml = "".join(bytes(s, "utf-8").decode("unicode_escape").encode("latin-1").decode("utf-8")
              for s in re.findall(r'"((?:[^"\\]|\\.)*)"', m.group(1)))
open(T + "/barramento.conf", "w").write(xml)
os.makedirs(T + "/run")
leitura, escrita = os.pipe()
d = subprocess.Popen(["dbus-daemon", "--config-file=" + T + "/barramento.conf",
                      "--address=unix:path=" + T + "/run/bus", "--nofork", "--nopidfile",
                      "--print-address=%d" % escrita], pass_fds=[escrita])
procs.append(d)
os.close(escrita)
END = os.read(leitura, 4096).decode().strip()
if not END.startswith("unix:path=" + T):
    falhou("o barramento não subiu: " + END)
env = dict(os.environ, DBUS_SESSION_BUS_ADDRESS=END)


def gdbus(*args, timeout=10):
    r = subprocess.run(["gdbus", "call", "--session"] + list(args), env=env,
                       capture_output=True, text=True, timeout=timeout)
    return r.stdout.strip() + r.stderr.strip()


at = gdbus("--dest", "org.freedesktop.DBus", "--object-path", "/org/freedesktop/DBus",
           "--method", "org.freedesktop.DBus.ListActivatableNames")
if at != "(['org.freedesktop.DBus'],)":
    falhou("o barramento da caixa ativa serviços: " + at)
ok("o barramento da caixa não sobe serviços sozinho")

# O portal, com este script no lugar do serviço da caixa.
nosso, dele = socket.socketpair()
escolha = T + "/escolha"
log = open(T + "/portal.log", "w")


def subir_portal(escolher):
    e = dict(os.environ, LUME_PORTAL_BARRAMENTO=END, LUME_PORTAL_FD=str(dele.fileno()),
             LUME_PORTAL_ESCOLHA=escolher, LUME_PORTAL_DEPURAR="1", LUME_PORTAL_APP="Teste",
             QT_QPA_PLATFORM="offscreen")
    e.pop("DBUS_SESSION_BUS_ADDRESS", None)
    p = subprocess.Popen([BIN], env=e, stdout=log, stderr=log,
                         pass_fds=[dele.fileno()])
    procs.append(p)
    return p


os.makedirs(T + "/casa")
doc = T + "/casa/relatório.txt"
open(doc, "w").write("conteúdo\n")
outro = T + "/casa/outro.txt"
open(outro, "w").write("2\n")
portal = subir_portal(doc)
nosso.settimeout(8)
linha = b""
while not linha.endswith(b"\n"):
    linha += nosso.recv(1)
if linha != b"pronto\n":
    falhou("o portal não disse pronto: %r" % linha)
ok("o portal avisa o serviço quando está pronto")

v = gdbus("--dest", "org.freedesktop.portal.Desktop", "--object-path",
          "/org/freedesktop/portal/desktop", "--method",
          "org.freedesktop.DBus.Properties.Get", "org.freedesktop.portal.FileChooser", "version")
if v != "(<uint32 3>,)":
    falhou("a versão: " + v)
ok("o FileChooser diz a versão 3")

pedidos = []


def servir(respostas, n):
    """Responde N pedidos do portal (ok com o caminho de dentro, ou erro)."""
    nosso.settimeout(10)
    buf = b""
    for i in range(n):
        while b"\n" not in buf:
            buf += nosso.recv(4096)
        l, buf = buf.split(b"\n", 1)
        pedidos.append(l.decode())
        nosso.sendall(respostas[i].encode() + b"\n")


def chamar(metodo, opcoes, respostas, nped, sinais=1):
    mon = subprocess.Popen(["gdbus", "monitor", "--session", "--dest",
                            "org.freedesktop.portal.Desktop"], env=env,
                           stdout=subprocess.PIPE, text=True)
    time.sleep(0.4)
    r = gdbus("--dest", "org.freedesktop.portal.Desktop", "--object-path",
              "/org/freedesktop/portal/desktop", "--method",
              "org.freedesktop.portal.FileChooser." + metodo, "", "Título", opcoes)
    if nped:
        servir(respostas, nped)
    fim = time.time() + 8
    resp = ""
    while time.time() < fim:
        l = mon.stdout.readline()
        if "Request.Response" in l:
            resp = l
            break
    mon.kill()
    return r, resp


r, resp = chamar("OpenFile", "{'handle_token': <'t1'>, 'filters': <[('Texto', [(uint32 0, '*.txt'), (uint32 1, 'text/plain')])]>}",
                 ["ok /var/run/lume-docs/0/relatório.txt"], 1)
if "/request/" not in r or not r.endswith("/t1',)"):
    falhou("OpenFile não devolveu o pedido: " + r)
if pedidos[-1] != "abrir " + doc:
    falhou("o pedido ao serviço: " + pedidos[-1])
if "uint32 0" not in resp or "file:///var/run/lume-docs/0/relat%C3%B3rio.txt" not in resp:
    falhou("a resposta do OpenFile: " + resp)
ok("Abrir: o serviço põe o arquivo na caixa e o app recebe o caminho de dentro")

portal.kill()
portal.wait()
portal = subir_portal(T + "/casa/novo.odt")
nosso.recv(7)
r, resp = chamar("SaveFile", "{'handle_token': <'t2'>, 'current_name': <'novo.odt'>}",
                 ["ok /var/run/lume-docs/1/novo.odt"], 1)
if pedidos[-1] != "salvar " + T + "/casa/novo.odt" or "file:///var/run/lume-docs/1/novo.odt" not in resp:
    falhou("Salvar: %s / %s" % (pedidos[-1], resp))
if os.path.exists(T + "/casa/novo.odt"):
    falhou("o portal criou o arquivo (é o serviço que cuida)")
ok("Salvar: o serviço é quem cuida do arquivo (uma cópia que volta)")

portal.kill()
portal.wait()
portal = subir_portal(doc + ":" + outro)
nosso.recv(7)
r, resp = chamar("OpenFile", "{'handle_token': <'t3'>, 'multiple': <true>}",
                 ["ok /var/run/lume-docs/2/relatório.txt", "ok /var/run/lume-docs/3/outro.txt"], 2)
if "lume-docs/2/" not in resp or "lume-docs/3/outro.txt" not in resp:
    falhou("vários: " + resp)
ok("vários arquivos de uma vez")

portal.kill()
portal.wait()
portal = subir_portal("-")
nosso.recv(7)
antes = len(pedidos)
r, resp = chamar("OpenFile", "{'handle_token': <'t4'>}", [], 0)
if "uint32 1" not in resp or len(pedidos) != antes:
    falhou("cancelar: " + resp)
ok("cancelar: resposta 1, nada pedido ao serviço")

portal.kill()
portal.wait()
portal = subir_portal(doc)
nosso.recv(7)
r, resp = chamar("OpenFile", "{'handle_token': <'t5'>}", ["erro arquivos demais nesta caixa"], 1)
if "uint32 2" not in resp or "uris" in resp:
    falhou("erro do serviço: " + resp)
ok("um erro do serviço: resposta 2, o app não recebe nada")

if CLIENTE:
    e = dict(env, QT_QPA_PLATFORM="offscreen", QT_QPA_PLATFORMTHEME="xdgdesktopportal")
    cl = subprocess.Popen([CLIENTE], env=e, stdout=subprocess.PIPE,
                          stderr=subprocess.DEVNULL, text=True)
    procs.append(cl)
    servir(["ok /var/run/lume-docs/4/relatório.txt"], 1)
    try:
        saida = cl.communicate(timeout=10)[0].strip()
    except subprocess.TimeoutExpired:
        falhou("o app Qt não voltou do QFileDialog")
    if saida != "/var/run/lume-docs/4/relatório.txt":
        falhou("o app Qt recebeu: %r" % saida)
    ok("um app Qt (tema xdgdesktopportal) abre pelo portal e recebe o caminho de dentro")

for p in procs:
    p.kill()
print("portal: tudo certo")
