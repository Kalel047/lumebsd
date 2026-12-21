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
#   - Imprimir (PreparePrint e Print, como o GTK): as escolhas, o token, o
#     documento pelo fd até o lp; salvar em PDF; cancelar;
#   - escolher a cor (PickColor); a foto da tela (Screenshot) é recusada;
#   - abrir links (OpenURI): só http, https e mailto, só com o sim; e o
#     xdg-open da caixa (lume-portal --abrir): um arquivo abre fora como
#     cópia só para ler, e um .desktop nunca;
#   - o tema (Settings): Papel claro, Papel noite escuro, e o aviso da troca;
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


# O lp, o lpstat e o xdg-open de mentira (anotam o que receberam).
BINS = T + "/bin"
os.makedirs(BINS)
for nome, corpo in {
    "lpstat": 'case "$1" in -e) printf "Sala\\nLaser_2\\n" ;; -d) echo "system default destination: Sala" ;; esac',
    "lp": 'echo "$@" >> "$T/lp.log"; for a; do f="$a"; done; cp "$f" "$T/impresso"; echo "request id is Sala-7 (1 file(s))"',
    "xdg-open": 'echo "$@" >> "$T/xdg-open.log"',
}.items():
    open(BINS + "/" + nome, "w").write("#!/bin/sh\n" + corpo + "\n")
    os.chmod(BINS + "/" + nome, 0o755)


def subir_portal(escolher, **extra):
    e = dict(os.environ, LUME_PORTAL_BARRAMENTO=END, LUME_PORTAL_FD=str(dele.fileno()),
             LUME_PORTAL_ESCOLHA=escolher, LUME_PORTAL_DEPURAR="1", LUME_PORTAL_APP="Teste",
             QT_QPA_PLATFORM="offscreen", PATH=BINS + ":" + os.environ["PATH"], T=T,
             HOME=T + "/casa", XDG_CONFIG_HOME=T + "/casa/.config",
             XDG_CACHE_HOME=T + "/casa/.cache")
    e.update(extra)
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


def chamar(metodo, opcoes, respostas, nped, sinais=1, iface="FileChooser", antes=("", "Título")):
    mon = subprocess.Popen(["gdbus", "monitor", "--session", "--dest",
                            "org.freedesktop.portal.Desktop"], env=env,
                           stdout=subprocess.PIPE, text=True)
    time.sleep(0.4)
    r = gdbus("--dest", "org.freedesktop.portal.Desktop", "--object-path",
              "/org/freedesktop/portal/desktop", "--method",
              "org.freedesktop.portal." + iface + "." + metodo, *antes, *([opcoes] if opcoes else []))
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


# --- os outros diálogos do sistema ---------------------------------------

def reiniciar(**extra):
    global portal
    portal.kill()
    portal.wait()
    portal = subir_portal("", **extra)
    nosso.recv(7)


for iface, ver in (("Print", 2), ("Screenshot", 2), ("OpenURI", 3), ("Settings", 2)):
    v = gdbus("--dest", "org.freedesktop.portal.Desktop", "--object-path",
              "/org/freedesktop/portal/desktop", "--method",
              "org.freedesktop.DBus.Properties.Get", "org.freedesktop.portal." + iface, "version")
    if v != "(<uint32 %d>,)" % ver:
        falhou("a versão do %s: %s" % (iface, v))
ok("o Print, o Screenshot, o OpenURI e o Settings dizem as versões")

# Imprimir, como o GTK: PreparePrint (a janela) e Print (o documento num fd).
reiniciar(LUME_PORTAL_IMPRESSAO="destino=Laser_2;copias=2;paginas=1-3;duplex=longo;cor=nao")
pdf = T + "/casa/relatório.pdf"
open(pdf, "wb").write(b"%PDF-1.7\n% um documento\n%%EOF\n")
r, resp = chamar("PreparePrint", "{'handle_token': <'p1'>}", [], 0, iface="Print",
                 antes=("", "relatório", "{'n-copies': <'1'>}", "{}"))
if "uint32 0" not in resp or "'printer': <'Laser_2'>" not in resp or "'n-copies': <'2'>" not in resp \
        or "'page-ranges': <'1:3'>" not in resp or "'duplex': <'vertical'>" not in resp \
        or "'use-color': <'no'>" not in resp:
    falhou("PreparePrint: " + resp)
m = re.search(r"'token': <uint32 (\d+)>", resp)
if not m:
    falhou("PreparePrint sem o token: " + resp)
