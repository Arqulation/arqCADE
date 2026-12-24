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
	"citycon": {
		"size": "240x224", "watch": [("work RAM", 0x1000), ("text", 0x1000), ("palette", 0x500)], "places": [0x0000, 0x1000, 0x3800],
	},
	"exerion": {
		"size": "320x224", "watch": [("work RAM", 0x800), ("text", 0x800), ("sprites", 0x80)], "places": [0x6000, 0x8000, 0x8800],
	},
	"fcombat": {
		"size": "320x224", "watch": [("work RAM", 0x800), ("text", 0x800), ("sprites", 0x100)], "places": [0xC000, 0xD000, 0xD800],
	},
	"kncljoe": {
		"size": "240x256", "watch": [("work RAM", 0x1000), ("map", 0x1000), ("sprites", 0x800)], "places": [0xF000, 0xC000, 0xE800],
	},
	"megasys1": {
		"size": "256x224",
		"watch": [("work RAM", 0x10000), ("map 0", 0x4000), ("map 1", 0x4000), ("map 2", 0x4000), ("objects", 0x2000), ("palette", 0x800)],
		"places": [":ram", ":scroll1", ":scroll2", ":scroll3", ":objectram", ":palette"],
		"machines": {"system_D": [":ram", ":scroll1", ":scroll2", None, ":objectram", ":palette"], "system_Z": [":ram", ":scroll1", ":scroll2", None, ":objectram", ":palette"]},
	},
	"momoko": {
		"size": "240x216", "watch": [("work RAM", 0x1000), ("letters", 0x400), ("palette", 0x400)], "places": [0xC000, 0xE000, 0xD800],
	},
	"psychic5": {
		"size": "256x224", "watch": [("work RAM", 0x2000), ("rear map", 0x1000)], "places": [0xE000, ":bg_videoram"],
		"machines": {"bombsa": [0xC000, (":bg_videoram", 0x1000)]},
	},
	"pturn": {
		"size": "256x224", "watch": [("work RAM", 0x800), ("letters", 0x400), ("sprites", 0x100)], "places": [0xC000, 0xE000, 0xF000],
	},
	"skyfox": {
		"size": "320x224", "watch": [("work RAM", 0x2000)], "places": [0xC000],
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
	"tetrisp2": {
		"size": "320x224",
		"watch": [("work RAM", 0x8000), ("palette", 0x20000), ("front map", 0x4000), ("rear map", 0x4000), ("turning map", 0x10000), ("sprites", 0x4000)],
		"places": [0x108000, 0x300000, 0x400000, 0x404000, 0x600000, 0x100000],
		"machines": {"rockn2": [0x108000, 0x300000, 0x800000, 0x804000, 0x600000, 0x100000]},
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
	"seibuspi": {                            # (the RAM by its share: the places of the ports in it do something when they are read)
		"size": "320x240", "watch": [("work RAM", 0x40000), ("palette", 0x3000), ("sprites", 0x1000), ("maps", 0x4000)],
		"places": [":mainram", ":palette_ram", ":sprite_ram", ":tilemap_ram"],
		"machines": {"sys386f": [":mainram", ":palette_ram", ":sprite_ram", None]},      # (sprites alone, without maps)
	},
}
