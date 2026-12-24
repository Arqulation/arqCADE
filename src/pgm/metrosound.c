/* Copyright (c) Luca Elia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's metro/metro.cpp (BSD-3-Clause). */

#include "metrosound.h"
#include "../es8712.h"
#include "../oki6295.h"
#include "../ym2151.h"
#include "../ym2413.h"
#include "../ym2610.h"
#include "../ymf278b.h"

#include <string.h>

#include "upd7810.h"

enum {
	UPD_HERTZ = 4000000, OPLL_HERTZ = 3579545, OPM_BUS_HERTZ = 4000000, OPL4_HERTZ = 33868800, Z80_HERTZ = 8000000, OPNB_HERTZ = 8000000, STREAM_HERTZ = 16000,
	BANK = 0x4000, BANKS = 8, STREAM_BANK = 0x100000, TURN = 256,
};

static struct {
	struct Upd7810 own;
	struct ArcZ80 z80;
	struct ArcClock clock, fmClock, okiClock;
	struct Oki6295 oki;
	struct Ym2413 opll;
	struct Ym2151 opm;
	struct Ymf278b opl4;
	struct Ym2610 opnb;
	struct Es8712 stream;
	uint8_t ram[0x2000];
	uint8_t bank;                // of the sound program's ROM
	uint8_t said;                // the byte for the sound's processor, or what is left of it
	uint8_t waits;               // which it hasn't taken yet
	uint8_t portA, portB;        // of the uPD78C10: the bus to its sound chips, and their strobes
	uint8_t streamBank;
	uint8_t spare[2];
} side;
static struct {
	struct MetroSoundBoard is;
	uint64_t base;
	unsigned rate;
	const uint8_t* program;
	struct Oki6295Rom voice;
	struct Ymf278bRom waves;
	struct Ym2610Rom samples;
	const uint8_t* stream;
	uint32_t streamSize;
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream fm, psg, oki;

static bool isUpd(void) {
	return hw.is.kind == METRO_OPLL || hw.is.kind == METRO_OPM;
}

static uint32_t fmHertz(void) {
	switch (hw.is.kind) {
	case METRO_OPL4: return OPL4_HERTZ;
	case METRO_OPNB: return OPNB_HERTZ;
	case METRO_OPM_BUS: return OPM_BUS_HERTZ;
	case METRO_MSM: return STREAM_HERTZ;
	default: return OPLL_HERTZ;
	}
}

// --- The chips, by the board's time ---

static void fmTo(uint64_t ticks) {
	int64_t const clock = arcCycles(&side.fmClock, ticks);
	uint32_t i = fm.count;
	switch (hw.is.kind) {
	case METRO_OPLL:
	case METRO_OPLL_BUS: ym2413To(&side.opll, clock, &fm); break;
	case METRO_OPM:
	case METRO_OPM_BUS: ym2151ToOne(&side.opm, clock, &fm); break;
	case METRO_OPL4:
		for (ymf278bTo(&side.opl4, &hw.waves, clock, &fm, true); i < fm.count; i++) {
			fm.left[i] = fm.right[i] += fm.left[i];  // (one speaker)
		}
		break;
	case METRO_OPNB:
		for (ym2610To(&side.opnb, &hw.samples, clock, &fm, &psg); i < fm.count && hw.is.one; i++) {
			fm.left[i] = fm.right[i] += fm.left[i];
		}
		break;
	default: break;
	}
}

static void okiTo(uint64_t ticks) {
	oki6295To(&side.oki, &hw.voice, arcCycles(&side.okiClock, ticks), &oki);
}

static void streamTo(uint64_t ticks) {
	es8712To(&side.stream, hw.stream + (side.streamBank ? STREAM_BANK : 0), hw.streamSize - (side.streamBank ? STREAM_BANK : 0),
		arcCycles(&side.fmClock, ticks), &fm);
}

// --- The uPD78C10 ---

static uint8_t updBus(uint16_t at) {
	if (at < BANK) {
		return hw.program[at];
	} else if (at < 2 * BANK) {
		return hw.program[side.bank * BANK + (at & (BANK - 1))];
	}
	return at < 0x8800 ? side.ram[at & 0x7FF] : 0;
}

static void updBusSet(uint16_t at, uint8_t data) {
	if (at >= 0x8000 && at < 0x8800) {
		side.ram[at & 0x7FF] = data;
	}
}

static uint64_t updTicks(void) {
	return arcTicks(&side.clock, side.own.clock);
}

// Port A is the sound chips' bus. A chip is written or read as its strobe falls, if port B says so in its other bits:
// 7 takes the 68000's byte, 6 the YM2151, 5 the YM2413, 4 low the MSM6295 with 2 for a write or 3 for a read, 1 the register's number or what goes in
static void strobes(uint8_t data) {
	uint8_t const falls = side.portB & (uint8_t) ~data;
	uint64_t const ticks = updTicks();
	unsigned const port = data >> 1 & 1;
	if (falls & 0x80) {
		side.waits = 0;
	} else if (hw.is.kind == METRO_OPM && falls & 0x40) {
		fmTo(ticks);
		if (!(data & 4)) {
			ym2151Write(&side.opm, port, side.portA);
		}
		if (!(data & 8)) {
			side.portA = ym2151Read(&side.opm, port, arcCycles(&side.fmClock, ticks));
		}
	} else if (hw.is.kind == METRO_OPLL && falls & 0x20) {
		if (!(data & 4)) {
			fmTo(ticks);
			ym2413Write(&side.opll, port, side.portA);
		}
	} else if (falls & 12 && !(data & 0x10)) {
		okiTo(ticks);
		if (falls & 4) {
			oki6295Write(&side.oki, &hw.voice, side.portA);
		}
		if (falls & 8) {
			side.portA = oki6295Read(&side.oki);
		}
	}
	side.portB = data;
}

static void portOut(unsigned n, uint8_t data) {
	if (n == UPD_PA) {
		side.portA = data;
	} else if (n == UPD_PB) {
		strobes(data);
	} else if (n == UPD_PC) {
		side.bank = data >> 4 & (hw.is.kind == METRO_OPM ? BANKS - 1 : BANKS / 2 - 1);
	}
}

// The 68000's byte comes to the serial input, the lowest bit first
static uint8_t serial(void) {
	uint8_t const bit = side.said & 1;
	side.said >>= 1;
	return bit;
}

#define upd side.own
#define UPD_READ(a) updBus(a)
#define UPD_WRITE(a, data) updBusSet(a, data)
#define UPD_PORT_IN(n) ((n) == UPD_PA ? side.portA : 0xFF)
#define UPD_PORT_OUT(n, data) portOut(n, data)
#define UPD_RXD() serial()
#include "upd7810.inc"

static void ownTo(uint64_t ticks) {
	int64_t const until = arcCycles(&side.clock, ticks);
	while (side.own.clock < until) {
		int64_t stop = side.own.clock + TURN < until ? side.own.clock + TURN : until;  // (in between it may set a timer)
		if (hw.is.kind == METRO_OPM) {
			int64_t const next = ym2151Next(&side.opm);
			int64_t const due = next == INT64_MAX ? stop : arcCycles(&side.clock, arcTicks(&side.fmClock, next)) + 1;
			stop = due < stop ? due : stop;
			stop = stop > side.own.clock ? stop : side.own.clock + 1;
		}
		updRun(stop);
		if (hw.is.kind == METRO_OPM) {
			updInt2(ym2151Irq(&side.opm, arcCycles(&side.fmClock, updTicks())));
		}
	}
}

// --- The Z80 ---

static uint64_t z80Ticks(void) {
	return arcTicks(&side.clock, arcZ80Now());
}

static void timersSet(void) {
	int64_t const next = ym2610Next(&side.opnb);
	side.z80.irq = ym2610Irq(&side.opnb);
	side.z80.event = next == INT64_MAX ? INT64_MAX : arcCycles(&side.clock, arcTicks(&side.fmClock, next)) + 1;
}

static void event(int64_t now) {
	(void) now;
	fmTo(z80Ticks());
	timersSet();
}

static void bankSet(void) {
	arcZ80Map(&bus, 0x8000, 0xBFFF, hw.program + (side.bank & (BANKS - 1)) * BANK, NULL);
}

static uint8_t in(uint16_t port) {
	uint8_t const at = (uint8_t) port;
	if (at == 0x40) {
		side.waits = 0;
		return side.said;
	} else if (at < 0x80 || at > 0x83) {
		return 0;
	}
	uint64_t const ticks = z80Ticks();
	fmTo(ticks);
	uint8_t const data = ym2610Read(&side.opnb, at & 3, arcCycles(&side.fmClock, ticks));
	timersSet();
	return data;
}

static void out(uint16_t port, uint8_t data) {
	uint8_t const at = (uint8_t) port;
	if (at == 0) {
		side.bank = data & (BANKS - 1);
		bankSet();
	} else if (at >= 0x80 && at <= 0x83) {
		uint64_t const ticks = z80Ticks();
		fmTo(ticks);
		ym2610Write(&side.opnb, at & 3, data, arcCycles(&side.fmClock, ticks));
		timersSet();
	}
}

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

// --- From the 68000 ---

static void processorTo(uint64_t ticks) {
	if (isUpd()) {
		ownTo(ticks);
	} else if (hw.is.kind == METRO_OPNB) {
		arcZ80Run(&side.z80, &bus, arcCycles(&side.clock, ticks));
	}
}

void metroSoundSay(uint8_t data, uint64_t ticks) {
	processorTo(ticks);
	side.said = data, side.waits = 1;
	if (isUpd()) {
		updNmi(true);
		updNmi(false);
	} else {
		side.z80.nmi = 1;
	}
}

bool metroSoundBusy(uint64_t ticks) {
	processorTo(ticks);
	return side.waits;
}

uint8_t metroSoundRead(unsigned port, uint64_t ticks) {
	if (port < METRO_VOICE) {
		int64_t const clock = arcCycles(&side.fmClock, ticks);
		fmTo(ticks);
		return hw.is.kind == METRO_OPL4 ? ymf278bRead(&side.opl4, &hw.waves, port, clock) : hw.is.kind == METRO_OPM_BUS ? ym2151Read(&side.opm, port, clock) : 0;
	}
	okiTo(ticks);
	return oki6295Read(&side.oki);
}

void metroSoundWrite(unsigned port, uint8_t data, uint64_t ticks) {
	if (port < METRO_VOICE) {
		fmTo(ticks);
		if (hw.is.kind == METRO_OPL4) {
			ymf278bWrite(&side.opl4, &hw.waves, port, data, arcCycles(&side.fmClock, ticks));
		} else if (hw.is.kind == METRO_OPM_BUS) {
			ym2151Write(&side.opm, port, data);
		} else {
			ym2413Write(&side.opll, port, data);
		}
	} else if (port < METRO_STREAM) {
		okiTo(ticks);
		oki6295Write(&side.oki, &hw.voice, data);
	} else {
		streamTo(ticks);
		if (port == METRO_STREAM_RESET) {
			es8712Reset(&side.stream);
		} else {
			es8712Write(&side.stream, port - METRO_STREAM, data);
		}
	}
}

void metroSoundBank(unsigned voice, unsigned stream, uint64_t ticks) {
	okiTo(ticks);
	if (hw.stream) {
		streamTo(ticks);
	}
	side.oki.bank = voice, side.streamBank = stream & 1;
}

bool metroSoundIrq(uint64_t ticks) {
	if (hw.is.kind == METRO_MSM) {
		streamTo(ticks);
		return side.stream.ended;
	} else if (hw.is.kind == METRO_OPL4) {
		fmTo(ticks);
		return ymf278bIrq(&side.opl4);
	} else if (hw.is.kind == METRO_OPM_BUS) {
		fmTo(ticks);
		return ym2151Irq(&side.opm, arcCycles(&side.fmClock, ticks));
	}
	return false;
}

uint64_t metroSoundNext(void) {
	int64_t const next = hw.is.kind == METRO_MSM ? es8712Next(&side.stream) : hw.is.kind == METRO_OPL4 ? ymf278bNext(&side.opl4) :
		hw.is.kind == METRO_OPM_BUS ? ym2151Next(&side.opm) : INT64_MAX;
	return next == INT64_MAX ? UINT64_MAX : arcTicks(&side.fmClock, next);
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&side.clock, isUpd() ? UPD_HERTZ : Z80_HERTZ, hw.base);
	arcClockRate(&side.fmClock, fmHertz(), hw.base);
	arcClockRate(&side.okiClock, hw.is.okiHertz, hw.base * oki6295Clocks(!hw.is.okiSlow));
}

