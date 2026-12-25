/* Copyright (c) Philip Bennett, Carlos A. Lozano, Rob Rosenbrock, Phil Stroffolino, Ernesto Corvi, David Haywood, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's technos/ddragon.cpp (BSD-3-Clause). */

#include "msmpair.h"

#include <string.h>

enum { FULL = 8 };  // (a chip's 12 bits to 16 are 16 times, and MAME has it at half of that)

static struct MsmPairWiring wires;
static struct ArcStream streams[2];

void msmPairLoad(const struct MsmPairWiring* wiring) {
	wires = *wiring;
	arcStreamPart(&streams[0]);
	arcStreamPart(&streams[1]);
}

void msmPairPower(struct MsmPair* p, uint64_t ticksSecond, bool idle) {
	memset(p, 0, sizeof(*p));
	for (unsigned n = 0; n < 2; n++) {
		msm5205Reset(&p->voice[n].msm);
		p->voice[n].at = wires.ticks, p->voice[n].idle = idle;
		arcStreamSet(&streams[n], (double) ticksSecond / (double) wires.ticks, arcOutput.soundRate, FULL * wires.gain);
	}
}

// (It counts on through its ROM while the program has it silent.)
static void next(struct MsmVoice* v, unsigned n) {
	unsigned half = 0;
	if (v->from >= v->to || v->from >= wires.size[n]) {
		v->idle = 1;
	} else if (v->lower) {
		half = v->data & 15, v->lower = 0;
	} else {
		v->data = wires.rom[n][v->from++], v->lower = 1;
		half = v->data >> 4;
	}
	int level = 0;
	if (v->idle) {
		msm5205Reset(&v->msm);
	} else {
		level = msm5205Next(&v->msm, half);
	}
	arcStreamAdd(&streams[n], level, level);
	v->at += wires.ticks;
}

void msmPairTo(struct MsmPair* p, uint64_t ticks) {
	for (unsigned n = 0; n < 2; n++) {
		while (p->voice[n].at <= (int64_t) ticks) {
			next(&p->voice[n], n);
		}
	}
}

void msmPairWrite(struct MsmPair* p, uint64_t ticks, unsigned place, uint8_t data) {
	enum { START, END, FROM, BLOCK = 512 };
	struct MsmVoice* const v = &p->voice[place & 1];
	msmPairTo(p, ticks);
	switch (place >> 1 & 3) {
	case START: v->idle = 0; break;
	case END: v->to = (uint16_t) ((data & 0x7F) * BLOCK); break;
	case FROM: v->from = (uint16_t) ((data & 0x7F) * BLOCK); break;
	default: v->idle = 1; break;
	}
}

uint8_t msmPairIdle(struct MsmPair* p, uint64_t ticks) {
	msmPairTo(p, ticks);
	return (uint8_t) (p->voice[0].idle | p->voice[1].idle << 1);
}

void msmPairFrame(struct MsmPair* p, uint64_t ticks, int32_t* sums, unsigned n) {
	msmPairTo(p, ticks);
	for (unsigned i = 0; i < 2; i++) {
		arcStreamMix(&streams[i], sums, n);
		p->voice[i].at -= (int64_t) ticks;
	}
}

void msmPairLoaded(struct MsmPair* p) {
	for (unsigned n = 0; n < 2; n++) {
		struct MsmVoice* const v = &p->voice[n];
		msm5205Loaded(&v->msm);
		v->at = v->at < 0 || v->at > wires.ticks ? 0 : v->at;
		v->idle &= 1, v->lower &= 1;
		arcStreamLoaded(&streams[n]);
	}
}
