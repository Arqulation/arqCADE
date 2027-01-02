# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""What the comparison with MAME watches on these boards (tools/places.py says what each line means)"""


def m62(layout, text=None):
	return [0xE000, layout, text, (":spriteram", 0x100), ":#m_m62_background_hscroll", ":#m_m62_background_vscroll"]


def m72(work, rear=(":videoram2", 0x4000)):
	return [work, ":videoram1", rear, ":spriteram", ":paletteram1", ":paletteram2", ":#m_scrollx", ":#m_scrolly"]


BOARDS = {
	"olibochu": {"size": "256x240", "watch": [("work RAM", 0x1000), ("map", 0x800)], "places": [0xF000, 0x8000]},
	"m63": {
		"size": "256x224", "watch": [("work RAM", 0x1000), ("sprites and maps", 0x1000)],
		"places": [0xD000, 0xE000], "machines": {"fghtbskt": [(0xC000, 0x800), 0xD000]},
	},
	"m52": {
		"size": "240x252", "sizes": {"alpha1v": "240x256"},
		"watch": [("work RAM", 0x1000), ("map", 0x400), ("map's colors", 0x400), ("sprites", 0x400), ("scroll across", 2), ("scroll down", 2)],
		"places": [(0xE000, 0x800), 0x8000, 0x8400, ":spriteram", ":#m_bgxpos", ":#m_bgypos"],
		"machines": {"alpha1v": [0xE000, 0x8000, 0x8400, (":spriteram", 0x200), ":#m_bgxpos", ":#m_bgypos"]},
	},
	"travrusa": {
		"size": "240x256", "watch": [("work RAM", 0x1000), ("map", 0x1000), ("sprites", 0x200), ("scroll", 2)],
		"places": [0xE000, 0x8000, ":spriteram", ":#m_scrollx"],
	},
	"m57": {
		"size": "240x240", "watch": [("work RAM", 0x800), ("map", 0x800), ("sprites", 0xE0), ("lines", 0x200)], "places": [0xE000, 0x8000, ":spriteram", 0x9000],
	},
	"m58": {
		"size": "256x224", "watch": [("work RAM", 0x1000), ("map", 0x1000), ("sprites", 0x60)], "places": [0xE000, 0x8000, ":spriteram"],
	},
	"m62": {
		"size": "384x256", "sizes": dict.fromkeys(["kungfum", "battroad", "youjyudn", "horizon"], "256x256"),
		"watch": [("work RAM", 0x1000), ("map", 0x2000), ("text", 0x1000), ("sprites", 0x200), ("scroll across", 4), ("scroll down", 4)],
		"places": m62((0xD000, 0x1000)),
		"machines": {"battroad": m62((0xD000, 0x1000), (0xC800, 0x800)), "lotlot": m62((0xD000, 0x1000), 0xA000), "kidniki": m62((0xA000, 0x1000), 0xD000),
			"spelunkr": m62(0xA000, (0xC800, 0x800)), "spelunk2": m62(0xA000, (0xC800, 0x800)), "youjyudn": m62((0xD000, 0x800), (0xC800, 0x800)),
			"bkungfu": [0xE000, (":tileram", 0x2000), None, (0xC000, 0x200), ":#m_m62_background_hscroll", ":#m_m62_background_vscroll"],
			"horizon": [0xE000, (0xD000, 0x1000), (0xC800, 0x40), 0xC000, ":#m_m62_background_hscroll", ":#m_m62_background_vscroll"]},
	},
	"m72": {
		"size": "384x256", "watch": [("work RAM", 0x4000), ("front map", 0x4000), ("rear map", 0x10000), ("sprites", 0x400), ("sprites' colors", 0xC00),
			("maps' colors", 0xC00), ("scroll across", 8), ("scroll down", 8)],
		"places": m72(0xE0000),
		"machines": {"rtype": m72(0x40000), "m72": m72(0xA0000), "m72_8751": m72(0xA0000), "imgfightjb": m72(0xA0000), "m72_airduel": m72(0xA0000),
			"m72_xmultipl": m72(0x80000), "m72_dbreed": m72(0x90000), "m72_dbreedw": m72(0x90000), "m81_hharry": m72(0xA0000), "m81_xmultipl": m72(0x9C000),
			"m81_dbreed": m72(0x88000), "m82": m72(0xD0000, ":videoram2")},
	},
	"m80": {
		"size": "512x256", "watch": [("work RAM", 0x2000), ("map", 0x1000), ("colors", 0x300)], "places": [0xE000, 0xD000, 0xC800],
	},
	"m90": {
		"size": "320x240", "sizes": {"hasamu": "384x240", "quizf1": "384x256", "matchit2": "384x256"},
		"watch": [("work RAM", 0x4000), ("video RAM", 0x10000), ("colors", 0x400), ("control", 0x10)], "places": [0xA0000, 0xD0000, 0xE0000, ":video_control"],
	},
	"m92": {
		"size": "320x240", "watch": [("work RAM", 0x10000), ("maps", 0x10000), ("sprites", 0x800), ("colors", 0x4000), ("control", 8)],
		"places": [0xE0000, 0xD0000, ":spriteram_buffer", ":#m_paletteram_buffer", ":#m_pf_master_control"],
		"machines": {"lethalth": [0xE0000, 0x80000, ":spriteram_buffer", ":#m_paletteram_buffer", ":#m_pf_master_control"],
			"ppan": [0xE0000, 0xD0000, (":spriteram", 0x800), ":#m_paletteram_buffer", ":#m_pf_master_control"]},
	},
	"m107": {
		"size": "320x240", "watch": [("work RAM", 0x10000), ("maps", 0x10000), ("sprites", 0x1000), ("colors", 0x1000), ("control", 0x20)],
		"places": [0xE0000, 0xD0000, 0xF8000, 0xF9000, ":#m_control"],
	},
	"vigilant": {
		"size": "256x256", "sizes": {"kikcubic": "384x256"}, "watch": [("work RAM", 0x2000), ("sprites", 0x100), ("colors", 0x800), ("map", 0x1000)],
		"places": [0xE000, 0xC000, 0xC800, 0xD000],
	},
}
