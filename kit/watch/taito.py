# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""Taito's small boards whose memories tools/taitoplaces.py doesn't have (tools/places.py says what each line means)"""

BOARDS = {
	"scyclone": {
		"size": "256x224", "watch": [("work RAM", 0x400), ("dots", 0x1C00)], "places": [0x4000, ":#m_vram"],
	},
	"crbaloon": {
		"size": "256x224", "watch": [("work RAM", 0x400), ("characters", 0x400), ("their colors", 0x400)], "places": [0x4000, 0x4800, 0x5000],
	},
	"ssrj": {
		"size": "272x240", "watch": [("work RAM", 0x800), ("maps", 0x2000), ("lists", 0x800)], "places": [0xE000, 0xC000, 0xE800],
	},
	"cyclemb": {
		"size": "256x224", "watch": [("work RAM", 0x800), ("codes", 0x800), ("colors", 0x800), ("objects", 0x1800)],
		"places": [0xB800, 0x9000, 0x9800, 0xA000],
	},
	"wyvernf0": {
		"size": "256x224", "watch": [("work RAM", 0x1000), ("maps", 0x1000), ("pieces", 0x2000), ("colors", 0x400), ("objects", 0x100), ("scroll", 4)],
		"places": [0x8000, 0xC000, ":objram", 0xD800, 0xD500, 0xD300],
	},
	"minivadr": {
		"size": "256x224", "watch": [("dots", 0x2000)], "places": [0xA000],
	},
	"sbowling": {
		"size": "240x224", "watch": [("work RAM", 0x400), ("dots", 0x4000)], "places": [0xFC00, 0x8000],
	},
	"roundup": {
		"size": "256x224", "watch": [("work RAM", 0x800), ("codes", 0x400), ("colors", 0x400), ("columns", 0x40), ("objects", 0x20)],
		"places": [0x8000, ":videoram", ":colorram", ":attributesram", ":spriteram"],
		"machines": {"theportr": [0x4000, ":videoram", ":colorram", ":attributesram", ":spriteram"]},
	},
	"galastrm": {
		"size": "320x232", "watch": [("work RAM", 0x20000), ("backgrounds", 0x10000), ("text", 0x10000), ("objects", 0x4000), ("colors", 0x2000), ("turners", 0x20)],
		"places": [0x200000, 0x800000, 0xD00000, 0x300000, ":tc0110pcr#m_ram", ":#m_tc0610_ctrl_reg"],
	},
}
