#!/bin/sh
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later

# Runs a set in MAME and in arqCADE and compares every frame's picture:
#
#   tools/mamecmp.sh folder set [frames]
#
# folder holds the set's zip as MAME wants it. ARCRUN and MAME name the two programs (build/arcrun and mame).
# The pictures are compared exactly, then with each color allowed to be
# off by a little (8 of 255); the first frame that differs by more is written as ours.ppm and mame.ppm.
set -e
folder=$1 set=$2 frames=${3:-1800}
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
ARC_FRAMES="$work/mame.raw" ARC_COUNT=$frames "${MAME:-mame}" "$set" -rompath "$folder" -video none -sound none -nothrottle \
	-skip_gameinfo -snapview native -norotate -seconds_to_run $((frames / 59 + 5)) -autoboot_delay 0 -autoboot_script "$here/mameframes.lua" \
	-cfg_directory "$work/cfg" -nvram_directory "$work/nvram" > "$work/mame.log" 2>&1 || { tail -5 "$work/mame.log"; exit 1; }
"${ARCRUN:-$here/../build/arcrun}" -mame -f "$frames" -raw "$work/ours.raw" "$folder/$set.zip"
python3 "$here/framecmp.py" "$work/ours.raw" "$work/mame.raw" ${WIDTH:-384} ${HEIGHT:-224}