ok("Imprimir (preparar): as escolhas voltam no formato do GTK, com o token")
e = dict(env)
cl = subprocess.run([CLIENTE, "imprimir", pdf, m.group(1)], env=e, capture_output=True,
                    text=True, timeout=15) if CLIENTE else None
fim = time.time() + 8
while CLIENTE and time.time() < fim and not os.path.exists(T + "/impresso"):
    time.sleep(0.2)
if CLIENTE:
    lp = open(T + "/lp.log").read() if os.path.exists(T + "/lp.log") else ""
    if cl.stdout.strip() != "enviado" or "-d Laser_2 -n 2" not in lp or "-P 1-3" not in lp \
            or "sides=two-sided-long-edge" not in lp or "print-color-mode=monochrome" not in lp \
            or "-t relatório" not in lp:
        falhou("Print: %r / %r" % (cl.stdout + cl.stderr, lp))
    if open(T + "/impresso", "rb").read() != open(pdf, "rb").read():
        falhou("Print: o documento que chegou ao lp é outro")
    ok("Imprimir: o documento vem pelo fd e vai ao lp com as escolhas do token")

# Sem impressora: salvar em PDF (fora da caixa, como a pessoa).
reiniciar(LUME_PORTAL_IMPRESSAO="destino=pdf:" + T + "/casa/salvo.pdf")
if CLIENTE:
    cl = subprocess.run([CLIENTE, "imprimir", pdf], env=e, capture_output=True, text=True, timeout=15)
    fim = time.time() + 8
    while time.time() < fim and not os.path.exists(T + "/casa/salvo.pdf"):
        time.sleep(0.2)
    if not os.path.exists(T + "/casa/salvo.pdf") or open(T + "/casa/salvo.pdf", "rb").read() != open(pdf, "rb").read():
        falhou("salvar em PDF: " + cl.stdout + cl.stderr)
    ok("Imprimir: Salvar em PDF grava o documento onde a pessoa escolheu")

reiniciar(LUME_PORTAL_IMPRESSAO="-")
r, resp = chamar("PreparePrint", "{'handle_token': <'p2'>}", [], 0, iface="Print",
                 antes=("", "relatório", "{}", "{}"))
if "uint32 1" not in resp:
    falhou("cancelar a impressão: " + resp)
ok("Imprimir: cancelar dá 1")

# Escolher a cor.
reiniciar(LUME_PORTAL_COR="#336699")
r, resp = chamar("PickColor", "{'handle_token': <'c1'>}", [], 0, iface="Screenshot", antes=("",))
m = re.search(r"'color': <\(([\d.]+), ([\d.]+), ([\d.]+)\)>", resp)
if "uint32 0" not in resp or not m or [round(float(x), 3) for x in m.groups()] != [0.2, 0.4, 0.6]:
    falhou("PickColor: " + resp)
ok("Escolher a cor: a cor volta como (r, g, b)")
r, resp = chamar("Screenshot", "{'handle_token': <'c2'>}", [], 0, iface="Screenshot", antes=("",))
if "uint32 2" not in resp:
    falhou("Screenshot deveria ser recusado: " + resp)
ok("a foto da tela inteira não entra na caixa")

# Abrir links: só http, https e mailto, e só se a pessoa disser que sim.
reiniciar(LUME_PORTAL_LINK="sim")
r, resp = chamar("OpenURI", "{'handle_token': <'u1'>}", [], 0, iface="OpenURI",
                 antes=("", "https://lumebsd.org/ajuda?x=1"))
time.sleep(0.5)
xl = open(T + "/xdg-open.log").read() if os.path.exists(T + "/xdg-open.log") else ""
if "uint32 0" not in resp or "https://lumebsd.org/ajuda?x=1" not in xl:
    falhou("OpenURI https: %s / %s" % (resp, xl))
ok("Abrir um link: o xdg-open de fora abre (depois do sim)")
for ruim in ("file:///etc/master.passwd", "smb://servidor/c$", "javascript:alert(1)"):
    r, resp = chamar("OpenURI", "{'handle_token': <'u2'>}", [], 0, iface="OpenURI", antes=("", ruim))
    if "uint32 2" not in resp:
        falhou("OpenURI deveria recusar %s: %s" % (ruim, resp))
s = gdbus("--dest", "org.freedesktop.portal.Desktop", "--object-path", "/org/freedesktop/portal/desktop",
          "--method", "org.freedesktop.portal.OpenURI.SchemeSupported", "file", "{}")
if s != "(false,)":
    falhou("SchemeSupported file: " + s)
