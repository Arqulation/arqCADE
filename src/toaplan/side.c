/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "side.h"
#include "../ym2203.h"
#include "../ym3526.h"
#include "../ym3812.h"

#include "msm6295.h"
#include "opm.h"

#include <string.h>

#define OPM_NAME(x) sideOpm##x
#include "opm.inc"

enum { OPM_SAMPLE = 64, PLAIN_RATE = 48000, LEAST_RATE = 40000, MOST_BEHIND = 200000 };
enum { DROP_TAKES = 6 };     // the MSM5205's clocks from its VCK to when it takes the nibble
enum { BY_CHIP = 1, BY_COMMAND = 2, CHIP_VECTOR = 0xD7, COMMAND_VECTOR = 0xDF };  // (RST 10h and 18h)

struct Oki {
	struct Msm6295 chip;
	int64_t at;              // how far it has run, in its clocks
};
static struct {
	struct ArcZ80 z80;
	struct ArcClock clock, chipClock, psgClock, okiClock[2], rateClock, dropClock, beatClock;
	struct Oki oki[2];
	int64_t opmAt;
	int64_t dropAt;          // when the MSM5205 takes its next nibble, in its clocks
	int64_t beatAt;          // which of the interrupts a second comes next
	uint8_t command, answer;
	uint8_t waits;           // the command hasn't been taken yet
	uint8_t asked;           // for an interrupt, by the board
	uint8_t serves;          // Seibu's: BY_CHIP and BY_COMMAND, the interrupts that the Z80 is at
	uint8_t spare[3];
} side;
static struct Opm opm;
static struct Ym2203 opn[2];
static struct Ym3812 opl;
static struct Ym3526 oldOpl;
static struct Psg psg[2];
static struct ArcStream notes[2], tones[2], voices[2], drops;
struct ArcZ80Bus sideBus;
uint8_t sideRam[SIDE_RAM];

static struct Side with;
static struct {
	const uint8_t* data;
	uint32_t size;
} samples[2];
static bool plain;           // the mix has a rate of its own, not the FM chip's

// --- The chips ---

static uint8_t okiByte(const struct Oki* o, uint32_t at) {
	unsigned const n = (unsigned) (o - side.oki);
	uint32_t const place = with.place ? with.place(n, at) : at;
	return place < samples[n].size ? samples[n].data[place] : 0;
}
#define MSM6295_NAME(x) sideMsm##x
#define MSM6295_BUS const struct Oki
#define MSM6295_ROM(m, s, a) okiByte((m), (a))
#define MSM6295_ONE_BYTE !arcMameLike  // (MAME's doesn't)
#include "msm6295.inc"

void sideOkiTo(uint64_t ticks, unsigned n) {
	static int32_t out[256];
	struct Oki* const o = &side.oki[n];
	if (!with.oki[n].tag) {
		return;
	}
	int64_t const each = sideMsmDivider(&o->chip), clock = arcCycles(&side.okiClock[n], ticks);
	while (o->at + each <= clock) {
		int64_t const due = (clock - o->at) / each;
		unsigned const some = due < 256 ? (unsigned) due : 256;
		if (!sideMsmRun(o, &o->chip, out, some)) {
			memset(out, 0, some * sizeof(out[0]));
		}
		for (unsigned i = 0; i < some; i++) {
			arcStreamAdd(&voices[n], with.stereo && !with.both && n ? 0 : out[i], with.stereo && !with.both && !n ? 0 : out[i]);
		}
		o->at += some * each;
	}
}

static void opmTo(int64_t clock) {
	static int16_t out[2 * 1024];
	while (side.opmAt < clock) {
		int64_t const some = clock - side.opmAt < 1000 * OPM_SAMPLE ? clock - side.opmAt : 1000 * OPM_SAMPLE;
		unsigned const n = sideOpmRun(&opm, (uint32_t) some, out);
		for (unsigned i = 0; i < n; i++) {
			int32_t const left = out[2 * i], right = out[2 * i + 1];
			arcStreamAdd(&notes[0], left + (with.stereo ? 0 : right), right + (with.stereo ? 0 : left));
		}
		side.opmAt += some;
	}
}

static void chipTo(uint64_t ticks, unsigned n) {
	int64_t const clock = arcCycles(&side.chipClock, ticks);
	switch (with.chip) {
	case SIDE_2151: opmTo(clock); break;
	case SIDE_2203: ym2203To(&opn[n], clock, &notes[n], &tones[n]); break;
	case SIDE_3812: ym3812To(&opl, clock, &notes[0]); break;
	case SIDE_3526: ym3526To(&oldOpl, clock, &notes[0]); break;
	default: break;
	}
}

