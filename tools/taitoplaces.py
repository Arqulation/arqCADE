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
	"TAITOP0": '{ { 0xE000, 0x1000 }, { 0xF000, 0x300 }, { 0xC000, 0x2000 }, { ":none#", 0x400 } }',
	"BUBLBOBL": "{ { 0xE000, 0x1800 }, { 0xC000, 0x2000 }, { 0xF800, 0x200 } }",
	"ARKANOID": "{ { 0xC000, 0x800 }, { 0xE000, 0x1000 } }",
	"FLSTORY": '{ { 0xE000, 0x800, all = 0x2000 }, { 0xC000, 0x800, all = 0x1000 }, { 0xDC00, 0xC0 }, { ":#m_paletteram", 0x200 }, { ":#m_paletteram_ext", 0x200 } }',
	"LKAGE": '{ { 0xE000, 0x800 }, { 0xF400, 0xC00 }, { 0xE800, 0x800 }, { ":spriteram", 0x60, all = 0x80 } }',
	"BUGGYCHL": '{ { 0x8000, 0x1000 }, { ":charram", 0x2000 }, { 0xC800, 0x800 }, { ":spriteram", 0x80 }, { ":palette", 0x80 }, { ":scrollh", 0x100 }, { ":scrollv", 0x20 }, { ":#m_sprite_lookup", 0x2000 } }',
	"LOVE40": '{ { 0x8000, 0x800 }, { 0x9000, 0x800 }, { 0x9800, 0x100 }, { ":#m_pixram1", 0x4000 }, { ":#m_pixram2", 0x4000 } }',
	"BIGEVGLF": '{ { 0xC000, 0x1000 }, { ":main_sub", 0x400 }, { ":paletteram", 0x800 }, { ":spriteram1", 0x800 }, { ":spriteram2", 0xC0 } }',
	"RETOFINV": '{ { ":sharedram", 0x1800 }, { ":fg_videoram", 0x800 }, { ":bg_videoram", 0x800 } }',
	"BKING": '{ { 0x8000, 0x400 }, { ":playfield_ram", 0x800 } }',
	"PITNRUN": '{ { 0x8000, 0x800 }, { ":videoram1", 0x800 }, { ":videoram2", 0x1000 }, { ":spriteram", 0x100 } }',
	"SUPERQIX": '{ { 0xE000, 0x2000 }, { ":bitmapram", 0x7000 }, { ":bitmapram2", 0x7000 }, { ":palette", 0x100 } }',
	"ASHNOJOE": "{ { 0x4C000, 0x4000 }, { 0x40000, 0x2000 }, { 0x42000, 0x2000 }, { 0x44000, 0x1000 }, { 0x45000, 0x1000 }, { 0x46000, 0x1000 }, { 0x48000, 0x1000 }, { 0x49000, 0x1000 } }",
	"KSAYAKYU": "{ { 0xA000, 0x800 }, { 0xB000, 0x800 }, { 0xB800, 0x800 } }",
	"GLADIATR": "{ { 0xF000, 0x800 }, { 0xC000, 0xC00 }, { 0xD000, 0x800 }, { 0xD800, 0x800 }, { 0xE000, 0x800 }, { 0xE800, 0x800 } }",
	"HALLEYS": '{ { ":blitter_ram", 0x1000 }, { 0xF000, 0xF00 }, { ":io_ram", 0xC0 }, { 0xFFC0, 0x20 } }',
	"CHAKNPOP": '{ { 0x8000, 0x800 }, { ":vram", 0x8000 }, { ":tx_ram", 0x400 }, { 0x9800, 0x100 } }',
	"TSAMURAI": "{ { 0xC000, 0x1000 }, { 0xE000, 0x800 }, { 0xE800, 0x800 }, { 0xF000, 0x400 } }",
	"ROLLRACE": '{ { 0xC000, 0x1000 }, { ":videoram", 0x400 }, { ":colorram", 0x80 }, { 0xF000, 0x100 } }',
	"JOLLYJGR": '{ { 0x8000, 0x800 }, { ":videoram", 0x400 }, { ":bitmap", 0x6000 }, { 0x9800, 0x100 } }',
	"SUPRRIDR": '{ { 0x8000, 0x800 }, { ":fgram", 0x800 }, { ":bgram", 0x400 }, { ":spriteram", 0xC0 } }',
	"GSWORD": '{ { 0x9000, 0x1000 }, { 0xB000, 0x800 }, { 0xA000, 0x800 }, { ":spriteattram", 0x80 } }',
	"QIX": '{ { ":sharedram", 0x400 }, { 0x8400, 0x400 }, { ":nvram", 0x400 }, { ":palette", 0x400 }, { ":videoram", 0x10000 } }',
	"EXZISUS": '{ { ":sharedram_ab", 0x800 }, { ":sharedram_ac", 0x1000 }, { ":objectram0", 0x600 }, { ":videoram0", 0x1A00 }, { ":objectram1", 0x600 }, { ":videoram1", 0x1A00 } }',
	"KIKIKAI": '{ { ":mainram", 0x2800 }, { 0xE800, 0x800 }, { ":subram", 0x800 } }',
	"LSASQUAD": '{ { 0xA000, 0x2000 }, { ":videoram", 0x2000 }, { ":scrollram", 0x400 }, { ":spriteram", 0x200, all = 0x400 } }',
	"TAITOSJ": '{ { 0x8000, 0x800 }, { 0xC000, 0x1000 }, { 0xD000, 0x200 }, { ":paletteram", 0x80 }, { ":characterram", 0x3000 }, { ":none#", 0x800 } }',
	"TAITOF3": "{ { 0x400000, 0x20000 }, { 0x610000, 0x10000 }, { 0x440000, 0x8000 }, { 0x600000, 0x10000 }, { 0x620000, 0x20000 } }",
	"TAITOSZ": "{ { 0x200000, 0x20000 }, { 0x800000, 0x10000 }, { 0xA00000, 0x10000 }, { 0x300000, 0x4000 }, { 0x900000, 0x10000 } }"}
