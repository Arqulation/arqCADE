# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""What the comparison with MAME watches on these boards (tools/places.py says what each line means)"""


BOARDS = {
	"m80": {
		"size": "512x256", "watch": [("work RAM", 0x2000), ("map", 0x1000), ("colors", 0x300)], "places": [0xE000, 0xD000, 0xC800],
	},
}
