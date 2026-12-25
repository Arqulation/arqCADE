/* Copyright (c) Quench, Yochizo, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's toaplan/batsugun.cpp, dogyuun.cpp, fixeight.cpp, ghox.cpp, kbash.cpp, pipibibi.cpp, raizing.cpp, raizing_batrider.cpp and tekipaki.cpp
 * (BSD-3-Clause). */

#include "tp2sound.h"
#include "../ym3812.h"
#include "../ymz280b.h"
#include "../z180.h"

#include "msm6295.h"
#include "nec.h"
#include "opm.h"

#include <stdio.h>
#include <string.h>

#define OPM_NAME(x) tp2Opm##x
#include "opm.inc"

enum { OPM_SAMPLE = 64, PLAIN_RATE = 48000, OKI_BANK = 0x40000, OKI_QUARTER = 0x10000, V25_PROGRAM = 0x80000, V25_SIZE = 0x8000, Z80_BANK = 0x4000 };
enum { BEAT = 12000 };         // bbakraid's Z80 is interrupted each time that so many of its clocks have gone by

struct Oki {
	struct Msm6295 chip;
	int64_t at;            // how far it has run, in its clocks
	uint8_t bank[4];       // of all of its samples, or of each quarter (and of that quarter of their list) where they are switched by those
	uint8_t spare[4];
};
struct Samples {
	const uint8_t* data;
	uint32_t size;
};
static struct {
	struct ArcZ80 z80;
	struct ArcClock clock, chipClock, okiClock, rateClock;
	struct Oki oki[2];
	int64_t opmAt;
	uint8_t latch[4];      // two for the sound's processor and two for the 68000
	uint8_t waits;         // what is in the latch hasn't been taken yet
	uint8_t bank;          // of the Z80's ROM
	uint8_t held;          // the V25 is held in reset
	uint8_t spare[1];
} side;
static struct Nec v25;
static struct ArcZ180 hd;
static struct Opm opm;
static struct Ym3812 opl;
static struct Ymz280b pcm;
uint8_t tp2Shared[TP2_SHARED];
static struct ArcStream notes, voices[2];
static struct Tp2Sound with;
static struct Samples samples[2];
static struct Ymz280bRom pcmRom;
static const uint8_t* program;
static uint32_t programSize;
static const uint32_t* switches[6];  // the V25's port T, ports 0 and 1, and what fixeight's has in its memory; or ghox's
static uint8_t opcodes[256];
static struct ArcZ80Bus bus;
static struct ArcZ180Bus hbus;

// --- The chips ---

static uint8_t okiByte(const struct Oki* o, uint32_t at) {
	const struct Samples* const s = &samples[o - side.oki];
	uint32_t const place = with.parts == TP2_QUARTERS ? (uint32_t) o->bank[at < 0x400 ? at >> 8 : at >> 16] * OKI_QUARTER + (at & (OKI_QUARTER - 1))
		: with.parts == TP2_LAST ? at + (at >> 16 == 3 ? (uint32_t) o->bank[0] * OKI_QUARTER : 0) : (uint32_t) o->bank[0] * OKI_BANK + at;
	return place < s->size ? s->data[place] : 0;
}
#define MSM6295_NAME(x) tp2Msm##x
#define MSM6295_BUS const struct Oki
#define MSM6295_ROM(m, s, a) okiByte((m), (a))
#include "msm6295.inc"

static void chipTo(uint64_t ticks) {
	int64_t const clock = arcCycles(&side.chipClock, ticks);
	if (with.chip == TP2_3812) {
		ym3812To(&opl, clock, &notes);
	} else if (with.chip == TP2_280B) {
		uint32_t i = notes.count;
		for (ymz280bTo(&pcm, &pcmRom, clock, &notes); i < notes.count; i++) {
			notes.left[i] = notes.right[i] += notes.left[i];  // (one speaker)
		}
	}
	while (with.chip == TP2_2151 && side.opmAt < clock) {
		static int16_t out[2 * 1024];
		int64_t const some = clock - side.opmAt < 1000 * OPM_SAMPLE ? clock - side.opmAt : 1000 * OPM_SAMPLE;
		unsigned const n = tp2OpmRun(&opm, (uint32_t) some, out);
		for (unsigned i = 0; i < n; i++) {
			int32_t const both = out[2 * i] + out[2 * i + 1];
			arcStreamAdd(&notes, both, both);
		}
		side.opmAt += some;
	}
}

