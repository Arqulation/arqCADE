/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atlus/cave.cpp (BSD-3-Clause). */

#include "cavesound.h"
#include "../nmk112.h"
#include "../ym2203.h"

#include "msm6295.h"
#include "opm.h"

#include <string.h>

#define OPM_NAME(x) caveOpm##x
#include "opm.inc"

enum { BANK = 0x4000, OPM_CLOCKS = 64, PLAIN_RATE = 48000, BACK = 32 };
struct Samples {
	const uint8_t* rom;
	uint32_t size;
	unsigned n;
};
static uint8_t okiByte(const struct Samples* m, uint32_t at);
#define MSM6295_NAME(x) caveOki##x
#define MSM6295_BUS const struct Samples
#define MSM6295_ROM(m, s, a) okiByte((m), (a))
#include "msm6295.inc"

static struct {
	struct ArcZ80 z80;
	struct ArcClock clock, fmClock, okiClock[2];
	struct Ym2203 opn;
	struct Opm opm;
	struct Msm6295 oki[2];
	int64_t opmAt, okiAt[2];     // how far each has run, in its own clocks
	struct Nmk112 nmk;
	uint8_t half[2][2];          // for each MSM6295, which 128 KB of its ROM each half of what it reaches shows
	uint8_t ram[0x2000];
	uint8_t back[BACK];          // the bytes for the 68000 that it hasn't read yet
	uint8_t backRead, backWrite, backCount;
	uint8_t waits;               // the word for the Z80 hasn't been read since it came
	uint16_t word;
	uint8_t bank;
	uint8_t spare;
	uint32_t rest;               // the pairs of a frame where the output has a rate of its own
} side;

// What each kind of board has
static const struct Kind {
	uint32_t z80Hertz, fmHertz, okiHertz[2];
	double fmGain, psgGain, okiGain[2];
	uint8_t banks;               // of the Z80's ROM, less one
	bool opm;
	bool slow;                   // the MSM6295s' pin 7 is low
	bool nmk, table[2];          // an NMK112, and whose table goes with the parts
} kinds[] = {
	[CAVE_MSM6295] = { .okiGain = { 1.0, 1.0 } },
	[CAVE_NMK112] = { .okiHertz = { 1055000, 2110000 }, .okiGain = { 1.6, 1.0 }, .nmk = true, .table = { false, true } },
	[CAVE_HOTDOGST] = { 4000000, 4000000, { 2000000 }, 0.8, 0.2, { 1.0 }, .banks = 15 },
	[CAVE_MAZINGER] = { 4000000, 4000000, { 1056000 }, 0.6, 0.2, { 2.0 }, .banks = 7 },
	[CAVE_METMQSTR] = { 8000000, 4000000, { 2000000, 2000000 }, 0.6, 0, { 0.5, 0.5 }, .banks = 15, .opm = true },
	[CAVE_PWRINST2] = { 8000000, 4000000, { 3000000, 3000000 }, 0.8, 0.4, { 0.8, 1.0 }, .banks = 7, .slow = true, .nmk = true, .table = { true, true } },
	[CAVE_SAILORMN] = { 8000000, 4000000, { 2112000, 2112000 }, 0.3, 0, { 1.0, 1.0 }, .banks = 31, .opm = true },
};
static struct Kind of;
static enum CaveSound kind;
static struct Samples samples[2];
static const uint8_t* program;
static uint32_t programBanks;
static uint64_t base;
static struct ArcZ80Bus bus;
static struct ArcStream fm, psg, oki[2];

static uint8_t okiByte(const struct Samples* m, uint32_t at) {
	uint32_t from = at;
	if (of.nmk) {
		from = nmk112Place(&side.nmk, m->n, of.table[m->n], m->size, at);
	} else if (m->size > 0x40000) {
		from = side.half[m->n][at >> 17] % (m->size >> 17) << 17 | (at & 0x1FFFF);
	}
	return from < m->size ? m->rom[from] : 0;
}

// --- The chips, by the board's time ---

