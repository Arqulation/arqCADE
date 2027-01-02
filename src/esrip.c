/* Copyright (c) Philip Bennett
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cpu/esrip/esrip.cpp (BSD-3-Clause). */

#include "esrip.h"

#include <stddef.h>
#include <string.h>

enum { Z = 1, C = 2, N = 4, V = 8, LINK = 0x10, FLAG_1 = 0x20, FLAG_2 = 0x40, FLAG_3 = 0x80 };

// --- The AM29116 ---

static unsigned nz(unsigned result) {
	return (result & 0xFFFF ? 0 : Z) | (result & 0x8000 ? N : 0);
}

static uint16_t plain(unsigned* flags, unsigned result) {     // one that carries nothing
	*flags = (*flags & ~(Z | C | N | V)) | nz(result);
	return (uint16_t) result;
}

static uint16_t added(unsigned* flags, unsigned a, unsigned b, unsigned carry) {
	unsigned const sum = a + b + carry;                       // (its carry out leaves the carry in aside, as MAME's does)
	*flags = (*flags & ~(Z | C | N | V)) | nz(sum) | (a + b > 0xFFFF ? C : 0) | ((a ^ sum) & (b ^ sum) & 0x8000 ? V : 0);
	return (uint16_t) sum;
}

static uint16_t taken(unsigned* flags, unsigned a, unsigned b) {  // a - b
	unsigned const rest = a - b;
	*flags = (*flags & ~(Z | C | N | V)) | nz(rest) | (b <= a ? C : 0) | ((a ^ b) & (rest ^ b) & 0x8000 ? V : 0);
	return (uint16_t) rest;
}

static uint16_t ofOne(unsigned* flags, unsigned how, unsigned r) {
	switch (how & 3) {
	case 0: return plain(flags, r);
	case 1: return plain(flags, r ^ 0xFFFF);
	case 2: return added(flags, r, 1, 0);
	default: return taken(flags, 0, r);
	}
}

static uint16_t ofTwo(unsigned* flags, unsigned how, unsigned r, unsigned s) {
	switch (how) {
	case 0x0: return taken(flags, s, r);
	case 0x2: return taken(flags, r, s);
	case 0x4: return added(flags, r, s, 0);
	case 0x5: return added(flags, r, s, *flags >> 1 & 1);
	case 0x6: return plain(flags, r & s);
	case 0x7: return plain(flags, (r & s) ^ 0xFFFF);
	case 0x8: return plain(flags, r ^ s);
	case 0x9: return plain(flags, (r | s) ^ 0xFFFF);
	case 0xA: return plain(flags, r | s);
	case 0xB: {
		uint16_t const result = plain(flags, r ^ s ^ 0xFFFF);
		*flags &= ~(unsigned) N;
		return result;
	}
	default: return 0;
	}
}

static uint16_t shifted(unsigned* flags, unsigned how, unsigned u) {
	if (how > 2) {
		return 0;
	}
	unsigned const in = how == 1 || (how == 2 && *flags & LINK);
	uint16_t const result = plain(flags, u << 1 | in);
	*flags = u & 0x8000 ? *flags | LINK : *flags & ~(unsigned) LINK;
	return result;
}

static uint16_t turned(unsigned* flags, unsigned u, unsigned by) {
	return plain(flags, (u << by | u >> (16 - by)) & 0xFFFF);
}

static void toRest(struct Esrip* e, unsigned where, uint16_t result) {  // where an instruction without a register puts it
	e->acc = where == 1 ? result : e->acc;
	e->result = result;
}

static void bitsOfRest(struct Esrip* e, unsigned* flags, unsigned how, unsigned bit) {
	uint16_t result = 0;
	switch (how) {
	case 0x00: result = plain(flags, e->acc & bit); break;
	case 0x01: result = e->acc = plain(flags, e->acc & ~bit); break;
	case 0x02: result = e->acc = plain(flags, e->acc | bit); break;
	case 0x04: result = e->acc = added(flags, e->acc, bit, 0); break;
	case 0x05: result = e->acc = taken(flags, e->acc, bit); break;
	case 0x10: result = plain(flags, e->latch & bit); break;
	case 0x12: result = e->latch = plain(flags, e->latch | bit); break;
	case 0x14: result = added(flags, e->latch, bit, 0); break;
	case 0x16: result = plain(flags, bit); break;
	case 0x17: result = plain(flags, bit ^ 0xFFFF); break;
	default: break;
	}
	e->result = result;
}

