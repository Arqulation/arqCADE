# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""What the comparison with MAME watches on these boards (tools/places.py says what each line means)"""


BOARDS = {
	"olibochu": {"size": "256x240", "watch": [("work RAM", 0x1000), ("map", 0x800)], "places": [0xF000, 0x8000]},
	"m52": {
		"size": "240x252", "sizes": {"alpha1v": "240x256"},
		"watch": [("work RAM", 0x1000), ("map", 0x400), ("map's colors", 0x400), ("sprites", 0x400), ("scroll across", 2), ("scroll down", 2)],
		"places": [(0xE000, 0x800), 0x8000, 0x8400, ":spriteram", ":#m_bgxpos", ":#m_bgypos"],
		"machines": {"alpha1v": [0xE000, 0x8000, 0x8400, (":spriteram", 0x200), ":#m_bgxpos", ":#m_bgypos"]},
	},
	"travrusa": {
		"size": "240x256", "watch": [("work RAM", 0x1000), ("map", 0x1000), ("sprites", 0x200), ("scroll", 2)],
		"places": [0xE000, 0x8000, ":spriteram", ":#m_scrollx"],
	},
	"m57": {
		"size": "240x240", "watch": [("work RAM", 0x800), ("map", 0x800), ("sprites", 0xE0), ("lines", 0x200)], "places": [0xE000, 0x8000, ":spriteram", 0x9000],
	},
	"m58": {
		"size": "256x224", "watch": [("work RAM", 0x1000), ("map", 0x1000), ("sprites", 0x60)], "places": [0xE000, 0x8000, ":spriteram"],
	},
	"m80": {
		"size": "512x256", "watch": [("work RAM", 0x2000), ("map", 0x1000), ("colors", 0x300)], "places": [0xE000, 0xD000, 0xC800],
	},
	"m107": {
		"size": "320x240", "watch": [("work RAM", 0x10000), ("maps", 0x10000), ("sprites", 0x1000), ("colors", 0x1000), ("control", 0x20)],
		"places": [0xE0000, 0xD0000, 0xF8000, 0xF9000, ":#m_control"],
	},
}
