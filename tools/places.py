#!/usr/bin/env python3
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""Usage: places.py FOLDER (from the repository's root)

Writes places.lua and parts.json into a kit's folder: which of each set's memories the comparison with MAME watches (tools/mameframes.lua and
kit/apart.py read them). The first Taito boards' come from taitoplaces.py; every other board's from kit/watch, where each family of boards has a file:

BOARDS = {
	"m72": {                                         # the board's name in the set list (boards.inc), in lower case
		"size": "384x256",                           # its picture's size; "sizes": {"a set or machine": "384x240"} for those with another
		"watch": [("work RAM", 0x4000), ("front", 0x4000), ("colors", 0xC00)],   # what is compared, and the bytes of each, as in arcWatched
		"places": [0xE0000, 0xD0000, (":palette", 0x800)],                       # where MAME has them
		"machines": {"rtype2": [0xE0000, 0xD4000, ":palette"]},                  # sets, or machines, that have them elsewhere
	},
}

A place is an address of the first processor's (":fgcpu@E000" one of another's), a memory share's tag (":spriteram", or ":videoram+1000" for what it has
from that byte on), several with a "+" between them that follow each other here, or ":device#item" for what MAME's device of that tag saves under that name
(":#m_ram" for the driver itself); with a size of its own, as (place, size), the rest counts as zeros. None is a memory that isn't there. "#2x400" is the
first memory of the whole machine that has 400h parts of two bytes, "#2x400.2" the second: for chips in whose name MAME has a stroke, as "K053244/053245",
whose items can't be had by their tag.
"random": {"a set or machine": [":maincpu@100A"]}: where those programs read random numbers, which both emulators then take from one series; "" is for
all others. A board with it must have all of its machines in it.
A part whose name begins with "other " isn't what a picture is drawn from, and neither is the first if its name has "RAM" in it.
"view" and "gap" are KIT_VIEW and KIT_GAP (kit/realsets.py), for cabinets with several screens; "view" may be {"a set or machine": "its view"}.
"""
import glob, importlib.util, json, re, subprocess, sys


def boards():
	"""Every board of kit/watch, by its name"""
	found = {}
	for path in sorted(glob.glob("kit/watch/*.py")):
		spec = importlib.util.spec_from_file_location("watch", path)
		module = importlib.util.module_from_spec(spec)
		spec.loader.exec_module(module)
		for name, board in module.BOARDS.items():
			if name in found:
				sys.exit("%s: another file has the board %s too" % (path, name))
			found[name] = board
	return found


def sets():
	"""(name, machine, board in lower case) of every set"""
	text = open("src/sets.inc", encoding="utf-8").read()
	return [(name, machine, board.lower()) for name, machine, board in
			re.findall(r'^\t\{"(\w+)", "(?:[^"\\]|\\.)*", "(?:[^"\\]|\\.)*", "(\w+)".*?ARC_BOARD_(\w+)', text, re.M)]


def places(board, name, machine):
	"""A set's places as Lua"""
	where = board.get("machines", {}).get(name) or board.get("machines", {}).get(machine) or board["places"]
	if len(where) != len(board["watch"]):
		sys.exit("%s: %d places for %d parts" % (name, len(where), len(board["watch"])))
	out = []
	for place, (_, size) in zip(where, board["watch"]):
		place, own = place if isinstance(place, tuple) else (place, size)
		place = '":none#"' if place is None else '"%s"' % place if isinstance(place, str) else "0x%X" % place
		out.append("{ %s, 0x%X%s }" % (place, own, ", all = 0x%X" % size if own < size else ""))
	random = board.get("random", {})
	random = random.get(name, random.get(machine, random.get("", [])))
	if random:
		out.append("random = { %s }" % ", ".join('"%s"' % place for place in random))
	return "{ %s }" % ", ".join(out)


def size(board, name, machine):
	return board.get("sizes", {}).get(name) or board.get("sizes", {}).get(machine) or board["size"]


if __name__ == "__main__":
	if len(sys.argv) != 2:
		sys.exit(__doc__)
	watched = boards()
	old = subprocess.run([sys.executable, "tools/taitoplaces.py"], capture_output=True, text=True, check=True).stdout.rstrip().rstrip("}")
	with open(sys.argv[1] + "/places.lua", "w") as out:
		out.write(old)
		for name, machine, board in sets():
			if board in watched:
				out.write('\t["%s"] = %s,\n' % (name, places(watched[board], name, machine)))
		out.write("}\n")
	with open(sys.argv[1] + "/parts.json", "w") as out:
		json.dump({name: {"size": board["size"], "parts": board["watch"], "random": "random" in board} for name, board in watched.items()}, out)
