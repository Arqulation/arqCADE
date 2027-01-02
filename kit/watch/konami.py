# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""What the comparison with MAME watches on these boards (tools/places.py says what each line means)"""

TILES, SPRITES = ":k052109#m_ram", ":k051960#m_ram"
PAGES, SCALED, PACKED = ":k056832#m_videoram", "#2x400", "#2x800"  # (the last two are the 053245's and the 053247's m_ram, which Lua doesn't get at by name)
HIGH = [":maincpu#4000-5fff", (":palette", 0x800), TILES, SPRITES, None, None]  # work RAM at 4000, with colors over its last quarter
LOW = [":maincpu#0-1fff", (":palette", 0x400), TILES, SPRITES, None, None]

OLDEST = [(0x60000, 0x8000), 0x40000, 0x52000, 0x50000, 0x56000, (0x5A000, 0x1000), ":audiocpu@4000"]  # (nemesis and konamigt)
HYPER = [(0x1000, 0x100), 0x2000, 0x2800, 0x3000, 0x3800]  # (hyperspt and those after it)
BASKET = [(0x3800, 0x400), 0x3000, None, 0x2000, 0x2800]

BOARDS = {
	"combatscb": {
		"size": "256x224",
		"watch": [("work RAM", 0x1800), ("colors", 0x100), ("first view", 0x2000), ("second view", 0x2000)],
		"places": [(":maincpu#800-1fff", 0x1800), (":palette", 0x100), ":videoram0", ":videoram1"],
	},
	"konami88": {
		"size": "320x224",
		"sizes": {"aliens": "288x224", "blockhl": "288x224", "ajax": "312x224", "bottom9": "288x224", "mainevt": "288x224", "devstors": "288x224",
			"chqflag": "304x224", "spy": "304x224"},
		"watch": [("work RAM", 0x2000), ("colors", 0x1000), ("tile RAM", 0x6000), ("sprites", 0x400), ("turning map", 0x800), ("other shared RAM", 0x2000)],
		"places": HIGH,
		"machines": {
			"thunderx": HIGH[:5] + [(":pmcram", 0x800)],
			"aliens": LOW,
			"crimfght": LOW,
			"ajax": [":maincpu#4000-5fff", ":palette", TILES, SPRITES, ":k051316#m_ram", ":main_sub_ram"],
			"_88games": [":maincpu#2000-2fff", ":palette", TILES, SPRITES, ":k051316#m_ram", None],
			"bottom9": HIGH[:4] + [":k051316#m_ram", None],
			"mainevt": [(":maincpu#4000-5dff", 0x1E00), (":palette", 0x200)] + HIGH[2:],
			"devstors": [(":maincpu#4000-5dff", 0x1E00), (":palette", 0x200)] + HIGH[2:],
			"chqflag": [(":maincpu#0-fff", 0x1000), (":palette", 0x800), None, SPRITES, ":k051316_1#m_ram", None],
			"spy": [(":maincpu#0-1aff", 0x1B00), (":palette", 0x800), TILES, SPRITES, None, (":pmcram", 0x800)],
		},
	},
	"konami90": {
		"size": "320x224",
		"sizes": {"parodius": "288x224", "rollerg": "288x224", "vendetta": "304x224", "esckids": "320x240"},
		"watch": [("work RAM", 0x2000), ("colors", 0x1000), ("tile RAM", 0x6000), ("sprites", 0x1000), ("turning map", 0x800)],
		"places": [(":maincpu#800-1fff", 0x1800), ":palette", TILES, (SCALED, 0x800), None],  # (the 2 KB below are a bank's)
		"machines": {
			"surpratk": [(":maincpu#800-1fff", 0x1800), ":palette", TILES, (SCALED, 0x800), None],
			"rollerg": [(":maincpu#2000-3aff", 0x1B00), (":palette", 0x800), None, (SCALED, 0x800), ":k051316#m_ram"],
			"simpsons": [":maincpu#4000-5fff", ":palette", TILES, PACKED, None],
			"vendetta": [":maincpu#2000-3fff", ":palette", TILES, PACKED, None],
			"esckids": [":maincpu#0-1fff", ":palette", TILES, PACKED, None],
		},
	},
	"tmnt": {
		"size": "320x224",
		"sizes": {"cuebrick": "304x224", "mia": "304x224"},
		"watch": [("work RAM", 0x4000), ("more work RAM", 0x4000), ("colors", 0x800), ("tile RAM", 0x6000), ("sprites", 0x400)],
		"places": [":maincpu#60000-63fff", None, (":palette", 0x800), TILES, SPRITES],
		"machines": {
			"cuebrick": [":maincpu#60000-63fff", ":maincpu#40000-43fff", (":palette", 0x800), TILES, SPRITES],
			"mia": [":maincpu#60000-63fff", ":maincpu#40000-43fff", (":palette", 0x800), TILES, SPRITES],
		},
	},
	"tmnt2": {
		"size": "288x224",
		"sizes": {"lgtnfght": "320x224", "blswhstl": "320x224", "tmnt2": "304x224"},
		"watch": [("work RAM", 0x4000), ("colors", 0x1000), ("tile RAM", 0x6000), ("sprites", 0x400), ("sprites and more", 0x4000), ("turning map's lines", 0x1000)],
		"places": [":maincpu#104000-107fff", ":palette", TILES, None, ":spriteram", None],
		"machines": {
			"punkshot": [":maincpu#80000-83fff", ":palette", TILES, SPRITES, None, None],
			"lgtnfght": [":maincpu#90000-93fff", ":palette", TILES, None, ":spriteram", None],
			"blswhstl": [":maincpu#204000-207fff", ":palette", TILES, None, ":spriteram", None],
			"glfgreat": [":maincpu#100000-103fff", ":palette", TILES, None, ":spriteram", ":k053936#m_linectrl"],
			"prmrsocr": [":maincpu#100000-103fff", ":palette", TILES, None, ":spriteram", ":k053936#m_linectrl"],
			"thndrx2": [":maincpu#100000-103fff", ":palette", TILES, SPRITES, None, None],
		},
	},
	"gradius3": {
		"size": "320x224",
		"watch": [("work RAM", 0x4000), ("the second's RAM", 0x4000), ("shared RAM", 0x4000), ("colors", 0x1000), ("tile RAM", 0x6000), ("sprites", 0x400),
			("tiles' shapes", 0x20000)],
		"places": [":maincpu#40000-43fff", ":sub#100000-103fff", ":sharedram", ":palette", TILES, SPRITES, ":k052109"],
	},
	"ultraman": {
		"size": "288x224",
		"watch": [("work RAM", 0x10000), ("colors", 0x4000), ("sprites", 0x400), ("turning map 1", 0x800), ("turning map 2", 0x800), ("turning map 3", 0x800)],
		"places": [":maincpu#80000-8ffff", ":palette", SPRITES, ":k051316_1#m_ram", ":k051316_2#m_ram", ":k051316_3#m_ram"],
	},
	"xmen": {
		"size": "304x224",
		"sizes": {"xmen6p": "576x224"},
		"watch": [("work RAM", 0x4000), ("colors", 0x1000), ("tile RAM", 0x6000), ("sprites", 0x1000)],
		"places": [":maincpu#110000-113fff", ":palette", TILES, PACKED + ".3"],
	},
	"konami121": {
		"size": "280x224",
		"sizes": {"combatsc": "256x224", "hcastle": "256x224"},
		"watch": [("work RAM", 0x2000), ("colors", 0x800), ("maps", 0x1000), ("sprites", 0x1000), ("second maps", 0x1000), ("second sprites", 0x1000),
			("registers", 8), ("second registers", 8)],
		"places": [None] * 8,
		"machines": {
			"contra": [(":maincpu#1000-1fff", 0x1000), (":palette", 0x100), 0x2000, 0x3000, 0x4000, 0x5000, ":k007121_1#m_ctrlram", ":k007121_2#m_ctrlram"],
			"combatsc": [(":maincpu#800-1fff", 0x1800), (":palette", 0x100), ":videoram0+0", ":videoram0+1000", ":videoram1+0", ":videoram1+1000",
				":k007121_1#m_ctrlram", ":k007121_2#m_ctrlram"],
			"flkatck": [(":maincpu#3000-3fff", 0x1000), (":palette", 0x400), 0x2000, 0x1000, None, None, ":k007121#m_ctrlram", None],
			"fastlane": [(":maincpu#1800-1fff", 0x800), ":palette", 0x2000, 0x3000, None, None, ":k007121#m_ctrlram", None],
			"labyrunr": [(":maincpu#1800-1fff", 0x800), (":palette", 0x100), 0x3000, 0x2000, None, None, ":k007121#m_ctrlram", None],
			"hcastle": [(":maincpu#1000-1fff", 0x1000), (":palette", 0x100), 0x2000, 0x3000, 0x4000, 0x5000, ":k007121_1#m_ctrlram", ":k007121_2#m_ctrlram"],
		},
	},
	"konami342": {
		"size": "256x224",
		"watch": [("work RAM", 0x2000), ("colors", 0x100), ("maps", 0x2000), ("sprites", 0x200), ("scrolls", 0x200), ("registers", 8)],
		"places": [":maincpu#4000-5fff", (":palette", 0x60), 0x0000, 0x2000, 0x2200, ":k007342#m_regs"],
		"machines": {
			"battlnts": [None, ":palette", 0x0000, 0x2000, 0x2200, ":k007342#m_regs"],
			"rockrage": [":maincpu#4000-5fff", (":palette", 0x80), 0x0000, 0x2000, 0x2200, ":k007342#m_regs"],
		},
	},
	"konami5885": {
		"size": "240x224",
		"sizes": {"ddribble": "256x224", "finalizr": "288x224"},
		"watch": [("shared RAM", 0x2000), ("colors", 0x400), ("maps", 0x1000), ("sprites", 0x1000), ("second maps", 0x1000), ("second sprites", 0x1000)],
		"places": [None, None, 0x2000, 0x3000, None, None],
		"machines": {
			"jackal": [(":mainsub", 0x1FA0), ":palette", ":videoram0", ":spriteram0", ":videoram1", ":spriteram1"],
			"ddribble": [":sharedram", (":palette", 0x80), 0x2000, 0x3000, 0x6000, 0x7000],
			"farwest": [None, None, 0x2000, 0x3000, None, (0x1C00, 0x300)],
		},
	},
	"konami5849": {
		"size": "240x224",
		"sizes": {"scotrsht": "256x224"},
		"watch": [("how", 0x800), ("numbers", 0x800), ("RAM", 0x1000), ("scrolls", 0x40)],
		"places": [0x0000, 0x0800, 0x1000, 0x2000],
		"machines": {
			"gberet": [0xC000, 0xC800, 0xD000, 0xE000],
			"gberetb": [0xC000, 0xC800, 0xD000, 0xE000],
			"scotrsht": [0x0000, 0x0800, 0x1000, (0x2000, 0x20)],
		},
	},
	"hexion": {
		"size": "512x256",
		"watch": [("RAM", 0x2000), ("front", 0x2000), ("back", 0x2000)],
		"places": [0xA000, ":vram0", ":vram1"],
	},
	"timeplt": {
		"size": "256x224",
		"watch": [("how", 0x400), ("numbers", 0x400), ("sprites", 0x40), ("second sprites", 0x40)],
		"places": [0xA000, 0xA400, 0xB000, 0xB400],
		"machines": {
			"pooyan": [0x8000, 0x8400, 0x9000, 0x9400],
			"rocnrope": [0x4800, 0x4C00, 0x4400, 0x4000],
		},
	},
	"tutankhm": {
		"size": "768x224",
		"watch": [("picture", 0x8000), ("colors", 0x10), ("other RAM", 0x800)],
		"places": [0x0000, 0x8000, 0x8800],
	},
	"gyruss": {
		"size": "256x224",
		"watch": [("how", 0x400), ("numbers", 0x400), ("sprites", 0xC0), ("shared RAM", 0x800)],
		"places": [0x8000, 0x8400, ":spriteram", 0xA000],
	},
	"megazone": {
		"size": "288x224",
		"sizes": {"pandoras": "256x224"},
		"watch": [("maps", 0x1000), ("sprites", 0x400), ("shared RAM", 0x800), ("other RAM", 0x800)],
		"places": [0x2000, 0x3000, 0x3800, None],
		"machines": {"pandoras": [(0x1000, 0x800), 0x0800, 0x6000, 0x0000]},
	},
	"trackfld": {
		"size": "256x224",
		"watch": [("sprites and scrolls", 0x800), ("numbers", 0x800), ("how", 0x800), ("other RAM", 0x800), ("other RAM 2", 0x800)],
		"places": [0x1800, 0x3000, 0x3800, 0x2800, None],
		"machines": {
			"mastkin": [0x1800, 0x3000, 0x3800, 0x2800, 0x2000],
			"reaktor": [0x9800, 0xB000, 0xB800, 0xA800, None],
			"hyperspt": HYPER,
			"hypersptb": HYPER,
			"roadf": HYPER,
			"roadfu": HYPER,
			"sbasketb": BASKET,
			"sbasketbu": BASKET,
		},
	},
	"circusc": {
		"size": "256x224",
		"watch": [("sprites", 0x400), ("how", 0x400), ("numbers", 0x400), ("RAM", 0x1000)],
		"places": [0x3800, 0x3000, 0x3400, 0x2000],
		"machines": {
			"mikie": [0x2800, 0x3800, 0x3C00, 0x2800],
			"shaolins": [0x2800, 0x3800, 0x3C00, 0x3000],
			"yiear": [0x5000, 0x5800, 0x5C00, 0x5000],
		},
	},
	"tp84": {
		"size": "256x224",
		"watch": [("numbers", 0x800), ("how", 0x800), ("sprites", 0x60), ("shared RAM", 0x800)],
		"places": [":cpu1@4000", ":cpu1@4800", ":spriteram", ":cpu1@5000"],
		"machines": {"tp84b": [":cpu1@0", ":cpu1@800", ":spriteram", ":cpu1@1000"]},
	},
	"pingpong": {
		"size": "256x224",
		"watch": [("how", 0x400), ("numbers", 0x400), ("sprites and RAM", 0x800), ("other RAM", 0x800)],
		"places": [0x8000, 0x8400, 0x9000, None],
		"machines": {"merlinmm": [0x8000, 0x8400, 0x9000, 0x5000]},
	},
	"mogura": {
		"size": "320x224",
		"watch": [("other RAM", 0x2000), ("tiles", 0x1000), ("map", 0x1000)],
		"places": [0xC000, 0xE000, 0xF000],
	},
	"nemesis": {
		"size": "256x224",
		"watch": [("work RAM", 0x10000), ("tiles' shapes", 0x10000), ("maps", 0x4000), ("scrolls", 0x1000), ("sprites", 0x1000), ("colors", 0x2000),
			("other sound RAM", 0x800)],
		"places": [0x10000, 0x30000, 0x52000, 0x50000, 0x56000, (0x5A000, 0x1000), ":audiocpu@8000"],
		"machines": {
			"nemesis": OLDEST,
			"konamigt": OLDEST,
			"salamand": [(0x80000, 0x8000), 0x120000, 0x100000, 0x190000, 0x180000, 0x90000, ":audiocpu@8000"],
			"blkpnthr": [(0x90000, 0x8000), 0x120000, 0x100000, 0x180000, 0x190000, 0x80000, ":audiocpu@8000"],
			"hcrash": [(0x80000, 0x4000), 0x120000, 0x100000, 0x190000, 0x180000, 0x90000, ":audiocpu@8000"],
			"citybomb": [(0x80000, 0x8000), 0x200000, 0x210000, 0x300000, 0x310000, 0xE0000, ":audiocpu@8000"],
			"nyanpani": [(0x40000, 0x8000), 0x210000, 0x200000, 0x310000, 0x300000, 0x60000, ":audiocpu@8000"],
		},
	},
	"twin16": {
		"size": "320x224",
		"sizes": {"miaj": "304x224", "cuebrickj": "304x224"},
		"watch": [("work RAM", 0x4000), ("other shared RAM", 0x4000), ("other RAM of the second", 0x4000), ("colors", 0x1000), ("maps", 0x4000), ("front map", 0x4000),
			("sprites", 0x4000)],
		"places": [0x60000, 0x40000, ":sub@60000", 0x80000, 0x120000, 0x100000, 0x140000],
		"machines": {"fround": [0x60000, 0x40000, None, 0x80000, 0x120000, 0x100000, 0x140000]},
	},
	"wecleman": {
		"size": "320x224",
		"watch": [("work RAM", 0x4000), ("other shared RAM", 0x4000), ("road", 0x1000), ("sprites", 0x1000), ("colors", 0x2000), ("maps", 0x4000), ("text", 0x1000)],
		"places": [0x40000, 0x124000, ":sub@60000", 0x130000, (0x110000, 0x1000), 0x100000, 0x108000],
		"machines": {"hotchase": [0x60000, 0x120000, ":sub@20000", 0x130000, 0x110000, (":k051316_1#m_ram", 0x800), (":k051316_2#m_ram", 0x800)]},
	},
	"divebomb": {
		"size": "256x224",
		"watch": [("front map", 0x800), ("sprites", 0x800), ("first turning map", 0x800), ("second turning map", 0x800), ("other RAM", 0x2000)],
		"places": [":fgram", ":spriteram", ":k051316_1#m_ram", ":k051316_2#m_ram", ":fgcpu@E000"],
	},
	"asterix": {
		"size": "288x224",
		"watch": [("work RAM", 0x8000), ("colors", 0x1000), ("tile RAM", 0x20000), ("sprites", 0x800)],
		"places": [0x100000, ":palette", PAGES, SCALED],
	},
	"gijoe": {
		"size": "288x224",
		"watch": [("work RAM", 0x10000), ("colors", 0x1000), ("tile RAM", 0x20000), ("sprites", 0x1000)],
		"places": [":workram", ":palette", PAGES, PACKED + ".3"],
	},
	"xexex": {
		"size": "384x256",
		"watch": [("work RAM", 0x10000), ("colors", 0x2000), ("tile RAM", 0x20000), ("sprites", 0x1000), ("road", 0x2000)],
		"places": [":workram", ":palette", PAGES, PACKED, ":k053250#m_ram"],
	},
	"moo": {
		"size": "384x224",
		"watch": [("work RAM", 0x10000), ("colors", 0x4000), ("tile RAM", 0x20000), ("sprites", 0x1000)],
		"places": [":workram", (":palette", 0x2000), PAGES, PACKED],
		"machines": {"bucky": [0x80000, ":palette", PAGES, PACKED]},
	},
	"dbz": {
		"size": "384x256",
		"watch": [("work RAM", 0x10000), ("colors", 0x4000), ("tile RAM", 0x20000), ("sprites", 0x1000), ("second turned map", 0x2000), ("first turned map", 0x2000),
			("second map's lines", 0x1000), ("first map's lines", 0x1000)],
		"places": [0x480000, ":palette", PAGES, PACKED, ":bg2_videoram", ":bg1_videoram", ":k053936_1#m_linectrl", ":k053936_2#m_linectrl"],
	},
	"bishi": {
		"size": "288x224",
		"watch": [("work RAM", 0x8000), ("colors", 0x4000), ("tile RAM", 0x20000)],
		"places": [0x400000, ":palette", PAGES],
	},
	"lethal": {
		"size": "288x224",
		"watch": [("work RAM", 0x2000), ("colors", 0x4000), ("sprite RAM", 0x800), ("tile RAM", 0x20000)],
		"places": [0x2000, ":palette", SCALED, PAGES],
	},
	"mystwarr": {
		"size": "288x224",
		"sizes": {"viostorm": "384x224", "viostormbl": "384x224", "martchmp": "384x224", "gaiapols": "376x224"},
		"watch": [("work RAM", 0x10000), ("colors", 0x2000), ("tile RAM", 0x20000), ("sprites", 0x1000), ("road", 0x4000), ("turned map's lines", 0x1000),
			("turned map's registers", 0x20)],
		"places": [":gx_workram", ":palette", PAGES, ":k055673#m_ram", None, None, None],
		"machines": {
			"metamrph": [":gx_workram", ":palette", PAGES, ":k055673#m_ram", ":k053250_1#m_ram", None, None],
			"dadandrn": [":gx_workram", ":palette", PAGES, ":k055673#m_ram", None, ":k053936_0_li16", ":k053936_0_ct16"],
			"gaiapols": [":gx_workram", ":palette", PAGES, ":k055673#m_ram", None, ":k053936_0_li16", ":k053936_0_ct16"],
		},
	},
	"konamigx": {
		"size": "288x224",
		"sizes": {"gxtype3": "576x224", "gxtype4": "384x224", "gxtype4_vsn": "576x224", "gxtype4sd2": "384x224"},
		"watch": [("work RAM", 0x20000), ("sprites", 0x1000), ("colors", 0x8000), ("tile RAM", 0x20000)],
		"places": [":workram", ":k055673#m_ram", ":palette", PAGES],
		"machines": {m: [":workram", ":k055673#m_ram", ":paletteram", PAGES] for m in ("gxtype3", "gxtype4", "gxtype4_vsn", "gxtype4sd2")},
	},
	"marineb": {
		"size": "256x224",
		"watch": [("RAM", 0x800), ("numbers and sprites", 0x400), ("how and sprites", 0x400), ("list", 0x40)],
		"places": [0x8000, 0x8800, 0x9000, None],
		"machines": {"hoccer": [0x8000, 0x8800, 0x9000, 0x8C00]},
	},
	"zodiack": {
		"size": "256x224",
		"watch": [("RAM", 0x800), ("lists", 0x400), ("front map", 0x400), ("back map", 0x400), ("other sound RAM", 0x400)],
		"places": [0x5800, 0x9000, 0xA000, 0xB000, ":audiocpu@2000"],
	},
	"espial": {
		"size": "256x224",
		"watch": [("RAM", 0x800), ("numbers", 0x800), ("how", 0x800), ("colors", 0x800), ("sprites", 0x20), ("sprites and scrolls", 0x40), ("other sound RAM", 0x400)],
		"places": [0x5800, (0x8400, 0x400), (0x8C00, 0x400), (0x9400, 0x400), 0x8000, 0x9000, ":audiocpu@2000"],
		"machines": {"netwars": [0x5800, ":videoram", ":attributeram", ":colorram", 0x8000, 0x9000, ":audiocpu@2000"]},
	},
	"vastar": {
		"size": "256x224",
		"watch": [("RAM", 0x800), ("near map", 0x1000), ("far map", 0x1000), ("front map and lists", 0xC00), ("other RAM", 0x800)],
		"places": [0xF000, 0x8000, 0x9000, 0xC400, None],
		"machines": {
			"dogfightp": [0xF000, (0x9000, 0x400), (0xA000, 0x400), (0xB000, 0x400), None],
			"akazukin": [0xF800, 0x8000, 0x9000, 0xA000, ":sub@4000"],
		},
	},
	"funkybee": {
		"size": "236x224",
		"watch": [("RAM", 0x800), ("numbers and sprites", 0x2000), ("how and sprites", 0x2000)],
		"places": [0x8000, 0xA000, 0xC000],
	},
	"sub": {
		"size": "256x224",
		"watch": [("RAM", 0x1000), ("how", 0x400), ("numbers", 0x400), ("sprites", 0x40), ("sprites and scrolls", 0x60), ("other sound RAM", 0x800)],
		"places": [0xB000, 0xC000, 0xC400, 0xD000, 0xD800, ":soundcpu@4000"],
	},
	"kyugo": {
		"size": "288x224",
		"watch": [("shared RAM", 0x800), ("back map", 0x800), ("its how", 0x800), ("front map and sprites", 0x800), ("sprites' how", 0x800), ("sprites", 0x800)],
		"places": [0xF000, 0x8000, 0x8800, 0x9000, ":spriteram_1", 0xA000],
	},
	"ladybug": {
		"size": "240x192",
		"watch": [("RAM", 0x1000), ("sprites", 0x400), ("map", 0x800), ("other RAM", 0x400), ("columns", 0x100)],
		"places": [0x6000, ":video#m_spr_ram", ":video#m_bg_ram", None, None],
		"machines": {
			"sraider": [0x6000, ":video#m_spr_ram", ":video#m_bg_ram", ":sub@6000", ":grid_data"],
			"mrsdyna": [0x6000, ":video#m_spr_ram", ":video#m_bg_ram", ":sub@6000", ":grid_data"],
		},
	},
	"zerohour": {
		"size": "240x192",
		"watch": [("RAM", 0x800), ("sprites", 0x400), ("map", 0x400)],
		"places": [0x3000, 0x3800, 0x4000],
		"machines": {"redclash": [0x6000, 0x6800, 0x4000]},
	},
	"mrdo": {
		"size": "240x192",
		"watch": [("RAM", 0x1000), ("back map", 0x800), ("front map", 0x800), ("sprites", 0x100)],
		"places": [0xE000, 0x8000, 0x8800, ":spriteram"],
	},
	"docastle": {
		"size": "240x192",
		"watch": [("RAM", 0x1800), ("sprites", 0x200), ("numbers", 0x400), ("how", 0x400), ("other RAM", 0x800)],
		"places": [0x8000, ":spriteram", ":videoram", ":colorram", ":subcpu@8000"],
		"machines": {
			"dorunrun": [0x2000, ":spriteram", ":videoram", ":colorram", ":subcpu@8000"],
			"idsoccer": [0x4000, ":spriteram", ":videoram", ":colorram", ":subcpu@8000"],
		},
	},
	"cheekyms": {
		"size": "256x192",
		"watch": [("RAM", 0x400), ("map", 0x400), ("sprites", 0x20)],
		"places": [0x3000, ":videoram", ":spriteram"],
	},
	"berzerk": {
		"size": "256x224",
		"watch": [("RAM", 0x400), ("picture", 0x2000), ("colors", 0x800)],
		"places": [":nvram", ":videoram", ":colorram"],
	},
	"zaccaria": {
		"size": "256x224",
		"watch": [("RAM", 0x800), ("map", 0x800), ("columns", 0x40), ("sprites A", 0x20), ("sprites B", 0x40), ("first sound RAM", 0x80), ("second sound RAM", 0x80)],
		"places": [0x7000, ":videoram", ":attributesram", ":spriteram1", ":spriteram2", ":audiopcb:audiocpu@0000", ":audiopcb:melodycpu@0000"],
	},
	"capbowl": {
		"size": "360x245",
		"watch": [("RAM", 0x800), ("sound RAM", 0x800), ("picture", 0x10000)],
		"places": [":nvram", ":audiocpu@0000", ":tms34061#m_vram"],
		"sizes": {"bowlrama": "360x240"},
	},
	"itech8": {
		"size": "256x240",
		"watch": [("RAM", 0x4000), ("sound RAM", 0x800)],
		"places": [(":nvram", 0x2000), ":soundcpu@3000"],
		"machines": {"grmatch": [(":nvram", 0x2000), ":soundcpu@6000"], "ninclown": [":nvram", ":soundcpu@3000"]},
		"sizes": {"grmatch": "400x240", "hstennis": "376x240", "hstennis10": "376x240", "peggle": "350x240", "pegglet": "350x240", "neckneck": "368x240", "ninclown": "360x240",
			"arlingtn": "374x240", "arlingtna": "374x240", "arlingtni": "374x240", "rimrockn": "352x240", "rimrockn12": "352x240", "rimrockn12b": "352x240", "rimrockn15": "352x240", "rimrockn16": "352x240", "rimrockn20": "352x240"},
	},
	"itech32": {
		"size": "384x240",
		"watch": [("battery RAM", 0x20000), ("sound RAM", 0x2000), ("palette", 0x20000), ("RAM", 0x8000)],
		"places": [":nvram32", ":soundcpu@2000", ":palette", ":main_ram"],
		"machines": {"timekill": [(":nvram16", 0x4000), ":soundcpu@2000", (":palette", 0x8000), None], "bloodstm": [(":nvram16", 0x10000), ":soundcpu@2000", ":palette", None]},
		"sizes": {"wcbowl": "384x256", "wcbowl165": "384x256", "wcbowl161": "384x256", "wcbowl16": "384x256", "wcbowl15": "384x256", "wcbowl14": "384x256",
			"wcbowl13": "384x256", "wcbowl13j": "384x256", "wcbowl12": "384x256", "wcbowl11": "384x256", "wcbowl10": "384x256", "wcbowldx": "384x256",
			"wcbowl140": "384x256", "wcbowl130": "384x256", "sftm": "384x256", "sftm111": "384x256", "sftm110": "384x256", "sftmj114": "384x256",
			"sftmj112": "384x256", "sftmk112": "384x256", "shufshot": "384x256", "shufshot139": "384x256", "shufshot138": "384x256", "shufshot137": "384x256",
			"shufshot135": "384x256", "shoottv": "384x256", "pubball": "384x256"},
	},
	"btoads": {
		"size": "512x224",
		"watch": [("RAM", 0x80000), ("sound RAM", 0x8000), ("sprites", 0x100000)],
		"places": [0x0, ":audiocpu@8000", ":vram_fg_data"],
	},
}
