/* Copyright (c) Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cpu/m68000/tmp68301.cpp (BSD-3-Clause). */

#include "tmp68301.h"
#include "board.h"

#include <string.h>

#define NEVER INT64_MAX

// Registers, by their word in the last kilobyte
enum {
	LEVELS = 0x40, MASKED = 0x4A, PENDING, SERVING, VECTORS, WIDER,
	DIRECTION = 0x80, PORT_KIND, PORT_DATA = 0x85,
	SERIAL = 0xC0, SERIAL_STEP = 8, KIND = 0, COMMAND, SPEED, STATUS, DATA, PRESCALER = 0xC6, SERIAL_CONTROL,
	TIMERS = 0x100, TIMER_STEP = 16, CONTROL = 0, FIRST_END = 2, SECOND_END = 4, COUNT = 6,
};
enum { NO_VECTOR = 0x1F, TIMER_VECTORS = 4, SERIAL_VECTORS = 8, PARALLEL_VECTORS = 20, VECTOR_COUNT = 24, SOURCES = 11 };
enum { BY_LEVEL = 8 };                                                       // of an outer interrupt's register: not by its edge
enum { SENDS = 1, RECEIVES = 4 };                                            // of a serial line's command
enum { READY = 1, HAS_BYTE = 2, EMPTY = 4, OVERRUN = 0x10, ERRORS = 0x38, BROKEN = 0x40 };  // of its status
enum { TWO_STOPS = 1, SENDS_QUIETLY = 2, PARITY = 0x10, FAILS_QUIETLY = 0x40, RECEIVES_QUIETLY = 0x80 };  // of its kind
enum { ALL_QUIET = 1 };                                                      // of the lines' common register
enum { COUNTS = 1, STOPPED = 2, ASKS = 4, OVER_AND_OVER = 0x80 };            // of a timer's

struct Register {
	uint16_t at, bits, start;  // its word, what of it can be written, and what it is after a reset
};
static const struct Register registers[] = {
	{ 0x00, 0xFFFF, 0x00FF }, { 0x01, 0x003F, 0x003D }, { 0x02, 0xFFFF, 0x00FF }, { 0x03, 0x003F, 0x0018 }, { 0x04, 0x001F, 0x0018 },
	{ 0x05, 0x000F, 0x0008 }, { 0x06, 0xFFFC, 0xFFFC },
	{ LEVELS, 0x1F, 7 }, { LEVELS + 1, 0x1F, 7 }, { LEVELS + 2, 0x1F, 7 }, { LEVELS + 3, 7, 7 }, { LEVELS + 4, 7, 7 }, { LEVELS + 5, 7, 7 },
	{ LEVELS + 6, 7, 7 }, { LEVELS + 7, 7, 7 }, { LEVELS + 8, 7, 7 }, { LEVELS + 9, 7, 7 },
	{ MASKED, 0x7F7, 0x7F7 }, { VECTORS, 0xE0, 0 }, { WIDER, 0x7F, 0 },
	{ DIRECTION, 0xFFFF, 0 }, { PORT_KIND, 0xF, 0 }, { 0x82, 0, 0x40 }, { 0x83, 0x1F, 0 }, { 0x84, 0xF, 0 }, { PORT_DATA, 0xFFFF, 0 }, { 0x86, 0x7F, 0 },
	{ 0x87, 0x7F, 0 },
	{ SERIAL + KIND, 0xFF, 0xC2 }, { SERIAL + COMMAND, 0x3F, 0x10 }, { SERIAL + SPEED, 0xFF, 1 }, { SERIAL + STATUS, 0, EMPTY },
	{ PRESCALER, 0xFF, 0 }, { SERIAL_CONTROL, 0xA1, 0xA1 },
	{ SERIAL + 8 + KIND, 0xFF, 0xC2 }, { SERIAL + 8 + COMMAND, 0x1D, 0x10 }, { SERIAL + 8 + SPEED, 0xFF, 1 }, { SERIAL + 8 + STATUS, 0, EMPTY },
	{ SERIAL + 16 + KIND, 0xFF, 0xC2 }, { SERIAL + 16 + COMMAND, 0x1D, 0x10 }, { SERIAL + 16 + SPEED, 0xFF, 1 }, { SERIAL + 16 + STATUS, 0, EMPTY },
	{ TIMERS + CONTROL, 0xFF87, 0x52 }, { TIMERS + FIRST_END, 0xFFFF, 0 },
	{ TIMERS + 16 + CONTROL, 0xFFF7, 0x12 }, { TIMERS + 16 + FIRST_END, 0xFFFF, 0 }, { TIMERS + 16 + SECOND_END, 0xFFFF, 0 },
	{ TIMERS + 32 + CONTROL, 0xFFF7, 0x12 }, { TIMERS + 32 + FIRST_END, 0xFFFF, 0 }, { TIMERS + 32 + SECOND_END, 0xFFFF, 0 },
};

