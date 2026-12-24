# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""Capcom's boards from before the CPS (tools/places.py says what each line means)"""

BOARDS = {
	"vulgus": {
		"size": "256x224", "watch": [("work RAM", 0x2000), ("characters", 0x800), ("map", 0x800), ("objects", 0x200)],
		"places": [0xE000, 0xD000, None, None],
		"machines": {
			"vulgus": [(0xE000, 0x1000), 0xD000, 0xD800, (":spriteram", 0x80)], "_1942": [(0xE000, 0x1000), 0xD000, (0xD800, 0x400), (":spriteram", 0x80)],
			"_1942p": [(0xE000, 0x1000), 0xD000, (0xD800, 0x400), 0xCE00], "higemaru": [(0xE000, 0x1000), 0xD000, None, (0xD880, 0x180)],
			"commando": [0xE000, 0xD000, 0xD800, None],
		},
	},
	"gng": {
		"size": "256x224", "sizes": {"sonson": "240x240", "srumbler": "352x240"},
		"watch": [("work RAM", 0x2000), ("characters", 0x1000), ("map", 0x2000), ("colors", 0x400), ("more of them", 0x100), ("objects", 0x80)],
		"places": [0x0000, (0x2000, 0x800), (0x2800, 0x800), (0x3900, 0x100), 0x3800, None],
		"machines": {
			"sonson": [(0x0000, 0x1000), (0x1000, 0x800), None, None, None, (0x2020, 0x60)],
			"srumbler": [0x0000, (":foregroundram", 0x1000), 0x2000, (":palette", 0x400), None, None],
		},
	},
	"lwings": {
		"size": "256x240", "watch": [("work RAM", 0x2000), ("characters", 0x800), ("map", 0x800), ("colors", 0x400), ("their upper halves", 0x400)],
		"places": [0xC000, 0xE000, 0xE800, ":palette", ":palette_ext"],
	},
	"blktiger": {
		"size": "256x224", "watch": [("work RAM", 0x2000), ("characters", 0x800), ("map", 0x4000), ("colors", 0x400), ("their upper halves", 0x400)],
		"places": [0xE000, 0xD000, ":scrollram", ":palette", ":palette_ext"],
	},
	"sidearms": {
		"size": "384x224",
		"watch": [("work RAM", 0x1000), ("objects", 0x1000), ("characters", 0x800), ("their colors", 0x800), ("colors", 0x400), ("their upper halves", 0x400)],
		"places": [0xE000, 0xF000, 0xD000, 0xD800, ":palette", ":palette_ext"],
		"machines": {"turtship": [0xC000, 0xD000, 0xF000, 0xF800, ":palette", ":palette_ext"]},
	},
	"mitchell": {
		"size": "384x240",
		"watch": [("work RAM", 0x2000), ("characters", 0x1000), ("their colors", 0x800), ("colors", 0x1000), ("objects", 0x1000)],
		"places": [0xE000, ":videoram", 0xC800, ":palette", ":objram"],
		"machines": {
			"mgakuen": [(0xE000, 0x1000), ":videoram", 0xC800, (":palette", 0x800), ":objram"],
			"egghunt": [0xE000, ":#m_bgram", 0xC800, (":palette", 0x800), ":#m_spram"],
		},
	},
	"cbasebal": {
		"size": "384x224",
		"watch": [("work RAM", 0x2000), ("map", 0x1000), ("characters", 0x1000), ("colors", 0x800)],
		"places": [0xE000, ":scrollram", ":textram", ":palette"],
	},
	"tigeroad": {
		"size": "256x224",
		"watch": [("work RAM", 0x4000), ("objects", 0x1000), ("characters", 0x1000), ("maps", 0x8000), ("colors", 0x800)],
		"places": [0xFC000, 0xE0000, (0xEC000, 0x800), None, ":palette"],
		"machines": {"bionicc": [0xFC000, 0xE0000, 0xEC000, 0xF0000, ":palette"], "supduck": [0xFFC000, 0xFE0000, 0xFEC000, 0xFF0000, ":palette"]},
	},
	"lastduel": {
		"size": "384x240",
		"watch": [("work RAM", 0x10000), ("objects", 0x1000), ("characters", 0x2000), ("front map", 0x4000), ("rear map", 0x4000), ("colors", 0x800)],
		"places": [(0xFE0000, 0x8000), 0xFC0000, 0xFCC000, 0xFD0000, 0xFD4000, ":palette"],
		"machines": {"madgear": [0xFF0000, 0xFC0000, 0xFC8000, 0xFD4000, 0xFD8000, ":palette"]},
	},
	"sf": {
		"size": "384x224",
		"watch": [("work RAM and objects", 0x8000), ("characters", 0x1000), ("colors", 0x800)],
		"places": [0xFF8000, 0x800000, ":palette"],
	},
	"cps1": {
		"size": "384x224", "watch": [("work RAM", 0x10000), ("graphics RAM", 0x30000), ("CPS-A's registers", 0x40), ("CPS-B's", 0x40)],
		"places": [0xFF0000, ":gfxram", ":cps_a_regs", ":cps_b_regs"],
	},
	"cpscopy": {
		"size": "384x224",
		"watch": [("work RAM", 0x10000), ("graphics RAM", 0x30000), ("CPS-A's registers", 0x40), ("CPS-B's", 0x40), ("objects", 0x4000)],
		"places": [0xFF0000, (":gfxram", 0x30000), ":cps_a_regs", ":cps_b_regs", 0x990000],
		"machines": {
			"fcrash": [0xFF0000, ":gfxram", ":cps_a_regs", ":cps_b_regs", None], "cawingbl": [0xFF0000, ":gfxram", ":cps_a_regs", ":cps_b_regs", None],
			"ffightblb": [0xFF0000, ":gfxram", ":cps_a_regs", ":cps_b_regs", None], "sgyxz": [0xFF0000, ":gfxram", ":cps_a_regs", ":cps_b_regs", None],
			"wofabl": [0xFF0000, ":gfxram", ":cps_a_regs", ":cps_b_regs", None], "kodb": [0xFF0000, ":gfxram", ":cps_a_regs", ":cps_b_regs", 0x900000],
			"sf2b": [0xFF0000, ":gfxram", ":cps_a_regs", ":cps_b_regs", 0x700000], "sf2mdt": [0xFF0000, ":gfxram", ":cps_a_regs", ":cps_b_regs", 0x700000],
			"slampic2": [0xFF0000, ":gfxram", ":cps_a_regs", ":cps_b_regs", 0x930000],
		},
	},
}