static void statusTest(struct Esrip* e, unsigned which) {
	static uint8_t const flags[12] = { 0, 0, Z, V, 0, C, 0, N, LINK, FLAG_1, FLAG_2, FLAG_3 };
	e->test = !(which & 1) && which < 24 && e->status & flags[which >> 1];
}

static void statusSet(struct Esrip* e, unsigned* flags, unsigned which, bool on) {
	unsigned const bits = which == 3 ? V | N | C | Z : which == 5 ? LINK : which == 6 ? FLAG_1 : which == 9 ? FLAG_2 : which == 10 ? FLAG_3 : 0;
	*flags = on ? *flags | bits : *flags & ~bits;
	e->result = on ? 0xFFFF : 0;
}

// Instructions whose value is the next word's: gives whether this is the first of both, which only keeps it.
static bool waits(struct Esrip* e, unsigned code) {
	e->waits ^= 1;
	e->immediate = e->waits ? (uint16_t) code : e->immediate;
	return e->waits;
}

static void execute(struct Esrip* e, unsigned const value, bool const keeps) {  // keeps: the flags stay
	unsigned const code = e->waits ? e->immediate : value;
	unsigned const at = code & 31, how = code >> 5 & 15, n = code >> 9 & 15;
	unsigned flags = e->status;
	uint16_t* const reg = &e->ram[at];
	switch (code >> 13 & 3) {
	case 0: {
		if (how > 11) {                                       // a register turned
			uint16_t const result = how == 14 ? 0 : turned(&flags, *reg, n);
			if (how == 12) {
				e->acc = result;
			} else if (how == 15) {
				*reg = result;
			}
			e->result = result;
			break;
		}
		if ((n & 3) == 2 && n != 6 && waits(e, code)) {
			return;
		}
		unsigned r = *reg, s = e->acc;
		switch (n & 3) {
		case 2: s = value; break;
		case 3: r = e->latch, s = *reg; break;
		default: break;
		}
		uint16_t const result = ofTwo(&flags, how, r, s);
		if (n < 4) {
			e->acc = result;
		} else if (n > 11) {
			*reg = result;
		}
		e->result = result;
		break;
	}
	case 1:
		if (how < 2) {
			*reg = e->result = turned(&flags, how ? e->latch : e->acc, n);
		}
		break;                                                // (the rest is turning with a comparison or a mask: no program has it)
	case 2:
		if (how > 11) {
			unsigned const bit = 1u << n;
			uint16_t const result = how == 12 ? plain(&flags, bit) : how == 13 ? plain(&flags, bit ^ 0xFFFF) : how == 14 ? added(&flags, *reg, bit, 0)
				: taken(&flags, *reg, bit);
			*reg = e->result = result;
		} else if ((code >> 5 & 0xFF) == 0x63 || (code >> 5 & 0xFF) == 0x69 || (code >> 5 & 0xFF) == 0x7A || (n > 7 && n < 12)) {
			break;                                            // (checksums and priorities: the same)
		} else if (n > 11) {
			if (how == 7 && waits(e, code)) {
				return;
			}
			unsigned const r = how == 4 ? e->acc : how == 6 ? e->latch : how == 7 ? value : how == 8 ? 0 : *reg;
			uint16_t const result = ofOne(&flags, n, r);
			if (how == 0) {
				e->acc = result;
			} else if (how != 2 && how != 3) {
				*reg = result;
			}
			e->result = result;
		} else if (n < 6) {
			if ((n == 2 || n == 5) && waits(e, code)) {
				return;
			}
			*reg = e->result = ofTwo(&flags, how, n == 2 ? e->acc : e->latch, n == 1 ? e->acc : value);
		} else {
			*reg = e->result = shifted(&flags, how, n == 6 ? *reg : e->latch);
		}
		break;
	default:
		if (code == 0x7140) {
			e->result = 0xFF;
		} else if ((code & 0xFFE0) == 0x7340) {
			statusTest(e, at);
		} else if ((code & 0xFFE0) == 0x7740 || (code & 0xFFE0) == 0x7540) {
			statusSet(e, &flags, at, (code & 0xFFE0) == 0x7740);
		} else if (how == 12 && at >= 24) {
			toRest(e, at & 1, turned(&flags, at & 4 ? e->acc : e->latch, n));
		} else if (how == 12) {
			bitsOfRest(e, &flags, at, 1u << n);
		} else if (how > 12) {
			uint16_t const result = plain(&flags, how == 13 ? *reg | 1u << n : how == 14 ? *reg & ~(1u << n) : *reg & 1u << n);
			*reg = how == 15 ? *reg : result;
			e->result = result;
		} else if (n > 11) {
			if (how == 7 && waits(e, code)) {
				return;
			}
			toRest(e, at, ofOne(&flags, n, how == 4 ? e->acc : how == 6 ? e->latch : how == 7 ? value : 0));
		} else if ((n & 6) == 6) {
			toRest(e, at, shifted(&flags, how, n == 6 ? e->acc : e->latch));
		} else if (!(n & 8)) {
			if (n == 5 && waits(e, code)) {
				return;
			}
			toRest(e, at, n == 1 || n == 5 ? ofTwo(&flags, how, e->latch, n == 1 ? e->acc : value) : ofTwo(&flags, how, 0, 0));
		}
		break;
	}
	if (!keeps) {
		e->status = e->tests = (uint8_t) flags;
	}
}

