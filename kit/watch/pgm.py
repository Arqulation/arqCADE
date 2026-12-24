# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""What the comparison with MAME watches on these boards (tools/places.py says what each line means)"""


def cave(work, sprites, colors, *layers):
	"""A board of cave.c: its memories, at most four layers' among them, and the sprite chip's registers"""
	return [work, sprites, colors, *layers] + [None] * (4 - len(layers)) + [":spritegen.0:videoregs|:videoregs.0"]


def namco(colors):
	"""One of those with a battery"""
	return cave(0x100000, 0x200000, colors, 0x300000)


def pgm(shared=None):
	"""IGS's PGM, with the RAM that a cartridge's chip shares with the 68000"""
	return [0x800000, 0x900000, 0x904000, 0x907000, 0xA00000, 0xB00000, shared]


BOARDS = {
	"cv1k": {
		"size": "320x240",
		"watch": [("part of the work RAM", 0x20000)],
		"places": [0xC040000],
		"machines": {"cv1k_d": [0xC1C0000]},
	},
	"pgm2": {
		"size": "448x224",
		"sizes": {"pgm2_hires": "512x240", "pgm2_lores": "320x240"},
		"watch": [("work RAM", 0x80000), ("other RAM with a battery", 0x10000), ("sprites", 0x2000), ("background", 0x2000), ("text", 0x6000), ("sprites' colors", 0x4000),
			("background's colors", 0x2000), ("text's colors", 0x800)],
		"places": [":mainram", ":sram", ":sp_videoram", ":bg_videoram", ":fg_videoram", ":sp_palette", ":bg_palette", ":tx_palette"],
	},
	"iqblock": {
		"size": "512x240",
		"watch": [("work RAM", 0x1000), ("small tiles", 0x1000), ("tall tiles", 0x200), ("colors' low bytes", 0x400), ("colors' high bytes", 0x400)],
		"places": [0xF000, ":bgvideoram", ":fgvideoram", ":palette", ":palette_ext"],
	},
	"lordgun": {
		"size": "448x224",
		"watch": [("work RAM", 0x10000), ("priorities", 0x10000), ("layer 0", 0x10000), ("layers 1 and 2", 0x8000), ("layer 3", 0x2000), ("line scroll", 0x800),
			("sprites", 0x800), ("colors", 0x1000)],
		"places": [0x200000, 0x210000, 0x300000, 0x310000, 0x318000, 0x31C000, 0x400000, 0x500000],
	},
	"igs011": {
		"size": "512x240",
		"watch": [("work RAM", 0x4000), ("priorities", 0x1000), ("colors' low bytes", 0x800), ("colors' high bytes", 0x800), ("layer 0", 0x20000), ("layer 1", 0x20000),
			("layer 2", 0x20000), ("layer 3", 0x20000)],
		"places": [0x100000, 0x200000, ":palette", ":palette_ext", ":igs011:layer0_ram", ":igs011:layer1_ram", ":igs011:layer2_ram", ":igs011:layer3_ram"],
	},
	"pgm": {
		"size": "448x224",
		"watch": [("work RAM", 0x20000), ("background", 0x1000), ("text", 0x2000), ("line scroll", 0x1000), ("colors", 0x1400), ("sprites", 0x1000),
			("other shared RAM", 0x4000)],
		"places": pgm(),
		"machines": {"pgm_022_025_killbld": pgm(0x300000), "pgm_022_025_dw3": pgm(0x300000), "pgm_028_025_ol": pgm(0x400000), "pgm_arm_type2": pgm(0xD00000),
			"pgm_arm_type2_22m": pgm(0xD00000)},
	},
	"cave": {
		"size": "320x240",
		"sizes": {"hotdogst": "384x240", "mazinger": "384x240", "metmqstr": "384x240", "gaia": "320x224", "korokoro": "318x239", "crusherm": "318x239", "cellage": "384x240"},
		"watch": [("work RAM", 0x10000), ("sprites", 0x10000), ("colors", 0x10000), ("layer 0", 0x8000), ("layer 1", 0x8000), ("layer 2", 0x8000), ("layer 3", 0x8000),
			("sprite chip", 0x80)],
		"places": cave(0x100000, 0x400000, 0xC00000, 0x500000, 0x600000, 0x700000),
		"machines": {
			"dfeveron": cave(0x100000, 0x400000, (0x708000, 0x1000), 0x500000, 0x600000),
			"ddonpach": cave(0x100000, 0x400000, 0xC00000, 0x500000, 0x600000, (0x700000, 0x4000)),
			"donpachi": cave(0x100000, 0x500000, (0xA08000, 0x1000), 0x300000, 0x200000, (0x400000, 0x4000)),
			"guwange": cave(0x200000, 0x400000, 0xC00000, 0x500000, 0x600000, 0x700000),
			"hotdogst": cave(0x300000, 0xF00000, (0x408000, 0x1000), 0x880000, 0x900000, 0x980000),
			"korokoro": cave(0x300000, (":spriteram.0", 0x8000), (":palette.0", 0x8000), (":tilemap.0:vram_16x16", 0x1000)),
			"crusherm": cave(0x340000, (":spriteram.0", 0x8000), (":palette.0", 0x8000), (":tilemap.0:vram_16x16", 0x1000)),
			"mazinger": cave(0x100000, 0x200000, (0xC08000, 0x8000), (0x500000, 0x4000), (0x400000, 0x4000)),
			"metmqstr": cave(None, 0xF00000, (0x408000, 0x1000), 0x980000, 0x900000, 0x880000),
			"pwrinst2": cave(0x400000, 0xA00000, (0xF00000, 0x5000), 0x880000, 0x900000, 0x800000, (0x980000, 0x4000)),
			"sailormn": cave(0x100000, 0x500000, (0x408000, 0x4000), 0x800000, 0x880000, 0x900000),
			"agallet": cave(0x100000, 0x500000, (0x408000, 0x4000), 0x800000, 0x880000, 0x900000),
			"uopoko": cave(0x100000, 0x400000, 0x800000, 0x500000),
			"tjumpman": namco(0x500000), "tekkencw": namco(0x600000), "tekkenbs": namco(0x400000), "pacslot": namco(0x600000), "paceight": namco(0x400000),
			"paccarn": namco(0x500000), "jumbogod": namco(0x600000), "cellage": namco(0x700000),
		},
	},
}