OTHERS = {"raimais": PLAIN["TAITOL"].replace("0x8000", "0xA000")}  # (by machine)
for name in ("nycaptor", "cyclshtg", "bronx"):
	OTHERS[name] = '{ { 0xE000, 0x2000 }, { 0xC000, %s }, { 0xDC00, 0xC0 }, { ":paletteram", 0x200 }, { ":paletteram_ext", 0x200 } }' % ("0x800, all = 0x1000" if name == "nycaptor" else "0x1000")
for name in ("missb2", "bublpong"):
	OTHERS[name] = '{ { 0xE000, 0x1800 }, { 0xC000, 0x2000 }, { 0xF800, 0x200 }, { ":bgpalette", 0x200 } }'
OTHERS["knightba"] = '{ { ":mainram", 0x2800 }, { 0xE800, 0x800 }, { ":none#", 0x800 } }'
OTHERS["daikaiju"] = '{ { 0xA000, 0x2000 }, { ":videoram", 0x2000 }, { ":scrollram", 0x400 }, { ":spriteram", 0x400 } }'
OTHERS["vsgongf"] = '{ { 0xC000, 0x800, all = 0x1000 }, { 0xE000, 0x47C, all = 0x800 }, { ":none#", 0x800 }, { ":none#", 0x400 } }'
OTHERS["pbillian"] = OTHERS["pbillianb"] = '{ { 0xE000, 0x2000 }, { ":palette", 0x200 } }'
for name in ("zookeep", "zookeepbl"):
	OTHERS[name] = PLAIN["QIX"].replace("0x8400", "0x0400")
OTHERS["kikstart"] = '{ { 0x8000, 0x800 }, { 0xC000, 0x1000 }, { ":none#", 0x100 }, { ":spriteram", 0x100 }, { ":paletteram", 0x80 }, { ":characterram", 0x3000 }, { ":kikstart_scroll", 0x800 } }'
OTHERS["undoukai"] = PLAIN["LOVE40"].replace("0x8000,", "0xA000,").replace("0x9", "0xB")
for name in ("superchs", "chase3"):
	OTHERS[name] = "{ { 0x100000, 0x20000 }, { 0x180000, 0x10000 }, { 0x280000, 0x8000, all = 0x10000 }, { 0x140000, 0x2000, all = 0x4000 }, { 0x200000, 0x10000 } }"
for name in ("wgp", "wgp2"):
	OTHERS[name] = "{ { 0x100000, 0x4000 }, { 0x300000, 0x10000 }, { 0x700000, 0x2000 }, { 0x400000, 0xE000 }, { 0x500000, 0x18000 } }"
for name in ("gunbustr", "gunbustrj"):
	OTHERS[name] = "{ { 0x200000, 0x20000 }, { 0x800000, 0x10000 }, { 0x900000, 0x2000, all = 0x10000 }, { 0x300000, 0x2000, all = 0x4000 }, { \":none#\", 0x10000 } }"
for name in re.findall(r'^\t\{ "(\w+)", \w+, \w+, ON_(?:FIRST|SECOND),', open("src/taito/p0.c", encoding="utf-8").read(), re.M):  # (colors that are RAM)
	OTHERS[name] = PLAIN["TAITOP0"].replace(":none#", ":palette")
sets = open("src/sets.inc", encoding="utf-8").read()
print("return {")
for board, (source, kinds) in BOARDS.items():
	text = re.sub(r"\\\n", " ", open(source, encoding="utf-8").read())
	macros = {m.group(1): m.group(2) for m in re.finditer(r"^#define (PLACES_\w+)(?:\(\w+\))? (.*)$", text, re.M)}
	machines = {}
	for m in re.finditer(r'^\t\{ "(\w+)", (.*?)(?=^\t\{ "|^\};|^#)', text, re.M | re.S):
		if m.group(1) in OTHERS:
			machines[m.group(1)] = OTHERS[m.group(1)]
			continue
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
			print("\t[\"%s\"] = %s," % (name, machines[machine]))
for board, where in PLAIN.items():
	for name, machine in re.findall(r'^\t\{"(\w+)", "(?:[^"\\]|\\.)*", "(?:[^"\\]|\\.)*", "(\w+)".*ARC_BOARD_%s\b' % board, sets, re.M):
		print("\t[\"%s\"] = %s," % (name, OTHERS.get(machine, where)))
print("}")