bool metroSoundLoad(const struct MetroSoundBoard* b, uint64_t base, unsigned rate) {
	const struct ArcMemory *const program = arcMemory("audiocpu"), *const voice = arcMemory("oki"), *const waves = arcMemory("ymf");
	const struct ArcMemory *const a = arcMemory("ymsnd:adpcma"), *const other = arcMemory("ymsnd:adpcmb"), *const stream = arcMemory("essnd");
	memset(&hw, 0, sizeof(hw));
	hw.is = *b, hw.base = base, hw.rate = rate;
	bool const own = isUpd() || b->kind == METRO_OPNB, fourth = b->kind == METRO_OPL4, streams = b->kind == METRO_MSM;
	if ((own && (!program || program->size < BANKS * BANK)) || (fourth && !waves) || (streams && (!stream || stream->size < 2 * STREAM_BANK)) ||
			(b->okiHertz && !voice) || (b->kind == METRO_OPNB && (!a || !other))) {
		return false;
	}
	hw.program = own ? program->data : NULL;
	hw.waves = (struct Ymf278bRom) { fourth ? waves->data : NULL, fourth ? (uint32_t) waves->size : 0, NULL };
	hw.voice = (struct Oki6295Rom) { b->okiHertz ? voice->data : NULL, b->okiHertz ? (uint32_t) voice->size : 0, b->okiFixed };
	hw.stream = streams ? stream->data : NULL, hw.streamSize = streams ? (uint32_t) stream->size : 0;
	if (b->kind == METRO_OPNB) {
		hw.samples = (struct Ym2610Rom) { a->data, other->data, (uint32_t) a->size, (uint32_t) other->size };
		memset(&bus, 0, sizeof(bus));
		bus.readOther = nothing, bus.writeOther = nowhere, bus.in = in, bus.out = out, bus.event = event;
		arcZ80Map(&bus, 0x0000, 0x7FFF, hw.program, NULL);
		arcZ80Map(&bus, 0xE000, 0xFFFF, side.ram, side.ram);
	}
	arcStatePart(&side, sizeof(side), metroSoundLoaded);
	arcStreamPart(&fm);
	arcStreamPart(&psg);
	arcStreamPart(&oki);
	return true;
}

