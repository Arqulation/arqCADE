#!/bin/sh
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later

# How fast each set in a folder runs, in each mode: speed.sh folder [frames]
folder=${1:?the folder of sets} frames=${2:-3000}
here=$(cd "$(dirname "$0")" && pwd)
arcrun=$here/arcrun-$(uname -m)
[ -x "$arcrun" ] || arcrun=${ARCRUN:-arcrun}
for zip in "$folder"/*.zip; do
	[ "$(basename "$zip")" = qsound.zip ] && continue
	line=$(basename "$zip" .zip)
	for mode in exact balanced fast; do
		speed=$("$arcrun" -mode $mode -time -f "$frames" "$zip" 2>/dev/null | sed -n 's/.* \([0-9.]*\) times full speed/\1/p')
		line="$line  $mode ${speed:-no}"
	done
	echo "$line"
done | sort -t' ' -k3,3 -rn
