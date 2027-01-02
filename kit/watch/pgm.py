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


def i4100(ram):
	"""A board with one of Imagetek's chips"""
	return [ram] + ["|".join(":vdp%s:%s" % (chip, name) for chip in ("", "2", "3")) for name in ("vram_0", "vram_1", "vram_2", "spriteram", "palette", "tiletable", "scrollregs")]


def seta(work, colors=":paletteram1", layers=2):
	"""A board of seta.c: where its program's memory and its colors are, and how many layers it has"""
	both = [":layer%d" % (i + 1) if i < layers else None for i in (0, 1)]
	return [work, colors, *both, ":spritegen#m_spritecode", ":spritegen#m_spriteylow", *(one and one + "#m_vctrl" for one in both)]


SETA_FEW = (":paletteram1", 0x400)  # 512 colors


BOARDS = {
	"metro": {
		"size": "320x224",
		"sizes": {"karatour": "320x240", "sankokushi": "320x240", "gakusai": "320x240", "gakusai2": "320x240", "skyalert": "360x224", "pangpoms": "360x224",
			"lastfort": "360x224", "lastforg": "360x224", "poitto": "360x224", "vmetal": "304x224", "blzntrnd": "304x224", "gstrik2": "304x224", "dokyusp": "384x224"},
		"watch": [("work RAM", 0x10000), ("layer 0", 0x20000), ("layer 1", 0x20000), ("layer 2", 0x20000), ("sprites", 0x1000), ("colors", 0x2000), ("tiles", 0x800),
			("scroll", 0xC)],
		"places": i4100(0xF00000),
		"machines": {"lastforg": i4100(0xC00000), "pangpoms": i4100(0xC00000), "skyalert": i4100(0xC00000), "lastfort": i4100(0x400000), "poitto": i4100(0x400000),
			"dharma": i4100(0x400000), "toride2g": i4100(0x400000), "sankokushi": i4100(0x700000), "pururun": i4100(0x800000), "daitorid": i4100(0x800000),
			"puzzli": i4100(0x800000), "puzzlia": i4100(0x800000)},
	},
	"hyprduel": {
		"size": "320x224",
		"watch": [("work RAM", 0x1C000), ("other shared RAM", 0x20000), ("layer 0", 0x20000), ("layer 1", 0x20000), ("layer 2", 0x20000), ("sprites", 0x1000),
			("colors", 0x2000), ("scroll", 0xC)],
		"places": [":sharedram3", ":sharedram1", ":vdp:vram_0", ":vdp:vram_1", ":vdp:vram_2", ":vdp:spriteram", ":vdp:palette", ":vdp:scrollregs"],
	},
	"fuukifg2": {
		"size": "320x240",
		"watch": [("work RAM", 0x10000), ("maps", 0x8000), ("sprites", 0x2000), ("colors", 0x4000)],
		"places": [0x400000, 0x500000, 0x600000, 0x700000],
	},
	"fuukifg3": {
		"size": "320x240",
		"watch": [("work RAM", 0x20000), ("maps", 0x8000), ("sprites", 0x2000), ("colors", 0x4000)],
		"places": [0x400000, 0x500000, 0x600000, 0x700000],
	},
	"rabbit": {
		"size": "320x224",
		"watch": [("work RAM", 0x10000), ("maps", 0x10000), ("sprites", 0x4000), ("colors", 0x10000)],
		"places": [0xFF0000, 0x480000, 0x494000, 0x4A0000],
	},
	"ohmygod": {
		"size": "320x240",
		"watch": [("work RAM", 0xC000), ("tiles", 0x4000), ("sprites", 0x4000), ("colors", 0x800)],
		"places": [0x704000, 0x304000, 0x700000, 0x600000],
	},
	"patapata": {
		"size": "480x352",
		"watch": [("work RAM", 0x10000), ("front", 0x10000), ("back", 0x10000), ("registers", 0x400), ("colors", 0x600)],
		"places": [0x180000, 0x130000, 0x140000, 0x110000, 0x120000],
	},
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
	"igsfear": {
		"size": "640x480",
		"watch": [("RAM with a battery", 0x10000), ("RAM in the chip", 0x400), ("sprites", 0x2000), ("colors", 0x4000)],
		"places": [":sram", ":iram", ":videoram", ":palette"],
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
		"machines": {"xymg": [0x1F0000, 0x200000, ":palette", ":palette_ext", ":igs011:layer0_ram", ":igs011:layer1_ram", ":igs011:layer2_ram", ":igs011:layer3_ram"],
			"lhb2": [0x100000, 0x20C000, ":palette", ":palette_ext", ":igs011:layer0_ram", ":igs011:layer1_ram", ":igs011:layer2_ram", ":igs011:layer3_ram"],
			"nkishusp": [0x100000, 0x20C000, ":palette", ":palette_ext", ":igs011:layer0_ram", ":igs011:layer1_ram", ":igs011:layer2_ram", ":igs011:layer3_ram"]},
	},
	"pgm": {
		"size": "448x224",
		"watch": [("work RAM", 0x20000), ("background", 0x1000), ("text", 0x2000), ("line scroll", 0x1000), ("colors", 0x1400), ("sprites", 0x1000),
			("other shared RAM", 0x4000)],
		"places": pgm(),
		"machines": {"pgm_022_025_killbld": pgm(0x300000), "pgm_022_025_dw3": pgm(0x300000), "pgm_028_025_ol": pgm(0x400000), "pgm_arm_type2": pgm(0xD00000),
			"pgm_arm_type2_22m": pgm(0xD00000)},
	},
	"ppsatan": {
		"size": "320x224",
		"watch": [("work RAM", 0x10000), ("upper sprites", 0x8000), ("left sprites", 0x8000), ("right sprites", 0x8000), ("upper layer", 0x8000), ("left layer", 0x8000),
			("right layer", 0x8000), ("upper colors", 0x9000)],
		"places": [0x040000, 0x9C0000, 0x1C0000, 0x5C0000, 0x900000, 0x100000, 0x500000, 0x980000],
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
	"seta": {
		"size": "384x240",
		"sizes": {"eightfrc": "384x224", "madshark": "384x224", "madsharkbl": "384x224", "utoukond": "384x224", "crazyfgt": "384x224", "extdwnhl": "320x240", "keroppi": "320x240",
			"orbs": "304x240", "krzybowl": "304x240", "oisipuzl": "320x224", "triplfun": "320x224"},
		"watch": [("work RAM", 0x10000), ("colors", 0xC00), ("layer 1", 0x4000), ("layer 2", 0x4000), ("sprites", 0x4000), ("places down", 0x300),
			("layer 1's registers", 6), ("layer 2's registers", 6)],
		"places": seta(0x200000),
		"machines": {
			"atehate": seta(0x900000, SETA_FEW, 0),
			"daioh": seta(0x100000),
			"crazyfgt": seta(0x400000),
			"umanclub": seta(0x200000, (0x300000, 0xC00), 0),
			**{name: seta(0xF00000, SETA_FEW, 1) for name in ("drgnunit", "stg", "qzkklogy", "qzkklgy2")},
			**{name: seta(0xF00000, SETA_FEW, 0) for name in ("orbs", "keroppi", "krzybowl", "blockcar", "blockcarb")},
			"pairlove": seta(0xF00000, ":paletteram1", 0),
			**{name: seta((0xFFC000, 0x4000), SETA_FEW, 0) for name in ("thunderl", "thunderlbl", "wits", "wiggie", "superbar")},
			**{name: seta((0xFFC000, 0x4000), None, 1) for name in ("jockeyc", "inttoote")},
			"setaroul": seta((0xC00000, 0x4000), None, 1),
		},
	},
	"downtown": {
		"size": "384x240",
		"sizes": {"tndrcade": "384x224", "metafox": "384x224", "arbalest": "384x224"},
		"watch": [("work RAM", 0x10000), ("colors", 0x400), ("layer", 0x4000), ("RAM of both", 0x800), ("sprites", 0x4000), ("places down", 0x300),
			("layer's registers", 6)],
		"places": [0xF00000, ":palette", ":tiles", ":sharedram", ":spritegen#m_spritecode", ":spritegen#m_spriteylow", ":tiles#m_vctrl"],
		"machines": {
			"tndrcade": [(0xE00000, 0x4000), ":palette", None, ":sharedram", ":spritegen#m_spritecode", ":spritegen#m_spriteylow", None],
			"calibr50": [0xFF0000, ":palette", ":tiles", None, ":spritegen#m_spritecode", ":spritegen#m_spriteylow", ":tiles#m_vctrl"],
			"usclssic": [0xFF0000, ":paletteram", ":tiles", None, ":spritegen#m_spritecode", ":spritegen#m_spriteylow", ":tiles#m_vctrl"],
		},
	},
	"kiwame": {
		"size": "448x240",
		"watch": [("RAM with a battery", 0x10000), ("colors", 0x400), ("sprites", 0x4000), ("places down", 0x300)],
		"places": [0x200000, ":palette", ":spritegen#m_spritecode", ":spritegen#m_spriteylow"],
	},
	"seta2": {
		"size": "384x240",
		"sizes": {"gundamex": "384x224", "grdians": "304x232", "grdiansa": "304x232", "myangel": "376x240", "myangel2": "376x240", "penbros": "320x224",
			"samshoot": "320x240", "reelquak": "320x240"},
		"watch": [("work RAM", 0x10000), ("colors", 0x10000), ("sprites", 0x40000), ("sprite chip", 0x40)],
		"places": [0x200000, ":palette", ":video:spriteram", ":video:vregs"],
	},
	"ssv": {
		"size": "336x240",
		"sizes": {"drifto94": "336x238", "keithlcy": "336x238", "meosism": "338x236", "gdfs": "338x240", "hypreact": "338x240", "hypreac2": "338x240", "cairblad": "338x240",
			"sxyreact": "338x240", "stmblade": "352x240", "pastelis": "352x240", "mslider": "352x240", "srmp7": "336x239", "eaglshot": "320x224"},
		"watch": [("work RAM", 0x10000), ("sprites", 0x40000), ("colors", 0x20000), ("picture chip", 0x80)],
		"places": [":mainram", ":spriteram", ":palette", ":scroll"],
	},
}
