#!/bin/bash
# Build Ghost-Library.pkg inside WSL/Linux. Usage: ps4/build-pkg.sh [server-url]
set -e
export OO_PS4_TOOLCHAIN=/opt/OpenOrbis/OpenOrbis/PS4Toolchain
export DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1
export CLR_OPENSSL_VERSION_OVERRIDE=1.1
export LD_LIBRARY_PATH=/opt/ssl11/root/usr/lib/x86_64-linux-gnu
SERVER="${1:-http://127.0.0.1:5080}"
SRC="$(cd "$(dirname "$0")/ghost_library" && pwd)"
B=/tmp/ghost_pkg_build; rm -rf $B; mkdir -p $B; cp -r "$SRC" $B/ghost_library
cd $B/ghost_library
S=$OO_PS4_TOOLCHAIN/samples/font
mkdir -p sce_module assets/fonts sce_sys/about
cp $S/sce_module/libc.prx $S/sce_module/libSceFios2.prx sce_module/
cp $S/sce_sys/about/right.sprx sce_sys/about/
cp "$(dirname "$SRC")"/img/logo.raw assets/fonts/   # same folder as the fonts: the PKG tool trips over a second asset subfolder
cp "$(dirname "$SRC")"/fonts/*.ttf "$(dirname "$SRC")"/fonts/OFL.txt assets/fonts/
make SERVER="$SERVER"
cp IV0000-GHST00001_00-GHOSTLIBRARY0000.pkg "$(dirname "$SRC")/Ghost-Library.pkg"
ls -la "$(dirname "$SRC")/Ghost-Library.pkg"