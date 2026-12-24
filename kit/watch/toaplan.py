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
	"toaplan2": {
		"size": "320x240",
		"watch": [("work RAM", 0x10000), ("video RAM", 0x3800), ("second video RAM", 0x3800), ("colors", 0x1000), ("text", 0x3200), ("characters", 0x10000),
			("other shared RAM", 0x8000)],
		"places": [0x100000, *VIDEO, ":palette", None, None, None],
		"machines": {
			"truxton2": [0x100000, *VIDEO, ":palette", TEXT, ":tx_gfxram", None],
			"kbash2": [(0x100000, 0x5000), *VIDEO, ":palette", None, None, None],
			"kbash": [(0x100000, 0x4000), *VIDEO, ":palette", None, None, (":shared_ram", 0x800)],
			"batsugun": [0x100000, *PAIR, ":palette", None, None, ":shared_ram"],
			"dogyuun": [(0x100000, 0x4000), *PAIR, ":palette", None, None, ":shared_ram"],
			"dogyuunto": [(0x100000, 0x4000), *PAIR, ":palette", None, None, (":shared_ram", 0x800)],
			"vfive": [(0x100000, 0x4000), *VIDEO, ":palette", None, None, ":shared_ram"],
			"fixeight": [(0x100000, 0x4000), *VIDEO, ":palette", TEXT, ":tx_gfxram", ":shared_ram"],
			"pipibibs": [(0x80000, 0x3000), *VIDEO, ":palette", None, None, (":shared_ram", 0x800)],
			"mahoudai": [0x100000, *VIDEO, ":palette", TEXT, None, SHARED],
			"shippumd": [0x100000, *VIDEO, ":palette", TEXT, None, SHARED],
			"bgaregga": [0x100000, *VIDEO, ":palette", TEXT, None, SHARED],
			"bgareggabl": [0x100000, *VIDEO, ":palette", TEXT, None, SHARED],
			"batrider": [0x200000, *VIDEO, ":palette", TEXT, (":tx_gfxram", 0x8000), None],
			"bbakraid": [0x200000, *VIDEO, ":palette", TEXT, (":tx_gfxram", 0x8000), None],
			"tekipaki": [(0x80000, 0x3000), *VIDEO, ":palette", None, None, None],
			"ghox": [(0x80000, 0x4000), *VIDEO, ":palette", None, None, (":shared_ram", 0x800)],
		},
	},
	"psikyo": {
		"size": "320x224",
		"watch": [("work RAM", 0x20000), ("sprite RAM", 0x2000), ("video RAM", 0x8000), ("colors", 0x2000), ("other sound RAM", 0x800)],
		"places": [0xFE0000, 0x400000, 0x800000, 0x600000, None],
	},
	"slapfght": {
		"size": "296x240",
		"sizes": {"perfrman": "256x240"},
		"watch": [("work RAM", 0x800), ("shared RAM", 0x800), ("tiles", 0x800), ("their colors", 0x800), ("sprite RAM", 0x800), ("characters", 0x800),
			("their colors", 0x800)],
		"places": [0xC000, 0xC800, 0xD000, 0xD800, 0xE000, 0xF000, 0xF800],
		"machines": {"perfrman": [0x8000, 0x8800, 0x9000, 0x9800, 0xA000, None, None]},
	},
	"psikyosh": {
		"size": "320x224",
		"sizes": {"psikyo5_240": "320x240"},
		"watch": [("work RAM", 0x10000), ("video RAM", 0x10000), ("colors", 0x5000), ("sprite steps", 0x200), ("registers", 0x20)],
		"places": [0x6000000, 0x4000000, 0x4040000, 0x4050000, 0x405FFE0],
		"machines": {"psikyo3v1": [0x6000000, 0x3000000, 0x3040000, 0x3050000, 0x305FFE0]},
	},
	"psikyo4": {
		"size": "640x224",
		"sizes": {"ps4small": "640x240"},
		"view": "Left-to-Right (Gapless)",
		"watch": [("work RAM", 0x10000), ("sprite RAM", 0x3800), ("colors", 0x2000), ("registers", 8)],
		"places": [0x6000000, 0x3000000, 0x3004000, 0x3003FE8],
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
	"snowbros": {
		"size": "256x224",
		"watch": [("work RAM", 0x4000), ("colors", 0x200), ("sprite RAM", 0x1000)],
		"places": [0x100000, 0x600000, ":pandora#m_spriteram"],
		"machines": {
			"wintbob": [0x100000, 0x600000, ":spriteram"],
			"honeydol": [0x100000, 0xA00000, ":spriteram"],
			"twinadv": [0x100000, 0x600000, ":spriteram"],
			"snowbro3": [0x100000, 0x600000, ":spriteram"],
			"yutnori": [0x700000, 0x500000, ":pandora#m_spriteram"],
		},
	},
	"kaneko16": {
		"size": "256x224",
		"sizes": {"blazeon": "320x232", "wingforc": "320x224", "gtmr": "320x240", "gtmre": "320x240", "gtmr2": "320x240", "bloodwar": "320x240", "bonkadv": "320x240"},
		"watch": [("work RAM", 0x10000), ("other shared RAM", 0x10000), ("maps", 0x4000), ("second maps", 0x4000), ("sprite RAM", 0x2000), ("colors", 0x10000)],
		"places": [0x100000, 0x200000, 0x500000, 0x580000, ":spriteram", 0x300000],
		"machines": {
			"berlwall": [0x200000, None, 0xC00000, None, ":spriteram", (0x400000, 0x1000)],
			"bakubrkr": [0x100000, None, 0x500000, 0x580000, ":spriteram", (0x700000, 0x1000)],
			"mgcrystl": [0x300000, None, 0x600000, 0x680000, ":spriteram", (0x500000, 0x1000)],
			"blazeon": [0x300000, None, 0x600000, None, (":spriteram", 0x1000), (0x500000, 0x1000)],
			"wingforc": [0x300000, None, 0x600000, None, (":spriteram", 0x1000), (0x500000, 0x1000)],
			"shogwarr": [0x100000, 0x200000, 0x600000, None, ":spriteram", (0x380000, 0x1000)],
			"brapboys": [0x100000, 0x200000, 0x600000, None, ":spriteram", (0x380000, 0x1000)],
		},
	},
	"panic": {
		"size": "256x224",
		"watch": [("work RAM", 0x10000), ("colors", 0x1000), ("sprite RAM", 0x1000)],
		"places": [0xC80000, 0x600000, 0x700000],
		"machines": {
			"galpanic": [0x530000, (0x600000, 0x800), ":pandora#m_spriteram"],
			"galpanica": [0x530000, (0x600000, 0x800), ":pandora#m_spriteram"],
			"smissw": [0xC00000, 0x600000, 0x700000],
			"fantsia2": [0xF80000, 0x600000, 0x700000],
			"supmodl2": [0xF80000, 0x600000, 0x700000],
			"galhustl": [0xE80000, 0x600000, 0x700000],
		},
	},
	"trio": {
		"size": "256x224",
		"watch": [("shared RAM", 0x2000), ("maps", 0x1000), ("colors", 0x600), ("sprite RAM", 0x1000)],
		"places": [(0xF000, 0x1000), ":videoram2+:colorram2+:videoram1+:colorram1", ":palette", ":pandora#m_spriteram"],
		"machines": {
			"hvyunit": [0xE000, (":videoram+:colorram", 0x800), (":palette+:palette_ext", 0x400), ":pandora#m_spriteram"],
			"djboy": [0xE000, ":videoram", (":palette", 0x400), ":pandora#m_spriteram"],
		},
	},
	"sandscrp": {
		"size": "256x224",
		"watch": [("work RAM", 0x10000), ("maps", 0x4000), ("colors", 0x1000), ("sprite RAM", 0x1000)],
		"places": [0x700000, 0x400000, 0x600000, ":pandora#m_spriteram"],
	},
	"nmk16": {
		"size": "256x224",
		"sizes": {"manybloc": "256x240", "gunnail_prot": "384x224", "gunnailb": "384x224", "macross2": "384x224", "tdragon2": "384x224", "tdragon3h": "384x224",
			"raphero": "384x224", "bjtwin": "384x224", "bjtwin_prot": "384x224", "cactus": "384x224", "tomagic": "384x224", "powerins": "320x224", "powerinsa": "320x224",
			"powerinsb": "320x224", "powerinsc": "320x224"},
		"watch": [("work RAM", 0x10000), ("maps", 0x10000), ("second maps", 0x4000), ("characters", 0x1000), ("colors", 0x1000)],
		"places": [":mainram", (":bgvideoram0", 0x4000), None, (":txvideoram", 0x800), (":palette", 0x800)],
		"machines": {
			"tharrier": [":mainram", (":bgvideoram0", 0x4000), None, (":txvideoram", 0x800), (":palette", 0x400)],
			"manybloc": [":mainram", (":bgvideoram0", 0x4000), None, (":txvideoram", 0x800), (":palette", 0x400)],
			"acrobatm": [":mainram", (":bgvideoram0", 0x4000), None, (":txvideoram", 0x800), (":palette", 0x600)],
			"acrobatmbl": [":mainram", (":bgvideoram0", 0x4000), None, (":txvideoram", 0x800), (":palette", 0x600)],
			"bioship": [":mainram", None, ":bgvideoram1", (":txvideoram", 0x800), (":palette", 0x800)],
			"strahl": [":mainram", (":bgvideoram0", 0x4000), ":bgvideoram1", (":txvideoram", 0x800), (":palette", 0x800)],
			"strahljbl": [":mainram", (":bgvideoram0", 0x4000), ":bgvideoram1", (":txvideoram", 0x800), (":palette", 0x800)],
			"gunnail_prot": [":mainram", (":bgvideoram0", 0x4000), None, ":txvideoram", (":palette", 0x800)],
			"gunnailb": [":mainram", (":bgvideoram0", 0x4000), None, ":txvideoram", (":palette", 0x800)],
			"tomagic": [":mainram", (":bgvideoram0", 0x4000), None, ":txvideoram", (":palette", 0x800)],
			"macross2": [":mainram", ":bgvideoram0", None, ":txvideoram", (":palette", 0x800)],
			"tdragon2": [0x1F0000, ":bgvideoram0", None, ":txvideoram", (":palette", 0x800)],
			"tdragon3h": [0x1F0000, ":bgvideoram0", None, ":txvideoram", (":palette", 0x800)],
			"raphero": [0x1F0000, ":bgvideoram0", None, ":txvideoram", (":palette", 0x800)],
			"bjtwin": [":mainram", (":bgvideoram0", 0x1000), None, None, (":palette", 0x800)],
			"bjtwin_prot": [":mainram", (":bgvideoram0", 0x1000), None, None, (":palette", 0x800)],
			"cactus": [":mainram", (":bgvideoram0", 0x1000), None, None, (":palette", 0x800)],
			"powerins": [":mainram", (":bgvideoram0", 0x4000), None, ":txvideoram", ":palette"],
			"powerinsa": [":mainram", (":bgvideoram0", 0x4000), None, ":txvideoram", ":palette"],
			"powerinsb": [":mainram", (":bgvideoram0", 0x4000), None, ":txvideoram", ":palette"],
			"powerinsc": [":mainram", (":bgvideoram0", 0x4000), None, ":txvideoram", ":palette"],
			"stagger1": [":mainram", (":bgvideoram0", 0x4000), None, (":txvideoram", 0x800), (":palette", 0x600)],
			"redhawki": [":mainram", (":bgvideoram0", 0x4000), None, (":txvideoram", 0x800), (":palette", 0x600)],
			"redhawkb": [":mainram", (":bgvideoram0", 0x4000), None, (":txvideoram", 0x800), (":palette", 0x600)],
			"grdnstrm": [":mainram", (":bgvideoram0", 0x4000), None, (":txvideoram", 0x800), (":palette", 0x600)],
			"grdnstrmk": [":mainram", (":bgvideoram0", 0x4000), None, (":txvideoram", 0x800), (":palette", 0x600)],
			"popspops": [":mainram", (":bgvideoram0", 0x4000), None, (":txvideoram", 0x800), (":palette", 0x600)],
			"spec2k": [":mainram", (":bgvideoram0", 0x4000), None, (":txvideoram", 0x800), (":palette", 0x600)],
			"firehawk": [":mainram", (":bgvideoram0", 0x4000), None, (":txvideoram", 0x800), (":palette", 0x600)],
		},
	},
	"skns": {
		"size": "320x240",
		"watch": [("work RAM", 0x10000), ("maps", 0x8000), ("lines", 0x2000), ("colors", 0x20000), ("sprites", 0x4000), ("sprites' registers", 0x40),
			("maps' registers", 0x80), ("colors' registers", 0x20)],
		"places": [0x06000000, 0x02500000, 0x02600000, 0x02A40000, 0x02000000, 0x02100000, 0x02400000, 0x02A00000],
	},
	"jchan": {
		"size": "320x240",
		"watch": [("work RAM", 0x10000), ("other guard's RAM", 0x10000), ("other shared RAM", 0x4000), ("maps", 0x4000), ("sprites", 0x4000), ("second sprites", 0x4000),
			("colors", 0x10000)],
		"places": [0x200000, ":mcuram", ":mainsub_shared", ":view2:vram_1+:view2:vram_0+:view2:scroll_1+:view2:scroll_0", ":spriteram_1", ":spriteram_2", ":palette"],
	},
	"galpani3": {
		"size": "320x240",
		"watch": [("work RAM", 0x10000), ("other guard's RAM", 0x10000), ("colors", 0x8000), ("sprites", 0x4000), ("first picture", 0x8000), ("second picture", 0x8000),
			("third picture", 0x8000), ("order", 0x8000)],
		"places": [0x200000, ":mcuram", ":palette", ":spriteram", 0x920000, 0xB20000, 0xD20000, 0xE20000],
	},
}