void metroSoundUnload(void) {
	memset(&hw, 0, sizeof(hw));
}

void metroSoundPower(void) {
	double const hertz = fmHertz();
	memset(&side, 0, sizeof(side));
	clocksSet();
	if (hw.is.okiHertz) {
		oki6295Power(&side.oki, !hw.is.okiSlow);
	}
	arcStreamSet(&oki, hw.is.okiHertz ? (double) hw.is.okiHertz / oki6295Clocks(!hw.is.okiSlow) : hw.rate, hw.rate, hw.is.oki * 16);
	arcStreamSet(&psg, hertz / YM2610_PSG, hw.rate, hw.is.oki * 2 / 3);
	switch (hw.is.kind) {
	case METRO_OPLL:
	case METRO_OPLL_BUS:
		ym2413Power(&side.opll);
		arcStreamSet(&fm, hertz / YM2413_SAMPLE, hw.rate, hw.is.fm * YM2413_LEVEL);
		break;
	case METRO_OPM:
	case METRO_OPM_BUS:
		ym2151Power(&side.opm);
		arcStreamSet(&fm, hertz / YM2151_SAMPLE, hw.rate, hw.is.fm);
		break;
	case METRO_OPL4:
		ymf278bPower(&side.opl4);
		arcStreamSet(&fm, hertz / YMF278B_SAMPLE, hw.rate, hw.is.fm);
		break;
	case METRO_OPNB:
		ym2610Power(&side.opnb, false);
		arcStreamSet(&fm, hertz / YM2610_FM, hw.rate, hw.is.fm);
		arcZ80Power(&side.z80);
		bankSet();
		timersSet();
		break;
	case METRO_MSM:
		es8712Power(&side.stream);
		arcStreamSet(&fm, hertz, hw.rate, hw.is.fm * 8);
		break;
	}
	if (isUpd()) {
		updPower();
	}
}