// --- What is around it ---

static bool lineStays(const struct Esrip* e, const struct EsripBus* b) {
	return b->scales[(e->yScale & 0x3F) << 3 | (e->line >> 3 & 7)] >> (e->line & 7) & 1;
}

static bool jumps(const struct Esrip* e, const struct EsripBus* b, unsigned how) {
	bool is = false;
	switch (how & 7) {
	case 0: is = e->test; break;
	case 4: is = e->tests & 1; break;
	case 2: is = e->tests & 2; break;
	case 6: is = e->tests & 4; break;
	case 1: is = e->tests & 8; break;
	case 5: is = !lineStays(e, b); break;
	case 3: is = how & 0x10 ? !e->draws : !b->dark(e->clock); break;
	case 7: is = how & 0x10; break;
	}
	return how & 0x10 ? is : !is;
}

static uint16_t fromList(const struct Esrip* e, const struct EsripBus* b) {
	const uint8_t* const at = b->list + 2 * (e->list & 0x7FF);
	return (uint16_t) (at[0] << 8 | at[1]);
}

static uint64_t wordAt(const struct EsripBus* b, unsigned at) {
	const uint8_t* const from = b->program + 8 * at;
	return (uint64_t) from[0] << 56 | (uint64_t) from[1] << 48 | (uint64_t) from[2] << 40 | (uint64_t) from[3] << 32 | (uint64_t) from[4] << 24
		| (uint64_t) from[5] << 16 | (uint64_t) from[6] << 8 | from[7];
}

// At the top of a loop: once it is there as it was the last time, every turn is the same until something changes outside, and is skipped. Gives whether
// less than a turn is left, which may wait.
enum { SMALL = offsetof(struct Esrip, memory) - offsetof(struct Esrip, word) };

static bool turnsSkip(struct Esrip* e, struct EsripWait* w, int64_t turn, int64_t until) {
	int64_t const end = until < w->edge ? until : w->edge;
	if (end > e->clock) {
		e->clock += (end - e->clock) / turn * turn;
	}
	w->clock = e->clock;
	return until <= w->edge && until - e->clock < turn;
}

static void topReached(struct Esrip* e, const struct EsripBus* b) {
	struct EsripWait* const w = b->wait;
	memcpy(&w->was.word, &e->word, SMALL);
	w->top = e->pc, w->clock = e->clock, w->edge = b->steady(e->clock), w->isKnown = true, w->changes = false;
}

