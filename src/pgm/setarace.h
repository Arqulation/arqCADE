/* Copyright (c) Luca Elia, Angelo Salese, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seta/seta.cpp, devices/machine/upd4992.cpp and devices/machine/ticket.cpp (BSD-3-Clause). */

// The cabinet's side of jockeyc and its kin: two panels of keys, two coin hoppers and a clock chip. Times are the board's ticks from the frame's start.

#ifndef ARQCADE_SETARACE_H
#define ARQCADE_SETARACE_H

#include <stdbool.h>
#include <stdint.h>

struct SetaRace {              // part of a board's state
	int64_t coin[2];           // when each hopper's coin switch changes next, or INT64_MAX while its motor stands
	uint16_t rows, out;        // the two registers: which keys are read, motors and lamps; meters, lamps and the hoppers' locks
	uint8_t passing[2];        // a coin is in the switch
	uint8_t spare[2];
};

void setaRaceLoad(uint64_t base);  // ticks a second
void setaRacePower(struct SetaRace* r);
uint16_t setaRaceKeys(const struct SetaRace* r);
uint16_t setaRaceSwitches(unsigned word);
uint8_t setaRaceClock(unsigned word, int64_t time);  // seconds since 2000 began
uint16_t setaRaceCoins(struct SetaRace* r, uint16_t port, uint64_t ticks);          // the coins' port with the hoppers' switches
void setaRaceWrite(struct SetaRace* r, bool out, uint16_t data, uint16_t mask, uint64_t ticks);
void setaRaceFrame(struct SetaRace* r, uint64_t ticks);
void setaRaceLoaded(struct SetaRace* r);

#endif
