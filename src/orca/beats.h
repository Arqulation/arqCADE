/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// How often the sound program of Orca's boards is interrupted: its AY-3-8910's port A says so, to a counter of the picture's lines. The numbers of
// lines are those that the programs play at the right speed with. What the counter makes of any other value isn't known.

#ifndef ARQCADE_ORCA_BEATS_H
#define ARQCADE_ORCA_BEATS_H

#include <stdbool.h>
#include <stdint.h>

struct OrcaBeats {                   // the state
	uint8_t number, mixer;           // the PSG's register that was chosen, and what is in its register 7,
	uint8_t port;                    // and in that of port A
	uint8_t asked;                   // what the counter was given last
	uint8_t every;                   // lines from one interrupt to the next, or 0
	uint8_t left;                    // until the next
	uint8_t spare[2];
};
struct OrcaBeat {                    // a board's table, which ends with a value of 0
	uint8_t value, lines;
};

static inline void orcaBeatsAsk(struct OrcaBeats* b, const struct OrcaBeat* table) {
	if (!(b->mixer & 0x40) || b->port == b->asked) {  // the port's pins are inputs, or it is nothing new
		return;
	}
	b->asked = b->port;
	for (; table->value && table->value != b->port; table++) {
	}
	if (table->value || !b->port) {
		b->every = b->left = table->lines;
	}
}

static inline void orcaBeatsWrite(struct OrcaBeats* b, const struct OrcaBeat* table, unsigned port, uint8_t data) {  // the PSG is written to
	enum { MIXER = 7, PORT_A = 14 };
	if (!port) {
		b->number = data;
	} else if (b->number == MIXER || b->number == PORT_A) {
		b->mixer = b->number == MIXER ? data : b->mixer, b->port = b->number == PORT_A ? data : b->port;
		orcaBeatsAsk(b, table);
	}
}

static inline bool orcaBeatsLine(struct OrcaBeats* b) {  // a line begins: is it time?
	if (!b->every || --b->left) {
		return false;
	}
	b->left = b->every;
	return true;
}

static inline void orcaBeatsLoaded(struct OrcaBeats* b) {
	b->left = b->every && !b->left ? b->every : b->left;
}

#endif