// --- Interrupts ---

// Which source a vector belongs to, by its bit in the masks; -1 for none
static int sourceOf(unsigned vector) {
	static const int8_t sources[VECTOR_COUNT] = { 0, 1, 2, -1, 8, 9, 10, -1, 4, 4, 4, 4, 5, 5, 5, 5, 6, 6, 6, 6, 7, 7, 7, 7 };
	return vector < VECTOR_COUNT ? sources[vector] : -1;
}

static int best(const struct Tmp68301* t, unsigned* vector, unsigned* source) {
	static const int8_t ranks[SOURCES] = { 9, 5, 0, -1, 7, 3, 2, 6, 8, 4, 1 };  // among those of one level
	unsigned const active = t->regs[PENDING] & (unsigned) ~t->regs[MASKED];
	int level = 0;
	*vector = NO_VECTOR, *source = 0;
	for (unsigned v = 0; v < VECTOR_COUNT; v++) {
		int const s = sourceOf(v);
		if (s >= 0 && t->asked >> v & 1 && active >> s & 1) {
			int const its = t->regs[LEVELS + s - (s > 3)] & 7;
			if (its && (its > level || (its == level && ranks[s] >= ranks[*source]))) {
				level = its, *vector = v, *source = (unsigned) s;
			}
		}
	}
	return level;
}

int tmp68301Level(const struct Tmp68301* t) {
	unsigned vector, source;
	return best(t, &vector, &source);
}

int tmp68301Vector(struct Tmp68301* t) {
	unsigned vector, source;
	best(t, &vector, &source);
	if (vector != NO_VECTOR) {
		t->regs[SERVING] |= (uint16_t) (1u << source);
		if (source >= TMP68301_LINES || !(t->regs[LEVELS + source] & BY_LEVEL)) {
			t->regs[PENDING] &= (uint16_t) ~(1u << source);
		}
		t->asked &= ~(1u << vector);
		if (vector >= SERIAL_VECTORS && vector < PARALLEL_VECTORS && !(t->serial[(vector - SERIAL_VECTORS) / 4] >> (vector & 3) & 1)) {
			vector |= 3;  // (what it asked for is over already)
		}
	}
	return (int) (t->regs[VECTORS] | vector);
}

static void ask(struct Tmp68301* t, unsigned vector) {
	t->asked |= 1u << vector;
	t->regs[PENDING] |= (uint16_t) (1u << sourceOf(vector));
}

void tmp68301Pin(struct Tmp68301* t, unsigned pin, bool on) {
	if ((t->pins >> pin & 1) == on) {
		return;
	}
	t->pins ^= (uint8_t) (1u << pin);
	if (on) {
		ask(t, pin);
	} else if (t->regs[LEVELS + pin] & BY_LEVEL) {
		t->regs[PENDING] &= (uint16_t) ~(1u << pin);
		t->asked &= ~(1u << pin);
	}
}

static void pendingWrite(struct Tmp68301* t, uint16_t data) {
	for (unsigned pin = 0; pin < TMP68301_LINES; pin++) {  // (these end only with their pin)
		data |= (uint16_t) (t->regs[LEVELS + pin] & BY_LEVEL ? 1u << pin : 0);
	}
	t->regs[PENDING] &= data;
	for (unsigned v = 0; v < VECTOR_COUNT; v++) {
		int const s = sourceOf(v);
		t->asked &= s < 0 || !(t->regs[PENDING] >> s & 1) ? ~(1u << v) : ~0u;
	}
}

