#!/bin/sh
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later

# Saved states of every set in some folders: states.sh folder... (JOBS=n: that many at a time)
# Each is saved after frame 600, with a coin and start pressed before, loaded in another mode, saved again and played on.
# It is good when the second state is the first byte for byte and the pictures and the sound go on the same. The others are named.
here=$(cd "$(dirname "$0")" && pwd)
arcrun=$here/arcrun-$(uname -m)
[ -x "$arcrun" ] || arcrun=${ARCRUN:-arcrun}
[ -n "$1" ] || { sed -n 's/^# //p' "$0" | sed -n 3,5p; exit 1; }
work=$(mktemp -d) && trap 'rm -rf "$work"' EXIT
cat > "$work/one.sh" <<'E1'
set=$(basename "$2"); set=${set%.*}
said=$(timeout -k 10 300 "$1" -set "$set" -mode fast -f 800 -state 600 -statemode exact -press coin@300-306 -press start@400-406 "$2" 2>&1)
case $? in
	0) echo "$set good" ;;
	*) echo "$set: $(echo "$said" | grep -E "state|arcrun:" | grep -v "replays the same" | tr '\n' ' ' | cut -c1-420)" ;;
esac
E1
for folder in "$@"; do find "$folder" -maxdepth 1 \( -name '*.zip' -o -name '*.7z' \) -print0; done |
	xargs -0 -P "${JOBS:-2}" -n 1 sh "$work/one.sh" "$arcrun" > "$work/said"
sort "$work/said" | grep -v ' good$'
echo "$(grep -c ' good$' "$work/said") of $(wc -l < "$work/said") good"