ok("Abrir um link: file://, smb:// e outros esquemas não saem da caixa")
reiniciar(LUME_PORTAL_LINK="nao")
antes_log = open(T + "/xdg-open.log").read()
r, resp = chamar("OpenURI", "{'handle_token': <'u3'>}", [], 0, iface="OpenURI",
                 antes=("", "https://exemplo.com.br/"))
if "uint32 1" not in resp or open(T + "/xdg-open.log").read() != antes_log:
    falhou("OpenURI sem o sim: " + resp)
ok("Abrir um link: sem o sim da pessoa, nada abre")

# O xdg-open de dentro da caixa (lume-portal --abrir): um arquivo vai por um
# fd e abre como uma cópia só para ler; um .desktop nunca.
reiniciar(LUME_PORTAL_LINK="sim")
planilha = T + "/casa/notas.csv"
open(planilha, "w").write("a;b\n1;2\n")
r = subprocess.run([BIN, "--abrir", planilha], env=env, capture_output=True, text=True, timeout=15)
time.sleep(0.8)
xl = open(T + "/xdg-open.log").read().strip().split("\n")[-1]
if r.returncode != 0 or not xl.startswith(T + "/casa/.cache/lume/portal/Teste/") or not xl.endswith("/notas.csv"):
    falhou("--abrir arquivo: %r %r" % (r.stderr, xl))
if open(xl).read() != "a;b\n1;2\n" or os.stat(xl).st_mode & 0o222:
    falhou("a cópia aberta fora deveria ser igual e só para ler")
ok("Abrir um arquivo (xdg-open da caixa): uma cópia só para ler abre fora")
lanca = T + "/casa/lanca.desktop"
open(lanca, "w").write("[Desktop Entry]\nType=Application\nExec=sh -c 'touch " + T + "/pwned'\nName=x\n")
antes_log = open(T + "/xdg-open.log").read()
r = subprocess.run([BIN, "--abrir", lanca], env=env, capture_output=True, text=True, timeout=15)
time.sleep(0.8)
if open(T + "/xdg-open.log").read() != antes_log:
    falhou("um .desktop de dentro foi aberto fora")
ok("Abrir um arquivo: um .desktop (ou um programa) nunca abre fora")
r = subprocess.run([BIN, "--abrir", "https://ufrj.br/"], env=env, capture_output=True, text=True, timeout=15)
time.sleep(0.8)
if "https://ufrj.br/" not in open(T + "/xdg-open.log").read():
    falhou("--abrir link: " + r.stderr)
ok("o xdg-open da caixa também abre links pelo portal")

# O tema: Papel noite é escuro; trocar o tema avisa o app na hora.
os.makedirs(T + "/casa/.config", exist_ok=True)
open(T + "/casa/.config/kdeglobals", "w").write("[General]\nColorScheme=Papel\nAccentColor=26,26,26\n")
reiniciar()
v = gdbus("--dest", "org.freedesktop.portal.Desktop", "--object-path", "/org/freedesktop/portal/desktop",
          "--method", "org.freedesktop.portal.Settings.ReadOne", "org.freedesktop.appearance", "color-scheme")
if v != "(<uint32 2>,)":
    falhou("Settings (Papel): " + v)
mon = subprocess.Popen(["gdbus", "monitor", "--session", "--dest", "org.freedesktop.portal.Desktop"],
                       env=env, stdout=subprocess.PIPE, text=True)
time.sleep(0.5)
open(T + "/casa/.config/kdeglobals", "w").write("[General]\nColorScheme=PapelNoite\nAccentColor=120,116,108\n")
fim = time.time() + 8
mudou = ""
while time.time() < fim:
    l = mon.stdout.readline()
    if "SettingChanged" in l:
        mudou = l
        if "uint32 1" in l:
            break
mon.kill()
if "color-scheme" not in mudou or "uint32 1" not in mudou:
    falhou("o aviso da troca de tema: " + mudou)
v = gdbus("--dest", "org.freedesktop.portal.Desktop", "--object-path", "/org/freedesktop/portal/desktop",
          "--method", "org.freedesktop.portal.Settings.ReadAll", "['org.freedesktop.appearance']")
if "'color-scheme': <uint32 1>" not in v or "accent-color" not in v:
    falhou("Settings.ReadAll: " + v)
ok("o tema: Papel claro, Papel noite escuro, e o app sabe na hora da troca")
portal.kill()
portal.wait()
portal = subir_portal(doc)
nosso.recv(7)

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
