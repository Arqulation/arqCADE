# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""What the comparison with MAME watches on these boards (tools/places.py says what each line means)"""


def gp9001(name):
	return "+".join(":%s:%s" % (name, part) for part in ("vram_0", "vram_1", "vram_2", "spriteram"))


VIDEO, PAIR = [gp9001("gp9001"), None], [gp9001("gp9001_0"), gp9001("gp9001_1")]
TEXT = "+".join(":tx_tilemap:" + part for part in ("videoram", "lineselect", "linescroll"))
SHARED = (":shared_ram", 0x2000)

BOARDS = {
	"psikyo": {
		"size": "320x224",
		"watch": [("work RAM", 0x20000), ("sprite RAM", 0x2000), ("video RAM", 0x8000), ("colors", 0x2000), ("other sound RAM", 0x800)],
		"places": [0xFE0000, 0x400000, 0x800000, 0x600000, None],
	},
	"twincobr": {
		"size": "320x240",
		"watch": [("work RAM", 0x4000), ("sprite RAM", 0x1000), ("colors", 0x1000), ("text", 0x1000), ("back", 0x4000), ("front", 0x2000), ("other shared RAM", 0x800)],
		"places": [0x30000, 0x40000, (0x50000, 0xE00), ":#m_txvideoram16", ":#m_bgvideoram16", ":#m_fgvideoram16", ":sharedram"],
		"machines": {
			"wardner": [(0x7000, 0x1000), ":spriteram8", ":palette", ":#m_txvideoram16", ":#m_bgvideoram16", ":#m_fgvideoram16", ":sharedram"],
		},
	},
	"toaplan1": {
		"size": "320x240",
		"watch": [("work RAM", 0x8000), ("sprite RAM", 0x1000), ("sprite sizes", 0x80), ("colors", 0x1000), ("maps", 0x10000), ("other shared RAM", 0x800)],
		"places": [(0x80000, 0x4000), (":spriteram", 0x800), ":spritesizeram", ":paletteram_0+:paletteram_1", ":bcu:vram_0+:bcu:vram_1+:bcu:vram_2+:bcu:vram_3", ":sharedram"],
		"machines": {
			"hellfire": [0x40000, (":spriteram", 0x800), ":spritesizeram", ":paletteram_0+:paletteram_1", ":bcu:vram_0+:bcu:vram_1+:bcu:vram_2+:bcu:vram_3", ":sharedram"],
			"zerowing": [0x80000, (":spriteram", 0x800), ":spritesizeram", ":paletteram_0+:paletteram_1", ":bcu:vram_0+:bcu:vram_1+:bcu:vram_2+:bcu:vram_3", ":sharedram"],
			"demonwld": [(0xC00000, 0x4000), (":spriteram", 0x800), ":spritesizeram", ":paletteram_0+:paletteram_1", ":bcu:vram_0+:bcu:vram_1+:bcu:vram_2+:bcu:vram_3", ":sharedram"],
			"outzone": [(0x240000, 0x4000), (":spriteram", 0x800), ":spritesizeram", ":paletteram_0+:paletteram_1", ":bcu:vram_0+:bcu:vram_1+:bcu:vram_2+:bcu:vram_3", ":sharedram"],
			"outzonecv": [0x80000, (":spriteram", 0x800), ":spritesizeram", ":paletteram_0+:paletteram_1", ":bcu:vram_0+:bcu:vram_1+:bcu:vram_2+:bcu:vram_3", ":sharedram"],
			"rallybik": [(0x80000, 0x4000), 0xC0000, None, ":paletteram_0+:paletteram_1", ":bcu:vram_0+:bcu:vram_1+:bcu:vram_2+:bcu:vram_3", ":sharedram"],
			"vimana": [0x480000, (":spriteram", 0x800), ":spritesizeram", ":paletteram_0+:paletteram_1", ":bcu:vram_0+:bcu:vram_1+:bcu:vram_2+:bcu:vram_3", ":sharedram"],
			"fireshrk": [(0xC0000, 0x4000), (":spriteram", 0x800), ":spritesizeram", ":paletteram_0+:paletteram_1", ":bcu:vram_0+:bcu:vram_1+:bcu:vram_2+:bcu:vram_3", None],
		},
	},
}
