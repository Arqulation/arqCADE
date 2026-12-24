# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""What the comparison with MAME watches on these boards (tools/places.py says what each line means)"""


BOARDS = {
	"olibochu": {"size": "256x240", "watch": [("work RAM", 0x1000), ("map", 0x800)], "places": [0xF000, 0x8000]},
	"m80": {
		"size": "512x256", "watch": [("work RAM", 0x2000), ("map", 0x1000), ("colors", 0x300)], "places": [0xE000, 0xD000, 0xC800],
	},
	"m107": {
		"size": "320x240", "watch": [("work RAM", 0x10000), ("maps", 0x10000), ("sprites", 0x1000), ("colors", 0x1000), ("control", 0x20)],
		"places": [0xE0000, 0xD0000, 0xF8000, 0xF9000, ":#m_control"],
	},
}