// The line of a chip's timers as it is now, and when it may change next, in the chip's clocks
static bool chipAsks(unsigned n, int64_t* next) {
	uint32_t const left = with.chip == SIDE_2151 ? sideOpmNextIrq(&opm) : 0;
	switch (with.chip) {
	case SIDE_2151: *next = left == UINT32_MAX ? INT64_MAX : side.opmAt + left; return !left;
	case SIDE_2203: *next = ym2203Next(&opn[n]); return ym2203Irq(&opn[n]);
	case SIDE_3812: *next = ym3812Next(&opl); return ym3812Irq(&opl);
	case SIDE_3526: *next = ym3526Next(&oldOpl); return ym3526Irq(&oldOpl);
	default: *next = INT64_MAX; return false;
	}
}

static void timersSet(void) {
	int64_t next = INT64_MAX;
	bool asks = false;
	if (with.line) {
		asks = chipAsks(0, &next);
		with.line(asks, next == INT64_MAX ? INT64_MAX : (int64_t) arcTicks(&side.chipClock, next));
		asks = false, next = INT64_MAX;
	}
	for (unsigned n = 0; n < with.asks; n++) {
		int64_t at;
		asks |= chipAsks(n, &at);
		next = at < next ? at : next;
	}
	if (with.latch == SIDE_SEIBU) {
		bool const command = side.waits && !(side.serves & BY_COMMAND);
		side.z80.irq = command || (asks && !(side.serves & BY_CHIP));
		side.z80.vector = command ? COMMAND_VECTOR : CHIP_VECTOR;
	} else {
		side.z80.irq = asks || side.asked || (with.latch == SIDE_INT && side.waits);
	}
	side.z80.event = asks || next == INT64_MAX ? INT64_MAX : arcCycles(&side.clock, arcTicks(&side.chipClock, next)) + 1;  // (never before it)
	if (with.dropHertz) {
		int64_t const drop = arcCycles(&side.clock, arcTicks(&side.dropClock, side.dropAt)) + 1;
		side.z80.event = drop < side.z80.event ? drop : side.z80.event;
	}
	if (with.beats) {
		int64_t const beat = arcCycles(&side.clock, arcTicks(&side.beatClock, side.beatAt)) + 1;
		side.z80.event = beat < side.z80.event ? beat : side.z80.event;
	}
}

static void beatsTo(uint64_t ticks) {
	int64_t const beat = with.beats ? arcCycles(&side.beatClock, ticks) : INT64_MIN;
	if (side.beatAt <= beat) {
		side.asked = 1, side.beatAt = beat + 1;
	}
}

static void dropsTo(uint64_t ticks) {
	int64_t const clock = with.dropHertz ? arcCycles(&side.dropClock, ticks) : INT64_MIN;
	for (; side.dropAt <= clock; side.dropAt += with.dropClocks) {
		int const level = with.drop();
		arcStreamAdd(&drops, level, level);
	}
}

static void event(int64_t now) {
	dropsTo(arcTicks(&side.clock, now));
	beatsTo(arcTicks(&side.clock, now));
	for (unsigned n = 0; n < with.asks; n++) {
		chipTo(arcTicks(&side.clock, now), n);
	}
	timersSet();
}

static void acknowledge(void) {
	side.asked = 0;
	if (with.latch == SIDE_SEIBU) {
		bool const command = side.z80.vector == COMMAND_VECTOR;
		side.serves |= command ? BY_COMMAND : BY_CHIP;
		side.waits = command ? 0 : side.waits;
	}
	timersSet();
}

void sideServed(bool command) {
	side.serves &= (uint8_t) ~(command ? BY_COMMAND : BY_CHIP);
	timersSet();
}

void sideLook(uint64_t ticks) {
	chipTo(ticks, 0);
	timersSet();
}

uint8_t sideChipRead(uint64_t ticks, unsigned n, unsigned port) {
	chipTo(ticks, n);
	switch (with.chip) {
	case SIDE_2151: return port ? sideOpmStatus(&opm, 0) : 0xFF;
	case SIDE_2203: {
		uint8_t const at = opn[n].address;
		bool const pins = port && with.pins && (at & 0xFE) == 0x0E && !(opn[n].psg.regs[7] >> (6 + (at & 1)) & 1);
		uint8_t const data = pins ? with.pins(n, at & 1) : ym2203Read(&opn[n], port, arcCycles(&side.chipClock, ticks));
		timersSet();
		return data;
	}
	case SIDE_3812: {
		uint8_t const data = ym3812Read(&opl, port);
		timersSet();
		return data;
	}
	case SIDE_3526: {
		uint8_t const data = ym3526Read(&oldOpl, port);
		timersSet();
		return data;
	}
	default: return 0;
	}
}

