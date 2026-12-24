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
}
