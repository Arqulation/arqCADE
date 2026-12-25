/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/machine/ds2404.cpp (BSD-3-Clause). */

// Dallas' DS2404: 512 bytes of battery RAM and a clock that counts seconds and 1/256ths of them, on one wire. As in MAME the wire's bits aren't here: the
// board hands over whole bytes. Of its commands there are those that programs use: to write its scratchpad, to copy that to a place, and to read from one.

#ifndef ARQCADE_DS2404_H
#define ARQCADE_DS2404_H

#include <stdbool.h>
#include <stdint.h>

enum { DS2404_RAM = 512 };
struct Ds2404 {            // part of a board's state
	int64_t part;          // of a 1/256th of a second, in the board's ticks
	uint8_t step;          // what the next byte is (enum in ds2404.c)
	uint8_t command;       // the one that runs
	uint8_t last;          // the last byte of the scratchpad that is copied
	uint8_t low;           // of the address
	uint16_t address;
	uint8_t offset;        // in the scratchpad
	uint8_t counter[5];    // 1/256ths of a second, and the seconds since the board's first day
	uint8_t pad[32];
	uint8_t spare[4];
};

// time: seconds since its first day. The RAM is the board's, which keeps it
void ds2404Power(struct Ds2404* d, uint32_t time);
void ds2404Reset(struct Ds2404* d);
void ds2404Write(struct Ds2404* d, uint8_t* ram, uint8_t data);
uint8_t ds2404Read(const struct Ds2404* d, const uint8_t* ram);
void ds2404Clock(struct Ds2404* d);                                // the next byte, when it reads
void ds2404Frame(struct Ds2404* d, uint32_t ticks, uint32_t hertz);  // so many of the board's ticks have passed
void ds2404Loaded(struct Ds2404* d);

#endif
