/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seta/seta.cpp (BSD-3-Clause). */

#include "setasound.h"
#include "../board.h"
#include "../oki6295.h"
#include "../x1010.h"
#include "../ym2151.h"
#include "../ym3812.h"

#include "opn.h"

#include <string.h>

#define OPN_NAME(x) setaOpn##x
#define OPN_YM3438 1
#include "opn.inc"

enum {
	MIX_RATE = 48000, Z80_HERTZ = 4000000, OPN_HERTZ = 8000000, OPN_STEP = 144, OPL_HERTZ = 4000000,
	OPN_BUSY = 96,  // in the Z80's clocks
	Z80_RAM = 0x1000,
};
enum Kind { ALONE, WITH_OKI, WITH_OPN, WITH_OPM };  // the board's Z80: none, wiggie's, utoukond's, thunderlbl's and blockcarb's

static struct {
	struct ArcZ80 z80;
	struct ArcClock z80Clock, x1Clock, okiClock, fmClock, mixClock;
	struct X1010 x1;
	struct Oki6295 oki;
	struct Ym3812 opl;
	struct Ym2151 opm;
	int64_t opnAt;       // the samples that the YM3438 has made
	int64_t busy;        // until when it is, in the Z80's clocks
	uint8_t ram[Z80_RAM];
	uint8_t latch, waits;  // the last byte for the Z80, which hasn't taken it
	uint8_t asked;       // the YM3438's line
	uint8_t bank;        // of samples
	uint8_t voicesBank;
	uint8_t spare[3];
} side;
static struct Opn opn;
static struct {
	const struct SetaMachine* is;
	uint64_t base;
	enum Kind kind;
	bool oki, opl;
	bool ports;          // the YM2151 is among the Z80's ports, and the latch interrupts it; or else in its memory, and it does itself
	uint32_t okiHertz, okiParts;  // its clock is one through the other
	const uint8_t* program;
	struct X1010Rom samples;
	struct Oki6295Rom voices;
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream x1Stream, okiStream, opnStream, oplStream, opmStream;

// --- The chips ---

static void x1To(uint64_t ticks) {
	if (!(hw.is->has & SETA_NO_SOUND)) {
		x1010To(&side.x1, &hw.samples, arcCycles(&side.x1Clock, ticks), &x1Stream);
	}
}

static void okiTo(uint64_t ticks) {
	if (hw.oki) {
		oki6295To(&side.oki, &hw.voices, arcCycles(&side.okiClock, ticks), &okiStream);
	}
}

static void opnTo(uint64_t ticks) {
	int64_t const samples = hw.kind == WITH_OPN ? arcCycles(&side.fmClock, ticks) : 0;
	for (; side.opnAt < samples; side.opnAt++) {
		int16_t out[2];
		setaOpnClock(&opn, out);
		arcStreamAdd(&opnStream, out[0], out[1]);
	}
}

static uint64_t z80Now(void) {
	return arcTicks(&side.z80Clock, arcZ80Now());
}

// The YM3438's line, which is the Z80's NMI, and when it may change next
static void opnLooked(void) {
	uint8_t const asked = (setaOpnReadStatus(&opn) & 3) != 0;
	int64_t samples = INT64_MAX;
	side.z80.nmi |= asked && !side.asked;
	side.asked = asked;
	if (opn.timerA.enable && opn.timerA.irq && !opn.timerA.line) {
		samples = opn.timerA.enable == opn.timerA.enableLatch ? 0x400 - (opn.timerA.counter & 0x3FF) : 1;
	}
	if (opn.timerB.enable && opn.timerB.irq && !opn.timerB.line) {
		int64_t const b = opn.timerB.enable == opn.timerB.enableLatch ? (0x100 - opn.timerB.counter) * 16 - (opn.timerB.divider & 15) : 1;
		samples = b < samples ? b : samples;
	}
	if (samples == INT64_MAX) {
		side.z80.event = INT64_MAX;
		return;
	}
	uint64_t const ticks = arcTicks(&side.fmClock, side.opnAt + samples);
	side.z80.event = arcCycles(&side.z80Clock, ticks);
	side.z80.event += arcTicks(&side.z80Clock, side.z80.event) < ticks;
}

static void opmLooked(void) {
	if (!hw.ports) {
		side.z80.irq = ym2151Irq(&side.opm, side.opm.at);
		int64_t const next = ym2151Next(&side.opm);
		side.z80.event = next == INT64_MAX ? INT64_MAX : next > side.opm.at ? next : side.opm.at + 1;
	}
}

static void opmTo(int64_t clock) {
	ym2151ToOne(&side.opm, clock, &opmStream);
}

static uint8_t opmRead(unsigned port) {
	return ym2151Read(&side.opm, port, arcZ80Now());
}

static void opmWrite(unsigned port, uint8_t data) {
	opmTo(arcZ80Now());
	ym2151Write(&side.opm, port, data);
	opmLooked();
}

static uint8_t latchTaken(void) {
	side.waits = side.z80.irq = 0;
	return side.latch;
}

static void event(int64_t at) {
	if (hw.kind == WITH_OPM) {
		opmTo(at);
		opmLooked();
		return;
	}
	opnTo(z80Now());
	opnLooked();
	side.z80.event = side.z80.event <= at ? at + 1 : side.z80.event;
}

// --- The Z80's bus ---

static uint8_t readOther(uint16_t address) {
	if (hw.kind == WITH_OPM) {
		return hw.ports ? 0xFF : address == 0xF000 || address == 0xF001 ? opmRead(address & 1) : address == 0xF008 ? side.latch : 0xFF;
	}
	if (hw.kind == WITH_OPN) {
		if (address < 0xF000) {
			return 0;
		}
		x1To(z80Now());
		return x1010Read(&side.x1, address & 0xFFF);
	}
	switch (address) {
	case 0x9800: return setaOkiRead(z80Now());
	case 0xA000:
		return latchTaken();
	default: return 0;
	}
}

static void writeOther(uint16_t address, uint8_t data) {
	if (hw.kind == WITH_OPM) {
		if (!hw.ports && (address == 0xF000 || address == 0xF001)) {
			opmWrite(address & 1, data);
		}
		return;
	}
	if (hw.kind == WITH_OPN && address >= 0xF000) {
		x1To(z80Now());
		x1010Write(&side.x1, address & 0xFFF, data);
	} else if (hw.kind == WITH_OKI && address == 0x9800) {
		setaOkiWrite(data, z80Now());
	}
}

static uint8_t in(uint16_t port) {
	if (hw.kind == WITH_OPM) {
		return (port & 0xFF) < 0x40 ? opmRead(port & 1) : (port & 0xFF) >= 0xC0 ? latchTaken() : 0xFF;
	}
	switch (port & 0xFF) {
	case 0: case 1: case 2: case 3:
		opnTo(z80Now());
		opnLooked();
		return (uint8_t) ((setaOpnReadStatus(&opn) & 3) | (arcZ80Now() < side.busy ? 0x80 : 0));
	case 0xC0: return side.latch;
	default: return 0;
	}
}

static void out(uint16_t port, uint8_t data) {
	if (hw.kind == WITH_OPM) {
		if ((port & 0xFF) < 0x40) {
			opmWrite(port & 1, data);
		}
		return;
	}
	switch (port & 0xFF) {
	case 0: case 1: case 2: case 3:
		opnTo(z80Now());
		setaOpnWrite(&opn, port & 3, data);
		side.busy = port & 1 ? arcZ80Now() + OPN_BUSY : side.busy;
		opnLooked();
		break;
	case 0x80:
		if (!(data & 0x40)) {
			side.waits = side.z80.irq = 0;
		}
		break;
	default: break;
	}
}

void setaSoundRun(uint64_t ticks) {
	if (hw.kind != ALONE) {
		arcZ80Run(&side.z80, &bus, arcCycles(&side.z80Clock, ticks));
	}
}

void setaLatchWrite(uint8_t data, uint64_t ticks) {
	(void) ticks;
	side.latch = data;
	side.waits = 1;
	side.z80.irq = hw.kind == WITH_OPM && !hw.ports ? side.z80.irq : hw.kind != ALONE;
}

// --- What the 68000 reaches ---

uint16_t setaSoundRead(unsigned word, uint64_t ticks) {
	x1To(ticks);
	return x1010ReadWord(&side.x1, word);
}

void setaSoundWrite(unsigned word, uint16_t data, uint16_t mask, uint64_t ticks) {
	x1To(ticks);
	x1010WriteWord(&side.x1, word, data, mask);
}

static void bankSet(void) {
	enum { SHORT = 0x40000, LONG = 0x80000 };
	uint32_t const size = hw.is->has & SETA_BANKS ? SHORT : LONG;
	uint32_t const at = hw.is->has & SETA_BANKS ? side.bank * SHORT : (side.bank ? side.bank : 1u) * LONG;
	if (hw.is->has & (SETA_BANKS | SETA_LONG_BANKS)) {
		for (uint32_t i = 0; i < size / X1010_PART; i++) {
			hw.samples.part[X1010_PARTS - size / X1010_PART + i] = (at + i * X1010_PART) % hw.samples.size;
		}
	}
}

void setaSoundBank(uint8_t bank, uint64_t ticks) {
	if (bank != side.bank) {
		x1To(ticks);
		side.bank = bank & 7;
		bankSet();
	}
}

uint8_t setaOkiRead(uint64_t ticks) {
	okiTo(ticks);
	return oki6295Read(&side.oki);
}

void setaOkiWrite(uint8_t data, uint64_t ticks) {
	okiTo(ticks);
	oki6295Write(&side.oki, &hw.voices, data);
}

static void voicesSet(void) {
	enum { UPPER = 0x20000 };
	if (hw.voices.fixed) {
		side.oki.bank = (uint32_t) side.voicesBank * UPPER - UPPER;
	}
}

void setaVoicesBank(unsigned bank, uint64_t ticks) {
	okiTo(ticks);
	side.voicesBank = bank & 3;
	voicesSet();
}

static void oplTo(uint64_t ticks) {
	if (hw.opl) {
		ym3812To(&side.opl, arcCycles(&side.fmClock, ticks), &oplStream);
	}
}

void setaOplWrite(unsigned port, uint8_t data, uint64_t ticks) {
	oplTo(ticks);
	ym3812Write(&side.opl, port, data);
}

bool setaOplIrq(uint64_t ticks) {
	oplTo(ticks);
	return hw.opl && ym3812Irq(&side.opl);
}

uint64_t setaOplNext(void) {
	int64_t const next = hw.opl ? ym3812Next(&side.opl) : INT64_MAX;
	return next == INT64_MAX ? UINT64_MAX : arcTicks(&side.fmClock, next);
}

// --- The board's part ---

static void clocksSet(void) {
	arcClockRate(&side.z80Clock, Z80_HERTZ, hw.base);
	arcClockRate(&side.x1Clock, hw.is->soundHertz ? hw.is->soundHertz : 1, hw.base * X1010_SAMPLE);
	arcClockRate(&side.okiClock, hw.oki ? hw.okiHertz : 1, hw.base * hw.okiParts * oki6295Clocks(true));
	arcClockRate(&side.fmClock, hw.kind == WITH_OPN ? OPN_HERTZ : OPL_HERTZ, hw.kind == WITH_OPN ? hw.base * OPN_STEP : hw.base);
	arcClockRate(&side.mixClock, MIX_RATE, hw.base);
}

static void stateLoaded(void) {
	clocksSet();
	arcZ80Loaded(&side.z80);
	x1010Loaded(&side.x1);
	oki6295Loaded(&side.oki);
	ym3812Loaded(&side.opl);
	ym2151Loaded(&side.opm);
	setaOpnLoaded(&opn);
	side.voicesBank &= 3;
	side.waits &= 1, side.asked &= 1, side.bank &= 7;
	side.opnAt = side.opnAt < -1000 || side.opnAt > 1000 ? 0 : side.opnAt;
	side.busy = side.busy > Z80_HERTZ ? 0 : side.busy;
	arcStreamLoaded(&x1Stream);
	arcStreamLoaded(&okiStream);
	arcStreamLoaded(&opnStream);
	arcStreamLoaded(&oplStream);
	arcStreamLoaded(&opmStream);
	voicesSet();
	bankSet();
}

bool setaSoundLoad(const struct SetaMachine* m, uint64_t base) {
	const struct ArcMemory *const samples = arcMemory("x1snd"), *const voices = arcMemory("oki"), *const program = arcMemory("audiocpu");
	memset(&hw, 0, sizeof(hw));
	hw.is = m, hw.base = base;
	hw.oki = voices != NULL, hw.okiHertz = 1000000, hw.okiParts = 1;
	if (!strcmp(m->name, "triplfun")) {
		hw.okiHertz = 792000;
	} else if (!strcmp(m->name, "crazyfgt")) {
		hw.okiHertz = 4433619, hw.okiParts = 4;
		hw.opl = true;
	}
	bool const copy = !strcmp(m->name, "blockcarb");
	hw.ports = !strcmp(m->name, "thunderlbl");
	hw.kind = hw.ports || copy ? WITH_OPM : !program ? ALONE : samples ? WITH_OPN : WITH_OKI;
	if (m->has & SETA_NO_SOUND ? !voices && hw.kind != WITH_OPM : !samples || !samples->size) {
		return false;
	}
	if (samples) {
		x1010Load(&hw.samples, samples->data, samples->size);
	}
	if (voices) {
		hw.voices = (struct Oki6295Rom) { .data = voices->data, .size = (uint32_t) voices->size, .fixed = !strcmp(m->name, "madsharkbl") ? 0x20000 : 0 };
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	if (hw.kind == WITH_OPM && !program) {
		return false;
	}
	if (hw.kind != ALONE) {
		uint32_t const most = hw.kind == WITH_OPN || hw.ports ? 0xE000 : 0x8000, size = program->size < most ? (uint32_t) program->size & ~0xFFu : most;
		if (!size) {
			return false;
		}
		arcZ80Map(&bus, 0, (uint16_t) (size - 1), program->data, NULL);
		if (hw.kind == WITH_OPN) {
			bus.in = in, bus.out = out, bus.event = event;
			arcZ80Map(&bus, 0xE000, 0xEFFF, side.ram, side.ram);
			arcStatePart(&opn, sizeof(opn), NULL);
		} else if (hw.ports) {
			bus.in = in, bus.out = out, bus.event = event;
			arcZ80Map(&bus, 0xF800, 0xFFFF, side.ram, side.ram);
		} else if (copy) {
			bus.event = event;
			arcZ80Map(&bus, 0xD000, 0xD7FF, side.ram, side.ram);
		} else {
			arcZ80Map(&bus, 0x8000, 0x87FF, side.ram, side.ram);
		}
	}
	arcStatePart(&side, sizeof(side), stateLoaded);
	arcStreamPart(&x1Stream);
	arcStreamPart(&okiStream);
	arcStreamPart(&opnStream);
	arcStreamPart(&oplStream);
	arcStreamPart(&opmStream);
	return true;
}

void setaSoundPower(void) {
	bool const two = hw.is->has & SETA_TWO_SPEAKERS;
	memset(&side, 0, sizeof(side));
	clocksSet();
	arcZ80Power(&side.z80);
	side.z80.vector = 0xFF;
	side.z80.held = hw.kind == ALONE;
	side.z80.event = INT64_MAX;
	x1010Power(&side.x1);
	oki6295Power(&side.oki, true);
	ym3812Power(&side.opl);
	setaOpnPower(&opn);
	ym2151Power(&side.opm);
	bankSet();
	voicesSet();
	// (An OPN's channel is 8192 at most here, and a sixth of the whole on the chip.)
	arcStreamSet(&x1Stream, (double) (hw.is->soundHertz ? hw.is->soundHertz : 1) / X1010_SAMPLE, MIX_RATE, (two ? 1.0 : 0.5) * X1010_LEVEL);
	arcStreamSet(&opnStream, (double) OPN_HERTZ / OPN_STEP, MIX_RATE, 0.30 * 2 / 3);
	arcStreamSet(&okiStream, (double) hw.okiHertz / hw.okiParts / oki6295Clocks(true), MIX_RATE, (hw.opl || hw.kind == WITH_OPM ? 0.5 : 1.0) * 16);
	arcStreamSet(&oplStream, (double) OPL_HERTZ / YM3812_SAMPLE, MIX_RATE, 0.5);
	// (Both of its outputs go to the one speaker, so each has half of what MAME gives them.)
	arcStreamSet(&opmStream, (double) Z80_HERTZ / YM2151_SAMPLE, MIX_RATE, hw.ports ? 0.5 : 0.25);
}

void setaSoundReset(void) {
	arcZ80Reset(&side.z80);
	x1010Power(&side.x1);
	oki6295Power(&side.oki, true);
	ym3812Power(&side.opl);
	ym2151Reset(&side.opm);
	side.waits = side.z80.irq = 0;
}

void setaSoundFrame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const samples = (unsigned) arcClockFrame(&side.mixClock, SETA_TICKS);
	x1To(SETA_TICKS);
	okiTo(SETA_TICKS);
	opnTo(SETA_TICKS);
	oplTo(SETA_TICKS);
	if (hw.kind == WITH_OPM) {
		opmTo(arcCycles(&side.z80Clock, SETA_TICKS));
	}
	memset(sums, 0, sizeof(sums));
	if (!(hw.is->has & SETA_NO_SOUND)) {
		arcStreamMix(&x1Stream, sums, samples);
	}
	if (hw.kind == WITH_OPN) {
		arcStreamMix(&opnStream, sums, samples);
	} else if (hw.kind == WITH_OPM) {
		arcStreamMix(&opmStream, sums, samples);
	}
	for (unsigned i = 0; !(hw.is->has & SETA_TWO_SPEAKERS) && i < samples; i++) {
		sums[2 * i] = sums[2 * i + 1] = sums[2 * i] + sums[2 * i + 1];
	}
	if (hw.oki) {
		arcStreamMix(&okiStream, sums, samples);
	}
	if (hw.opl) {
		arcStreamMix(&oplStream, sums, samples);
	}
	arcSoundFinish(sums, samples);
	if (!(hw.is->has & SETA_NO_SOUND)) {
		x1010Frame(&side.x1, arcClockFrame(&side.x1Clock, SETA_TICKS));
	}
	if (hw.oki) {
		oki6295Frame(&side.oki, arcClockFrame(&side.okiClock, SETA_TICKS));
	}
	if (hw.kind == WITH_OPN) {
		side.opnAt -= arcClockFrame(&side.fmClock, SETA_TICKS);
	} else if (hw.opl) {
		ym3812Frame(&side.opl, arcClockFrame(&side.fmClock, SETA_TICKS));
	}
	if (hw.kind != ALONE) {
		int64_t const cycles = arcClockFrame(&side.z80Clock, SETA_TICKS);
		arcZ80Frame(&side.z80, cycles);
		if (hw.kind == WITH_OPM) {
			ym2151Frame(&side.opm, cycles);
		}
		side.busy = side.busy > cycles ? side.busy - cycles : 0;
	}
}
