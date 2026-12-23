#!/usr/bin/env python3
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""Usage: taitoplaces.py > places.lua (from the repository's root)

Lists where each set of Taito's boards has its work RAM, tiles, colors and sprites, and how much of each to compare,
from their files and src/sets.inc, for tools/mameframes.lua. Colors behind a chip's registers are "pcr", and "device#name" is
what MAME's device of that tag saves under that name (zeros where a set has no such device).
"""
import re

BOARDS = {
	"TAITOF2": ("src/taito/f2.c", {"WORK": ("WORK", 0, 0x10000), "TILES": ("TILES", 0, 0x10000), "BIG": ("TILES", 0, 0x10000),
		"COLORS": ("COLORS", 0, 0x2000), "SPRITES": ("SPRITES", 0, 0x10000)}),
	"TAITOB": ("src/taito/b.c", {"WORK": ("WORK", 0, 0x4000), "COLORS": ("COLORS", 0, 0x2000), "PICTURE": ("TILES", 0, 0x10000)}),
	"RASTAN": ("src/taito/rastan.c", {"WORK": ("WORK", 0, 0x4000), "COLORS": ("COLORS", 0, 0x1000), "TILES": ("TILES", 0, 0x10000), "SCREENS": ("TILES", 0, 0x10000),
		"DOTS": ("TILES", 0, 0x10000), "SPRITES": ("SPRITES", 0, 0x800), "SPRITES_LOW": ("SPRITES", 0, 0x800)}),
	"TAITOWIDE": ("src/taito/wide.c", {"WORK": ("WORK", 0, 0x4000), "TILES_ALL": ("TILES", 0, 0x10000), "BACKS": ("TILES", 0, 0x10000),
		"COLORS": ("COLORS", 0, 0x2000), "COLORS_ALL": ("COLORS", 0, 0x1000), "SPRITES": ("SPRITES", 0, 0x1000)}),
	"TAITOH": ("src/taito/h.c", {"WORK": ("WORK", 0, 0x4000), "PICTURE": ("TILES", 0, 0x20000), "PALETTE": ("COLORS", 0, 0x800)}),
	"TAITOZ": ("src/taito/z.c", {"WORK": ("WORK", 0, 0x4000), "SHARED": ("WORK", 0, 0x4000), "BACKS": ("TILES", 0, 0x10000), "COLORS": ("COLORS", 0, 0x2000), "TILES": ("TILES", 0, 0x10000), "BIG": ("TILES", 0, 0x10000),
		"SPRITES": ("SPRITES", 0, 0x1000)}),
}
# Those whose sets all have them at the same places
PLAIN = {"TAITOX": "{ { 0xF00000, 0x4000 }, { 0xE00000, 0x4000 }, { 0xB00000, 0x1000 } }",
	"TAITOL": '{ { 0x8000, 0x2000 }, { ":maincpu:vram", 0x10000 }, { ":maincpu:palette", 0x200 } }',
	"TAITOP0": "{ { 0xE000, 0x1000 }, { 0xF000, 0x300 } }",
	"BUBLBOBL": "{ { 0xE000, 0x1800 }, { 0xC000, 0x2000 }, { 0xF800, 0x200 } }",
	"TAITOF3": "{ { 0x400000, 0x20000 }, { 0x610000, 0x10000 }, { 0x440000, 0x8000 }, { 0x600000, 0x10000 }, { 0x620000, 0x20000 } }"}
OTHERS = {"raimais": PLAIN["TAITOL"].replace("0x8000", "0xA000")}  # (by machine)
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
		where = {"COLORS": '{ "pcr", 0x%X }' % next(k[2] for k in kinds.values() if k[0] == "COLORS")}
		found = set()
		for kind, first, last in re.findall(r"\{ (\w+), (?:[A-Z0-9_]+, ){0,2}(0x\w+)(?:, (0x\w+) \})?", body):
			if kind in kinds and kinds[kind][0] not in found:  # (the first processor's)
				name, more, size = kinds[kind]
				found.add(name)
				size = min(size, int(last, 16) + 1 - int(first, 16)) if last and board == "TAITOWIDE" else size
				where[name] = "{ 0x%X, 0x%X }" % (int(first, 16) + more, size)
				if name == "SPRITES" and board == "TAITOZ" and int(last, 16) + 1 - int(first, 16) < size:  # (some have less: the rest is zeros)
					where[name] = "{ 0x%X, 0x%X, all = 0x%X }" % (int(first, 16), int(last, 16) + 1 - int(first, 16), size)
				if kind == "PICTURE":  # (one chip has both)
					where["SPRITES"] = "{ 0x%X, 0x%X }" % ((int(first, 16) + 0x20400, 0x800) if board == "TAITOH" else (int(first, 16) + 0x10000, 0x4000))
		machines[m.group(1)] = "{ %s%s }" % (", ".join(where[k] for k in ("WORK", "TILES", "COLORS", "SPRITES")), ', { ":tc0150rod#m_ram", 0x2000 }' if board == "TAITOZ" else "")
	for name, machine in re.findall(r'^\t\{"(\w+)", "(?:[^"\\]|\\.)*", "(?:[^"\\]|\\.)*", "(\w+)".*ARC_BOARD_%s' % board, sets, re.M):
		if machine in machines:
			print("\t%s = %s," % (name, machines[machine]))
for board, where in PLAIN.items():
	for name, machine in re.findall(r'^\t\{"(\w+)", "(?:[^"\\]|\\.)*", "(?:[^"\\]|\\.)*", "(\w+)".*ARC_BOARD_%s\b' % board, sets, re.M):
		print("\t%s = %s," % (name, OTHERS.get(machine, where)))
print("}")
