/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Sega's 315-5313, the Mega Drive's picture chip, as arcade boards have it: a line at a time, and everything written to it
// taken at once. From Sega's Genesis Software Manual. Interlaced pictures aren't here, as no board uses them.

#ifndef ARQCADE_VDP5313_H
#define ARQCADE_VDP5313_H

#include <stdbool.h>
#include <stdint.h>

enum { VDP5313_WIDTH = 320, VDP5313_COLOR = 0x3F, VDP5313_SOLID = 0x40 };

struct Vdp5313 {
	uint16_t vram[0x8000], cram[64], vsram[40];
	uint8_t regs[32];
	uint32_t address;   // 17 bits
	uint8_t code;
	uint8_t second;     // the next word to the control port is an address's second
	uint8_t fill;       // the next word of data is what to fill with
	uint8_t flags;      // the status's bits 5 and 6: sprites that touched, and too many on a line
};
typedef uint16_t (*Vdp5313Fetch)(uint32_t address);  // the 68000's memory, for the chip's own reads

void vdp5313Power(struct Vdp5313* v);
void vdp5313Loaded(struct Vdp5313* v);
// The ports, n in words from the first. line: from the picture's top, 0 to 261; dot: 0 to 399 along it.
uint16_t vdp5313Read(struct Vdp5313* v, unsigned n, unsigned line, unsigned dot);
void vdp5313Write(struct Vdp5313* v, unsigned n, uint16_t data, Vdp5313Fetch fetch);
// A line's dots: a color in bits 0-5, and VDP5313_SOLID for one that isn't the background's
void vdp5313Line(struct Vdp5313* v, unsigned y, uint8_t out[VDP5313_WIDTH]);

#endif
