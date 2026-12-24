#!/bin/sh
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
# Builds the two programs that hold arqCADE's TMS34010 and TMS34020 against MAME's: build.sh <MAME 0.289 source folder> <output folder>; then
# <output folder>/fuzz TESTS SEED [1 for the 34020] for the instructions, and lines, with the same, for what a line's start and the host do
set -e
here=$(cd "$(dirname "$0")" && pwd); repo=$here/../../..; out=$2
python3 "$here/patch.py" "$1" "$out"
folders=$(for d in "$repo"/arqulators/cpu/*/ "$repo"/arqulators/snd/*/; do printf ' -I%s' "$d"; done)
gcc -std=gnu11 -O2 -Wall -Wextra -c -I"$here" -I"$repo/src" -I"$repo/arqulators" $folders -o "$out/mine.o" "$here/mine.c"
for t in fuzz lines; do g++ -std=gnu++20 -O1 -fwrapv -w -I"$here/stub" -I"$out" -I"$here" -o "$out/$t" "$here/$t.cpp" "$out/mine.o"; done
