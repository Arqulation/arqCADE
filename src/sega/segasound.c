/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segaorun.cpp, segaxbd.cpp and segaybd.cpp (BSD-3-Clause). */

#include "segasound.h"
#include "segapcm.h"

#include "opm.h"

#include <string.h>

#define OPM_NAME(x) segaSoundOpm##x
#include "opm.inc"

static struct SegaSound {
	struct ArcZ80 z80;
	struct ArcClock clock;
	struct Opm opm;
	struct SegaPcm pcm;
	int64_t opmAt, pcmAt;  // how far each has run, in clocks from the frame's start
	uint8_t ram[0x800];
	uint8_t latch;
	uint8_t waiting;       // the byte hasn't been read: the NMI line is held
	uint8_t spare[6];
} sides[SEGA_SOUNDS];
static struct ArcStream streams[SEGA_SOUNDS][2];
static struct ArcZ80Bus buses[SEGA_SOUNDS];
static struct {
	struct SegaSoundRom rom;
	struct SegaPcmRom pcm;
	uint64_t base;
} parts[SEGA_SOUNDS];
static unsigned n;  // the one that runs

static void opmTo(int64_t clock) {
	static int16_t out[2 * 1024];
	struct SegaSound* const s = &sides[n];
	while (s->opmAt < clock) {
		int64_t const some = clock - s->opmAt < 64 * 1000 ? clock - s->opmAt : 64 * 1000;
		unsigned const count = segaSoundOpmRun(&s->opm, (uint32_t) some, out);
		for (unsigned i = 0; i < count; i++) {
			arcStreamAdd(&streams[n][0], out[2 * i + parts[n].rom.crossed], out[2 * i + !parts[n].rom.crossed]);
		}
		s->opmAt += some;
	}
}

static void pcmTo(int64_t clock) {
	struct SegaSound* const s = &sides[n];
	unsigned const divider = segaPcmDivider(&parts[n].pcm);
	while (s->pcmAt + divider <= clock) {
		int32_t out[2];
		segaPcmClock(&s->pcm, &parts[n].pcm, out);
		arcStreamAdd(&streams[n][1], out[0], out[1]);
		s->pcmAt += divider;
	}
}

static uint8_t readOther(uint16_t address) {
	if (address >= 0xF000 && address < 0xF800) {
		pcmTo(arcZ80Now());
		return sides[n].pcm.ram[address & 0xFF];
	}
	return 0xFF;
}

static void writeOther(uint16_t address, uint8_t data) {
	if (address >= 0xF000 && address < 0xF800) {
		pcmTo(arcZ80Now());
		sides[n].pcm.ram[address & 0xFF] = data;
	}
}

static uint8_t in(uint16_t port) {
	struct SegaSound* const s = &sides[n];
	switch (port & 0xC0) {
	case 0x00: {
		int64_t const now = arcZ80Now();
		return parts[n].rom.fm && (port & 1) ? segaSoundOpmStatus(&s->opm, (uint32_t) (now > s->opmAt ? now - s->opmAt : 0)) : 0xFF;
	}
	case 0x40:
		s->waiting = 0;
		return s->latch;
	default:
		return 0xFF;
	}
}

static void out(uint16_t port, uint8_t data) {
	if ((port & 0xC0) || !parts[n].rom.fm) {
		return;
	}
	if (port & 1) {
		opmTo(arcZ80Now());
		segaSoundOpmWrite(&sides[n].opm, data);
	} else {
		segaSoundOpmAddress(&sides[n].opm, data);
	}
}

void segaSoundLoad(unsigned which, const struct SegaSoundRom* rom, uint64_t ticksSecond) {
	struct ArcZ80Bus* const b = &buses[which];
	parts[which].rom = *rom, parts[which].base = ticksSecond;
	parts[which].pcm = (struct SegaPcmRom) { .data = rom->samples, .mask = rom->samplesMask, .voices = 16, .bankShift = rom->bankShift, .bankMask = rom->bankMask };
	memset(b, 0, sizeof(*b));
	b->readOther = readOther, b->writeOther = writeOther, b->in = in, b->out = out;
	arcZ80Map(b, 0, 0xEFFF, rom->program, NULL);
	arcZ80Map(b, 0xF800, 0xFFFF, sides[which].ram, sides[which].ram);
	arcStatePart(&sides[which], sizeof(sides[which]), NULL);
	arcStreamPart(&streams[which][0]);
	arcStreamPart(&streams[which][1]);
}

void segaSoundPower(unsigned which) {
	struct SegaSound* const s = &sides[which];
	memset(s, 0, sizeof(*s));
	arcClockSet(&s->clock, parts[which].rom.hertz8, 8 * parts[which].base);
	segaPcmPower(&s->pcm);
	segaSoundOpmPower(&s->opm);
	segaSoundOpmReset(&s->opm);
	double const rate = segaSoundRate(&parts[which].rom);
	arcStreamSet(&streams[which][0], rate, rate, parts[which].rom.fmGain);
	arcStreamSet(&streams[which][1], rate * 64 / segaPcmDivider(&parts[which].pcm), rate, parts[which].rom.samplesGain);
	arcZ80Power(&s->z80);
	s->z80.vector = 0xFF;
	s->z80.event = INT64_MAX;
}

void segaSoundLate(unsigned which, uint64_t ticks) {
	sides[which].z80.clock = arcCycles(&sides[which].clock, ticks);
}

void segaSoundLoaded(unsigned which) {
	struct SegaSound* const s = &sides[which];
	arcZ80Loaded(&s->z80);
	segaSoundOpmLoaded(&s->opm);
	arcStreamLoaded(&streams[which][0]);
	arcStreamLoaded(&streams[which][1]);
	s->clock.hertz = parts[which].rom.hertz8, s->clock.base = 8 * parts[which].base, s->clock.rest %= s->clock.base;
	s->opmAt = s->opmAt < -100000 || s->opmAt > 100000 ? 0 : s->opmAt;
	s->pcmAt = s->pcmAt < -100000 || s->pcmAt > 100000 ? 0 : s->pcmAt;
}

void segaSoundTo(unsigned which, uint64_t ticks) {
	n = which;
	arcZ80Run(&sides[n].z80, &buses[n], arcCycles(&sides[n].clock, ticks));
}

void segaSoundByte(unsigned which, uint8_t data) {
	struct SegaSound* const s = &sides[which];
	s->latch = data;
	s->z80.nmi |= !s->waiting;
	s->waiting = 1;
}

void segaSoundHold(unsigned which, bool held) {
	struct ArcZ80* const z = &sides[which].z80;
	if (held != z->held) {
		if (!held) {
			arcZ80Reset(z);
		}
		z->held = held;
	}
}

unsigned segaSoundFrame(unsigned which, uint64_t ticks, int32_t* sums, unsigned count) {
	struct SegaSound* const s = &sides[which];
	segaSoundTo(which, ticks);
	int64_t const cycles = arcCycles(&s->clock, ticks);
	if (parts[which].rom.fm) {
		opmTo(cycles);
		count = streams[which][0].count - 1;
		arcStreamMix(&streams[which][0], sums, count);
	}
	pcmTo(cycles);
	arcStreamMix(&streams[which][1], sums, count);
	int64_t const passed = arcClockFrame(&s->clock, ticks);
	arcZ80Frame(&s->z80, passed);
	s->opmAt -= parts[which].rom.fm ? passed : 0, s->pcmAt -= passed;
	return count;
}