// --- Serial lines ---

static uint16_t* line(struct Tmp68301* t, unsigned n) {
	return &t->regs[SERIAL + n * SERIAL_STEP];
}

static void serialLooked(struct Tmp68301* t, unsigned n) {
	const uint16_t* const r = line(t, n);
	uint8_t asks = 0;
	if (!(t->regs[SERIAL_CONTROL] & ALL_QUIET)) {
		bool const receives = r[COMMAND] & RECEIVES;
		asks |= (!(r[KIND] & FAILS_QUIETLY) && receives && r[STATUS] & ERRORS) || (!(r[KIND] & RECEIVES_QUIETLY) && r[STATUS] & BROKEN) ? 1 : 0;
		asks |= !(r[KIND] & RECEIVES_QUIETLY) && receives && r[STATUS] & HAS_BYTE ? 2 : 0;
		asks |= !(r[KIND] & SENDS_QUIETLY) && r[STATUS] & READY ? 4 : 0;
	}
	for (unsigned i = 0; i < 3; i++) {
		if (asks >> i & 1 && !(t->serial[n] >> i & 1)) {
			ask(t, SERIAL_VECTORS + 4 * n + i);
		}
	}
	t->serial[n] = asks;
}

// The cycles to an eighth of a bit
static int64_t serialStep(const struct Tmp68301* t, unsigned n) {
	unsigned const speed = t->regs[SERIAL + n * SERIAL_STEP + SPEED], before = t->regs[PRESCALER] ? t->regs[PRESCALER] : 256;
	unsigned highest = 1;
	while (highest * 2 <= speed) {  // (only the highest bit that is set counts)
		highest *= 2;
	}
	return (int64_t) before * highest;
}

static void send(struct Tmp68301* t, unsigned n, int64_t at) {
	uint16_t* const r = line(t, n);
	if (r[COMMAND] & SENDS) {
		int64_t const step = serialStep(t, n), edge = (at / step + 1) * step;
		r[STATUS] &= (uint16_t) ~(EMPTY | READY);
		t->starts[n] = t->free[n] > at ? t->free[n] : edge;
		serialLooked(t, n);
	}
}

static void sendStarts(struct Tmp68301* t, unsigned n) {
	uint16_t* const r = line(t, n);
	unsigned const bits = 5 + (r[KIND] >> 2 & 3) + (r[KIND] & PARITY ? 1 : 0) + (r[KIND] & TWO_STOPS ? 3 : 2);  // (with the one before it)
	t->free[n] = t->starts[n] + serialStep(t, n) * 8 * bits;
	t->starts[n] = NEVER;
	r[STATUS] |= EMPTY | READY;
	serialLooked(t, n);
}

static uint16_t receive(struct Tmp68301* t, unsigned n) {
	uint16_t* const r = line(t, n);
	r[STATUS] = r[STATUS] & HAS_BYTE ? r[STATUS] & (uint16_t) ~HAS_BYTE : r[STATUS] | OVERRUN;
	serialLooked(t, n);
	return 0;
}

// --- Timers ---

static uint16_t* timer(struct Tmp68301* t, unsigned n) {
	return &t->regs[TIMERS + n * TIMER_STEP];
}

// The clock is halved up to eight times
static unsigned halvings(uint16_t control) {
	unsigned const n = control >> 10 & 15;
	return n < 8 ? n : 8;
}

static uint32_t endOf(const uint16_t* r) {
	unsigned const which = r[CONTROL] >> 4 & 3;
	return which == 1 ? r[FIRST_END] : which == 2 ? r[SECOND_END] : 0;
}

