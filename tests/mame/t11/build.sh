#!/bin/sh
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
# Builds a program that holds arqCADE's T-11 against MAME's: build.sh <MAME 0.289 source folder> <output folder>; then <output folder>/fuzz CASES SEED
set -e
here=$(cd "$(dirname "$0")" && pwd); repo=$here/../../..; mame=$1; out=$2; mkdir -p "$out/mame"
cp "$mame"/src/devices/cpu/t11/t11.cpp "$mame"/src/devices/cpu/t11/t11.h "$mame"/src/devices/cpu/t11/*.hxx "$out/mame/"  # (away from its disassembler)
: > "$out/mame/t11dasm.h"
gcc -std=gnu11 -O1 -Wall -Wextra -c -I"$repo/src" -o "$out/mine.o" "$repo/src/cput11.c"
g++ -std=c++20 -O1 -w -I"$here/stub" -I"$out/mame" -I"$repo/src" -o "$out/fuzz" "$here/fuzz.cpp" "$out/mine.o"
