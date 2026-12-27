#!/bin/bash
# Renders the real PS4 screens (list, menu, detail, setup, busy, AI dialog; English and Arabic) to PPM files in /tmp/ghost_preview on this machine.
set -e; cd "$(dirname "$0")"
OUT=/tmp/ghost_preview; rm -rf $OUT; mkdir -p $OUT/assets; cp fonts/*.ttf img/logo.raw $OUT/assets/
clang++ -std=gnu++17 -O1 -w -Itests/host -I/usr/include/freetype2 -DGHOST_APP_VERSION='"1.3.3"' tests/preview_ui.cpp ghost_library/ghost_library/core.cpp /tmp/ghost_core_tests/miniz.o -lfreetype -o $OUT/preview_ui -DMINIZ_NO_STDIO
$OUT/preview_ui $OUT/assets
ls $OUT