void sideChipWrite(uint64_t ticks, unsigned n, unsigned port, uint8_t data) {
	chipTo(ticks, n);
	if (with.chip == SIDE_2151 && port) {
		sideOpmWrite(&opm, data);
	} else if (with.chip == SIDE_2151) {
		sideOpmAddress(&opm, data);
	} else if (with.chip == SIDE_2203) {
		uint8_t const at = opn[n].address;
		ym2203Write(&opn[n], port, data, arcCycles(&side.chipClock, ticks));
		if (port && with.pinned && (at & 0xFE) == 0x0E && opn[n].psg.regs[7] >> (6 + (at & 1)) & 1) {
			with.pinned(n, at & 1, data);
		}
	} else if (with.chip == SIDE_3812) {
		ym3812Write(&opl, port, data);
	} else if (with.chip == SIDE_3526) {
		ym3526Write(&oldOpl, port, data);
	}
	timersSet();
}

static void psgBring(uint64_t ticks, unsigned n) {
	psgTo(&psg[n], &with.psg[n], arcCycles(&side.psgClock, ticks), &tones[n]);
}

uint8_t sidePsgRead(uint64_t ticks, unsigned n) {
	psgBring(ticks, n);
	return psgRead(&psg[n], &with.psg[n]);
}

void sidePsgWrite(uint64_t ticks, unsigned n, bool address, uint8_t data) {
	if (address) {
		psgAddress(&psg[n], data);
	} else {
		psgBring(ticks, n);
		psgWrite(&psg[n], &with.psg[n], data);
	}
}

uint8_t sideOkiRead(uint64_t ticks, unsigned n) {
	sideOkiTo(ticks, n);
	return sideMsmRead(&side.oki[n].chip);
}

void sideOkiWrite(uint64_t ticks, unsigned n, uint8_t data) {
	sideOkiTo(ticks, n);
	sideMsmWrite(&side.oki[n], &side.oki[n].chip, data);
}

// --- The Z80 ---

uint64_t sideNow(void) {
	return arcTicks(&side.clock, arcZ80Now());
}

void sideTo(uint64_t ticks) {
	if (with.hertz) {
		arcZ80Run(&side.z80, &sideBus, arcCycles(&side.clock, ticks));
	}
}

void sideAsk(uint64_t ticks) {
	sideTo(ticks);
	side.asked = 1;
	timersSet();
}

void sideNmi(void) {
	side.z80.nmi = 1;
}

void sideHold(uint64_t ticks, bool held) {
	sideTo(ticks);
	if (side.z80.held && !held) {
		arcZ80Reset(&side.z80);
	}
	side.z80.held = held;
}

static void chipsPower(void) {
	if (with.chip == SIDE_2151) {
		memset(&opm, 0, sizeof(opm));
		sideOpmPower(&opm);
		sideOpmReset(&opm);
	}
	for (unsigned n = 0; n < 2; n++) {
		if (with.chip == SIDE_2203) {
			ym2203Power(&opn[n]);
		}
		psgPower(&psg[n]);
		sideMsmPower(&side.oki[n].chip, with.oki[n].fast);
	}
	ym3812Power(&opl);
	ym3526Power(&oldOpl);
}

void sideReset(uint64_t ticks) {
	sideTo(ticks);
	for (unsigned n = 0; n < 2; n++) {
		sideOkiTo(ticks, n);
		if (n < with.chips) {
			chipTo(ticks, n);
		}
		if (n < with.psgs) {
			psgBring(ticks, n);
		}
	}
	if (with.chip == SIDE_2151) {
		sideOpmReset(&opm);
	}
	int64_t const oplAt = opl.at, oldAt = oldOpl.at;
	ym3812Power(&opl);
	ym3526Power(&oldOpl);
	opl.at = oplAt, oldOpl.at = oldAt;
	for (unsigned n = 0; n < 2; n++) {
		int64_t const at = psg[n].at;
		if (with.chip == SIDE_2203) {
			ym2203Reset(&opn[n]);
		}
		psgPower(&psg[n]);
		psg[n].at = at;
		sideMsmReset(&side.oki[n].chip);
	}
	side.waits = side.asked = side.serves = 0;
	if (with.hertz) {
		arcZ80Reset(&side.z80);
	}
	timersSet();
}

