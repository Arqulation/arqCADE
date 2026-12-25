/* Copyright (c) AJR
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/machine/ds2430a.cpp (BSD-3-Clause). */

#include "ds2430a.h"

#include <string.h>

enum Doing { NOTHING, PRESENCE, ROM_COMMAND, ROM_READ, ROM_MATCH, SEARCH, SEARCH_OTHER, SEARCH_CHOSEN, COMMAND, READ, WRITE, COPY };
enum {
	MICRO = 1000, RESET = 480 * MICRO, RECOVERY = 480 * MICRO, PRESENCE_WAIT = 16 * MICRO, PRESENCE_PULSE = 120 * MICRO,
	ZERO = 60 * MICRO, SLOT = 60 * MICRO, READ_SLOT = 46 * MICRO, HOLD = 30 * MICRO, SHORTEST = 1 * MICRO, COPY_TIME = 10000 * MICRO,
};
// Commands
enum { FIND_READ = 0x33, FIND_MATCH = 0x55, FIND_SKIP = 0xCC, FIND_SEARCH = 0xF0 };
enum { WRITE_SCRATCH = 0x0F, WRITE_ONCE = 0x99, COPY_SCRATCH = 0x55, COPY_ONCE = 0x5A, READ_STATUS = 0x66, READ_DATA = 0xF0, READ_SCRATCH = 0xAA, READ_ONCE = 0xC3 };
enum { COPY_KEY = 0xA5 };

void ds2430aPower(struct Ds2430a* d) {
	memset(d->scratch, 0, sizeof(d->scratch));
	memset(d->once, 0, sizeof(d->once));
	d->began = 0, d->next = INT64_MAX, d->bits = 0;
	d->doing = NOTHING, d->shift = d->command = d->first = 0;
	d->in = d->out = 1;
}

static void now(struct Ds2430a* d, enum Doing doing) {
	d->doing = (uint8_t) doing;
	d->bits = 0;
}

// What the chip does by itself up to a time
static void run(struct Ds2430a* d, int64_t nanos) {
	while (d->next <= nanos) {
		int64_t const at = d->next;
		d->next = INT64_MAX;
		if (d->doing == PRESENCE) {
			d->out = !d->out;
			if (d->out) {
				now(d, ROM_COMMAND);
			} else {
				d->next = at + PRESENCE_PULSE;
			}
		} else if (d->doing == COPY) {
			if (d->command == COPY_SCRATCH) {
				memcpy(d->data, d->scratch, sizeof(d->data));
			}
			d->doing = NOTHING;
		} else {
			d->out = 1;  // (it holds a 0 for this long)
		}
	}
}

static uint8_t byteOf(const struct Ds2430a* d, unsigned n) {
	if (d->doing != READ) {
		return d->number[n % DS2430A_NUMBER];
	}
	switch (d->command) {
	case READ_SCRATCH: case READ_DATA: return d->scratch[(d->first + n) % DS2430A_BYTES];
	case READ_ONCE: return d->once[(d->first + n) % DS2430A_NUMBER];
	default: return 0xFF;
	}
}

static void hold(struct Ds2430a* d, bool zero, int64_t nanos) {
	if (zero) {
		d->out = 0;
		d->next = nanos + HOLD;
	}
}

static void falls(struct Ds2430a* d, int64_t nanos) {
	if (nanos < d->began) {
		return;
	}
	d->began = nanos;
	switch (d->doing) {
	case READ: case ROM_READ: case SEARCH:
		if (!(d->bits & 7)) {
			d->shift = byteOf(d, d->bits >> 3);
		}
		hold(d, !(d->shift & 1), nanos);
		break;
	case ROM_MATCH:
		if (!(d->bits & 7)) {
			d->shift = byteOf(d, d->bits >> 3);
		}
		break;
	case SEARCH_OTHER:
		hold(d, d->shift & 1, nanos);
		break;
	case COPY:
		d->next = INT64_MAX;
		now(d, NOTHING);
		break;
	default: break;
	}
}

// A byte of a command for the memory has come
static enum Doing commanded(struct Ds2430a* d, unsigned n) {
	switch (d->command) {
	case READ_DATA:
		if (!n) {
			memcpy(d->scratch, d->data, sizeof(d->scratch));
		}
		// fall through
	case READ_SCRATCH: case READ_ONCE: case WRITE_SCRATCH: case WRITE_ONCE:
		if (!n) {
			return COMMAND;
		}
		d->first = d->shift;
		return d->command == WRITE_SCRATCH || d->command == WRITE_ONCE ? WRITE : READ;
	case COPY_SCRATCH: case COPY_ONCE: return !n ? COMMAND : d->shift == COPY_KEY ? COPY : NOTHING;
	case READ_STATUS: return !n ? COMMAND : d->shift ? NOTHING : READ;
	default: return NOTHING;
	}
}