static void okiTo(unsigned n, uint64_t ticks) {
	static int32_t out[256];
	struct Oki* const o = &side.oki[n];
	int64_t const each = tp2MsmDivider(&o->chip), clock = arcCycles(&side.okiClock, ticks);
	while (samples[n].size && o->at + each <= clock) {
		int64_t const due = (clock - o->at) / each;
		unsigned const some = due < 256 ? (unsigned) due : 256;
		if (!tp2MsmRun(o, &o->chip, out, some)) {
			memset(out, 0, some * sizeof(out[0]));
		}
		for (unsigned i = 0; i < some; i++) {
			arcStreamAdd(&voices[n], out[i], out[i]);
		}
		o->at += some * each;
	}
}

uint8_t tp2ChipRead(uint64_t ticks, unsigned port) {
	if (with.chip == TP2_2151) {
		int64_t const ahead = arcCycles(&side.chipClock, ticks) - side.opmAt;
		return port ? tp2OpmStatus(&opm, (uint32_t) (ahead > 0 ? ahead : 0)) : 0xFF;
	}
	chipTo(ticks);
	return with.chip == TP2_3812 ? ym3812Read(&opl, port) : with.chip == TP2_280B ? ymz280bRead(&pcm, &pcmRom, port) : 0xFF;
}

void tp2ChipWrite(uint64_t ticks, unsigned port, uint8_t data) {
	chipTo(ticks);
	if (with.chip == TP2_3812) {
		ym3812Write(&opl, port, data);
	} else if (with.chip == TP2_280B) {
		ymz280bWrite(&pcm, &pcmRom, port, data);
	} else if (with.chip == TP2_2151 && port) {
		tp2OpmWrite(&opm, data);
	} else if (with.chip == TP2_2151) {
		tp2OpmAddress(&opm, data);
	}
}

uint8_t tp2OkiRead(uint64_t ticks, unsigned n) {
	okiTo(n, ticks);
	return tp2MsmRead(&side.oki[n].chip);
}

void tp2OkiWrite(uint64_t ticks, unsigned n, uint8_t data) {
	okiTo(n, ticks);
	tp2MsmWrite(&side.oki[n], &side.oki[n].chip, data);
}

void tp2OkiBank(uint64_t ticks, unsigned n, uint8_t bank) {
	okiTo(n, ticks);
	side.oki[n].bank[0] = bank;
}

// The banks of two quarters that follow each other, to a byte
static void quartersSet(uint64_t ticks, unsigned at, uint8_t data) {
	for (unsigned i = 0; i < 2; i++, at++, data >>= 4) {
		okiTo(at >> 2 & 1, ticks);
		side.oki[at >> 2 & 1].bank[at & 3] = data & 15;
	}
}

// --- The Z80 ---

static uint64_t zNow(void) {
	return arcTicks(&side.clock, arcZ80Now());
}

static void bankSet(void) {
	uint32_t const at = (uint32_t) side.bank * Z80_BANK % programSize;
	arcZ80Map(&bus, 0x8000, 0xBFFF, program + at, NULL);
}

// The YM3812's timers: its clock is the Z80's
static void timersSet(void) {
	side.z80.irq = ym3812Irq(&opl);
	side.z80.event = side.z80.irq ? INT64_MAX : ym3812Next(&opl);
}

static void event(int64_t now) {
	if (with.side == TP2_BBAKRAID) {
		side.z80.irq = 1;
		side.z80.event += BEAT;
		return;
	}
	(void) now;
	chipTo(zNow());
	timersSet();
}