void sideCommand(uint64_t ticks, uint8_t data) {
	sideTo(ticks);
	side.command = data;
	side.z80.nmi |= with.latch == SIDE_PULSE || (with.latch == SIDE_NMI && !side.waits);
	side.waits = 1;
	timersSet();
}

uint8_t sideTake(void) {
	side.waits = 0;
	timersSet();
	return side.command;
}

bool sideWaits(uint64_t ticks) {
	sideTo(ticks);
	return side.waits;
}

void sideAnswer(uint8_t data) {
	side.answer = data;
}

uint8_t sideAnswered(uint64_t ticks) {
	sideTo(ticks);
	return side.answer;
}

// --- All of it ---

static unsigned sampleClocks(void) {
	return with.chip == SIDE_2151 ? OPM_SAMPLE : with.chip == SIDE_2203 ? YM2203_FM : YM3812_SAMPLE;
}

static void clocksSet(void) {
	side.clock.hertz = with.hertz, side.chipClock.hertz = with.chipHertz, side.psgClock.hertz = with.psgHertz / PSG_CLOCKS;
	side.okiClock[0].hertz = with.oki[0].hertz, side.okiClock[1].hertz = with.oki[1].hertz, side.rateClock.hertz = with.rate;
	side.dropClock.hertz = with.dropHertz, side.beatClock.hertz = with.beats, side.dropClock.base = side.beatClock.base = with.ticks;
	side.clock.base = side.chipClock.base = side.psgClock.base = side.okiClock[0].base = side.okiClock[1].base = side.rateClock.base = with.ticks;
}

static uint8_t nothing(uint16_t address) {
	(void) address;
	return 0;
}

