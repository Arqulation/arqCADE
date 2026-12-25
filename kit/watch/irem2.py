# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""What the comparison with MAME watches on the second list's boards (tools/places.py says what each line means)"""


def ninja(work, sprites):
	return [(work, 0x1A00), sprites, ":fg_videoram"]


def spikes(work, rear, front, looks, bodies, rows, palette):
	return [work, rear, front, looks, bodies, rows, palette]


AERO = [0xC0000, (0xD0000, 0x2000), (0xD2000, 0x2000), (0xE0000, 0x4000), (0xFC000, 0x800), (0xFF000, 0x1000), (0xFD000, 0x800)]

TWO_V30S = [("work RAM", 0x7000), ("sprites", 0x1000), ("shared RAM", 0x1000), ("text", 0x800), ("rear map", 0x800), ("front map", 0x800), ("palette", 0x1000)]
BOARDS = {
	"aeroboto": {
		"size": "248x224", "watch": [("work RAM", 0x800), ("map", 0x800), ("sprites", 0x100)], "places": [0x0000, 0x1000, 0x2800],
	},
	"aerofgt": {
		"size": "320x224", "watch": [("work RAM", 0x10000), ("maps", 0x4000), ("sprites", 0x2000), ("sprites' numbers", 0x8000), ("palette", 0x800)],
		"places": [0xFEF000, 0x1B2000, 0x1D0000, 0x1C0000, 0x1A0000],
	},
	"taotaido": {
		"size": "320x224", "watch": [("work RAM", 0x10000), ("maps", 0x4000), ("sprites", 0x2000), ("sprites' numbers", 0x10000), ("palette", 0x1000)],
		"places": [0xFE0000, 0x800000, 0xA00000, 0xC00000, 0xFFC000],
	},
	"ambush": {
		"size": "256x224", "watch": [("work RAM", 0x1000), ("video RAM", 0x800)], "places": [(0x8000, 0x800), 0xC000],
		"machines": dict.fromkeys(["mariobl", "mariobla", "dkong3abl"], [0x6000, 0x7000]),
	},
	"appoooh": {
		"size": "256x224", "watch": [("work RAM", 0x1000), ("video RAM", 0x1000)], "places": [0xE000, 0xF000],
	},
	"argus": {
		"size": "256x224", "sizes": {"butasan": "256x240"}, "watch": [("work RAM", 0x2000), ("palette", 0xC00), ("text", 0x800)],
		"places": [0xE000, 0xC400, ":txram"], "machines": {"butasan": [0xE000, 0xC400, ":#m_butasan_pagedram[1]"]},
	},
	"bigstrkb": {
		"size": "256x224",
		"watch": [("work RAM", 0x20000), ("rear map", 0x4000), ("front map", 0x4000), ("text", 0x4000), ("sprites", 0x800), ("palette", 0x800)],
		"places": [0xFE0000, 0x0E0000, 0x0E8000, 0x0EC000, 0x1F8000, 0x0F8000],
	},
	"bestleag": {
		"size": "256x224",
		"watch": [("work RAM", 0x20000), ("rear map", 0x4000), ("front map", 0x4000), ("text", 0x4000), ("sprites", 0x800), ("palette", 0x800)],
		"places": [0xFE0000, 0x0E0000, 0x0E8000, 0x0F0000, 0x200000, 0x100000],
	},
	"blueprnt": {
		"size": "256x224", "watch": [("work RAM", 0x800), ("map", 0x400), ("colors", 0x400)], "places": [0x8000, 0x9000, 0xF000],
	},
	"cclimber": {
		"size": "256x224", "watch": [("work RAM", 0x1000), ("map", 0x400), ("sprites", 0xA0), ("map's colors", 0x400)],
		"places": [(0x6000, 0xC00), 0x9000, 0x9800, 0x9C00],
		"machines": {"yamato": [0x6000, 0x9000, 0x9800, 0x9C00], "swimmer": [0x8000, 0x9000, 0x9800, 0x9C00], "guzzler": [0x8000, 0x9000, 0x9800, 0x9C00]},
	},
	"citycon": {
		"size": "240x224", "watch": [("work RAM", 0x1000), ("text", 0x1000), ("palette", 0x500)], "places": [0x0000, 0x1000, 0x3800],
	},
	"clshroad": {
		"size": "288x224", "watch": [("work RAM", 0x2000), ("maps", 0x800), ("letters", 0x800)], "places": [0x8000, 0xC000, 0xA800],
	},
	"cop01": {
		"size": "256x224", "watch": [("work RAM", 0x1000), ("map", 0x1000), ("sprites", 0x100), ("letters", 0x400)],
		"places": [0xC000, 0xD000, 0xE000, 0xF000],
	},
	"dacholer": {
		"size": "256x224", "watch": [("work RAM", 0x1000), ("other work RAM", 0x1800), ("map", 0x400), ("letters", 0x400), ("sprites", 0x100)],
		"places": [0x8800, None, 0xC000, 0xD000, 0xE000], "machines": {"itaten": [None, 0xA000, 0xC000, 0xD000, 0xE000]},
	},
	"drmicro": {
		"size": "256x224", "watch": [("work RAM", 0x2000), ("front map", 0x800), ("rear map", 0x800)], "places": [0xC000, 0xE000, 0xE800],
	},
	"exerion": {
		"size": "320x224", "watch": [("work RAM", 0x800), ("text", 0x800), ("sprites", 0x80)], "places": [0x6000, 0x8000, 0x8800],
	},
	"fcombat": {
		"size": "320x224", "watch": [("work RAM", 0x800), ("text", 0x800), ("sprites", 0x100)], "places": [0xC000, 0xD000, 0xD800],
	},
	"galivan": {
		"size": "256x224", "watch": [("work RAM", 0x2000), ("text", 0x800)], "places": [0xE000, 0xD800],
	},
	"holeland": {
		"size": "512x448", "sizes": {"crzrally": "256x224"}, "watch": [("work RAM", 0x800), ("video RAM", 0x800), ("sprites", 0x400)],
		"places": [0x8000, 0xE000, 0xF000], "machines": {"crzrally": [0xC000, 0xE000, 0xE800]},
	},
	"inufuku": {
		"size": "320x224", "watch": [("work RAM", 0x10000), ("maps", 0x4000), ("sprites", 0x2000), ("sprites' numbers", 0x20000), ("palette", 0x2000)],
		"places": [0xFD0000, 0x400000, 0x580000, 0x600000, 0x300000],
	},
	"kncljoe": {
		"size": "240x256", "watch": [("work RAM", 0x1000), ("map", 0x1000), ("sprites", 0x800)], "places": [0xF000, 0xC000, 0xE800],
	},
	"magmax": {
		"size": "256x224", "watch": [("work RAM", 0x1000), ("text", 0x800), ("sprites", 0x200)], "places": [0x18000, 0x20000, 0x28000],
	},
	"markham": {
		"size": "240x224", "watch": [("work RAM", 0x800), ("shared RAM", 0x800), ("map", 0x800)], "places": [0xC000, ":share1", 0xD000],
	},
	"ikki": {
		"size": "240x224", "watch": [("work RAM", 0x800), ("shared RAM", 0x800), ("map", 0x800)], "places": [0xC000, ":shared_ram", 0xD000],
	},
	"megasys1": {
		"size": "256x224",
		"watch": [("work RAM", 0x10000), ("map 0", 0x4000), ("map 1", 0x4000), ("map 2", 0x4000), ("objects", 0x2000), ("palette", 0x800)],
		"places": [":ram", ":scroll1", ":scroll2", ":scroll3", ":objectram", ":palette"],
		"machines": {"system_D": [":ram", ":scroll1", ":scroll2", None, ":objectram", ":palette"], "system_Z": [":ram", ":scroll1", ":scroll2", None, ":objectram", ":palette"]},
	},
	"mjkjidai": {
		"size": "464x224", "watch": [("work RAM", 0x1000), ("kept RAM", 0x1000), ("video RAM", 0x1800)], "places": [0xC000, ":nvram", 0xE000],
	},
	"momoko": {
		"size": "240x216", "watch": [("work RAM", 0x1000), ("letters", 0x400), ("palette", 0x400)], "places": [0xC000, 0xE000, 0xD800],
	},
	"mouser": {
		"size": "256x224", "watch": [("work RAM", 0xC00), ("map", 0x400)], "places": [0x6000, 0x9000],
	},
	"ninjakd2": {
		"size": "256x192", "watch": [("work RAM", 0x1A00), ("sprites", 0x600), ("front map", 0x800)], "places": ninja(0xE000, 0xFA00),
		"machines": {"mnight": ninja(0xC000, 0xDA00), "arkarea": ninja(0xC000, 0xDA00)},
	},
	"nova2001": {
		"size": "256x192", "watch": [("work RAM", 0x800), ("rear map", 0x800), ("sprites", 0x800)], "places": [0xE000, ":bg_videoram", ":spriteram"],
		"machines": {"pkunwar": [0xC000, ":bg_videoram", ":spriteram"]},
	},
	"pipedrm": {
		"size": "352x240", "watch": [("work RAM", 0x2000), ("palette", 0x1000)], "places": [0x8000, 0xC000],
	},
	"pspikes": {
		"size": "352x240", "sizes": dict.fromkeys(["spikes91", "aerofgtb", "aerfboot", "aerfboo2", "wbbc97"], "320x224"),
		"watch": [("work RAM", 0x10000), ("rear map", 0x2000), ("front map", 0x2000), ("sprites' numbers", 0x10000), ("sprites", 0x4000), ("lines", 0x1000),
			("palette", 0x1000)],
		"places": spikes(0x100000, (0xFF8000, 0x1000), None, (0x200000, 0x4000), (0xFFC000, 0xC00), 0xFFD000, 0xFFE000),
		"machines": {
			"spikes91": spikes(0x100000, (0xFF8000, 0x1000), None, (0x200000, 0x4000), (0xFFC000, 0x1000), 0xFFD000, 0xFFE000),
			"karatblz": spikes(0xC0000, 0x80000, 0x82000, 0xA0000, (0xFC000, 0x800), None, (0xFE000, 0x800)),
			"spinlbrk": spikes((0xFF8000, 0x4000), (0x80000, 0x1000), (0x82000, 0x1000), None, (0xFFC000, 0x800), (0xFFD000, 0x200), (0xFFE000, 0x800)),
			"turbofrc": spikes(0xC0000, 0xD0000, 0xD2000, (0xE0000, 0x4000), (0xFC000, 0x800), 0xFD000, (0xFE000, 0x800)),
			"aerofgtb": AERO, "aerfboo2": AERO, "aerfboot": AERO[:4] + [0x108000] + AERO[5:],
		},
	},
	"psychic5": {
		"size": "256x224", "watch": [("work RAM", 0x2000), ("rear map", 0x1000)], "places": [0xE000, ":bg_videoram"],
		"machines": {"bombsa": [0xC000, (":bg_videoram", 0x1000)]},
	},
	"pturn": {
		"size": "256x224", "watch": [("work RAM", 0x800), ("letters", 0x400), ("sprites", 0x100)], "places": [0xC000, 0xE000, 0xF000],
	},
	"route16": {
		"size": "256x240", "watch": [("shared RAM", 0x400), ("map 0", 0x4000), ("map 1", 0x4000)], "places": [":sharedram", ":videoram1", ":videoram2"],
	},
	"bankp": {
		"size": "224x224", "watch": [("work RAM", 0x1000), ("maps", 0x1000)], "places": [0xE000, 0xF000],
	},
	"mrjong": {
		"size": "240x224", "watch": [("work RAM", 0x800), ("map", 0x800)], "places": [0x8000, 0xE000],
	},
	"seicross": {
		"size": "256x224", "watch": [("work RAM", 0x800), ("map", 0x400)], "places": [0x7800, 0x9000],
	},
	"shangha3": {
		"size": "384x224", "watch": [("work RAM", 0x10000), ("palette", 0x1000)], "places": [0x300000, ":palette"],
	},
	"skyfox": {
		"size": "320x224", "watch": [("work RAM", 0x2000)], "places": [0xC000],
	},
	"sprcros2": {
		"size": "240x224", "watch": [("front map and work RAM", 0x1800), ("rear map", 0x400), ("rear map's looks", 0x400), ("shared RAM", 0x800)],
		"places": [0xE000, ":bg_vram", ":bg_attr", ":shared_ram"],
	},
	"tankbust": {
		"size": "320x240", "watch": [("work RAM", 0x800), ("map", 0x800), ("letters", 0x800), ("sprites", 0x100)],
		"places": [0xF000, 0xC000, 0xD000, 0xD800],
	},
	"terracre": {
		"size": "256x224", "watch": [("work RAM", 0x2000), ("map", 0x1000), ("text", 0x1000)], "places": [0x20000, 0x22000, 0x28000],
		"machines": dict.fromkeys(["amazon_1412m2", "amazon_base", "horekidb2"], [(0x40000, 0x1000), 0x42000, 0x50000]),
	},
	"tubep": {
		"size": "256x224", "watch": [("work RAM", 0x800), ("letters", 0x800)], "places": [0xA000, ":textram"],
	},
	"welltris": {
		"size": "351x240", "sizes": {"quiz18k": "319x224"}, "watch": [("work RAM", 0x4000), ("map", 0x1000), ("sprites", 0x400), ("palette", 0x1000)],
		"places": [0xFF8000, 0xFFD000, 0xFFC000, 0xFFE000],
	},
	"wiping": {
		"size": "288x224", "watch": [("work RAM", 0x800), ("map", 0x400), ("shared RAM", 0x400)], "places": [0xB000, 0x8000, 0x9000],
	},
	"xxmissio": {
		"size": "512x192", "watch": [("work RAM", 0x1000), ("second work RAM", 0x1000), ("rear map", 0x800)], "places": [0xE000, 0xF000, 0xC800],
	},
	"cischeat": {
		"size": "256x224", "sizes": {"cischeat": "256x216"},
		"watch": [("work RAM", 0x10000), ("map 0", 0x4000), ("map 1", 0x4000), ("map 2", 0x4000), ("first road", 0x800), ("second road", 0x800), ("palette", 0x8000)],
		"places": [":ram", (":scroll0", 0x4000), (":scroll1", 0x4000), (":scroll2", 0x4000), ":road0", ":road1", ":palette"],
	},
	"scudhamm": {
		"size": "256x224", "watch": [("work RAM", 0x10000), ("map 0", 0x4000), ("map 1", 0x4000), ("palette", 0x8000)],
		"places": [":ram", (":scroll0", 0x4000), (":scroll1", 0x4000), ":palette"],
	},
	"ms32": {
		"size": "320x224",
		"watch": [("work RAM", 0x20000), ("palette", 0x20000), ("text", 0x4000), ("large tiles", 0x4000), ("turning map", 0x10000), ("sprites", 0x10000)],
		"places": [0xFEE00000, ":palram", ":txram", ":bgram", ":rozram", ":sprram"],
	},
	"bnstars": {
		"size": "640x224",
		"view": "Dual Side-by-Side (Gapless)",
		"watch": [("work RAM", 0x20000), ("palette", 0x20000), ("text", 0x4000), ("large tiles", 0x4000), ("turning map", 0x10000), ("sprites", 0x10000)],
		"places": [0xFEE00000, ":paletteram.0", ":ascii_vram_0", ":scroll_vram_0", ":rotate_vram_0", ":objram_0"],
	},
	"raiden2": {
		"size": "320x240", "sizes": {"zeroteam": "320x256", "xsedae": "320x256"},
		"watch": [("work RAM", 0xB000), ("sprites", 0x1000), ("maps", 0x2800), ("palette", 0x1000)],
		"places": [0x800, 0xC000, 0xD000, 0x1F000],
		"machines": dict.fromkeys(["zeroteam", "xsedae"], [0x800, 0xF000, 0xB800, 0xE000]),
	},
	"r2dx": {
		"size": "320x240", "sizes": {"nzerotea": "320x256", "zerotm2k": "320x256"},
		"watch": [("work RAM", 0xB000), ("sprites", 0x1000), ("maps", 0x2800), ("palette", 0x1000)],
		"places": [0x800, 0xC000, 0xD000, 0x1F000],
	},
	"legionna": {
		"size": "256x224", "sizes": {"heatbrl": "256x256", "godzilla": "320x224", "denjinmk": "320x256", "grainbow": "320x224"},
		"watch": [("work RAM", 0x18000), ("sprites", 0x1000), ("maps", 0x2000), ("palette", 0x1000)],
		"places": [0x108000, 0x105000, 0x101000, 0x104000],
		"machines": {"heatbrl": [0x108000, 0x103000, 0x100800, 0x104000], "grainbow": [0x108000, 0x107000, 0x100800, 0x103000]},
	},
	"stfight": {
		"size": "256x224", "watch": [("work RAM", 0x1000), ("sprites", 0x1000), ("text", 0x800), ("palette", 0x200)],
		"places": [0xE000, 0xF000, 0xD000, 0xC000],
	},
	"cabal": {
		"size": "256x224", "watch": [("work RAM", 0x10000), ("text", 0x800), ("map", 0x400), ("palette", 0x800)],
		"places": [0x40000, 0x60000, 0x80000, 0xE0000],
	},
	"deadang": {
		"size": "256x224",
		"watch": [("work RAM", 0x3800), ("sprites", 0x800), ("shared RAM", 0x1000), ("middle map", 0x800), ("text", 0x800), ("palette", 0x1000)],
		"places": [0x0000, ":spriteram", ":share1", ":video_data", ":videoram", ":palette"],
	},
	"mustache": {
		"size": "240x248", "watch": [("work RAM", 0x1000), ("map", 0x1000), ("sprites", 0x800)], "places": [0xF000, 0xC000, ":spriteram"],
	},
	"darkmist": {
		"size": "256x224", "watch": [("work RAM", 0x1000), ("sprites", 0x1000), ("text", 0x800), ("palette", 0x100), ("reds", 0x100)],
		"places": [0xE000, 0xF000, 0xD800, 0xD000, 0xD200],
	},
	"metlfrzr": {
		"size": "256x224", "watch": [("work RAM", 0x1000), ("more RAM", 0x1800), ("map", 0x1000), ("palette", 0x200)], "places": [0xF000, 0xD800, 0xC000, 0xD000],
	},
	"wiz": {
		"size": "256x224", "sizes": {"scion": "240x224"},
		"watch": [("work RAM", 0x800), ("second map", 0x400), ("first map", 0x400), ("second sprites", 0x20), ("first sprites", 0x20)],
		"places": [0xC000, 0xD000, 0xE000, 0xD840, 0xE840],
	},
	"raiden": {
		"size": "256x224", "watch": TWO_V30S, "places": [0x00000, ":spriteram", ":shared_ram", ":textram", ":bgram", ":fgram", ":palette"],
	},
	"dynduke": {
		"size": "256x224", "watch": TWO_V30S, "places": [0x00000, ":spriteram", ":share", ":videoram", ":back_data", ":fore_data", ":palette"],
	},
	"toki": {
		"size": "256x224",
		"watch": [("work RAM", 0xD800), ("sprites", 0x800), ("palette", 0x800), ("rear map", 0x800), ("front map", 0x800), ("text", 0x800)],
		"places": [0x60000, 0x6D800, 0x6E000, 0x6E800, 0x6F000, 0x6F800],
	},
	"bloodbro": {
		"size": "256x224", "watch": [("work RAM", 0xB000), ("sprites and maps", 0x3800), ("palette", 0x1800)], "places": [0x80000, 0x8B000, 0x8E800],
	},
	"dcon": {
		"size": "320x224", "watch": [("work RAM", 0xB000), ("maps", 0x3800), ("palette and sprites", 0x1800)], "places": [0x80000, 0x8B000, 0x8E800],
	},
	"armedf": {
		"size": "320x240", "watch": [("work RAM", 0x4000), ("front map", 0x1000), ("rear map", 0x1000), ("palette", 0x1000), ("sprites' colors", 0x1000)],
		"places": [0x60000, 0x70000, 0x74000, 0x64000, 0x6C000],
		"machines": {
			"armedf": [0x60000, 0x67000, 0x66000, 0x6A000, 0x6B000], "bigfghtr": [0x80000, 0x87000, 0x86000, 0x8A000, 0x8B000],
		},
	},
	"bagman": {
		"size": "256x224", "watch": [("work RAM", 0x800), ("map", 0x400), ("looks and sprites", 0x400)], "places": [0x6000, 0x9000, 0x9800],
		"machines": {"pickin": [0x7000, 0x8800, 0x9800], "botanic": [0x7000, 0x8800, 0x9800]},
	},
	"sauro": {
		"size": "240x224", "watch": [("work RAM", 0x800), ("sprites", 0x400), ("rear map", 0x800)], "places": [0xE000, 0xE800, 0xF000],
	},
	"speedbal": {
		"size": "256x224", "watch": [("work RAM and sprites", 0xA00), ("shared RAM", 0x400), ("rear map", 0x200), ("front map", 0x800), ("palette", 0x600)],
		"places": [0xF600, 0xDC00, 0xE000, 0xE800, 0xF000],
	},
	"kangaroo": {
		"size": "512x240", "watch": [("work RAM", 0x400), ("video RAM", 0x10000)], "places": [0xE000, ":videoram"],
	},
	"arabian": {
		"size": "256x234", "watch": [("shared RAM", 0x800), ("video RAM", 0x10000)], "places": [0xD000, None],
	},
	"rpunch": {
		"size": "288x216", "watch": [("work RAM", 0x4000), ("maps", 0x4000), ("sprites", 0x1000), ("palette", 0x800)],
		"places": [0xFC000, 0x80000, 0x60000, 0xA0000],
	},
	"tetrisp2": {
		"size": "320x224",
		"watch": [("work RAM", 0x8000), ("palette", 0x20000), ("front map", 0x4000), ("rear map", 0x4000), ("turning map", 0x10000), ("sprites", 0x4000)],
		"places": [0x108000, 0x300000, 0x400000, 0x404000, 0x600000, 0x100000],
		"machines": {m: [0x108000, 0x300000, 0x800000, 0x804000, 0x600000, 0x100000] for m in ("rockn2", "rocknms")},  # (rocknms: the upper screen is compared, the memories are the other's)
	},
	"f1gp": {
		"size": "320x240", "watch": [("work RAM", 0x4000), ("front map", 0x1000), ("turning map", 0x2000), ("palette", 0x1000), ("shared RAM", 0x1000)],
		"places": [0xFF8000, 0xFFD000, 0xD00000, 0xFFE000, 0xFFC000],
	},
	"crshrace": {
		"size": "320x224", "watch": [("work RAM", 0x10000), ("rear map", 0x1000), ("turning map", 0x2000), ("palette", 0x1000), ("sprites", 0x2000)],
		"places": [0xFE0000, 0xFFD000, 0xD00000, 0xFFE000, 0xE00000],
	},
	"ddayjlc": {
		"size": "256x224", "watch": [("work RAM", 0x1000), ("sprites", 0x400), ("letters", 0x400), ("map", 0x800)],
		"places": [0x8000, 0x9000, 0x9400, 0x9800],
	},
	"ginganin": {
		"size": "256x224",
		"watch": [("work RAM", 0x4000), ("map", 0x4000), ("text", 0x800), ("sprites", 0x800), ("palette", 0x800), ("registers", 0x10)],
		"places": [0x20000, 0x68000, 0x30000, 0x40000, 0x50000, 0x60000],
	},
	"tail2nos": {
		"size": "320x240",
		"watch": [("work RAM", 0x4000), ("sprites", 0x1000), ("text", 0x1000), ("palette", 0x1000), ("tiles", 0x8000)],
		"places": [0xFF8000, 0xFFC000, 0xFFD000, 0xFFE000, 0x400000],
	},
	"seibuspi": {                            # (the RAM by its share: the places of the ports in it do something when they are read)
		"size": "320x240", "watch": [("work RAM", 0x40000), ("palette", 0x3000), ("sprites", 0x1000), ("maps", 0x4000)],
		"places": [":mainram", ":palette_ram", ":sprite_ram", ":tilemap_ram"],
		"machines": {"sys386f": [":mainram", ":palette_ram", ":sprite_ram", None]},      # (sprites alone, without maps)
	},
}