static void opmTo(int64_t clock) {
	static int16_t out[2 * 1024];
	while (side.opmAt < clock) {
		int64_t const some = clock - side.opmAt < OPM_CLOCKS * 1000 ? clock - side.opmAt : OPM_CLOCKS * 1000;
		unsigned const n = caveOpmRun(&side.opm, (uint32_t) some, out);
		for (unsigned i = 0; i < n; i++) {
			int32_t const both = out[2 * i] + out[2 * i + 1];  // (one speaker)
			arcStreamAdd(&fm, both, both);
		}
		side.opmAt += some;
	}
}

static void fmTo(uint64_t ticks) {
	int64_t const clock = arcCycles(&side.fmClock, ticks);
	if (of.opm) {
		opmTo(clock);
	} else {
		ym2203To(&side.opn, clock, &fm, &psg);
	}
}

static void okiTo(unsigned n, uint64_t ticks) {
	enum { MOST = 256 };
	int64_t const clock = arcCycles(&side.okiClock[n], ticks);
	int64_t const each = caveOkiDivider(&side.oki[n]);
	int32_t out[MOST];
	while (samples[n].rom && clock - side.okiAt[n] >= each) {
		int64_t const due = (clock - side.okiAt[n]) / each;
		unsigned const count = due < MOST ? (unsigned) due : MOST;
		if (!caveOkiRun(&samples[n], &side.oki[n], out, count)) {
			memset(out, 0, count * sizeof(out[0]));
		}
		for (unsigned i = 0; i < count; i++) {
			arcStreamAdd(&oki[n], out[i], out[i]);
		}
		side.okiAt[n] += count * each;
	}
}

// --- The Z80's bus ---

static uint64_t nowTicks(void) {
	return arcTicks(&side.clock, arcZ80Now());
}

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static void bankSet(void) {
	uint16_t const at = kind == CAVE_PWRINST2 ? 0x8000 : 0x4000;
	arcZ80Map(&bus, at, at + BANK - 1, program + side.bank % programBanks * BANK, NULL);
}

// What the FM chip's timers ask for, and when they next may
static void fmPins(void) {
	int64_t next;
	if (of.opm) {
		side.z80.irq = (uint8_t) caveOpmIrq(&side.opm, 0);  // (it has just been run)
		uint32_t const ahead = side.z80.irq ? UINT32_MAX : caveOpmNextIrq(&side.opm);
		next = ahead == UINT32_MAX ? INT64_MAX : side.opmAt + ahead;
	} else {
		side.z80.irq = ym2203Irq(&side.opn);
		next = ym2203Next(&side.opn);
	}
	if (next != INT64_MAX) {
		uint64_t const ticks = arcTicks(&side.fmClock, next);
		next = arcCycles(&side.clock, ticks);
		next += arcTicks(&side.clock, next) < ticks;
	}
	side.z80.event = next;
}

static void event(int64_t now) {
	fmTo(nowTicks());
	fmPins();
	side.z80.event = side.z80.event <= now ? now + 1 : side.z80.event;
}

static uint8_t fmRead(unsigned port) {
	uint64_t const now = nowTicks();
	int64_t const clock = arcCycles(&side.fmClock, now);
	if (of.opm) {
		return port ? caveOpmStatus(&side.opm, (uint32_t) (clock > side.opmAt ? clock - side.opmAt : 0)) : 0xFF;
	}
	fmTo(now);
	fmPins();
	return ym2203Read(&side.opn, port, clock);
}

static void fmWrite(unsigned port, uint8_t data) {
	uint64_t const now = nowTicks();
	fmTo(now);
	if (!of.opm) {
		ym2203Write(&side.opn, port, data, arcCycles(&side.fmClock, now));
	} else if (port) {
		caveOpmWrite(&side.opm, data);
	} else {
		caveOpmAddress(&side.opm, data);
	}
	fmPins();
}

static uint8_t okiRead(unsigned n) {
	okiTo(n, nowTicks());
	return caveOkiRead(&side.oki[n]);
}

