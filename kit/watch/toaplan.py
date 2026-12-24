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
	"twincobr": {
		"size": "320x240",
		"watch": [("work RAM", 0x4000), ("sprite RAM", 0x1000), ("colors", 0x1000), ("text", 0x1000), ("back", 0x4000), ("front", 0x2000), ("other shared RAM", 0x800)],
		"places": [0x30000, 0x40000, (0x50000, 0xE00), ":#m_txvideoram16", ":#m_bgvideoram16", ":#m_fgvideoram16", ":sharedram"],
		"machines": {
			"wardner": [(0x7000, 0x1000), ":spriteram8", ":palette", ":#m_txvideoram16", ":#m_bgvideoram16", ":#m_fgvideoram16", ":sharedram"],
		},
	},
}
