/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's machine/ticket.cpp (BSD-3-Clause). */

// A ticket dispenser: while its motor is on, a switch in it opens and closes as the tickets go by, one each time that it closes. Times are the
// board's own, from the frame's start.

#ifndef ARQCADE_TICKET_H
#define ARQCADE_TICKET_H

#include <stdbool.h>
#include <stdint.h>

struct ArcTicket {      // part of a board's state
	int64_t since;      // when the motor was switched on
	uint8_t on, held;   // it is; and what its switch says while it isn't
	uint8_t spare[6];
};

// half: how long the switch stays as it is
static inline bool arcTicketOut(const struct ArcTicket* t, int64_t now, int64_t half) {
	return t->on ? (now - t->since) / half & 1 : t->held;
}

static inline void arcTicketMotor(struct ArcTicket* t, int64_t now, int64_t half, bool on) {
	if (on && !t->on) {
		t->since = now, t->held = 0;
	} else if (!on && t->on) {
		t->held = arcTicketOut(t, now, half);
	}
	t->on = on;
}

static inline void arcTicketFrame(struct ArcTicket* t, int64_t ticks) {
	t->since -= t->on ? ticks : 0;
}

static inline void arcTicketLoaded(struct ArcTicket* t) {
	t->on &= 1, t->held &= 1, t->since = t->on && t->since < 0 ? t->since : 0;
}

#endif