static void acknowledge(void) {
	if (with.side == TP2_BBAKRAID) {
		side.z80.irq = 0;
	}
}

static uint8_t zRead(uint16_t at) {
	switch (at) {
	case 0xE000: case 0xE001:
		return tp2ChipRead(zNow(), at & 1);
	case 0xE004:
		return with.oki[0] ? tp2OkiRead(zNow(), 0) : 0;
	case 0xE01C:
		return with.side == TP2_BGAREGGA ? side.latch[0] : 0;
	case 0xE01D:
		return with.side == TP2_BGAREGGA && !side.waits;
	default:
		return 0;
	}
}

static void zWrite(uint16_t at, uint8_t data) {
	bool const later = with.side == TP2_BGAREGGA;
	if (at == 0xE000 || at == 0xE001) {
		tp2ChipWrite(zNow(), at & 1, data);
		if (with.chip == TP2_3812) {
			timersSet();
		}
	} else if (at == 0xE004 && with.oki[0]) {
		tp2OkiWrite(zNow(), 0, data);
	} else if (at >= 0xE006 && at <= 0xE008 && later) {
		quartersSet(zNow(), at - 0xE006u, data);
	} else if (at == 0xE00A && later) {
		side.bank = data & 15;
		bankSet();
	} else if (at == 0xE00C && later) {
		side.waits = 0, side.z80.irq = 0;
	} else if (at == 0xE00E && with.side == TP2_MAHOUDAI) {
		tp2Coins(data);
	}
}

static uint8_t zIn(uint16_t port) {
	bool const rider = with.side == TP2_BATRIDER;
	switch (port & 0xFF) {
	case 0x48: return side.latch[0];
	case 0x4A: return side.latch[1];
	case 0x80: case 0x81: return tp2ChipRead(zNow(), port & 1);
	case 0x82: return rider ? tp2OkiRead(zNow(), 0) : 0;
	case 0x84: return rider ? tp2OkiRead(zNow(), 1) : 0;
	default: return 0;
	}
}

static void zOut(uint16_t port, uint8_t data) {
	bool const rider = with.side == TP2_BATRIDER;
	unsigned const at = port & 0xFF;
	if (at == 0x40 || at == 0x42) {
		side.latch[2 + (at >> 1 & 1)] = data;
	} else if (at == 0x44) {
		tp2Asks();
	} else if (at == 0x46) {
		side.waits = 0;  // (its NMI's line goes back)
	} else if (at == 0x80 || at == 0x81) {
		tp2ChipWrite(zNow(), port & 1, data);
	} else if ((at == 0x82 || at == 0x84) && rider) {
		tp2OkiWrite(zNow(), at >> 2 & 1, data);
	} else if (at == 0x88 && rider) {
		side.bank = data & 15;
		bankSet();
	} else if (at >= 0xC0 && at <= 0xC6 && rider) {
		quartersSet(zNow(), at & 7, data);
	}
}

// --- The HD647180X ---

static uint64_t hNow(void) {
	return arcTicks(&side.clock, arcZ180Now());
}

static void hdTimersSet(void) {
	hd.irq[0] = ym3812Irq(&opl);
	hd.event = arcCycles(&side.clock, arcTicks(&side.chipClock, ym3812Next(&opl))) + 1;
}

static void hdEvent(int64_t now) {
	if (with.chip == TP2_3812) {
		chipTo(arcTicks(&side.clock, now));
		hdTimersSet();
	} else {
		hd.event = INT64_MAX;
	}
}

static uint8_t hdIn(uint16_t port) {
	unsigned const at = port & 0xFF;
	if (at == 0x84) {
		side.waits = 0;
		return side.latch[0];
	} else if (at != 0x82) {
		return 0;
	}
	uint8_t const data = tp2ChipRead(hNow(), 0);
	hdTimersSet();
	return data;
}

