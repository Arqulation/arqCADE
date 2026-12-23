/* Copyright (c) David Graves, Bryan McPhail, Brad Oliver, Andrew Prime, Brian Troha, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/taito_f2_v.cpp, slapshot_v.cpp, tc0280grd.cpp and tc0360pri.cpp (BSD-3-Clause). */

// The picture of Taito's F2 boards: sprites of 16 x 16 dots that join into larger ones of any size, one or two chips' worth of
// tiles, on some a layer that turns, and a chip that says what is in front of what.

#ifndef ARQCADE_F2VIDEO_H
#define ARQCADE_F2VIDEO_H

#include "tc0100scn.h"
#include "tc0480scp.h"

enum { F2_WIDTH = 320, F2_HEIGHT = 224, F2_TOP = 16, F2_COLORS = 8192 };
// How the picture is put together
enum F2Mix {
	F2_MIX_PLAIN,      // backgrounds, sprites, text
	F2_MIX_BEHIND,     // sprites behind it all
	F2_MIX_SPRITES,    // nothing else
	F2_MIX_PRIORITY,   // as the priority chip says
	F2_MIX_TURNING,    // and with the turning layer
	F2_MIX_TWO,        // and with a second tile chip
	F2_MIX_480,        // the TC0480SCP's layers, as the priority chip says
	F2_MIX_480_BLEND,  // and with its ways to blend a sprite with what is behind it
	F2_MIX_480_FRONT,  // or without them, and its text in front of everything
};
// Which of a sprite's words are a frame younger than the others when a picture is made
enum F2Delay { F2_DELAY_NONE, F2_DELAY_ALL, F2_DELAY_PLACES, F2_DELAY_PLACES_NOT_SIZES, F2_DELAY_TWO_WORDS };
// Where the upper bits of a sprite's number come from: eight banks, or a second memory
enum F2Codes { F2_CODES_BANKS, F2_CODES_SIX_BITS, F2_CODES_UPPER, F2_CODES_LOWER };
enum F2Colors { F2_COLORS_444, F2_COLORS_555, F2_COLORS_4441, F2_COLORS_BGR, F2_COLORS_888 };  // (888: two words each)

struct F2Rom {
	enum F2Mix mix;
	enum F2Delay delay;
	enum F2Codes codes;
	enum F2Colors format;
	bool older;                  // sprites' sizes as MAME has them on two boards, to compare with it: this chip's are known better from others
	bool marksInY;               // which half of the sprites is next is in a mark's third word, not its fifth
	int8_t edge, edgeTurned;     // dots to the sprites' left edge
	const uint8_t* sprites;
	const uint8_t* spritesHigh;  // two more bits of each dot, or NULL
	uint32_t spriteCount;
	struct Tc0100Rom tiles[2];
	struct Tc0480Rom big;
	const uint8_t* turning;      // the turning layer's tiles
	uint32_t turningCount;
	int8_t turningX, turningY, turningScale;
};
struct F2Video {                 // part of the board's state
	uint16_t sprite[0x8000], delayed[0x8000], shown[0x8000];
	uint16_t extension[0x1000];  // (the sprites use half)
	struct Tc0100 tiles[2];
	struct Tc0480 big;
	uint16_t turning[0x1000];
	uint16_t turningControl[8];
	uint16_t color[2 * F2_COLORS];
	int32_t bankNext[8], bank[8];
	int32_t scrollX, scrollY;    // what the last picture's sprites left behind: the scroll all share,
	uint16_t half;               // the half of their memory in use, in words,
	uint8_t off, turned;         // and whether they show, and are turned over
	uint8_t copy;                // the picture takes the sprites as they are when it is made
	uint8_t priority[16];
	uint8_t spare[3];
};

void f2VideoPower(struct F2Video* v);
void f2VideoLoaded(struct F2Video* v);
void f2BankWrite(struct F2Video* v, unsigned n, uint16_t data);
void f2BankPairsWrite(struct F2Video* v, uint16_t data);     // three pairs of banks at once
void f2Blank(struct F2Video* v, const struct F2Rom* rom);    // the blank starts, and the last picture is made
void f2Draw(struct F2Video* v, const struct F2Rom* rom, uint32_t* to);

#endif
