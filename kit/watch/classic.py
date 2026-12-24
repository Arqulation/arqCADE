# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""What the comparison with MAME watches on these boards (tools/places.py says what each line means)"""

PENGO = [0x8C00, 0x8FF0, 0x8000, 0x8400, ":spriteram2"]
SMALL = [0x1C00, ":spriteram", ":videoram", ":colorram", ":spriteram2"]
NO_SPRITES = [0x4C00, 0x4FF0, 0x4000, 0x4400, None]

BOARDS = {
	"pacman": {
		"size": "288x224", "sizes": {"vanvan": "256x224", "drivfrcp": "256x224", "_8bpm": "256x224", "porky": "256x224"},
		"watch": [("work RAM", 0x3F0), ("sprites", 0x10), ("video RAM", 0x400), ("colors", 0x400), ("sprites' places", 0x10)],
		"places": [0x4C00, 0x4FF0, 0x4000, 0x4400, ":spriteram2"],
		"machines": {
			"pengo": PENGO, "pengou": PENGO, "pengoe": PENGO, "jrpacmbl": PENGO, "pengojpm": PENGO,
			"drivfrcp": SMALL, "_8bpm": SMALL, "porky": SMALL, "rocktrv2": NO_SPRITES, "bigbucks": NO_SPRITES,
		},
	},
}
