# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""Sega's boards of before 1987 (tools/places.py says what each line means)"""

BOARDS = {
	"system1": {
		"size": "512x224", "sizes": {m: "479x224" for m in ("starjack", "mrviking", "wmatch", "spatter", "spattera")},
		"watch": [("work RAM", 0x1000), ("objects", 0x800), ("colors", 0x800), ("maps", 0x4000), ("maps touched", 0x40), ("objects touched", 0x400)],
		"places": [":ram", ":spriteram", ":paletteram", ":#m_videoram", ":#m_mix_collide", ":#m_sprite_collide"],
	},
	"vicdual": {
		"size": "256x224",
		"watch": [("work RAM", 0x400), ("characters", 0x400), ("patterns", 0x800), ("other RAM", 0x1000)],
		"places": [0x8400, ":videoram", ":characterram", None],
		"machines": {m: [0xC400, ":videoram", ":characterram", 0x8000 if m == "safari" else None] for m in
			("safari", "headon", "headons", "sspaceat", "headon2", "headon2bw", "digger", "nsub", "nsubc", "invinco")},
	},
	"blockade": {"size": "256x224", "watch": [("work RAM", 0x100), ("characters", 0x400)], "places": [0x9000, ":videoram"]},
	"dotrikun": {"size": "128x192", "watch": [("work RAM", 0x200), ("dots", 0x600)], "places": [0x8600, ":vram"]},
	"suprloco": {"size": "240x224", "watch": [("work RAM", 0x800), ("objects", 0x200), ("maps", 0x700), ("scrolls", 0x20)],
		"places": [0xF800, ":spriteram", ":videoram", ":scrollram"]},
	"angelkds": {"size": "256x240", "watch": [("work RAM", 0x2000), ("first map", 0x400), ("second map", 0x400), ("characters", 0x400), ("objects", 0x100),
		("colors", 0x100), ("blue", 0x100)], "places": [0xC000, ":bgvideoram0", ":bgvideoram1", ":txvideoram", ":spriteram", ":palette", ":palette_ext"]},
	"deniam": {"size": "320x224", "watch": [("work RAM", 0x10000), ("maps", 0x10000), ("text", 0x1000), ("objects", 0x800), ("colors", 0x1000)],
		"places": [0xFF0000, ":videoram", ":textram", ":spriteram", ":palette"]},
	"zaxxon": {"size": "256x224", "watch": [("work RAM", 0x1000), ("characters", 0x400), ("objects", 0x100), ("their colors", 0x400)],
		"places": [0x6000, ":videoram", ":spriteram", None], "machines": {"congo": [0x8000, ":videoram", ":spriteram", ":colorram"]}},
	"sys16b": {  # (but for the boards with more work RAM, more colors or more objects: system16c, lockonph and fpointbl)
		"size": "320x224", "watch": [("work RAM", 0x4000), ("tiles", 0x10000), ("text", 0x1000), ("colors", 0x1000), ("objects", 0x800)],
		"places": [0xFFC000, 0x400000, 0x410000, 0x840000, 0x440000],
	},
	"s16copy": {
		"size": "320x224", "watch": [("work RAM", 0x4000), ("tiles", 0x10000), ("text", 0x1000), ("objects", 0x1000), ("colors", 0x1000), ("maps as shown", 0x2000), ("sound's RAM", 0x800),
			("other RAM", 0xC000)],
		"places": [0xFFC000, 0x400000, 0x410000, 0x440000, 0x840000, None, ":soundcpu@F800", None],
		"machines": {
			"shinobi_datsu": [0xFFC000, 0x400000, 0x410000, 0x440000, 0x840000, 0x411000, ":soundcpu@F800", None],
			"passshtb": [0xFFC000, (0x400000, 0x8000), 0x410000, 0x440000, 0x840000, 0x409000, ":soundcpu@F800", None],
			"passsht4b": [0xFFC000, (0x400000, 0x8000), 0x410000, 0x440000, 0x840000, 0x409000, ":soundcpu@F800", None],
			"wb3bb": [0xFFC000, (0x400000, 0x8000), 0x410000, 0x440000, 0x840000, 0x409000, ":soundcpu@F800", 0xFF0000],
			"eswatbl2": [0xFFC000, 0x400000, 0x410000, 0x200000, 0x840000, None, ":soundcpu@F800", None],
			"goldnaxeb2": [0xFFC000, 0x100000, 0x110000, 0x200000, 0x140000, None, ":soundcpu@F800", None],
			"tturfbl": [0x200000, 0x400000, 0x410000, 0x300000, 0x500000, None, ":soundcpu@F800", None],
			"bayrouteb2": [0x500000, 0x700000, 0x710000, 0x600000, 0x800000, None, ":soundcpu@F800", None],
			"shdancbl": [0xFFC000, 0x400000, 0x410000, 0x440000, 0x840000, None, ":soundcpu@F800", (":soundcpu@E000", 0x2000)],
			"shdancbla": [0xFFC000, 0x400000, 0x410000, 0x440000, 0x840000, None, ":soundcpu@F800", (":soundcpu@E000", 0x2000)],
			"bloxeedbl": [0xFFC000, 0x400000, 0x410000, 0x440000, 0x840000, None, ":soundcpu@8000", None],
			"mwalkbl": [0xFFC000, 0x400000, 0x410000, 0x440000, 0x840000, None, ":soundcpu@8000", None],
		},
	},
	"segag80v": {"size": "640x480", "watch": [("work RAM", 0x800), ("vectors", 0x1000)], "places": [":mainram", ":vectorram"]},
	"segag80r": {"size": "256x224", "watch": [("work RAM", 0x800), ("characters", 0x2000)], "places": [":mainram", ":videoram"]},
	"turbo": {"size": "512x224", "watch": [("work RAM", 0x800), ("characters", 0x800), ("starts", 0x400), ("objects", 0x80), ("stars", 0xE000)],
		"places": [0xF000, ":videoram", ":spritepos", ":spriteram", None],
		"machines": {"subroc3d": [0xB000, ":videoram", ":spritepos", ":spriteram", None], "buckrogu": [0xF800, ":videoram", ":spritepos", ":spriteram", ":bitmap_ram"],
			"buckroge": [0xF800, ":videoram", ":spritepos", ":spriteram", ":bitmap_ram"]}},
}
