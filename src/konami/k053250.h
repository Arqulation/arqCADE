/* Copyright (c) Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k053250.cpp (BSD-3-Clause). */

// Konami's 053250: a layer whose every line, or column, is a strip of dots from a ROM, stretched and moved by numbers of its own.

#ifndef ARQCADE_K053250_H
#define ARQCADE_K053250_H

#include "picture.h"

enum { K053250_RAM = 0x2000, K053250_LINES = 0x800, K053250_REGISTERS = 8 };

struct K053250 {                         // part of a board's state
	uint16_t ram[K053250_RAM];           // four words a line, of which the chip takes the first quarter (and of which xexex' board has half)
	uint16_t lines[2][K053250_LINES];    // its last two copies
	uint8_t registers[K053250_REGISTERS];
	uint8_t next;                        // where the next copy goes, and which is seen until then
	uint8_t taken;                       // there has been one in this frame
	uint8_t spare[6];
};
struct K053250Wiring {
	const uint8_t* rom;                  // two dots a byte
	uint32_t size;
	int right, down;                     // how far the board's timing moves the picture
};

bool k053250Load(struct K053250Wiring* w, const char* tag);
void k053250Power(struct K053250* k);
void k053250Write(struct K053250* k, unsigned n, uint8_t data);
uint8_t k053250Rom(const struct K053250* k, const struct K053250Wiring* w, unsigned n);  // a byte of the ROM's window
// `color`: its first, in 16s
void k053250Draw(const struct K053250* k, const struct K053250Wiring* w, struct KonamiPicture* p, unsigned color, uint8_t mark);

#endif
