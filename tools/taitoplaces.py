#!/usr/bin/env python3
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""Usage: taitoplaces.py > places.lua (from the repository's root)

Lists where each set of Taito's boards has its work RAM, tiles, colors and sprites, and how much of each to compare,
from their files and src/sets.inc, for tools/mameframes.lua. Colors behind a chip's registers are "pcr".
"""
import re

BOARDS = {
	"TAITOF2": ("src/taito/f2.c", {"WORK": ("WORK", 0, 0x10000), "TILES": ("TILES", 0, 0x10000), "BIG": ("TILES", 0, 0x10000),
		"COLORS": ("COLORS", 0, 0x2000), "SPRITES": ("SPRITES", 0, 0x10000)}),
	"TAITOB": ("src/taito/b.c", {"WORK": ("WORK", 0, 0x4000), "COLORS": ("COLORS", 0, 0x2000), "PICTURE": ("TILES", 0, 0x10000)}),
	"RASTAN": ("src/taito/rastan.c", {"WORK": ("WORK", 0, 0x4000), "COLORS": ("COLORS", 0, 0x1000), "TILES": ("TILES", 0, 0x10000), "SCREENS": ("TILES", 0, 0x10000),
		"DOTS": ("TILES", 0, 0x10000), "SPRITES": ("SPRITES", 0, 0x800), "SPRITES_LOW": ("SPRITES", 0, 0x800)}),
}
sets = open("src/sets.inc", encoding="utf-8").read()
print("return {")
for board, (source, kinds) in BOARDS.items():
	text = re.sub(r"\\\n", " ", open(source, encoding="utf-8").read())
	macros = {m.group(1): m.group(2) for m in re.finditer(r"^#define (PLACES_\w+)(?:\(\w+\))? (.*)$", text, re.M)}
	machines = {}
	for m in re.finditer(r'^\t\{ "(\w+)", (.*?)(?=^\t\{ "|^\};)', text, re.M | re.S):
		body = m.group(2)
		for _ in range(2):  # (one list may hold another)
			body = re.sub(r"\b(PLACES_\w+)\b", lambda n: macros[n.group(1)], body)
		where = {"COLORS": '{ "pcr", 0x%X }' % kinds["COLORS"][2]}
		found = set()
		for kind, first in re.findall(r"\{ (\w+), (?:[A-Z0-9_]+, ){1,2}(0x\w+)", body):
			if kind in kinds and kinds[kind][0] not in found:  # (the first processor's)
				name, more, size = kinds[kind]
				found.add(name)
				where[name] = "{ 0x%X, 0x%X }" % (int(first, 16) + more, size)
				if kind == "PICTURE":  # (one chip has both)
					where["SPRITES"] = "{ 0x%X, 0x4000 }" % (int(first, 16) + 0x10000)
		machines[m.group(1)] = "{ %s }" % ", ".join(where[k] for k in ("WORK", "TILES", "COLORS", "SPRITES"))
	for name, machine in re.findall(r'^\t\{"(\w+)", "(?:[^"\\]|\\.)*", "(?:[^"\\]|\\.)*", "(\w+)".*ARC_BOARD_%s' % board, sets, re.M):
		if machine in machines:
			print("\t%s = %s," % (name, machines[machine]))
print("}")
