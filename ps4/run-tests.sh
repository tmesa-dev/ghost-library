#!/bin/bash
# Builds and runs the native tests for the PS4 core (needs clang++ and clang).
set -e
cd "$(dirname "$0")"
OUT=/tmp/ghost_core_tests
mkdir -p $OUT
clang -c -O1 -DMINIZ_NO_STDIO -DMINIZ_NO_TIME ghost_library/ghost_library/miniz.c -o $OUT/miniz.o
clang++ -std=c++17 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -DMINIZ_NO_STDIO -DMINIZ_NO_TIME tests/core_tests.cpp ghost_library/ghost_library/core.cpp $OUT/miniz.o -o $OUT/core_tests
$OUT/core_tests