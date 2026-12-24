#!/bin/sh
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
# Builds a program that holds arqCADE's 8088 against MAME's: build.sh <MAME 0.289 source folder> <output folder>; then <output folder>/fuzz CASES SEED
set -e
here=$(cd "$(dirname "$0")" && pwd); repo=$here/../../..; mame=$1; out=$2; mkdir -p "$out"
folders=$(for d in "$repo"/arqulators/cpu/*/ "$repo"/arqulators/snd/*/; do printf ' -I%s' "$d"; done)
gcc -std=gnu11 -O1 -c -I"$repo/src" -I"$repo/arqulators" $folders -o "$out/mine.o" "$repo/src/cpu8088.c"
g++ -std=c++20 -O1 -w -I"$here/stub" -I"$mame/src/devices" -I"$repo/src" -o "$out/fuzz" "$here/fuzz.cpp" "$out/mine.o"