void metroSoundLoaded(void) {
	clocksSet();
	side.bank &= BANKS - 1, side.waits &= 1, side.streamBank &= 1;
	switch (hw.is.kind) {  // (a chip that isn't on this board stays as it is)
	case METRO_OPLL:
	case METRO_OPLL_BUS: ym2413Loaded(&side.opll); break;
	case METRO_OPM:
	case METRO_OPM_BUS: ym2151Loaded(&side.opm); break;
	case METRO_OPL4: ymf278bLoaded(&side.opl4); break;
	case METRO_OPNB: ym2610Loaded(&side.opnb); break;
	case METRO_MSM: es8712Loaded(&side.stream); break;
	}
	if (hw.is.okiHertz) {
		oki6295Loaded(&side.oki);
	}
	arcStreamLoaded(&fm);
	arcStreamLoaded(&psg);
	arcStreamLoaded(&oki);
	if (isUpd()) {
		updLoaded();
	} else if (hw.is.kind == METRO_OPNB) {
		arcZ80Loaded(&side.z80);
		bankSet();
	}
}

// --- Running ---

void metroSoundTo(uint64_t ticks) {
	processorTo(ticks);
	if (hw.is.kind == METRO_MSM) {
		streamTo(ticks);
	} else {
		fmTo(ticks);
	}
	if (hw.is.okiHertz) {
		okiTo(ticks);
	}
}

