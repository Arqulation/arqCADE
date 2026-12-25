#!/bin/sh
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
# mamecore.sh SET OPTION… : MAME's libretro core run with the options of MAME's own program, where a machine has only the core. It is what to give
# realsets.py as --mame and sound.sh as its MAME. The options that the core can't take are left out; it shows and plays nothing.
# MAMECORE=/usr/lib/libretro/mame_libretro.so ; RETRORUN=./retrorun, which is Arqulators' tools/retrorun.c:
#	cc -O2 -Iarqulators/libretro -o kit/retrorun arqulators/tools/retrorun.c -ldl
core=${MAMECORE:-/usr/lib/libretro/mame_libretro.so}; run=${RETRORUN:-$(dirname "$0")/retrorun}
[ "$1" = -version ] && echo "MAME's libretro core ($core)" && exit
work=$(mktemp -d "${HOME:-/tmp}/core.XXXXXX") || exit 1; mkdir -p "$work/system/mame"
line=$1; shift
while [ $# -gt 0 ]; do
	case $1 in
	-video|-sound) shift ;;
	-noreadconfig|-nothrottle|-skip_gameinfo) ;;
	*" "*) line="$line \"$1\"" ;;
	*) line="$line $1" ;;
	esac; shift
done
# (Where a cabinet shows its picture in a mirror, the core turns it by itself. What is compared is the picture that the board makes.)
echo "$line -noflipx -noflipy" > "$work/set.cmd"
"$run" "$core" "$work/set.cmd" $((${ARC_COUNT:-900} + 5)) --system "$work/system" 2>&1 | grep -v -i -e fontconfig -e 'Illegal float value for joystick'
rm -r "$work"
