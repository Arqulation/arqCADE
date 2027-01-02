#!/usr/bin/env python3
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later

"""Makes src/capcom/cps1-games.inc, how each CPS1 set's board is wired, from a MAME source tree.

    tools/mkcps1.py MAME_SOURCE > src/capcom/cps1-games.inc

The facts it takes from src/mame/capcom/cps1_v.cpp: where each version of the CPS-B has its registers and
which bits of its layer register turn which layer on, which graphics ROMs each game's PAL picks for which
tiles, and which version, PAL and extra ports each set has. No hardware document lists these per game.
"""

import re
import sys

SOURCE = "src/mame/capcom/cps1_v.cpp"
# Sets of src/altered.txt whose boards are like none of MAME's, by where their programs write and read: (set, CPS-B, PAL, the same four numbers)
OURS = [
	("pang3b6", "CPS_B_04", "mapper_CP1B1F", [0, 0, 0, 0]), ("pang3b7", "CPS_B_04", "mapper_CP1B1F", [0, 0, 0, 0]),
	("knightsb5", "CPS_B_21_DEF", "mapper_KR63B", [0x36, 0, 0x34, 0]), ("knightsh", "CPS_B_21_DEF", "mapper_KR63B", [0x36, 0, 0x34, 0]),
	("knightsh2", "CPS_B_21_DEF", "mapper_KR63B", [0x36, 0, 0x34, 0]),
	("kodda", "CPS_B_21_DEF", "mapper_KD29B", [0x36, 0, 0x34, 0]), ("kodh", "CPS_B_21_DEF", "mapper_KD29B", [0x36, 0, 0x34, 0]),
	("dinoh", "CPS_B_21_DEF", "mapper_CD63B", [0x36, 0, 0, 0]), ("dinot", "CPS_B_21_DEF", "mapper_CD63B", [0x36, 0, 0, 0]),
	("dinopic5", "CPS_B_21_QS2", "mapper_CD63B", [0, 0, 0, 0]), ("punisherb", "CPS_B_21_QS3", "mapper_PS63B", [0, 0, 0, 0]),
	("wofsgzb", "CPS_B_21_DEF", "mapper_apart", [0x36, 0, 0, 0]),
	("cps1demo", "CPS_B_04", "mapper_S224B", [0, 0, 0, 0x80]),  # (it asks for its colors once, before it has any: made for a board that copies them at every frame)
]
LAYERS = {"SPRITES": "OBJ", "SCROLL1": "SCROLL1", "SCROLL2": "SCROLL2", "SCROLL3": "SCROLL3", "STARS": "STARS"}


def numbers(text):
	return [int(n, 0) for n in re.findall(r"-?\b(?:0x[0-9a-fA-F]+|\d+)\b", text)]


def register(value):
	return "CPSVIDEO_NONE" if value < 0 else "0x%02x" % value


def main():
	text = open(sys.argv[1] + "/" + SOURCE, encoding="utf-8").read()
	text = re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S).replace("__not_applicable__", "-1,-1,-1,-1,-1,-1,-1")
	chips = {m.group(1): numbers(m.group(2)) for m in re.finditer(r"#define[ \t]+(\w*(?:CPS_B|HACK_B)\w*)[ \t]+([^\n]*)", text)}
	banks = {m.group(1): numbers(m.group(2)) for m in re.finditer(r"#define[ \t]+(mapper_\w+)[ \t]*\{([^}]*)\}", text)}
	# The bootleg of Pang! 3 has four pairs of 512 KB ROMs, two to a bank, and doesn't connect its A19 line to them (the
	# comment on its PAL says so): a bank is $8000 tiles, not the $10000 that its board could hold
	banks["mapper_CP1B1F_boot"] = [0x8000, 0x8000, 0, 0]
	tables = {}
	for m in re.finditer(r"gfx_range (mapper_\w+)_table\[\][^{]*\{(.*?)\};", text, re.S):
		rows = []
		for entry in re.findall(r"\{([^{}]*)\}", m.group(2)):
			uses, *rest = entry.split(",")
			if "GFXTYPE" in uses:
				first, last, bank = numbers(",".join(rest))
				rows.append(("|".join("CPSVIDEO_" + LAYERS[w] for w in re.findall(r"GFXTYPE_(\w+)", uses)), bank, first, last))
		tables[m.group(1)] = rows
	games = []
	# A copy that has the sprites' tiles in its first 4 MB and the layers' in ROMs of their own behind them, both counted from 0
	banks["mapper_apart"] = [0x8000, 0x8000, 0x8000, 0]
	layers = "|".join("CPSVIDEO_SCROLL%d" % n for n in (1, 2, 3))
	tables["mapper_apart"] = [("CPSVIDEO_OBJ", 0, 0, 0x7FFF), ("CPSVIDEO_OBJ", 1, 0x8000, 0xFFFF), (layers, 2, 0, 0x7FFF)]
	table = text[text.index("cps1_config_table[]"):]
	for m in re.finditer(r"\{\s*\"(\w+)\"\s*,\s*(\w+)\s*,\s*(mapper_\w+)\s*([^}]*)\}", table[:table.index("End of table") if "End of table" in table else None]):
		games.append((m.group(1), m.group(2), m.group(3), (numbers(m.group(4)) + [0, 0, 0, 0])[:4]))
	games += OURS
	used = [sorted({g[k] for g in games}) for k in (1, 2)]

	print("// Made by tools/mkcps1.py from MAME 0.289's lists. Change the tool, not this.\n")
	print("static const struct Cps1Chip cps1Chips[] = {")
	for name in used[0]:
		v = chips[name]
		if len(v) != 20:
			sys.exit("mkcps1: %s has %d numbers" % (name, len(v)))
		check, value, x, y, low, high = v[:6]
		print("\t{%s, 0x%04x, {%s}, %s, {%s}, %s, {%s}},  // %s" % (register(check), value & 0xFFFF, ", ".join(map(register, (x, y, low, high))),
			register(v[9]), ", ".join(map(register, v[10:14])), register(v[14]), ", ".join("0x%02x" % n for n in v[15:]), name))
	print("};\n\nstatic const struct Cps1Pal cps1Pals[] = {")
	for name in used[1]:
		print("\t{{%s}, {  // %s" % (", ".join("0x%x" % n for n in banks[name]), name[7:]))
		for uses, bank, first, last in tables[name]:
			print("\t\t{%s, %d, 0x%05x, 0x%05x}," % (uses, bank, first, last))
		print("\t}},")
	print("};\n\nstatic const struct Cps1Game cps1Games[] = {")
	for name, chip, pal, (in2, in3, out2, quirk) in games:
		print("\t{\"%s\", %d, %d, 0x%02x, 0x%02x, 0x%02x, 0x%02x}," % (name, used[0].index(chip), used[1].index(pal), in2, in3, out2, quirk))
	print("};")
	print("mkcps1: %d games, %d chips, %d PALs of up to %d ranges" % (len(games), len(used[0]), len(used[1]), max(len(tables[n]) for n in used[1])), file=sys.stderr)


main()