static void hdOut(uint16_t port, uint8_t data) {
	unsigned const at = port & 0xFF;
	if (at == 0x82 || at == 0x83) {
		tp2ChipWrite(hNow(), at & 1, data);
		hdTimersSet();
	}
}

static uint8_t hdPins(unsigned port) {
	return port || side.waits ? 0xFF : 0;  // (all of port A says that something is in the latch)
}

static uint8_t hdRead(uint32_t at) {
	if (with.side != TP2_GHOX) {
		return 0;
	} else if (at >= 0x40000 && at < 0x40800) {
		return tp2Shared[at & 0x7FF];
	}
	switch (at) {
	case 0x80002: case 0x80004:
		return (uint8_t) *switches[(at >> 1 & 3) - 1];
	case 0x80008: case 0x8000A:
		return (uint8_t) *switches[3 + (at >> 1 & 1)];
	case 0x8000C: case 0x8000D:
		return (uint8_t) *switches[2];
	case 0x8000E: case 0x8000F:
		return tp2ChipRead(hNow(), at & 1);
	default:
		return 0;
	}
}

static void hdWrite(uint32_t at, uint8_t data) {
	if (with.side != TP2_GHOX) {
		return;
	} else if (at >= 0x40000 && at < 0x40800) {
		tp2Shared[at & 0x7FF] = data;
	} else if (at == 0x8000E || at == 0x8000F) {
		tp2ChipWrite(hNow(), at & 1, data);
	}
}

// --- The V25 ---

static uint64_t vNow(void) {
	return arcTicks(&side.clock, v25.clock);
}

static int loud;  // whether it has done more since its loop's last round than read what stays as it is

// The chips' place in its memory, and the MSM6295's
static unsigned chipsAt(void) {
	return with.side == TP2_KBASH ? 0x4000 : with.side == TP2_FIXEIGHT ? 0x0A : 0;
}

static unsigned okiAt(void) {
	return with.side == TP2_KBASH ? 0x4002 : with.side == TP2_FIXEIGHT ? 0x0C : 4;
}

static uint8_t vRead(uint32_t at) {
	if (at & V25_PROGRAM) {
		return program[at & (V25_SIZE - 1)];
	} else if (with.side == TP2_KBASH && at < 0x800) {
		return tp2Shared[at];
	} else if ((at & ~1u) == chipsAt()) {
		loud = 1;
		return tp2ChipRead(vNow(), at & 1);
	} else if (at == okiAt() && with.oki[0]) {
		loud = 1;
		return tp2OkiRead(vNow(), 0);
	}
	return with.side == TP2_FIXEIGHT && at < 6 && !(at & 1) ? (uint8_t) *switches[3 + at / 2] : 0;
}

static void vWrite(uint32_t at, uint8_t data) {
	loud = 1;
	if (at & V25_PROGRAM) {
		if (with.side != TP2_KBASH) {
			tp2Shared[at & (V25_SIZE - 1)] = data;
		}
	} else if (with.side == TP2_KBASH && at < 0x800) {
		tp2Shared[at] = data;
	} else if ((at & ~1u) == chipsAt()) {
		tp2ChipWrite(vNow(), at & 1, data);
	} else if (at == okiAt() && with.oki[0]) {
		tp2OkiWrite(vNow(), 0, data);
	}
}

static uint8_t vPort(unsigned n) {
	if (with.side == TP2_FIXEIGHT) {
		loud = 1;
		return n ? 0xFF : tp2PinsRead(vNow());
	}
	return n == 2 ? 0xFF : (uint8_t) ~*switches[n == 3 ? 0 : 1 + n];
}

static void vPins(unsigned n, uint8_t data) {
	loud = 1;
	if (with.side == TP2_FIXEIGHT && !n) {
		tp2Pins(vNow(), data);
	}
}