static void okiWrite(unsigned n, uint8_t data) {
	okiTo(n, nowTicks());
	caveOkiWrite(&samples[n], &side.oki[n], data);
}

static void halves(unsigned n, unsigned mask, uint8_t data) {
	okiTo(n, nowTicks());
	side.half[n][0] = data & mask, side.half[n][1] = data >> 4 & mask;
}

static uint8_t wordRead(bool high) {
	side.waits = 0;
	return (uint8_t) (high ? side.word >> 8 : side.word);
}

static void answer(uint8_t data) {
	if (side.backCount < BACK) {
		side.back[side.backWrite] = data;
		side.backWrite = (side.backWrite + 1) % BACK, side.backCount++;
	}
}

static uint8_t in(uint16_t port) {
	unsigned const at = port & 0xFF;
	if (kind == CAVE_PWRINST2) {
		switch (at) {
		case 0x00: case 0x08: return okiRead(at >> 3);
		case 0x40: case 0x41: return fmRead(at & 1);
		case 0x60: case 0x70: return wordRead(at == 0x60);
		default: return 0;
		}
	}
	switch (at) {
	case 0x30: return wordRead(false);
	case 0x40: return kind == CAVE_MAZINGER ? 0 : wordRead(true);
	case 0x50: case 0x51: return kind == CAVE_MAZINGER ? 0 : fmRead(at & 1);
	case 0x52: case 0x53: return kind == CAVE_MAZINGER ? fmRead(at & 1) : 0;
	case 0x60: return kind == CAVE_HOTDOGST || kind == CAVE_SAILORMN ? okiRead(0) : 0;
	case 0x80: return kind == CAVE_SAILORMN ? okiRead(1) : 0;
	default: return 0;  // (20 has flags, of which MAME says that they are low when a half of the word can be read)
	}
}

static void out(uint16_t port, uint8_t data) {
	unsigned const at = port & 0xFF;
	if (at == (kind == CAVE_PWRINST2 ? 0x80 : 0x00)) {
		side.bank = data & of.banks;
		bankSet();
		return;
	}
	switch (kind << 8 | at) {
	case CAVE_MAZINGER << 8 | 0x10: case CAVE_SAILORMN << 8 | 0x10: case CAVE_PWRINST2 << 8 | 0x50:
		answer(data);
		break;
	case CAVE_HOTDOGST << 8 | 0x50: case CAVE_MAZINGER << 8 | 0x50: case CAVE_METMQSTR << 8 | 0x50: case CAVE_SAILORMN << 8 | 0x50: case CAVE_PWRINST2 << 8 | 0x40:
	case CAVE_HOTDOGST << 8 | 0x51: case CAVE_MAZINGER << 8 | 0x51: case CAVE_METMQSTR << 8 | 0x51: case CAVE_SAILORMN << 8 | 0x51: case CAVE_PWRINST2 << 8 | 0x41:
		fmWrite(at & 1, data);
		break;
	case CAVE_HOTDOGST << 8 | 0x60: case CAVE_MAZINGER << 8 | 0x70: case CAVE_METMQSTR << 8 | 0x60: case CAVE_SAILORMN << 8 | 0x60: case CAVE_PWRINST2 << 8 | 0x00:
		okiWrite(0, data);
		break;
	case CAVE_METMQSTR << 8 | 0x80: case CAVE_SAILORMN << 8 | 0x80: case CAVE_PWRINST2 << 8 | 0x08:
		okiWrite(1, data);
		break;
	case CAVE_HOTDOGST << 8 | 0x70: case CAVE_MAZINGER << 8 | 0x74:
		halves(0, 3, data);
		break;
	case CAVE_METMQSTR << 8 | 0x70: case CAVE_METMQSTR << 8 | 0x90:
		halves(at == 0x90, 7, data);
		break;
	case CAVE_SAILORMN << 8 | 0x70: case CAVE_SAILORMN << 8 | 0xC0:
		halves(at == 0xC0, 15, data);
		break;
	default:
		if (kind == CAVE_PWRINST2 && at >= 0x10 && at < 0x18) {
			caveSoundPart(nowTicks(), at & 7, data);
		}
		break;
	}
}

