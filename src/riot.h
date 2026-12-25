/* Copyright (c) Curt Coder
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's machine/mos6530.cpp (BSD-3-Clause), and MOS's MCS6532 data sheet. */

// MOS's 6532: 128 bytes of RAM, two ports of eight pins and a timer that counts every one, eighth, 64th or 1,024th clock. Past its end the timer
// goes on with every clock, so that a program can see how long ago that was. Port A's last pin can tell of its edges.

#ifndef ARQCADE_RIOT_H
#define ARQCADE_RIOT_H

#include <stdbool.h>
#include <stdint.h>

struct Riot {                    // part of a board's state; times are in its clocks, from the frame's start
	int64_t ends;                // when the count is through
	int64_t ended;               // when that was the last time
	uint8_t ram[0x80];
	uint8_t out[2], direction[2], pins[2];  // of ports A and B; the pins as they are driven from outside
	uint8_t shift;               // a count is 2 to the power of this clocks
	uint8_t past;                // the count is through, and goes on with every clock
	uint8_t timer, edge;         // what it can ask for
	uint8_t timerAsks, edgeAsks; // and what the program wants to be asked for
	uint8_t rising, last;        // which edge, and how the pin was
	uint8_t spare[2];
};
struct RiotBus {
	uint8_t (*in)(unsigned port);              // what drives a port's pins from outside; NULL: what riotPins said last
	void (*out)(unsigned port, uint8_t data);  // what it puts on them, with 1 where it drives none
	void (*asks)(void);                        // what riotAsks says may have changed. All may be NULL
};

void riotPower(struct Riot* r);
void riotReset(struct Riot* r, const struct RiotBus* b);
void riotTo(struct Riot* r, const struct RiotBus* b, int64_t now);
int64_t riotNext(const struct Riot* r);  // when its timer asks next
uint8_t riotRead(struct Riot* r, const struct RiotBus* b, unsigned at, int64_t now);  // its 32 places but for the RAM
void riotWrite(struct Riot* r, const struct RiotBus* b, unsigned at, uint8_t data, int64_t now);
void riotPins(struct Riot* r, const struct RiotBus* b, unsigned port, uint8_t data);
bool riotAsks(const struct Riot* r);
void riotFrame(struct Riot* r, int64_t clocks);
void riotLoaded(struct Riot* r);

#endif