#define nec v25
#define NEC_READ(a) vRead(a)
#define NEC_WRITE(a, data) vWrite((a), (data))
#define NEC_PORT_IN(n) vPort(n)
#define NEC_PORT_OUT(n, data) vPins((n), (data))
#define NEC_OPCODES opcodes
#define NEC_LOUD loud
#include "nec.inc"
#undef nec

// --- From the 68000 ---

static bool isV25(void) {
	return with.side >= TP2_KBASH;
}

static bool isHd(void) {
	return with.side == TP2_TEKIPAKI || with.side == TP2_GHOX;
}

void tp2SoundTo(uint64_t ticks) {
	int64_t const until = arcCycles(&side.clock, ticks);
	if (with.side == TP2_ALONE) {
		return;
	} else if (isHd()) {
		arcZ180Run(&hd, &hbus, until);
	} else if (!isV25()) {
		arcZ80Run(&side.z80, &bus, until);
	} else if (side.held) {
		v25.clock = v25.clock > until ? v25.clock : until;
	} else if (v25.clock < until) {
		necRun(until);
	}
}

static void restart(void) {
	if (isV25()) {
		int64_t const clock = v25.clock;
		necPower();
		v25.clock = clock;
	} else if (isHd()) {
		arcZ180Reset(&hd);
	} else if (with.side != TP2_ALONE) {
		arcZ80Reset(&side.z80);
	}
}

void tp2SoundReset(uint64_t ticks) {
	tp2SoundTo(ticks);
	restart();
}

void tp2SoundHold(uint64_t ticks, bool held) {
	tp2SoundTo(ticks);
	if (held) {
		restart();
	}
	side.held = side.z80.held = held;
}

void tp2SoundPause(uint64_t ticks, bool paused) {
	tp2SoundTo(ticks);
	side.z80.held = paused;
}

bool tp2SoundPaused(void) {
	return side.z80.held;
}

uint8_t tp2SharedRead(uint64_t ticks, unsigned at) {
	tp2SoundTo(ticks);
	return tp2Shared[at];
}

void tp2SharedWrite(uint64_t ticks, unsigned at, uint8_t data) {
	tp2SoundTo(ticks);
	tp2Shared[at] = data;
}

void tp2LatchWrite(uint64_t ticks, unsigned n, uint8_t data) {
	tp2SoundTo(ticks);
	side.latch[n] = data;
	if (with.side == TP2_BGAREGGA) {
		side.z80.irq = 1;
	} else if (!side.waits && !isHd()) {
		side.z80.nmi = 1;
	}
	side.waits = 1;
}

bool tp2LatchWaits(uint64_t ticks) {
	tp2SoundTo(ticks);
	return side.waits;
}

uint8_t tp2LatchRead(uint64_t ticks, unsigned n) {
	tp2SoundTo(ticks);
	return side.latch[2 + n];
}

uint8_t tp2SoundRom(uint32_t at) {
	return at < programSize ? program[at] : 0;
}

// --- All of it ---

static unsigned sampleClocks(void) {
	return with.chip == TP2_2151 ? OPM_SAMPLE : with.chip == TP2_3812 ? YM3812_SAMPLE : YMZ280B_SAMPLE;
}

static void clocksSet(void) {
	side.clock.hertz = with.hertz, side.chipClock.hertz = with.chipHertz, side.okiClock.hertz = with.okiHertz, side.rateClock.hertz = PLAIN_RATE;
	side.clock.base = side.chipClock.base = side.okiClock.base = side.rateClock.base = with.ticks;
}

static bool memories(void) {
	const struct ArcMemory *const m = arcMemory("audiocpu"), *const pcmSamples = arcMemory("ymz");
	for (unsigned n = 0; n < 2; n++) {
		const struct ArcMemory* const s = with.oki[n] ? arcMemory(with.oki[n]) : NULL;
		if (with.oki[n] && !s) {
			return false;
		}
		samples[n] = s ? (struct Samples) { s->data, (uint32_t) s->size } : (struct Samples) { NULL, 0 };
	}
	pcmRom = (struct Ymz280bRom) { pcmSamples ? pcmSamples->data : NULL, pcmSamples ? (uint32_t) pcmSamples->size : 0, NULL };
	bool const own = with.side != TP2_ALONE && with.side != TP2_BATSUGUN && with.side != TP2_FIXEIGHT;  // (those have their program from the 68000)
	program = own && m ? m->data : tp2Shared, programSize = own && m ? (uint32_t) m->size : TP2_SHARED;
	return (!own || (m && m->size >= 0x8000)) && (with.chip != TP2_280B || pcmSamples);
}