// --- The 68000's side ---

static void z80To(uint64_t ticks) {
	if (program) {
		arcZ80Run(&side.z80, &bus, arcCycles(&side.clock, ticks));
	}
}

void caveSoundCommand(uint64_t ticks, uint16_t data) {
	z80To(ticks);
	side.word = data;
	side.z80.nmi |= !side.waits;
	side.waits = 1;
}

uint8_t caveSoundAnswer(uint64_t ticks) {
	z80To(ticks);
	if (!side.backCount) {
		return 0xFF;
	}
	uint8_t const data = side.back[side.backRead];
	side.backRead = (side.backRead + 1) % BACK, side.backCount--;
	return data;
}

uint16_t caveSoundFlags(uint64_t ticks) {
	z80To(ticks);
	return side.backCount ? 0 : 2;
}

uint8_t caveSoundChipRead(uint64_t ticks, unsigned n) {
	okiTo(n, ticks);
	return caveOkiRead(&side.oki[n]);
}

void caveSoundChipWrite(uint64_t ticks, unsigned n, uint8_t data) {
	okiTo(n, ticks);
	caveOkiWrite(&samples[n], &side.oki[n], data);
}

void caveSoundPart(uint64_t ticks, unsigned at, uint8_t data) {
	okiTo(at >> 2 & 1, ticks);
	nmk112Write(&side.nmk, at, data);
}

// --- All of it ---

double caveSoundRate(void) {
	return program ? (double) of.fmHertz / OPM_CLOCKS : PLAIN_RATE;  // (a YM2203's PSG comes as often as a YM2151)
}

bool caveSoundLoad(enum CaveSound which, uint32_t okiHertz, uint64_t ticksSecond) {
	kind = which, of = kinds[which], base = ticksSecond;
	const struct ArcMemory* const sound = arcMemory("audiocpu");
	static const char* const tags[2] = { "oki1", "oki2" };
	bool const plain = kind == CAVE_MSM6295 || kind == CAVE_NMK112;
	program = NULL;
	if (kind == CAVE_MSM6295) {
		of.okiHertz[0] = of.okiHertz[1] = okiHertz;
	}
	for (unsigned n = 0; n < 2; n++) {
		const struct ArcMemory* const rom = arcMemory(tags[n]);
		samples[n] = (struct Samples) { rom ? rom->data : NULL, rom ? rom->size : 0, n };
		if (!rom && (n == 0 || kind != CAVE_MSM6295) && of.okiHertz[n]) {
			return false;
		}
	}
	memset(&bus, 0, sizeof(bus));
	if (!plain) {
		if (!sound || sound->size < 2 * BANK) {
			return false;
		}
		program = sound->data, programBanks = sound->size / BANK;
		bus.readOther = nothing, bus.writeOther = nowhere, bus.in = in, bus.out = out, bus.event = event;
		arcZ80Map(&bus, 0x0000, kind == CAVE_PWRINST2 ? 0x7FFF : 0x3FFF, program, NULL);
		if (kind == CAVE_MAZINGER) {
			arcZ80Map(&bus, 0xC000, 0xC7FF, side.ram, side.ram);
			arcZ80Map(&bus, 0xF800, 0xFFFF, side.ram + 0x800, side.ram + 0x800);
		} else {
			arcZ80Map(&bus, 0xE000, 0xFFFF, side.ram, side.ram);
			if (kind == CAVE_SAILORMN) {
				arcZ80Map(&bus, 0xC000, 0xDFFF, side.ram, side.ram);
			}
		}
	}
	arcStatePart(&side, sizeof(side), NULL);
	arcStreamPart(&fm);
	arcStreamPart(&psg);
	arcStreamPart(&oki[0]);
	arcStreamPart(&oki[1]);
	return true;
}

