/* Copyright (c) Luca Elia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/video/x1_020_dx_101.cpp (BSD-3-Clause). */

// Allumer's X1-020, which NEC made too as the DX-101: a picture that is all sprites. A list has groups of up to 256 of them. A sprite is one of up to
// 8x8 tiles, or a window of up to 63x64 squares of sixteen dots onto one of 32 maps of 64x32 tiles. A group chooses which bits of the dots count, and may
// shade what is there already. The whole can be moved, turned, made smaller and larger.

#ifndef ARQCADE_X1020_H
#define ARQCADE_X1020_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { X1020_WIDTH = 512, X1020_RAM = 0x40000, X1020_LIST = 0x1000, X1020_REGS = 0x20, X1020_COLORS = 0x8000 };
enum { X1020_ASKS = 0x3C / 2, X1020_LINE = 0x3E / 2 };  // registers: whether an interrupt comes at a line (bit 0), and at which one
struct X1020 {                      // part of a board's state
	uint16_t ram[X1020_RAM / 2];
	uint16_t list[X1020_LIST / 2];  // the chip's own copy, which it draws from
	uint16_t regs[X1020_REGS];
};
struct X1020Rom {
	const uint8_t* dots;            // 64 bytes a tile
	uint32_t count;                 // tiles
};

void x1020Load(struct X1020Rom* rom, uint8_t* data, size_t size);  // the memory's planes become dots where they are
void x1020Power(struct X1020* x);
void x1020Write(struct X1020* x, unsigned reg, uint16_t data, uint16_t mask);  // the register's number
// Draws the lines from `from` on up to, but not with, `to`; `width` dots of each, as numbers of colors
void x1020Draw(const struct X1020* x, const struct X1020Rom* rom, int from, int to, int width, uint16_t picture[][X1020_WIDTH]);

#endif
