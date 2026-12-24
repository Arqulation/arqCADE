/* Copyright (c) Olivier Galibert, Angelo Salese, David Haywood, Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later AND GPL-2.0-or-later
 *
 * After MAME's seibu/seibucop.cpp, seibucop.h, seibucop_cmd.ipp, seibucop_dma.ipp and raiden2.cpp (LGPL-2.1+). */

// Seibu's coprocessor of 1992 to 1994 (SEI300, SEI1000), as far as it is understood. The program uploads a table of what each command does, step by
// step, but what is known is the outcome of whole commands: angles, sines and distances of the objects in the work RAM, their moves, whether two of
// them touch, numbers as digits, and transfers that fill, fade and copy what the picture is made of. All of it is done at once.

#ifndef ARQCADE_IREM_SEIBUCOP_H
#define ARQCADE_IREM_SEIBUCOP_H

#include <stdbool.h>
#include <stdint.h>

struct SeibuCopBus {
	uint16_t (*read)(uint32_t at);                             // the main processor's memory: the word at an even address
	void (*write)(uint32_t at, uint16_t data, uint16_t mask);  // (the mask as the processor's own bus has it)
	void (*tile)(unsigned at, uint16_t data);                  // the copies that the picture is made from, in words
	void (*color)(unsigned at, uint16_t data);
	uint64_t (*clock)(void);                                   // the main processor's cycles since the start, for random numbers
	// A 68000's: the higher word and the higher byte come first, and these games' programs give their commands other numbers, so that each is known by
	// the steps that were uploaded for it
	bool big;
};
struct SeibuCopBody {            // one of the two that may touch
	int16_t place[3], from[3], to[3];
	uint16_t flags, swaps;
	uint8_t size[3];
	int8_t apart[3];
};
struct SeibuCop {                // part of a board's state
	uint32_t regs[8];
	uint32_t number, keys, list;
	uint16_t program[0x100];     // what was uploaded: eight steps a command, and what it answers to
	uint16_t trigger[0x20], value[0x20], mask[0x20];
	uint16_t at, newTrigger, newValue, newMask;
	uint16_t from[0x200], to[0x200], size[0x200];  // the transfers, by their mode
	uint16_t mode, fill[2], other;
	uint16_t fade, fadeHow, sortHow, most;
	uint16_t status, scale, angle, distance, target, step;
	uint16_t hits, hitsToo, hitPage;
	int16_t hitApart[3];
	uint16_t digitsHow;
	uint8_t digits[10];
	struct SeibuCopBody bodies[2];
	uint32_t partsHow, partsFrom;  // grainbow's sprites are put together out of parts, one after the other
	int32_t partsLeft;           // how many are still to come
	uint16_t partsAcross, partsDown;  // where the picture is
	int16_t partX;               // where the last one came to be
	uint8_t partAcross, partDown;  // and the next one's place in the sprite
};

void seibuCopPower(struct SeibuCop* c);
// Its registers, by the lowest 11 bits of the address; false where it has none
bool seibuCopRead(struct SeibuCop* c, const struct SeibuCopBus* b, unsigned at, uint16_t* data);
bool seibuCopWrite(struct SeibuCop* c, const struct SeibuCopBus* b, unsigned at, uint16_t data, uint16_t mask);
void seibuCopLoaded(struct SeibuCop* c);

// The sprites' list of the boards with a V30 or a V33, made out of the objects one by one: an object's place, less the picture's, is the middle of its
// sprite. If that can be seen it goes to the list, and the object is told.
struct SeibuObjects {            // part of a board's state too
	uint16_t head, segment;      // where in an object its sprite is, and where the objects are, in sixteens of bytes
	uint16_t place;              // of the next entry of the list
	uint16_t wide, left, top;    // the picture
};
bool seibuObjectsRead(const struct SeibuObjects* o, unsigned at, uint16_t* data);
bool seibuObjectsWrite(struct SeibuObjects* o, const struct SeibuCopBus* b, unsigned at, uint16_t data);

#endif
