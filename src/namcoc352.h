// Copyright (c) 2026 Magnominus
//
// SPDX-License-Identifier: GPL-2.0-or-later

// The boards' C352: Arqulators' snd/c352, on two outputs or four.

#ifndef ARQCADE_NAMCOC352_H
#define ARQCADE_NAMCOC352_H

#include "board.h"

#include "c352.h"

struct ArcC352Out {
	struct ArcStream *front, *rear;  // rear may be NULL
};

void arcC352Power(struct C352* c);
// Before anything is written or read
void arcC352To(struct C352* c, const uint8_t* rom, uint32_t size, int64_t sample, struct ArcC352Out* out);
uint16_t arcC352Read(const struct C352* c, unsigned word);
void arcC352Write(struct C352* c, unsigned word, uint16_t data, uint16_t mask);
void arcC352Frame(struct C352* c, int64_t samples);
void arcC352Loaded(struct C352* c);

#endif
