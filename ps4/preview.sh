#!/bin/bash
# Renders the PS4 text engine to a PPM/PNG on this machine (no console needed). Usage: ps4/preview.sh [out.ppm]
set -e; cd "$(dirname "$0")"
clang++ -std=c++17 -O1 -I/usr/include/freetype2 tests/render_preview.cpp ghost_library/ghost_library/core.cpp /tmp/ghost_core_tests/miniz.o -lfreetype -o /tmp/render_preview
/tmp/render_preview fonts "${1:-/tmp/preview.ppm}"