static void run(struct Esrip* e, const struct EsripBus* b, int64_t until, bool mayWait) {
	struct EsripWait* const w = b->wait;
	while (e->clock < until) {
		uint64_t const word = e->word;
		unsigned const code = (unsigned) (word >> 48), to = (unsigned) (word >> 40) & 0xFF, moves = (unsigned) (word >> 32) & 0xFF, from = (unsigned) (word >> 16) & 0xFF;
		uint16_t across = 0, down;                            // the buses X and Y
		e->draws -= e->draws != 0;
		if (to & 2) {                                         // the AM29116 listens
			down = 0;
			if (!(from & 1)) {
				down = (uint16_t) (b->status(e->clock) | (e->draws ? 0 : 8));
			} else if (!(moves & 0x10) && !(from & 8) && moves & 0x40) {
				down = fromList(e, b);
			} else if (!(from & 0x40) && !(moves & 0x20)) {
				down = e->memory[e->place];
			}
			e->latch = to & 1 ? down : e->latch;
			execute(e, code, to & 4);
		} else {
			execute(e, code, to & 4);
			down = e->result;
			e->latch = to & 1 ? down : e->latch;
		}
		if (!(moves & 0x10)) {
			across = fromList(e, b);
		} else if (!(from & 8) && !(moves & 0x40)) {
			across = !(to & 2) ? down : !(from & 0x40) && !(moves & 0x20) ? e->memory[e->place] : 0;
		}
		uint16_t const own = !(from & 0x40) ? e->memory[e->place] : moves & 0x20 ? 0 : to & 2 ? across : down;
		if (!(from & 8) && !(moves & 0x48)) {
			uint8_t* const at = b->list + 2 * (e->list & 0x7FF);
			w->changes |= at[0] != across >> 8 || at[1] != (across & 0xFF);
			at[0] = (uint8_t) (across >> 8), at[1] = (uint8_t) across;
		}
		if (!(from & 0x80) && !(moves & 0x20)) {
			w->changes |= e->memory[e->place] != own;
			e->memory[e->place] = own;
		}

		uint8_t const next = (to & 0xC0) != 0xC0 && jumps(e, b, to >> 3) ? (uint8_t) (word >> 8) : (uint8_t) (e->pc + 1);
		e->word = wordAt(b, e->pc | (e->out & 1u) << 8);
		uint64_t const rises = ~word & e->word;
		if (rises & UINT64_C(0x04FF000000)) {
			unsigned const latches = (unsigned) (rises >> 24) & 0xFF;
			e->color = latches & 1 ? (uint8_t) (across >> 12) : e->color;
			e->right = latches & 2 ? across & 0xFFF : e->right;
			e->left = latches & 4 ? across & 0xFFF : e->left;
			w->changes |= (latches & 0x88) != 0;              // (what it says of itself is seen at any time)
			if (latches & 8) {
				e->attribute = across;
				e->draws = (uint16_t) b->draw(e);
			}
			e->xScale = latches & 0x10 ? (uint8_t) (across >> 8) : e->xScale;
			if (rises & UINT64_C(0x0400000000)) {
				e->yScale = (uint8_t) across, e->bank = down >> 14;
			}
			e->image = latches & 0x20 ? down : e->image;
			if (latches & 0x40) {
				e->line = (uint8_t) (own >> 10), e->figure = own & 0x3FF;
			}
			e->out = latches & 0x80 ? (uint8_t) down : e->out;
		}
		e->list = !(from & 2) ? down & 0xFFF : (uint16_t) ((e->list + (from >> 2 & 1)) & 0xFFF);
		e->place = !(from & 0x10) ? down & 0x1FFF : (uint16_t) ((e->place + (from >> 5 & 1)) & 0x1FFF);
		bool const goesBack = next <= e->pc;
		e->pc = next;
		e->clock++;
		if (goesBack) {
			if (w->isKnown && !w->changes && w->top == next && w->clock < e->clock && !memcmp(&w->was.word, &e->word, SMALL)) {
				w->turn = e->clock - w->clock;
				if (turnsSkip(e, w, w->turn, until) && mayWait) {
					w->owed = until;
					return;
				}
				if (w->edge <= e->clock) {
					w->isKnown = false;
				}
			} else {
				topReached(e, b);
				w->turn = 0;
			}
		}
	}
}

void esripRun(struct Esrip* e, const struct EsripBus* b, int64_t until) {
	struct EsripWait* const w = b->wait;
	if (e->held) {
		e->clock = until > e->clock ? until : e->clock;
		return;
	}
	if (w->owed && until <= w->owed) {
		return;
	}
	if (w->owed) {                                            // (it is at the loop's top)
		if (turnsSkip(e, w, w->turn, until)) {
			w->owed = until;
			return;
		}
	}
	w->owed = 0;
	run(e, b, until, true);
}

void esripSettle(struct Esrip* e, const struct EsripBus* b) {
	if (b->wait->owed && !e->held) {
		run(e, b, b->wait->owed, false);
	}
	b->wait->owed = 0, b->wait->isKnown = false;
}

void esripReset(struct Esrip* e) {
	e->pc = 0, e->word = UINT64_C(0xFFFFFFFFFFFFFF00), e->out = 0, e->waits = 0;
}

void esripPower(struct Esrip* e) {
	memset(e, 0, sizeof(*e));
	esripReset(e);
}

void esripLoaded(struct Esrip* e) {
	e->list &= 0xFFF, e->place &= 0x1FFF, e->figure &= 0x3FF, e->bank &= 3, e->color &= 15, e->waits &= 1, e->test = e->test != 0;
}