static void came(struct Ds2430a* d) {  // a whole byte
	unsigned const n = d->bits >> 3;
	enum Doing next = (enum Doing) d->doing;
	if (!n && d->doing != WRITE) {
		d->command = d->shift;
	}
	if (d->doing == ROM_COMMAND) {
		next = d->command == FIND_READ ? ROM_READ : d->command == FIND_MATCH ? ROM_MATCH : d->command == FIND_SKIP ? COMMAND
			: d->command == FIND_SEARCH ? SEARCH : NOTHING;
	} else if (d->doing == COMMAND) {
		next = commanded(d, n);
	} else if (d->command == WRITE_SCRATCH) {
		d->scratch[(d->first + n) % DS2430A_BYTES] = d->shift;
	} else {
		d->once[(d->first + n) % DS2430A_NUMBER] = d->shift;
	}
	if (next == (enum Doing) d->doing) {
		d->bits++;
	} else {
		now(d, next);
	}
}

static void given(struct Ds2430a* d) {  // a bit was read, or was the right one of the chip's number
	bool const last = (d->bits & 7) == 7;
	unsigned const n = d->bits >> 3;
	if (last && d->doing == READ && d->command == READ_STATUS) {
		now(d, NOTHING);
	} else if (last && d->doing == ROM_READ && n == DS2430A_NUMBER - 1) {
		now(d, NOTHING);
	} else if (last && (d->doing == ROM_MATCH || d->doing == SEARCH_CHOSEN) && n == DS2430A_NUMBER - 1) {
		now(d, COMMAND);
	} else {
		d->bits++;
		d->doing = d->doing == SEARCH_CHOSEN ? SEARCH : d->doing;
	}
}

static void rises(struct Ds2430a* d, int64_t nanos) {
	int64_t const width = nanos - d->began;
	if (width <= 0) {
		return;
	}
	if (width >= RESET) {
		now(d, PRESENCE);
		d->next = nanos + PRESENCE_WAIT;
		d->began = nanos + RECOVERY;
		return;
	}
	if (width < SHORTEST) {
		return;
	}
	switch (d->doing) {
	case ROM_COMMAND: case COMMAND: case WRITE:
		d->shift = (uint8_t) (d->shift >> 1 | (width < ZERO ? 0x80 : 0));
		if ((d->bits & 7) == 7) {
			came(d);
			if (d->doing == COPY) {
				d->next = nanos + COPY_TIME;
			}
		} else {
			d->bits++;
		}
		d->began += SLOT;
		break;
	case READ: case ROM_READ:
		d->shift >>= 1;
		given(d);
		d->began += READ_SLOT;
		break;
	case SEARCH: case SEARCH_OTHER:
		d->doing++;
		d->began += READ_SLOT;
		break;
	case ROM_MATCH: case SEARCH_CHOSEN:
		if ((width >= ZERO) == (d->shift & 1)) {
			now(d, NOTHING);  // another chip is meant
		} else {
			d->shift >>= 1;
			given(d);
		}
		d->began += SLOT;
		break;
	default: break;
	}
}

void ds2430aSet(struct Ds2430a* d, bool high, int64_t nanos) {
	run(d, nanos);
	if (d->in != high) {
		d->in = high;
		if (high) {
			rises(d, nanos);
		} else {
			falls(d, nanos);
		}
	}
}

bool ds2430aRead(struct Ds2430a* d, int64_t nanos) {
	run(d, nanos);
	return d->in && d->out;
}

void ds2430aFrame(struct Ds2430a* d, int64_t nanos) {
	run(d, nanos);
	d->next -= d->next == INT64_MAX ? 0 : nanos;
	d->began -= d->began > -1000000000 ? nanos : 0;  // (after a second it doesn't matter when)
}

void ds2430aLoaded(struct Ds2430a* d) {
	d->doing = d->doing > COPY ? NOTHING : d->doing;
	d->in &= 1, d->out &= 1;
	d->next = d->next < -1000000000 ? 0 : d->next;
	d->began = d->began < -2000000000 || d->began > 1000000000 ? 0 : d->began;
}