void metroSoundFrame(uint64_t ticks) {
	int64_t const cycles = arcClockFrame(&side.clock, ticks), clocks = arcClockFrame(&side.fmClock, ticks), samples = arcClockFrame(&side.okiClock, ticks);
	switch (hw.is.kind) {
	case METRO_OPLL:
	case METRO_OPLL_BUS: ym2413Frame(&side.opll, clocks); break;
	case METRO_OPM:
	case METRO_OPM_BUS: ym2151Frame(&side.opm, clocks); break;
	case METRO_OPL4: ymf278bFrame(&side.opl4, clocks); break;
	case METRO_OPNB: ym2610Frame(&side.opnb, clocks); break;
	case METRO_MSM: es8712Frame(&side.stream, clocks); break;
	}
	if (hw.is.okiHertz) {
		oki6295Frame(&side.oki, samples);
	}
	if (isUpd()) {
		updFrame(cycles);
	} else if (hw.is.kind == METRO_OPNB) {
		arcZ80Frame(&side.z80, cycles);
	}
}

void metroSoundMix(int32_t* sums, unsigned n) {
	arcStreamMix(&fm, sums, n);
	if (hw.is.kind == METRO_OPNB) {
		arcStreamMix(&psg, sums, n);
	}
	if (hw.is.okiHertz) {
		arcStreamMix(&oki, sums, n);
	}
}
