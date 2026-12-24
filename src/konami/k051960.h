/* Copyright (c) Fabio Priuli, Acho A. Tang, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k051960.cpp (BSD-3-Clause). */

// Konami's 051960 and 051937: 128 sprites of 1 x 1 to 8 x 8 blocks of 16 x 16 dots, which can be made smaller. Each has a place of its own in the
// order from the back to the front, and a byte with its color and whatever else the board makes of it.

#ifndef ARQCADE_K051960_H
#define ARQCADE_K051960_H

#include "picture.h"

enum { K051960_RAM = 0x400 };
enum K051960Line { K051960_IRQ = 1, K051960_FIRQ = 2, K051960_NMI = 4 };
enum K051960Planes { K051960_PLANES, K051960_PLANES_BACK, K051960_PLANES_PACKED };  // the order of the four bits of a dot in the ROMs

struct K051960 {                 // part of a board's state
	uint8_t ram[K051960_RAM], shown[K051960_RAM];
	uint8_t control, shadows, bank[3];
	uint8_t romRead;             // the line of the ROMs last asked for
	uint16_t nmiLine;
	int32_t busy;                // until when it reads its list, in clocks of 24 MHz from the frame's start
};
struct K051960Cell {
	uint32_t code;
	uint32_t color;              // in: its byte; out: the color, 16 dots' worth
	uint32_t under;              // the layers that hide it, or a number for boards that draw the sprites in turns
	bool shadow;                 // its highest dots are a shadow
};
struct K051960Wiring {
	struct ArcTiles tiles;
	const uint8_t* rom;
	uint32_t size;
	bool far;                    // shadows fall on the sprites behind too
	bool lights;                 // the board has the line that makes lights of them
	void (*cell)(struct K051960Cell* c);
	void (*line)(enum K051960Line which, bool on);
};

bool k051960Load(struct K051960Wiring* w, const char* tag, enum K051960Planes planes);
void k051960Free(struct K051960Wiring* w);
void k051960Power(struct K051960* k);
uint8_t k051960Read(struct K051960* k, const struct K051960Wiring* w, unsigned n);        // the list, or the ROMs
void k051960Write(struct K051960* k, unsigned n, uint8_t data);
uint8_t k051937Read(struct K051960* k, const struct K051960Wiring* w, unsigned n, int64_t clock);  // the registers
void k051937Write(struct K051960* k, const struct K051960Wiring* w, unsigned n, uint8_t data);
void k051960Beam(struct K051960* k, const struct K051960Wiring* w, unsigned line, int64_t clock);  // a line begins (none is missed)
enum { K051960_ALL = -1 };
// All at once, beneath and above the layers by their marks; or those whose `under` is this number, over all that is there
void k051960Draw(const struct K051960* k, const struct K051960Wiring* w, struct KonamiPicture* p, int which);
void k051960Frame(struct K051960* k, int32_t clocks);
void k051960Loaded(struct K051960* k);

#endif