static void count(struct Tmp68301* t, unsigned n, int64_t at) {
	uint16_t* const r = timer(t, n);
	bool const counts = r[CONTROL] & COUNTS, runs = counts && !(r[CONTROL] & STOPPED);
	unsigned const halved = halvings(r[CONTROL]), which = r[CONTROL] >> 4 & 3;
	r[COUNT] = counts ? r[COUNT] : 0;
	if (runs) {
		uint32_t to = (uint32_t) (r[COUNT] + ((at >> halved) - (t->counted[n] >> halved)));
		uint32_t end = endOf(r) ? endOf(r) : 0x10000;
		if (which == 1 || which == 2) {
			if (r[COUNT] >= end) {  // (it was past its end already, and goes round once)
				end = to >= 0x10000 ? end : 0x10000;
				to -= to >= 0x10000 ? 0x10000 : 0;
			}
			if (to >= end) {
				if (r[CONTROL] & ASKS) {
					ask(t, TIMER_VECTORS + n);
				}
				to %= end;
			}
		}
		r[COUNT] = (uint16_t) to;
	}
	if (runs || !arcMameLike) {  // (MAME counts the time before a timer was started when it first comes to its end)
		t->counted[n] = at;
	}
}

static void plan(struct Tmp68301* t, unsigned n, int64_t at) {
	uint16_t* const r = timer(t, n);
	unsigned const control = r[CONTROL], which = control >> 4 & 3, halved = halvings(r[CONTROL]);
	r[COUNT] = control & COUNTS ? r[COUNT] : 0;
	t->due[n] = NEVER;
	if ((control & (ASKS | STOPPED | COUNTS)) == (ASKS | COUNTS) && (which == 1 || which == 2) && control & OVER_AND_OVER && !(control >> 14)) {
		int32_t const left = (int32_t) endOf(r) - r[COUNT];
		t->due[n] = ((at >> halved) + (left > 0 ? left : left + 0x10000)) << halved;
	}
}

// --- The 68000's side ---

void tmp68301To(struct Tmp68301* t, int64_t now) {
	int64_t const at = t->total + now;
	for (unsigned n = 0; n < TMP68301_LINES; n++) {
		while (t->starts[n] <= at) {
			sendStarts(t, n);
		}
		while (t->due[n] <= at) {
			int64_t const due = t->due[n];
			count(t, n, due);
			plan(t, n, due);
		}
	}
}

int64_t tmp68301Next(const struct Tmp68301* t) {
	int64_t next = NEVER;
	for (unsigned n = 0; n < TMP68301_LINES; n++) {
		next = t->starts[n] < next ? t->starts[n] : next;
		next = t->due[n] < next ? t->due[n] : next;
	}
	return next == NEVER ? NEVER : next - t->total;
}

static bool isPort(const struct Tmp68301* t) {  // sixteen lines that the program sets and reads by itself
	return !(t->regs[PORT_KIND] & 3);
}

uint16_t tmp68301Read(struct Tmp68301* t, const struct Tmp68301Port* port, uint32_t at, int64_t now) {
	unsigned const word = at >> 1 & 0x1FF;
	if (word == PORT_DATA && isPort(t) && t->regs[DIRECTION] != 0xFFFF) {
		return (uint16_t) ((t->regs[PORT_DATA] & t->regs[DIRECTION]) | ((port->in ? port->in() : 0xFFFF) & ~t->regs[DIRECTION]));
	} else if (word >= SERIAL && word < SERIAL + 3 * SERIAL_STEP && word % SERIAL_STEP == DATA) {
		return receive(t, (word - SERIAL) / SERIAL_STEP);
	} else if (word >= TIMERS && word < TIMERS + 3 * TIMER_STEP && word % TIMER_STEP == COUNT) {
		count(t, (word - TIMERS) / TIMER_STEP, t->total + now);
	} else if (arcMameLike && word == WIDER) {  // (two slips of MAME's)
		return t->regs[VECTORS];
	} else if (arcMameLike && word == TIMERS + 2 * TIMER_STEP + CONTROL) {
		return t->regs[TIMERS + TIMER_STEP + CONTROL];
	}
	return word < TMP68301_WORDS ? t->regs[word] : 0;
}

static uint16_t bitsOf(unsigned word) {
	for (unsigned i = 0; i < sizeof(registers) / sizeof(registers[0]); i++) {
		if (registers[i].at == word) {
			return registers[i].bits;
		}
	}
	return 0;
}

