#!/bin/sh
# Constrói o pendrive do LumeBSD "Farol" (ao vivo + instalador) a partir do
# código-fonte do FreeBSD 15.1.
# Roda em Linux (cross-build com LLVM) ou FreeBSD. Uso: sh build-lumebsd.sh
#
# Precisa de: git, cargo (Rust: as ferramentas, ferramentas/montar), curl e
# bsdtar (libarchive-tools), o wayland-scanner (libwayland-bin; os
# protocolos do lume-moldura); no Linux também python3 (o tools/build/make.py
# do FreeBSD), clang/lld/llvm 19 (o mesmo LLVM do FreeBSD 15.1),
# libarchive-dev, libbz2-dev, zlib1g-dev, bison, flex e time. Veja
# docs/ARQUITETURA.md.
set -e

TOP=$(cd "$(dirname "$0")" && pwd)
SRC=$TOP/src
OBJ=$TOP/obj
STAGE=$TOP/stage
PACOTES=$TOP/pacotes
JOBS=${JOBS:-$(nproc 2>/dev/null || sysctl -n hw.ncpu)}
VERSAO=$(cat "$TOP/VERSAO")
# O nome da imagem leva só X.Y da versão (2.0.0 -> LumeBSD-2.0-Farol-...),
# o mesmo que o workflow "Build completo" procura.
IMG=$TOP/LumeBSD-${VERSAO%.*}-Farol-pendrive.img
ISO=$TOP/LumeBSD-${VERSAO%.*}-Farol.iso
ATUALIZACAO=$TOP/atualizacao

# Commit do releng/15.1 em que os patches foram testados (FREEBSD_COMMIT=...
# para outro; o CI semanal confere o topo do ramo).
FREEBSD_COMMIT=${FREEBSD_COMMIT:-bb03631fe3b7a8bfa8071e8063f554528d4e4618}

# 1. Código-fonte do FreeBSD 15.1 + mudanças do LumeBSD
if [ ! -d "$SRC" ]; then
	git init -q "$SRC"
	git -C "$SRC" fetch -q --depth 1 \
	    https://github.com/freebsd/freebsd-src.git "$FREEBSD_COMMIT"
	git -C "$SRC" checkout -q FETCH_HEAD
fi
if [ ! -d "$SRC/usr.sbin/vigia" ]; then
	for p in "$TOP"/patches/*.patch; do
		(cd "$SRC" && git apply "$p")
	done
fi

mkdir -p "$OBJ"
export MAKEOBJDIRPREFIX=$OBJ
mk() {
	if [ "$(uname -s)" = FreeBSD ]; then
		make -C "$SRC" -j"$JOBS" SRCCONF="$TOP/conf/src.conf" \
		    KERNCONF=LUME "$@"
	else
		"$SRC/tools/build/make.py" \
		    --cross-bindir="${LLVM_BIN:-/usr/lib/llvm-19/bin}" \
		    --host-bindir="${HOST_BIN:-/usr/bin}" -j"$JOBS" \
		    SRCCONF="$TOP/conf/src.conf" TARGET=amd64 TARGET_ARCH=amd64 \
		    KERNCONF=LUME "$@"
	fi
}

# 2. Userland (com clang, ZFS e DTrace) e kernel LUME com todos os módulos
mk buildworld
mk buildkernel

# 3. Instalação num diretório, sem root (gera o METALOG)
rm -rf "$STAGE" && mkdir -p "$STAGE"
mk -DNO_ROOT DESTDIR="$STAGE" installworld distribution installkernel

# 4. Pacotes que vão no pendrive: gerenciador de pacotes, vídeo Intel, AMD e
#    NVIDIA, firmwares de vídeo e Wi-Fi e microcódigo da CPU (Intel e AMD)
"$TOP/ferramentas/montar" pacotes "$PACOTES" pkg drm-612-kmod nvidia-kmod \
    'gpu-firmware-intel-kmod-*' 'gpu-firmware-amd-kmod-*' \
    'gpu-firmware-radeon-kmod-*' wifi-firmware-iwlwifi-kmod \
    cpu-microcode-intel cpu-microcode-amd

# 4b. Os apps (Atualizações e Programas do LumeBSD, Qt 6) e os efeitos do
#     KWin (o filtro e-ink e as animações), compilados contra os pacotes do
#     FreeBSD; o Qt e o KWin em si vêm com o desktop, não no pendrive
"$TOP/ferramentas/montar" pacotes --sem-dependencias "$TOP/qt" qt6-base qt6-multimedia \
    kf6-kcoreaddons kf6-kconfig kf6-kglobalaccel plasma6-kwin plasma6-kwin-x11 \
    libepoxy libxcb xorgproto libdrm wayland libxkbcommon libglvnd mesa-libs \
    freetype2 png plasma6-kdecoration kf6-kwindowsystem libinput libudev-devd libxcb
"$TOP/ferramentas/montar" app "$STAGE" "$(ls "$TOP"/qt/qt6-base-[0-9]*.pkg | head -1)"
"$TOP/ferramentas/montar" efeitos "$STAGE" "$TOP/qt"
# O lume-motor (app/lume-motor): o motor de renderização vetorial
"$TOP/ferramentas/montar" motor "$STAGE" "$TOP/qt"
# O lume-moldura (app/lume-moldura): o compositor Wayland, sobre o motor
"$TOP/ferramentas/montar" moldura "$STAGE" "$TOP/qt"
# O lume-macho (mac/): programas do macOS, experimental
"$TOP/ferramentas/montar" mac "$STAGE"

# 5. Imagem do pendrive (UEFI e BIOS) e a .iso (DVD, máquina virtual ou
#    pendrive; UEFI e BIOS)
"$TOP/ferramentas/montar" pendrive --iso "$ISO" "$STAGE" "$PACOTES" \
    "$OBJ$SRC/amd64.amd64/tmp/legacy/bin" "$IMG" "$VERSAO"

# 6. Pacote de atualização (lume atualizar): o sistema base inteiro e o índice
#    e as novidades que o app mostra
"$TOP/ferramentas/montar" atualizacao "$STAGE" "$VERSAO" "$ATUALIZACAO" \
    --notas "$TOP/docs/novidades.md"

echo
echo "Pronto: $IMG e $ISO (LumeBSD $VERSAO)"
echo "Atualização: $ATUALIZACAO/ (publique atualizacao.txt, o .tar.zst e as notas juntos)"
echo "Grave num pendrive de 8 GB ou mais (no Windows: Rufus, modo DD;"
echo "no Linux/FreeBSD: dd if=$(basename "$IMG") of=/dev/SEU_PENDRIVE bs=1m)."
