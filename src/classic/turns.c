/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After the order in which MAME's emu/schedule.cpp (BSD-3-Clause) runs processors. */

#include "turns.h"
#include "../board.h"

#include <string.h>

void turnsRun(const struct Turns* t, int64_t from, int64_t until) {
	int64_t base = from;
	while (base < until) {
		int64_t const next = t->next();
		if (next <= base) {
			t->happen(base);
			continue;
		}
		int64_t turn = base + (t->fineUntil && base < *t->fineUntil ? t->fine : t->longest);
		turn = next < turn ? next : turn;
		turn = until < turn ? until : turn;
		for (unsigned i = 0; i < 2 * t->count; i++) {
			const struct TurnsCpu* const c = &t->cpus[i % t->count];
			int64_t const left = turn - *c->clock * c->cycle + c->early;
			if ((c->held && *c->held) == (i >= t->count) && left >= c->cycle) {
				c->run(*c->clock + left / c->cycle);
				int64_t const now = *c->clock * c->cycle - c->early;
				turn = now >= turn ? turn : now > base ? now : base;
			}
		}
		base = turn;
	}
	if (t->next() <= base) {
		t->happen(base);
	}
}

int64_t turnsMixed(int64_t second, uint64_t* part) {
	if (!arcMameLike) {
		return second / 50;
	}
	float const rate = (float) arcOutput.frameRate;
	uint64_t const sum = (*part & UINT32_MAX) + (uint64_t) ((double) second / (rate * rate) * 4294967296.0);
	*part = sum & UINT32_MAX;
	return (int64_t) (sum >> 32);
}

void laterAdd(struct Later* l, int64_t at, unsigned what, uint8_t data) {
	unsigned i = l->count < LATER_MOST ? l->count++ : LATER_MOST - 1;
	for (; i && l->list[i - 1].at > at; i--) {
		l->list[i] = l->list[i - 1];
	}
	l->list[i] = (struct LaterOne) { at, (uint16_t) what, data, { 0 } };
}

int64_t laterNext(const struct Later* l) {
	return l->count ? l->list[0].at : INT64_MAX;
}

bool laterTake(struct Later* l, int64_t now, struct LaterOne* one) {
	if (!l->count || l->list[0].at > now) {
		return false;
	}
	*one = l->list[0];
	l->count--;
	memmove(l->list, l->list + 1, l->count * sizeof(l->list[0]));
	memset(&l->list[l->count], 0, sizeof(l->list[0]));
	return true;
}

void laterFrame(struct Later* l, int64_t units) {
	for (unsigned i = 0; i < l->count; i++) {
		l->list[i].at -= units;
	}
}

void laterLoaded(struct Later* l) {
	l->count = l->count > LATER_MOST ? 0 : l->count;
	for (unsigned i = 0; i < LATER_MOST; i++) {
		memset(l->list[i].spare, 0, sizeof(l->list[i].spare));
		if (i >= l->count) {
			memset(&l->list[i], 0, sizeof(l->list[i]));
		}
	}
}