bool tp2SoundLoad(const struct Tp2Sound* s, char* problem, size_t size) {
	with = *s;
	with.ticks = with.ticks ? with.ticks : TP2_HERTZ;
	if (!memories()) {
		snprintf(problem, size, "This set has no sound ROMs that arqCADE knows");
		return false;
	}
	for (unsigned i = 0; i < 256; i++) {
		opcodes[i] = with.opcodes ? with.opcodes[i] : (uint8_t) i;
	}
	static const char* const mapped[3] = { "IN1", "IN2", "IN3" };
	for (unsigned i = 0; i < 3; i++) {
		switches[i] = arcPort(with.switches[i] ? with.switches[i] : ""), switches[3 + i] = arcPort(mapped[i]);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = zRead, bus.writeOther = zWrite, bus.event = event, bus.acknowledge = acknowledge;
	bool const ports = with.side == TP2_BATRIDER || with.side == TP2_BBAKRAID, banks = with.side == TP2_BGAREGGA || with.side == TP2_BATRIDER;
	if (isHd()) {
		memset(&hbus, 0, sizeof(hbus));
		hbus.rom = program, hbus.event = hdEvent, hbus.in = hdIn, hbus.out = hdOut;
		hbus.readOther = hdRead, hbus.writeOther = hdWrite;
		hbus.pins = with.side == TP2_TEKIPAKI ? hdPins : NULL;
	} else if (with.side != TP2_ALONE && !isV25()) {
		bool const small = with.side == TP2_PIPIBIBS || with.side == TP2_DOGYUUNTO;
		arcZ80Map(&bus, 0x0000, banks || small || programSize < 0xC000 ? 0x7FFF : 0xBFFF, program, NULL);
		if (with.side == TP2_PIPIBIBS) {
			arcZ80Map(&bus, 0x8000, 0x87FF, tp2Shared, tp2Shared);
		} else {
			arcZ80Map(&bus, 0xC000, with.side == TP2_BBAKRAID ? 0xFFFF : small ? 0xC7FF : 0xDFFF, tp2Shared, tp2Shared);
		}
	}
	if (ports) {
		bus.in = zIn, bus.out = zOut;
	}
	arcOutput.soundRate = with.chip ? (double) with.chipHertz / sampleClocks() : PLAIN_RATE;

	arcStatePart(&side, sizeof(side), NULL);
	arcStatePart(tp2Shared, sizeof(tp2Shared), NULL);
	arcStreamPart(&notes);
	arcStreamPart(&voices[0]);
	arcStreamPart(&voices[1]);
	if (isV25()) {
		arcStatePart(&v25, sizeof(v25), NULL);
	} else if (isHd()) {
		arcStatePart(&hd, sizeof(hd), NULL);
	}
	if (with.chip == TP2_2151) {
		arcStatePart(&opm, sizeof(opm), NULL);
	} else if (with.chip == TP2_3812) {
		arcStatePart(&opl, sizeof(opl), NULL);
	} else if (with.chip == TP2_280B) {
		arcStatePart(&pcm, sizeof(pcm), NULL);
	}
	return true;
}

void tp2SoundPower(void) {
	memset(&side, 0, sizeof(side));
	memset(tp2Shared, 0, sizeof(tp2Shared));
	clocksSet();
	arcZ80Power(&side.z80);
	arcZ180Power(&hd);
	necPower();
	memset(&opm, 0, sizeof(opm));
	tp2OpmPower(&opm);
	tp2OpmReset(&opm);
	ym3812Power(&opl);
	ymz280bPower(&pcm);
	arcStreamSet(&notes, arcOutput.soundRate, arcOutput.soundRate, with.chipGain * (with.chip == TP2_280B ? YMZ280B_GAIN : 1.0));
	for (unsigned n = 0; n < 2; n++) {
		tp2MsmPower(&side.oki[n].chip, with.okiFast[n]);
		arcStreamSet(&voices[n], with.okiHertz ? (double) with.okiHertz / tp2MsmDivider(&side.oki[n].chip) : arcOutput.soundRate, arcOutput.soundRate, with.okiGain * 16);
	}
	side.held = isV25() && with.side != TP2_KBASH;
	side.z80.held = with.side == TP2_DOGYUUNTO;
	if (with.side == TP2_BGAREGGA || with.side == TP2_BATRIDER) {
		bankSet();
	} else if (with.side == TP2_BBAKRAID) {
		side.z80.event = BEAT;
	} else if (with.side == TP2_PIPIBIBS) {
		timersSet();
	} else if (with.side == TP2_TEKIPAKI) {
		hdTimersSet();
	}
}

void tp2SoundLoaded(void) {
	struct ArcClock* const clocks[4] = { &side.clock, &side.chipClock, &side.okiClock, &side.rateClock };
	for (unsigned i = 0; i < 4; i++) {
		clocks[i]->rest %= with.ticks;
	}
	clocksSet();
	side.held &= 1, side.waits &= 1, side.bank &= 15;
	side.opmAt = side.opmAt < -200000 || side.opmAt > 200000 ? 0 : side.opmAt;
	arcStreamLoaded(&notes);
	for (unsigned n = 0; n < 2; n++) {
		struct Oki* const o = &side.oki[n];
		tp2MsmLoaded(&o->chip);
		o->at = o->at < -200000 || o->at > 200000 ? 0 : o->at;
		arcStreamLoaded(&voices[n]);
	}
	if (with.chip == TP2_2151) {
		tp2OpmLoaded(&opm);
	} else if (with.chip == TP2_3812) {
		ym3812Loaded(&opl);
	} else if (with.chip == TP2_280B) {
		ymz280bLoaded(&pcm);
	}
	if (isV25()) {
		necLoaded();
	} else if (isHd()) {
		arcZ180Loaded(&hd);
	} else if (with.side != TP2_ALONE) {
		arcZ80Loaded(&side.z80);
	}
	if (with.side == TP2_BGAREGGA || with.side == TP2_BATRIDER) {
		bankSet();
	}
}

unsigned tp2SoundFrame(uint32_t ticks, int32_t* sums) {
	tp2SoundTo(ticks);
	chipTo(ticks);
	okiTo(0, ticks), okiTo(1, ticks);
	int64_t const plain = arcClockFrame(&side.rateClock, ticks);
	unsigned const n = with.chip ? notes.count - 1 : (unsigned) plain;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	if (with.chip) {
		arcStreamMix(&notes, sums, n);
	}
	arcStreamMix(&voices[0], sums, n);
	arcStreamMix(&voices[1], sums, n);

	int64_t const chip = arcClockFrame(&side.chipClock, ticks), oki = arcClockFrame(&side.okiClock, ticks), own = arcClockFrame(&side.clock, ticks);
	side.opmAt -= with.chip == TP2_2151 ? chip : 0;
	ym3812Frame(&opl, with.chip == TP2_3812 ? chip : 0);
	ymz280bFrame(&pcm, with.chip == TP2_280B ? chip : 0);
	side.oki[0].at -= samples[0].size ? oki : 0, side.oki[1].at -= samples[1].size ? oki : 0;
	if (isV25()) {
		necFrame(own);
	} else if (isHd()) {
		arcZ180Frame(&hd, own);
	} else if (with.side != TP2_ALONE) {
		arcZ80Frame(&side.z80, own);
	}
	return n;
}
