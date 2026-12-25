/* Copyright (c) Olivier Galibert, Angelo Salese, David Haywood, Tomasz Slanina, Nicola Salmoria, Ville Linde, hap
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND LGPL-2.1-or-later AND GPL-2.0-or-later
 *
 * After MAME's seibu/raiden2_v.cpp and seibu_crtc.cpp (LGPL-2.1+), and seibu/sei25x_rise1x_spr.cpp (BSD-3-Clause). */

// The picture of Seibu's boards of 1993 to 2000 with a V30 or a V33: three maps of 32 by 32 tiles of 16 dots, one of 64 by 32 of 8 dots on top, and
// sprites of up to eight by eight tiles, whose ROMs are encrypted on most. The program keeps maps and colors in its own RAM; a transfer brings them
// here. Some colors are mixed half and half with what lies under them.

#ifndef ARQCADE_IREM_SEIBUPICTURE_H
#define ARQCADE_IREM_SEIBUPICTURE_H

#include "../tiles.h"

enum { SEIBU_CELLS = 0x1400, SEIBU_COLORS = 0x800, SEIBU_BODIES = 0x800, SEIBU_REGS = 0x28 };
enum SeibuLayer { SEIBU_BACK, SEIBU_FORE, SEIBU_MID, SEIBU_TEXT, SEIBU_LAYERS };  // in the order in which the transfer has them
enum SeibuCipher { SEIBU_PLAIN, SEIBU_SEI252, SEIBU_SEI251 };
struct SeibuPicture {                // part of a board's state
	uint16_t cells[SEIBU_CELLS];
	uint16_t colors[SEIBU_COLORS];
	uint16_t bodies[SEIBU_BODIES];   // the sprites' list, as it was when the program asked for it
	uint16_t regs[SEIBU_REGS];       // the SEI300's or CRTC's own: which layers are off, and where the maps are
	uint8_t banks[SEIBU_LAYERS];     // which 4,096 tiles each map has
	uint8_t spare[4];
};
struct SeibuPictureWires {
	enum SeibuCipher cipher;
	uint32_t encrypted;              // how many bytes of the sprites' ROMs are
	bool behind;                     // sprites of priority 0 lie behind the map at the back
	const uint16_t* mixed;           // the colors that are mixed, up to 0xFFFF; or NULL
};

extern const uint16_t seibuMixedRaiden[], seibuMixedTeam[];

bool seibuPictureLoad(const struct SeibuPictureWires* wires);
void seibuPictureFree(void);
void seibuPicturePower(struct SeibuPicture* p);
// at: a place from 0 to 0x4E; the arrangement of raidendx' board has two of its lines the other way round
uint16_t seibuPictureRead(const struct SeibuPicture* p, unsigned at);
void seibuPictureWrite(struct SeibuPicture* p, unsigned at, uint16_t data, uint16_t mask);
static inline unsigned seibuPictureOther(unsigned at) {
	return (at & ~0x30u) | (at >> 1 & 0x10) | (at << 1 & 0x20);
}
void seibuPictureDraw(const struct SeibuPicture* p);  // as large as arcOutput says
void seibuPictureLoaded(struct SeibuPicture* p);

#endif