static void serialWrite(struct Tmp68301* t, unsigned n, unsigned which, int64_t at) {
	uint16_t* const r = line(t, n);
	if (which == DATA) {
		send(t, n, at);
	} else if (which == COMMAND && r[COMMAND] & SENDS && r[STATUS] & EMPTY) {
		r[STATUS] |= READY;
	}
	serialLooked(t, n);
}

void tmp68301Write(struct Tmp68301* t, const struct Tmp68301Port* port, uint32_t at, uint16_t data, uint16_t mask, int64_t now) {
	unsigned const word = at >> 1 & 0x1FF;
	uint16_t const bits = bitsOf(word), old = word < TMP68301_WORDS ? t->regs[word] : 0;
	uint16_t const set = (uint16_t) ((old & ~mask) | (data & mask));
	int64_t const total = t->total + now;
	bool const ofTimer = word >= TIMERS && word < TIMERS + 3 * TIMER_STEP;
	unsigned const n = ofTimer ? (word - TIMERS) / TIMER_STEP : 0;
	if (ofTimer) {
		count(t, n, total);
	}
	if (bits) {
		t->regs[word] = (uint16_t) ((set & bits) | (word == TIMERS + CONTROL ? 0x50 : 0));
	}
	if (word >= LEVELS && word < LEVELS + TMP68301_LINES && set & BY_LEVEL && t->pins >> (word - LEVELS) & 1) {
		t->regs[PENDING] |= (uint16_t) (1u << (word - LEVELS));
	} else if (word == PENDING) {
		pendingWrite(t, set);
	} else if (word == SERVING) {
		t->regs[SERVING] &= set;
	} else if ((word == DIRECTION || word == PORT_DATA) && set != old && t->regs[DIRECTION] && (word == DIRECTION || isPort(t)) && port->out) {
		port->out(t->regs[PORT_DATA] & t->regs[DIRECTION]);
	} else if (word >= SERIAL && word < SERIAL + 3 * SERIAL_STEP && mask & 0xFF) {
		bool const common = word == SERIAL_CONTROL || word == PRESCALER;
		for (unsigned i = 0; common && i < TMP68301_LINES; i++) {
			serialLooked(t, i);
		}
		if (!common) {
			serialWrite(t, (word - SERIAL) / SERIAL_STEP, word % SERIAL_STEP, total);
		}
	} else if (ofTimer) {
		if (word % TIMER_STEP == COUNT && n) {
			t->regs[word] = 0;
		}
		plan(t, n, total);
	}
}

// --- Its state ---

void tmp68301Reset(struct Tmp68301* t) {
	uint16_t const data = t->regs[PORT_DATA];
	int64_t const total = t->total;
	uint8_t const pins = t->pins;
	memset(t, 0, sizeof(*t));
	t->total = total, t->pins = arcMameLike ? 0 : pins;
	for (unsigned i = 0; i < sizeof(registers) / sizeof(registers[0]); i++) {
		t->regs[registers[i].at] = registers[i].start;
	}
	t->regs[PORT_DATA] = data;
	for (unsigned n = 0; n < TMP68301_LINES; n++) {
		t->due[n] = t->starts[n] = NEVER;
	}
}

void tmp68301Power(struct Tmp68301* t) {
	memset(t, 0, sizeof(*t));
	tmp68301Reset(t);
}

void tmp68301Frame(struct Tmp68301* t, int64_t cycles) {
	t->total += cycles;
}

void tmp68301Loaded(struct Tmp68301* t) {
	int64_t const most = (int64_t) 1 << 25;  // (longer than the longest timer runs)
	t->total = t->total < 0 || t->total > INT64_MAX / 4 ? 0 : t->total;
	for (unsigned n = 0; n < TMP68301_LINES; n++) {
		t->due[n] = t->due[n] == NEVER || (t->due[n] >= t->total - most && t->due[n] <= t->total + most) ? t->due[n] : t->total;
		t->starts[n] = t->starts[n] == NEVER || (t->starts[n] >= t->total - most && t->starts[n] <= t->total + most) ? t->starts[n] : t->total;
		t->counted[n] = t->counted[n] < 0 || t->counted[n] > t->total + most ? t->total : t->counted[n];
	}
	t->pins &= 7;
}
