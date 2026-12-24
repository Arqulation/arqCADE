/* Copyright (c) Victor Trucco, Steve Ellenoff, Phil Stroffolino, Tatsuyuki Satoh, Tomasz Slanina, Nicola Salmoria, Vas Crabb
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/gladiatr.cpp (BSD-3-Clause). */

// The controllers of Taito's boards of 1984 and 1985 with two Z80s, 8741s that were never read out. Two of them, one beside each Z80, pass
// a byte both ways over two wires; the second Z80 has one or two more, which read the controls and count the coins. This is what the
// programs on both sides of them say that they do, and those of a later board's, which are known.

#ifndef ARQCADE_TAITO_PAIR_H
#define ARQCADE_TAITO_PAIR_H

#include <stdbool.h>
#include <stdint.h>

struct TaitoPair {               // part of a board's state
	uint8_t asked, result, told; // what the main program last told its one; what the second said of its own test, and whether it has
	uint8_t toMain, toSecond;
	uint8_t spare[3];
};
// a0: the status or a command, or else the data. first, second: the five switches beside each, from bit 2 on.
uint8_t taitoPairMainRead(const struct TaitoPair* p, unsigned a0, uint8_t first, uint8_t second);
void taitoPairMainWrite(struct TaitoPair* p, unsigned a0, uint8_t data);
uint8_t taitoPairRead(const struct TaitoPair* p, unsigned a0, uint8_t second);
void taitoPairWrite(struct TaitoPair* p, unsigned a0, uint8_t data);
void taitoPairLoaded(struct TaitoPair* p);

// The one with the coins and one of three groups of controls: the start buttons, or a player's
struct TaitoHands {              // part of a board's state
	uint8_t alive, choice, perCoin, credits, coin;
	uint8_t spare[3];
};
uint8_t taitoHandsRead(struct TaitoHands* h, unsigned a0, uint8_t starts, uint8_t player1, uint8_t player2);
void taitoHandsWrite(struct TaitoHands* h, unsigned a0, uint8_t data);
void taitoHandsCoin(struct TaitoHands* h, bool in);  // once a frame: whether the coin's switch is closed

#endif
