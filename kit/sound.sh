#!/bin/sh
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later

# The sound of some sets beside MAME's: sound.sh mame folder set...
# Both play the same presses (KEYS="coin@600-605 ...", or the ones of realsets.py), and soundlike has a line for each set.
# FRAMES=n (2100), JOBS=n sets at a time (2), KEEP=folder keeps the recordings, which are 10 MB a minute, there.
# soundlike is tools/soundlike.c, built with: cc -O2 -o soundlike soundlike.c -lm
here=$(cd "$(dirname "$0")" && pwd)
arcrun=$here/arcrun-$(uname -m)
[ -x "$arcrun" ] || arcrun=${ARCRUN:-arcrun}
[ -n "$3" ] || { sed -n 's/^# //p' "$0" | sed -n 3,6p; exit 1; }
mame=$1 folder=$(cd "$2" && pwd); shift 2
work=$(mktemp -d) && trap 'rm -rf "$work"' EXIT
[ -n "$KEYS" ] || KEYS=$(python3 -c '
import re, sys
print(" ".join(eval(re.search(r"^PLAY = (\"\"\".*?\"\"\")", open(sys.argv[1]).read(), re.M | re.S).group(1)).split()))' "$here/realsets.py")
[ -z "$KEEP" ] || { mkdir -p "$KEEP" && KEEP=$(cd "$KEEP" && pwd); }
export here arcrun mame folder work KEYS KEEP FRAMES="${FRAMES:-2100}"
cat > "$work/one.sh" <<'E1'
set=$1; mkdir -p "$work/$set" && cd "$work/$set" || exit
presses=; for key in $KEYS; do presses="$presses -press $key"; done
file=$folder/$set.zip; [ -f "$file" ] || file=$folder/$set.7z
timeout -k 10 600 "$arcrun" -mame -set "$set" -f "$FRAMES" $presses -wav ours.wav "$file" > ours.txt 2>&1 &
"$arcrun" -set "$set" -wires "$file" > wires 2> /dev/null
KIT_WIRES=$PWD/wires ARC_FRAMES=/dev/null ARC_COUNT=$FRAMES ARC_KEYS=$KEYS ARC_KEYS_LAG=0 timeout -k 10 900 "$mame" "$set" -noreadconfig -rompath "$folder" -samplepath "$folder/samples" -homepath "$PWD" \
	-video none -sound none -samplerate 48000 -wavwrite "$PWD/mame.wav" -nothrottle -skip_gameinfo \
	-autoboot_delay 0 -autoboot_script "$here/mameframes.lua" -cfg_directory cfg -nvram_directory nvram > mame.txt 2>&1
wait
if [ -s ours.wav ] && [ -s mame.wav ]; then "${SOUNDLIKE:-$here/soundlike}" ours.wav mame.wav "$set"
else echo "$set: no recording: $(grep -hE 'arcrun:|rror|missing' ours.txt mame.txt | head -n 2 | tr '\n' ' ' | cut -c1-200)"; fi
[ -z "$KEEP" ] || for side in ours mame; do [ -s $side.wav ] && mv $side.wav "$KEEP/$set-$side.wav"; done
cd "$work" && rm -rf "${work:?}/$set"
E1
for set in "$@"; do echo "$set"; done | xargs -P "${JOBS:-2}" -n 1 sh "$work/one.sh"
