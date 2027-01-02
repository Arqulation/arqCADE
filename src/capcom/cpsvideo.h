/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQCADE_CPSVIDEO_H
#define ARQCADE_CPSVIDEO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The CPS1's and the CPS2's picture: Capcom's CPS-A-01, which reads the graphics RAM and drives the graphics ROM, and
// CPS-B, which puts the layers together. docs/cpsvideo.md says what each part is based on.
//
// Lines and columns are the chips' own counts: 262 lines of 512 dots, of which lines 16 to 239 and dots 64
// to 447 are seen. The board calls cpsVideoStep once for each of the 262 lines, and cpsVideoLine for each
// line it wants drawn. cpsVideoLine changes nothing, so it can run on another thread from a copy of the
// state and of the graphics RAM.

enum {
	CPSVIDEO_WIDTH = 384,
	CPSVIDEO_HEIGHT = 224,
	CPSVIDEO_LINES = 262,
	CPSVIDEO_FIRST = 16,       // the first line seen
	CPSVIDEO_VBLANK = 240,     // the first line of vertical blank
	CPSVIDEO_RAM = 0x30000,    // the graphics RAM's bytes, at 0x900000 on the 68000's bus
	CPSVIDEO_COLORS = 0xC00,
	CPSVIDEO_SPRITES = 256,    // the most 16x16 blocks the chip fetches for a frame
	CPSVIDEO_RANGES = 12,
	CPSVIDEO_NONE = 0xFF,      // a register that this CPS-B doesn't have
};

// What a range of the graphics ROM may be used for
enum {
	CPSVIDEO_OBJ = 1,
	CPSVIDEO_SCROLL1 = 2,
	CPSVIDEO_SCROLL2 = 4,
	CPSVIDEO_SCROLL3 = 8,
	CPSVIDEO_STARS = 16,
};

// What differs between games: the CPS-B's registers, and the B-board's PAL, which chooses the ROMs.
// Registers are byte offsets into the CPS-B's 64 bytes, or CPSVIDEO_NONE.
struct CpsVideoConfig {
	uint8_t id, multX, multY, multLow, multHigh;
	uint8_t layers, priority[4], palette;
	uint16_t idValue;
	uint16_t enable[5];        // the layer register's bits for scroll 1, 2 and 3 and stars 1 and 2 (any is on)
	// The PAL, in units of 64 ROM bytes. The first range that holds a layer's address is used.
	struct {
		uint8_t uses, bank;    // (uses is 0 after the last one)
		uint32_t start, end;   // the last unit is part of it
	} range[CPSVIDEO_RANGES];
	uint32_t bank[4];          // each bank's size, a power of two, or 0; they follow each other in the ROM
	// What boards that aren't Capcom's do otherwise
	int16_t moved[3];          // added to scroll 1, 2 and 3's X
	uint16_t objects;          // where the sprite list always is, as its register would say, or 0
	uint8_t backToFront;       // the last sprite in the list is in front
	uint8_t endInY;            // the list's end is a Y with its top bit set
	uint8_t everyFrame;        // the palette is copied every frame, asked for or not
	uint8_t noColorTable;      // the sprites' attribute bit 7 does nothing: a bootleg's own chips, not the CPS-A
	uint8_t noSprites;         // the board's sprites aren't the CPS-A's: the CPS2's
	uint8_t likeMame;          // for comparing: a palette copy happens at once, and with MAME's brightness, and
	                           // cpsVideoLine gives numbers of colors in place of colors
};

struct CpsVideo {
	struct CpsVideoConfig config;
	uint16_t a[32], b[32];     // the two chips' registers as written
	uint32_t color[CPSVIDEO_COLORS];  // XRGB8888
	struct CpsVideoBlock {
		uint16_t x, y, tile;
		uint8_t color, flip;   // flip: 1 is left to right, 2 is top to bottom
	} block[CPSVIDEO_SPRITES];
	uint16_t blocks;
	uint8_t frame, star16, star15;  // the stars' frame count and their two color counters
	uint8_t copy;              // 1: a palette copy was asked for
};

// The CPS2's sprites, which chips of its own draw: the list as it was when the vertical blank began, in front to
// back order, and what goes with it.
enum { CPS2_OBJECTS = 1024, CPS2_OBJECT_RAM = 0x2000 };
struct Cps2Sprites {
	uint16_t count;
	uint16_t priority;         // how far in front each layer is, 4 bits each; scroll 1's are bits 4 to 7
	uint16_t moveX, moveY;     // the offsets' registers, as they are now
	struct Cps2Sprite {
		uint16_t x, y;         // x's top three bits are its priority
		uint32_t tile;
		uint16_t attribute, spare;
	} sprite[CPS2_OBJECTS];
};
// Takes a list from the object RAM's words. large: a board that isn't Capcom's, with 64 MiB of graphics, whose tiles' highest line is y's bit 12
void cps2SpritesTake(struct Cps2Sprites*, const uint16_t* ram, uint16_t priority, bool large);
// Draws a line as cpsVideoLine does, with these sprites. (The size of the ROM is at least 128 bytes.)
void cps2VideoLine(const struct CpsVideo*, const struct Cps2Sprites*, unsigned line, const uint16_t* ram, const uint8_t* rom, size_t romSize,
	uint32_t* out);

void cpsVideoReset(struct CpsVideo*, const struct CpsVideoConfig*);
// After a state is loaded: puts anything out of range back in range. The config is the game's, not the state's.
void cpsVideoLoaded(struct CpsVideo*, const struct CpsVideoConfig*);

// The offsets are in bytes from the chip's first register, and the mask is of the bits written.
void cpsVideoWriteA(struct CpsVideo*, unsigned offset, uint16_t data, uint16_t mask);
void cpsVideoWriteB(struct CpsVideo*, unsigned offset, uint16_t data, uint16_t mask);
// With likeMame, after a write to the CPS-A: the palette copied if that asked for it.
void cpsVideoAtOnce(struct CpsVideo*, const uint16_t* ram);
// With likeMame, after a frame, whose lines were drawn as the colors' numbers: MAME gives them the colors that they have now.
void cpsVideoColored(const struct CpsVideo*, uint32_t* picture);
// (The C-board's extra inputs are the board's to answer before it asks here.)
uint16_t cpsVideoReadB(const struct CpsVideo*, unsigned offset);

// Starts a line, 0 to 261. The ram is CPSVIDEO_RAM / 2 words in the host's order. It returns how long the
// CPS-A keeps the 68000 off its bus, in 4 MHz periods. A palette copy is made and counted at once, so the
// sum can be longer than the line (256 periods).
unsigned cpsVideoStep(struct CpsVideo*, unsigned line, const uint16_t* ram);

// Draws a line, 16 to 239, CPSVIDEO_WIDTH dots wide. The rom is as the chips see it: 8 bytes for 16 dots,
// the left 8 dots first, and in each 4 bytes one bit plane a byte, the lowest first.
void cpsVideoLine(const struct CpsVideo*, unsigned line, const uint16_t* ram, const uint8_t* rom, size_t romSize, uint32_t* out);

// For boards that copy the CPS1 with chips of their own, which read their sprites from a list of their own. A line as above with that list, front
// to back, in which a tile's number is its place in the ROM.
void cpsCopyLine(const struct CpsVideo*, const struct CpsVideoBlock*, unsigned count, unsigned line, const uint16_t* ram, const uint8_t* rom,
	size_t romSize, uint32_t* out);
// And all their colors at once, from CPSVIDEO_COLORS words. plain: the brightness in them does nothing.
void cpsCopyColors(struct CpsVideo*, const uint16_t* words, bool plain, bool likeMame);

#endif