void caveSoundReset(void) {
	arcZ80Reset(&side.z80);
	ym2203Reset(&side.opn);
	caveOpmReset(&side.opm);
	caveOkiReset(&side.oki[0]);
	caveOkiReset(&side.oki[1]);
	memset(&side.nmk, 0, sizeof(side.nmk));
	side.backRead = side.backWrite = side.backCount = 0;
	if (program) {
		fmPins();
	}
}

void caveSoundPower(void) {
	double const rate = caveSoundRate();
	memset(&side, 0, sizeof(side));
	arcClockSet(&side.clock, of.z80Hertz, base);
	arcClockSet(&side.fmClock, of.fmHertz, base);
	arcZ80Power(&side.z80);
	ym2203Power(&side.opn);
	caveOpmPower(&side.opm);
	caveOpmReset(&side.opm);
	for (unsigned n = 0; n < 2; n++) {
		arcClockSet(&side.okiClock[n], of.okiHertz[n], base);
		caveOkiPower(&side.oki[n], !of.slow);
		arcStreamSet(&oki[n], (double) of.okiHertz[n] / caveOkiDivider(&side.oki[n]), rate, of.okiGain[n] * 16);
	}
	arcStreamSet(&fm, of.opm ? rate : (double) of.fmHertz / YM2203_FM, rate, of.fmGain);
	arcStreamSet(&psg, rate, rate, of.psgGain);
	if (program) {
		bankSet();
		fmPins();
	}
}

void caveSoundLoaded(void) {
	struct ArcClock* const clocks[4] = { &side.clock, &side.fmClock, &side.okiClock[0], &side.okiClock[1] };
	uint32_t const hertz[4] = { of.z80Hertz, of.fmHertz, of.okiHertz[0], of.okiHertz[1] };
	for (unsigned i = 0; i < 4; i++) {
		clocks[i]->hertz = hertz[i], clocks[i]->base = base, clocks[i]->rest %= base;
	}
	arcZ80Loaded(&side.z80);
	ym2203Loaded(&side.opn);
	caveOpmLoaded(&side.opm);
	arcStreamLoaded(&fm);
	arcStreamLoaded(&psg);
	for (unsigned n = 0; n < 2; n++) {
		caveOkiLoaded(&side.oki[n]);
		arcStreamLoaded(&oki[n]);
		side.okiAt[n] = side.okiAt[n] < -1000 || side.okiAt[n] > 200000 ? 0 : side.okiAt[n];
	}
	side.opmAt = side.opmAt < -1000 || side.opmAt > 200000 ? 0 : side.opmAt;
	side.backRead %= BACK, side.backWrite %= BACK, side.backCount = side.backCount > BACK ? 0 : side.backCount;
	side.waits &= 1, side.bank &= of.banks, side.rest %= (uint32_t) base;
	if (program) {
		bankSet();
	}
}

unsigned caveSoundFrame(uint64_t ticks, int32_t* sums) {
	unsigned n;
	z80To(ticks);
	okiTo(0, ticks);
	okiTo(1, ticks);
	if (program) {
		fmTo(ticks);
		n = (of.opm ? fm.count : psg.count) - 1;
	} else {
		uint64_t const due = ticks * PLAIN_RATE + side.rest;
		n = (unsigned) (due / base), side.rest = (uint32_t) (due % base);
	}
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	if (program) {
		arcStreamMix(&fm, sums, n);
		if (!of.opm) {
			arcStreamMix(&psg, sums, n);
		}
		arcZ80Frame(&side.z80, arcClockFrame(&side.clock, ticks));
		int64_t const passed = arcClockFrame(&side.fmClock, ticks);
		if (of.opm) {
			side.opmAt -= passed;
		} else {
			ym2203Frame(&side.opn, passed);
		}
	}
	for (unsigned i = 0; i < 2; i++) {
		if (samples[i].rom && of.okiHertz[i]) {
			arcStreamMix(&oki[i], sums, n);
			side.okiAt[i] -= arcClockFrame(&side.okiClock[i], ticks);
		}
	}
	return n;
}
