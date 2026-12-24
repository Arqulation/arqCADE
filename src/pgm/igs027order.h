/* Copyright (c) David Haywood, ElSemi, Xing Xing
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's igs/pgmprot_igs027a_type1.cpp (BSD-3-Clause). */

// What the chips of kovsh's successors call the orders that kovsh's 027A knows, whose ROM is the only one of them that is dumped and stands in for all.

#ifndef ARQCADE_IGS027ORDER_H
#define ARQCADE_IGS027ORDER_H

#include <stdbool.h>
#include <stdint.h>

enum Igs027Numbers { IGS027_KOVSH, IGS027_KOVSHP, IGS027_GSYX, IGS027_LSQH, IGS027_LSJB, IGS027_LSJBA };

uint8_t igs027Order(enum Igs027Numbers chip, uint8_t order);  // kovsh's number for an order
bool igs027OrderEnds(uint8_t order);                          // whether an order (by kovsh's number) has no answer but that it is done
uint8_t igs027OrderDone(enum Igs027Numbers chip);             // and the chip's word for that

#endif
