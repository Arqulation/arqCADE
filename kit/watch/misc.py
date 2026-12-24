# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""The small makers' boards (tools/places.py says what each line means)"""

BOARDS = {
	"freekick": {
		"size": "256x224", "watch": [("work RAM", 0x1000), ("characters", 0x800), ("objects", 0x100), ("more RAM", 0x700)],
		"places": [0xC000, ":videoram", ":spriteram", 0xD900], "machines": {"freekick": [0xD000, ":videoram", ":spriteram", None]},
	},
	"epos": {
		"size": "272x236", "watch": [("work RAM", 0x1000), ("dots", 0x8000)], "places": [(0x7800, 0x800), 0x8000], "machines": {"tristar9000": [0x7000, 0x8000]},
	},
	"ettrivia": {
		"size": "256x224", "watch": [("work RAM", 0x800), ("front", 0x800), ("back", 0x800)], "places": [":nvram", ":fg_videoram", ":bg_videoram"],
	},
	"edevices": {
		"size": "366x240", "sizes": {"twinbrat": "328x240"},
		"watch": [("work RAM", 0x20000), ("maps", 0x3000), ("scrolls", 0x1000), ("colors", 0x1000), ("objects", 0x800), ("more RAM", 0x7000)],
		"places": [(0x110000, 0x10000), 0x100000, 0x103000, ":palette", ":spriteram", 0x109000],
		"machines": {"mortalr": [0x110000, 0x100000, 0x103000, ":palette", ":spriteram", 0x109000],
			"mwarr": [(":work_ram", 0x10000), (0x100000, 0x2800), 0x103000, ":palette", ":spriteram", None]},
	},
	"ppmast93": {
		"size": "256x256", "watch": [("work RAM", 0x800), ("front", 0x800), ("back", 0x800)], "places": [0xF800, ":fgram", ":bgram"],
	},
	"diverboy": {
		"size": "318x240", "watch": [("work RAM", 0x10000), ("objects", 0x4000), ("colors", 0x800)], "places": [0x40000, ":spriteram", ":palette"],
		"machines": {"tumblebed": [(0x120000, 0x4000), ":spriteram", ":palette"]},
	},
	"shangkid": {
		"size": "288x224", "watch": [("work RAM", 0x2000), ("map", 0x1000), ("objects", 0x1000)], "places": [0xE000, 0xD000, None],
		"machines": {"dynamski": [(0xF000, 0x800), (0xC000, 0xC00), (0xD000, 0xC00)]},
	},
	"beaminv": {
		"size": "256x216", "sizes": {"dorachan": "256x240"}, "watch": [("work RAM", 0x800), ("bits", 0x2000)], "places": [0x1800, 0x4000],
	},
	"skyarmy": {
		"size": "256x240", "watch": [("work RAM", 0x800), ("map", 0x800), ("colors", 0x400), ("objects", 0x60)], "places": [0x8000, 0x8800, 0x9000, 0x9800],
	},
	"timelimt": {
		"size": "256x224", "watch": [("work RAM", 0x800), ("text", 0x400), ("map", 0x800), ("objects", 0x100)], "places": [0x8000, 0x8800, 0x9000, 0x9800],
	},
	"usgames": {
		"size": "512x264", "watch": [("work RAM", 0x2000), ("map", 0x1000), ("shapes", 0x800)], "places": [0x0000, 0x3000, 0x2800],
	},
	"mirax": {
		"size": "256x240", "watch": [("work RAM", 0x1000), ("map", 0x400), ("objects", 0x200), ("columns", 0x40)], "places": [0xC800, 0xE000, 0xE800, 0xEA00],
	},
	"gotya": {
		"size": "288x224", "watch": [("work RAM", 0x1000), ("map", 0x800), ("colors", 0x800), ("strips", 0x400)], "places": [0x5000, 0xC000, 0xC800, 0xD000],
	},
	"carjmbre": {"size": "256x224", "watch": [("work RAM", 0x800), ("map", 0x800), ("objects", 0x100)], "places": [0x8000, 0x9000, 0x9800]},
	"popper": {"size": "280x224", "watch": [("work RAM", 0x1000), ("objects", 0x800), ("shared RAM", 0x800)], "places": [0xC000, 0xD000, 0xD800]},
	"battlex": {"size": "256x224", "watch": [("work RAM", 0x400), ("map", 0x1000), ("objects", 0x200)], "places": [0xA000, 0x8000, 0x9000]},
	"fenraya": {
		"size": "256x224", "watch": [("work RAM", 0x1000), ("battery RAM", 0x800), ("map", 0x1000)], "places": [None, 0x6000, ":videoram"],
		"machines": {"_4enraya": [":workram", None, ":videoram"]},
	},
	"dday": {
		"size": "256x224", "watch": [("work RAM", 0x400), ("characters", 0x400), ("front map", 0x400), ("back map", 0x400)], "places": [0x6000, 0x5000, 0x5400, 0x5800],
	},
	"himesiki": {
		"size": "256x192", "watch": [("work RAM", 0x2000), ("objects", 0x800), ("colors", 0x800), ("map", 0x1000)], "places": [0x8000, 0xA000, 0xA800, 0xB000],
	},
	"wink": {"size": "256x256", "watch": [("work RAM", 0x800), ("battery RAM", 0x800), ("map", 0x400)], "places": [0x8000, 0x9000, 0xA000]},
	"onetwo": {
		"size": "512x256", "watch": [("work RAM", 0x2000), ("map", 0x1000), ("colors low", 0x80), ("colors high", 0x80)], "places": [0xE000, 0xD000, 0xC800, 0xC900],
	},
	"dribling": {"size": "256x216", "watch": [("dots", 0x2000), ("colors", 0x2000)], "places": [":videoram", ":colorram"]},
	"news": {"size": "256x224", "watch": [("work RAM", 0x2000), ("front", 0x800), ("back", 0x800), ("colors", 0x200)], "places": [0xE000, 0x8000, 0x8800, 0x9000]},
	"musclem": {
		"size": "312x240", "watch": [("work RAM", 0x10000), ("front", 0x800), ("middle", 0x800), ("back", 0x800), ("objects", 0x1000)],
		"places": [0x200000, 0x800000, 0x880000, 0x8C0000, 0x840000],
	},
	"pirates": {
		"size": "288x224", "watch": [("work RAM", 0x10000), ("maps", 0x4000), ("objects", 0x800), ("colors", 0x4000)], "places": [0x100000, 0x900000, ":spriteram", 0x800000],
	},
	"aquarium": {
		"size": "320x256", "watch": [("work RAM", 0x10000), ("near", 0x1000), ("far", 0x1000), ("text", 0x2000), ("colors", 0x1000), ("objects", 0x1000)],
		"places": [0xFF0000, 0xC00000, 0xC01000, 0xC02000, 0xD00000, ":spritegen#m_ram"],
	},
	"gotcha": {
		"size": "320x240", "watch": [("work RAM", 0x10000), ("front", 0x1000), ("back", 0x1000), ("objects", 0x800), ("colors", 0x600)],
		"places": [0x120000, ":fgvideoram", ":bgvideoram", 0x160000, 0x140000],
	},
	"amspdwy": {
		"size": "256x224", "watch": [("work RAM", 0x800), ("map", 0x400), ("colors", 0x400), ("objects", 0x100)], "places": [0xE000, 0x9000, 0x9800, 0xC000],
	},
	"kickgoal": {
		"size": "368x224", "sizes": {"actionhw": "352x240", "topdrive": "384x240"},
		"watch": [("work RAM", 0x10000), ("maps", 0x10000), ("objects", 0x800), ("colors", 0x800), ("more RAM", 0x30000)],
		"places": [0xFF0000, 0xA00000, ":spriteram", 0xC00000, None], "machines": {"topdrive": [0xFF0000, 0xA00000, 0xB00000, 0xC00000, 0xF00000]},
	},
	"blackt96": {
		"size": "256x224", "watch": [("work RAM", 0x4000), ("text", 0x1000), ("objects", 0x8000), ("colors", 0x1000)], "places": [0xC00000, 0x100000, ":spriteram", 0x400000],
	},
	"speedspn": {
		"size": "384x240", "watch": [("work RAM", 0x2000), ("map", 0x1000), ("objects", 0x1000), ("looks", 0x800), ("colors", 0x800)],
		"places": [0xA000, ":tileram", ":spriteram", 0x8800, 0x8000],
	},
	"wallc": {"size": "256x256", "watch": [("work RAM", 0x400), ("map", 0x400)], "places": [0xA000, ":videoram"]},
	"taxidriv": {
		"size": "256x208", "watch": [("work RAM", 0x800), ("other RAM", 0x4000), ("maps", 0x1400), ("helper's RAM", 0x800), ("helper's other RAM", 0x800), ("sound's RAM", 0x400)],
		"places": [0xF800, 0x8000, 0xE000, ":sub@6000", ":sub@8000", ":audiocpu@FC00"],
	},
	"sstrangr": {"size": "256x224", "watch": [("work RAM", 0x2000)], "places": [0x2000]},
	"efdt": {"size": "256x224", "watch": [("work RAM", 0x800), ("video RAM", 0x1000), ("sound's RAM", 0x400)], "places": [0x8000, ":videoram", ":audiocpu@8000"]},
	"r2dtank": {"size": "256x224", "watch": [("work RAM", 0x2000), ("other RAM", 0x2000), ("bits", 0x2000), ("colors", 0x2000)], "places": [0x6000, 0x2000, ":videoram", ":colorram"]},
	"flower": {
		"size": "288x224", "watch": [("work RAM", 0x2000), ("text", 0x1000), ("front", 0x200), ("back", 0x200), ("sound's RAM", 0x800)],
		"places": [":workram", ":txvram", ":fgvram", ":bgvram", ":audiocpu@C000"],
	},
	"megaphx": {
		"size": "338x246", "watch": [("work RAM", 0x10000), ("video RAM", 0x80000), ("sound's RAM", 0x4000)],
		"places": [":mainram", ":inder_vid:vram", ":inder_sb:audiocpu@4000"],
	},
	"littlerb": {"size": "338x246", "watch": [("work RAM", 0x4000), ("video RAM", 0x80000)], "places": [0x200000, ":inder_vid:vram"]},
	"aztarac": {
		"size": "640x480", "watch": [("work RAM", 0x2000), ("vectors", 0x3000), ("sound's RAM", 0x800)],
		"places": [0xFFE000, ":vectorram", ":audiocpu@8000"],
	},
	"thief": {
		"size": "256x256", "sizes": {"sharkatt": "256x192"}, "watch": [("work RAM", 0x1000), ("video RAM", 0x10000)],
		"places": [0x8000, ":videoram"],
	},
	"pengadvb": {"size": "280x216", "watch": [("work RAM", 0x4000)], "places": [0xC000]},
	"vampire": {
		"size": "256x224", "watch": [("work RAM", 0x2000), ("shapes", 0x1000), ("sound RAM", 0x400)], "places": [0x2000, 0x1000, ":audiocpu@0000"],
	},
	"mole": {
		"size": "320x200", "watch": [("work RAM", 0x400), ("map", 0x800)], "places": [0x0000, ":tileram"],
	},
	"mrflea": {
		"size": "256x248", "watch": [("work RAM", 0x1000), ("map", 0x800), ("objects", 0x100), ("colors", 0x40), ("sound RAM", 0x100)],
		"places": [0xC000, 0xE000, 0xEC00, 0xE800, ":subcpu@8000"],
	},
	"cvs": {
		"size": "240x248", "watch": [("work RAM", 0x400), ("text", 0x400), ("colors", 0x400), ("shots", 0x100), ("characters", 0x1800)],
		"places": [0x1C00, ":video_ram", ":color_ram", ":bullet_ram", ":character_ram"],
	},
	"fantland": {
		"size": "352x256", "sizes": {"wheelrun": "256x224"},
		"watch": [("work RAM", 0x8000), ("objects", 0x2800), ("offsets", 0x10000), ("colors", 0x200), ("other: sound RAM", 0x2000)],
		"places": [0, ":spriteram", ":spriteram2", ":palette", ":audiocpu@0"],
		"machines": {"wheelrun": [0, ":spriteram", ":spriteram2", ":palette", (":audiocpu@8000", 0x800)], "borntofi": [0, ":spriteram", ":spriteram2", ":palette", (":audiocpu@0", 0x400)]},
	},
	"lockon": {
		"size": "320x240",
		"watch": [("work RAM", 0x4000), ("words", 0x1000), ("glass", 0x200), ("sky", 0x1000), ("ground", 0x1000), ("objects", 0x200), ("other: ground RAM", 0x4000), ("other: sound RAM", 0x800)],
		"places": [0, ":char_ram", ":hud_ram", ":scene_ram", ":ground_ram", ":object_ram", ":ground@0", ":audiocpu@7800"],
	},
}
