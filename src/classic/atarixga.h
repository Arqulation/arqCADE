/* Copyright (c) Morten Shearman Kirkegaard, Samuel Neves, Peter Wilhelmsen
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/atarixga.cpp (BSD-3-Clause). */

// Atari's guards of 1992: a gate array with some RAM for keys. The program puts words in cipher and gets them back in plain.

#ifndef ARQCADE_ATARIXGA_H
#define ARQCADE_ATARIXGA_H

#include <stdbool.h>
#include <stdint.h>

enum AtariXgaKind { ATARI_XGA_NONE, ATARI_XGA_094, ATARI_XGA_095 };  // 136094-0072 and 136095-0072
struct AtariXga {                 // part of a board's state
	uint16_t keys[4096];
	uint32_t feedback[64];        // what was written beside the work RAM: the second kind's other constant is there
	uint16_t at, word, answer;    // what was put last, and what comes of it
	uint8_t mode, constant, feedbackAt, spare[3];
};
uint32_t atariXgaRead(struct AtariXga* x, enum AtariXgaKind kind, uint32_t at, uint32_t mask);  // at: from its first address on, a whole longword's
void atariXgaWrite(struct AtariXga* x, enum AtariXgaKind kind, uint32_t at, uint32_t data, uint32_t mask);
uint32_t atariXgaFeedbackRead(struct AtariXga* x, uint32_t at, uint32_t mask);
void atariXgaFeedbackWrite(struct AtariXga* x, uint32_t at, uint32_t data, uint32_t mask);

#endif
