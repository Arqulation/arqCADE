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
	"seibuspi": {                            # (the RAM by its share: the places of the ports in it do something when they are read)
		"size": "320x240", "watch": [("work RAM", 0x40000), ("palette", 0x3000), ("sprites", 0x1000), ("maps", 0x4000)],
		"places": [":mainram", ":palette_ram", ":sprite_ram", ":tilemap_ram"],
		"machines": {"sys386f": [":mainram", ":palette_ram", ":sprite_ram", None]},      # (sprites alone, without maps)
	},
}