static void nowhere(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

bool sideLoad(const struct Side* s) {
	with = *s;
	for (unsigned n = 0; n < 2; n++) {
		const struct ArcMemory* const m = with.oki[n].tag ? arcMemory(with.oki[n].tag) : NULL;
		if (with.oki[n].tag && !m) {
			return false;
		}
		samples[n].data = m ? m->data : NULL, samples[n].size = m ? (uint32_t) m->size : 0;
	}
	memset(&sideBus, 0, sizeof(sideBus));
	sideBus.readOther = nothing, sideBus.writeOther = nowhere, sideBus.event = event, sideBus.acknowledge = acknowledge;
	with.rate = with.rate ? with.rate : PLAIN_RATE;
	plain = !with.chip || with.chipHertz / sampleClocks() < LEAST_RATE;
	arcOutput.soundRate = plain ? with.rate : (double) with.chipHertz / sampleClocks();

	arcStatePart(&side, sizeof(side), NULL);
	arcStatePart(sideRam, sizeof(sideRam), NULL);
	if (with.chip == SIDE_2151) {
		arcStatePart(&opm, sizeof(opm), NULL);
	} else if (with.chip == SIDE_3812) {
		arcStatePart(&opl, sizeof(opl), NULL);
	} else if (with.chip == SIDE_3526) {
		arcStatePart(&oldOpl, sizeof(oldOpl), NULL);
	}
	for (unsigned n = 0; n < 2; n++) {
		if (n < with.chips) {
			arcStreamPart(&notes[n]);
		}
		if (n < with.chips && with.chip == SIDE_2203) {
			arcStatePart(&opn[n], sizeof(opn[n]), NULL);
		}
		if (n < with.psgs) {
			arcStatePart(&psg[n], sizeof(psg[n]), NULL);
		}
		if (n < with.psgs || (n < with.chips && with.chip == SIDE_2203)) {
			arcStreamPart(&tones[n]);
		}
		if (with.oki[n].tag) {
			arcStreamPart(&voices[n]);
		}
	}
	if (with.dropHertz) {
		arcStreamPart(&drops);
	}
	return true;
}

void sidePower(void) {
	double const mix = arcOutput.soundRate;
	memset(&side, 0, sizeof(side));
	memset(sideRam, 0, sizeof(sideRam));
	clocksSet();
	arcZ80Power(&side.z80);
	chipsPower();
	for (unsigned n = 0; n < 2; n++) {
		arcStreamSet(&notes[n], with.chip ? (double) with.chipHertz / sampleClocks() : mix, mix, with.gain);
		arcStreamSet(&tones[n], n < with.psgs ? (double) with.psgHertz / PSG_CLOCKS / with.psg[n].steps : with.chip == SIDE_2203 ? (double) with.chipHertz / YM2203_PSG : mix,
			mix, with.psgGain);
		arcStreamSet(&voices[n], with.oki[n].tag ? (double) with.oki[n].hertz / sideMsmDivider(&side.oki[n].chip) : mix, mix, with.oki[n].gain * 16);
	}
	arcStreamSet(&drops, with.dropHertz ? (double) with.dropHertz / with.dropClocks : mix, mix, with.dropGain * 8);
	side.dropAt = with.dropClocks + DROP_TAKES, side.beatAt = 1;
	timersSet();
}

static int64_t near(int64_t at) {
	return at < -MOST_BEHIND || at > MOST_BEHIND ? 0 : at;
}

void sideLoaded(void) {
	struct ArcClock* const clocks[8] = { &side.clock, &side.chipClock, &side.psgClock, &side.okiClock[0], &side.okiClock[1], &side.rateClock, &side.dropClock,
		&side.beatClock };
	for (unsigned i = 0; i < 8; i++) {
		clocks[i]->rest %= with.ticks;
	}
	clocksSet();
	side.waits &= 1, side.asked &= 1, side.serves &= BY_CHIP | BY_COMMAND;
	side.opmAt = near(side.opmAt), side.dropAt = near(side.dropAt), side.beatAt = near(side.beatAt);
	arcStreamLoaded(&drops);
	if (with.chip == SIDE_2151) {
		sideOpmLoaded(&opm);
	} else if (with.chip == SIDE_3812) {
		ym3812Loaded(&opl);
	} else if (with.chip == SIDE_3526) {
		ym3526Loaded(&oldOpl);
	}
	for (unsigned n = 0; n < 2; n++) {
		if (n < with.chips && with.chip == SIDE_2203) {
			ym2203Loaded(&opn[n]);
		}
		if (n < with.psgs) {
			psgLoaded(&psg[n]);
		}
		sideMsmLoaded(&side.oki[n].chip);
		side.oki[n].at = near(side.oki[n].at);
		arcStreamLoaded(&notes[n]);
		arcStreamLoaded(&tones[n]);
		arcStreamLoaded(&voices[n]);
	}
	if (with.hertz) {
		arcZ80Loaded(&side.z80);
	}
}

unsigned sideFrame(uint32_t ticks, int32_t* sums) {
	sideTo(ticks);
	for (unsigned n = 0; n < 2; n++) {
		if (n < with.chips) {
			chipTo(ticks, n);
		}
		if (n < with.psgs) {
			psgBring(ticks, n);
		}
		sideOkiTo(ticks, n);
	}
	dropsTo(ticks);
	beatsTo(ticks);
	int64_t const own = arcClockFrame(&side.rateClock, ticks);
	unsigned const n = plain ? (unsigned) own : notes[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	for (unsigned i = 0; i < 2; i++) {
		if (i < with.chips) {
			arcStreamMix(&notes[i], sums, n);
		}
		if (i < with.psgs || (i < with.chips && with.chip == SIDE_2203)) {
			arcStreamMix(&tones[i], sums, n);
		}
		if (with.oki[i].tag) {
			arcStreamMix(&voices[i], sums, n);
		}
	}
	if (with.dropHertz) {
		arcStreamMix(&drops, sums, n);
		side.dropAt -= arcClockFrame(&side.dropClock, ticks);
	}
	if (with.beats) {
		side.beatAt -= arcClockFrame(&side.beatClock, ticks);
	}

	int64_t const chip = arcClockFrame(&side.chipClock, ticks), steps = arcClockFrame(&side.psgClock, ticks), z80 = arcClockFrame(&side.clock, ticks);
	side.opmAt -= with.chip == SIDE_2151 ? chip : 0;
	ym3812Frame(&opl, with.chip == SIDE_3812 ? chip : 0);
	ym3526Frame(&oldOpl, with.chip == SIDE_3526 ? chip : 0);
	for (unsigned i = 0; i < 2; i++) {
		int64_t const clocks = arcClockFrame(&side.okiClock[i], ticks);
		side.oki[i].at -= with.oki[i].tag ? clocks : 0;
		if (i < with.chips && with.chip == SIDE_2203) {
			ym2203Frame(&opn[i], chip);
		}
		if (i < with.psgs) {
			psgFrame(&psg[i], steps);
		}
	}
	if (with.hertz) {
		arcZ80Frame(&side.z80, z80);
	}
	return n;
}
