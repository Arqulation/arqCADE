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
	"fastfred": {
		"size": "256x224",
		"watch": [("work RAM", 0x800), ("video RAM", 0x400), ("columns and sprites", 0x400)],
		"places": [0xC000, 0xD000, 0xD800],
		"machines": { "jumpcoas": [0xC000, 0xD800, 0xD000], "imago": [0xC000, 0xD000, (0xD800, 0x100)] },
	},
	"phoenix": {
		"size": "256x208",
		"watch": [("RAM, first page", 0x1000), ("second page", 0x1000)],
		"places": [":#m_videoram_pg[0]", ":#m_videoram_pg[1]"],
		"machines": { "safarir": [":vram", None] },
	},
	"naughtyb": {
		"size": "288x224",
		"watch": [("work RAM", 0x800), ("map before", 0x800), ("map behind", 0x800), ("place", 2)],
		"places": [0x4000, 0x8000, 0x8800, 0x9800],
	},
	"dkong": {
		"size": "256x224",
		"watch": [("work RAM", 0xC00), ("more RAM", 0x400), ("map", 0x400), ("sprites", 0x400)],
		"places": [0x6000, None, 0x7400, 0x7000],
		"machines": {
			**dict.fromkeys(["dkongjr", "dkj_braze", "ddk_braze", "pestplce", "dkong3b", "dkong3", "dk3_braze", "drktnjr"], [0x6000, 0x6C00, 0x7400, 0x7000]),
			**dict.fromkeys(["s2650", "herbiedk", "spclforc"], [(0x1600, 0x200), (0x1C00, 0x380), 0x1800, 0x1000]),
			"jammin": [0x6000, (0x5000, 0x100), 0x7400, 0x7000],
		},
	},
	"mario": {
		"size": "256x224",
		"watch": [("work RAM", 0x800), ("kept RAM", 0x800), ("map", 0x400), ("sprites", 0x400)],
		"places": [0x6000, 0x6800, 0x7400, 0x7000],
	},
	"popeye": {
		"size": "512x448",
		"watch": [("work RAM", 0x800), ("high RAM", 0x400), ("characters", 0x400), ("their colors", 0x400), ("blocks behind", 0x1000)],
		"places": [(0x8800, 0x400), 0x8C00, ":videoram", ":colorram", ":#m_background_ram"],
		"machines": dict.fromkeys(["skyskipr", "popeyej", "popeyejo", "popeyebl", "popeyeb2"], [0x8000, 0x8C00, ":videoram", ":colorram", ":#m_background_ram"]),
	},
	"punchout": {
		"size": "256x448",
		"view": "Dual Over-Under (Gapless)",
		"watch": [("work RAM", 0x800), ("map and registers", 0x800), ("sprites", 0x1000), ("lower screen", 0x1000), ("kept RAM", 0x400)],
		"places": [0xD000, 0xD800, 0xE000, 0xF000, 0xC000],
	},
	"spacefb": {
		"size": "512x224",
		"watch": [("work RAM", 0x800), ("list", 0x400)],
		"places": [0xC000, 0x8000],
	},
	"mmagic": {
		"size": "256x192",
		"watch": [("work RAM", 0x200), ("map", 0x200)],
		"places": [0x2000, 0x3000],
	},
	"invaders": {
		"size": "260x224",
		"sizes": {"cosmo": "1040x224", "spacecom": "256x224", "shuttlei": "256x192"},
		"watch": [("RAM", 0x2000), ("colors", 0x800)],
		"places": [":main_ram", None],
		"machines": {
			**dict.fromkeys(["schaser", "crashrd", "schasercv", "lupin3a", "polaris", "orbite", "sflush"], [":main_ram", ":#m_scattered_colorram"]),
			**dict.fromkeys(["rollingc", "mraker"], [":main_ram", (":#m_scattered_colorram", 0x400)]),
			"cosmo": [":main_ram", (":colorram", 0x400)],
			"shuttlei": [(":main_ram", 0x1800), None],
		},
	},
}
