"""What the comparison with MAME watches on boards that no other list here has (tools/places.py says how this is written)."""

LELAND = {"places": {
	"first": [(":mainram", 0x1000), ":#m_video_ram", (":palette", 0x400), None, ":slave@E000", None],
	"large": [(":mainram", 0x1000), ":#m_video_ram", (":palette", 0x400), None, ":slave@E000", ":custom:audiocpu@0"],
	"last": [":mainram", ":#m_video_ram", ":palette", ":qram", ":slave@E000", ":custom:audiocpu@0"],
}}

BOARDS = {
	"leland": {
		"size": "320x240",
		"watch": [("work RAM", 0x1800), ("video RAM", 0x10000), ("colors", 0x800), ("maps", 0x10000), ("other slave RAM", 0x1000), ("other sound RAM", 0x4000)],
		"places": LELAND["places"]["large"],
		"machines": {"leland": LELAND["places"]["first"], **{m: LELAND["places"]["last"] for m in ("ataxx", "wsf", "asylum")}},
	},
	"balsente": {
		"size": "256x240",
		"watch": [("sprite RAM", 0x800), ("video RAM", 0x7800), ("colors", 0x1000), ("other sound RAM", 0x4000)],
		"places": [":spriteram", ":videoram", ":palette", ":audio6vb:audiocpu@2000"],
		"machines": {"triviamb": [(":spriteram", 0x100), ":videoram", (":palette", 0x400), None]},
	},
	"cosmic": {
		"size": "256x192",
		"watch": [("video RAM", 0x2000), ("sprites", 0x20)],
		"places": [":videoram", ":spriteram"],
	},
	"cinemat": {
		"size": "640x480",
		"watch": [("RAM", 0x800), ("other sound RAM", 0x400)],
		"places": [None, None],
		"machines": {"demon": [None, ":audiocpu@3000"], "qb3": [":rambase", ":audiocpu@3000"]},
	},
	"n8080": {
		"size": "256x224",
		"watch": [("video RAM", 0x4000), ("color RAM", 0x2000)],
		"places": [":videoram", None],
		"machines": {"helifire": [":videoram", ":colorram"]},
	},
	"cyberbal": {
		"size": "1344x240", "view": {"cyberbal": "screens", "cyberbalt": "screens"}, "sizes": {"cyberbal2p": "672x240"},
		"watch": [("RAM", 0x10000), ("colors", 0x1000), ("other monitor's colors", 0x1000)],
		"places": [0xFF0000, 0xFEC000, 0xFE8000],
		"machines": {"cyberbal2p": [0xFF0000, 0xFCA000, None]},
	},
	"atarig42": {
		"size": "336x240",
		"watch": [("RAM", 0x8000), ("maps", 0x8000), ("colors", 0x1000)],
		"places": [0xFF8000, 0xFF0000, 0xFC0000],
	},
	"atarigx2": {
		"size": "336x240",
		"watch": [("RAM", 0x8000), ("maps", 0x8000), ("maps 2", 0x8000), ("colors", 0x1000)],
		"places": [0xFF8000, 0xD70000, 0xD78000, 0xD40000],
	},
	"atarigt": {
		"size": "336x240",
		"watch": [("RAM", 0x80000), ("maps", 0x10000), ("colors", 0x80000)],
		"places": [0xF80000, 0xD70000, ":colorram"],
	},
	"sprint2": {
		"size": "512x224",
		"watch": [("RAM", 0x400)],
		"places": [0x0400],
	},
	"firetrk": {
		"size": "320x240",
		"watch": [("RAM", 0x100), ("map", 0x100)],
		"places": [0, 0x0800],
		"machines": {"superbug": [0, 0x0500]},
	},
	"dragrace": {
		"size": "256x240",
		"watch": [("RAM", 0x80), ("map", 0x100), ("places", 0x100)],
		"places": [0x0080, ":playfield_ram", ":position_ram"],
	},
	"skyraid": {
		"size": "512x240",
		"watch": [("RAM", 0x100), ("letters", 0x80)],
		"places": [0, 0x0800],
	},
	"videopin": {
		"size": "304x256",
		"watch": [("RAM", 0x200), ("map", 0x600)],
		"places": [0, 0x0200],
	},
	"liberatr": {
		"size": "240x232",
		"watch": [("RAM", 0x4000), ("dots", 0x10000)],
		"places": [0, ":videoram"],
	},
	"tunhunt": {
		"size": "256x240",
		"watch": [("RAM", 0x400), ("letters", 0x100), ("object", 0x400), ("colors", 0x10)],
		"places": [0, ":videoram", ":spriteram", ":paletteram"],
	},
	"tx1": {
		"size": "768x240", "view": {"tx1": "Triple Side-by-Side (Gapless)", "buggyboy": "Triple Side-by-Side (Gapless)"}, "sizes": {"buggybjr": "256x240"},
		"watch": [("RAM", 0x6000), ("letters", 0x2000), ("road", 0x1000), ("objects", 0x300), ("other math RAM", 0x800), ("other sound RAM", 0x800)],
		"places": [None, ":vram", ":rcram", ":objram", ":math_ram", ":soundbrd:z80_ram"],
		"machines": {"buggyboy": [(":nvram", 0x4000), ":vram", ":rcram", ":objram", ":math_ram", ":soundbrd:z80_ram"],
			"buggybjr": [(":nvram", 0x4000), (":vram", 0x1000), ":rcram", ":objram", ":math_ram", ":soundbrd:z80_ram"]},
	},
	"esripsys": {
		"size": "512x384",
		"watch": [("RAM", 0x4000), ("colors", 0x300)],
		"places": [":share1", ":pal_ram"],
	},
	"tomcat": {
		"size": "640x480",
		"watch": [("RAM", 0x1000), ("other shared RAM", 0x2000), ("list", 0x4000)],
		"places": [0xFFC000, ":shared_ram", 0x800000],
	},
}
