/* Copyright (c) Aaron Giles, Mike Harris, Quench
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's bally/midway_sound.cpp, bally/csd.cpp and shared/ballysound.cpp (BSD-3-Clause). */

#include "midwaysound.h"
#include "../board.h"
#include "../cpu6801.h"
#include "../cpu6809.h"
#include "../dac.h"
#include "../filter.h"
#include "../pia.h"
#include "../psg.h"
#include "../tms5220.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SSIO, SQUEAK, GOOD, TALK, CPUS };                       // the processors: both boards with a 68000 are never there at once
enum { SQUEAK_PIA, GOOD_PIA, TALK_PIA, TALK_WORDS, PIAS };     // TALK_WORDS: the one that leads to the TMS5200
enum { DAC_SQUEAK, DAC_GOOD, DAC_TALK, DACS };
enum {
	SSIO_HERTZ = 2000000, SQUEAK_HERTZ = 2000000, GOOD_HERTZ = 8000000, TALK_CRYSTAL = 3579545, WORDS_HERTZ = 640000, BEATS = 50000,
	PSG_STEPS = 4, DAC_RATE = 62500, TALK_STEPS = 16, FILLS = 4096,
};
#define NEVER INT64_MAX

static struct {
	struct ArcZ80 ssio;
	struct Arc6809 squeak;
	struct Arc68k good;
	struct Arc6801 talk;
	struct Psg psg[2];
	struct Tms5220 words;
	struct ArcClock wordsClock;
	struct Pia pia[PIAS];
	struct ArcDac dac[DACS];
	struct ArcPole pole[2];
	struct ArcPair pair[2][2];
	struct Later later;
	int64_t beat;                  // when the Super Sound I/O's counter next counts
	int64_t early[CPUS];           // how far each processor's first cycle lies before the frame's start, in units
	int64_t fine;                  // midwayFineUntil
	uint8_t ram[0x800], talkRam[0x80];
	_Alignas(2) uint8_t goodRam[0x1000];
	uint8_t data[4], command[PIAS];  // from the game
	uint8_t status[MIDWAY_BOARDS];
	uint8_t count;                 // of the beats
	uint8_t duty[2][3], muted, psgRest;
	uint8_t asks[PIAS];
	uint8_t strobes;
	uint8_t spare[2];
	uint16_t dacs[2];              // the ten bits of each
} s;
int64_t midwayFineUntil;

static struct {
	struct MidwayWiring w;
	int64_t cycle[CPUS];
	const uint8_t* rom[CPUS];
	uint8_t loud[16];              // how long a voice is let through, of 160, for each number
} hw;
static struct ArcZ80Bus ssioBus;
static struct Arc6809Bus squeakBus;
static struct Arc68kBus goodBus;
static struct Arc6801Bus talkBus;
static struct ArcStream sides[2], voices[DACS], speech;
static struct ArcStream raw;                                       // what a DAC gives before the filters: emptied at once
static unsigned running = CPUS;

static bool has(enum MidwayBoard board) {
	return hw.w.boards >> board & 1;
}

// --- Time ---

static int64_t clockOf(unsigned cpu) {
	return cpu == SSIO ? s.ssio.clock : cpu == SQUEAK ? s.squeak.clock : cpu == GOOD ? s.good.clock : s.talk.clock;
}

static int64_t clockNow(unsigned cpu) {                            // of one that may be running
	return running != cpu ? clockOf(cpu) : cpu == SSIO ? arcZ80Now() : cpu == GOOD ? arc68kNow() : clockOf(cpu);
}

static int64_t unitsOf(unsigned cpu, int64_t clock) {
	int64_t const at = clock * hw.cycle[cpu] - s.early[cpu];
	return at > 0 ? at : 0;
}

static void stop(void) {                                           // whoever runs lets the others come to its time
	switch (running) {
	case SSIO: arcZ80Stop(); break;
	case SQUEAK: arc6809Stop(); break;
	case GOOD: arc68kStop(); break;
	case TALK: arc6801Stop(); break;
	}
}

static void fine(int64_t from, unsigned microseconds) {
	int64_t const until = from + hw.w.units / 1000000 * microseconds;
	s.fine = midwayFineUntil = until > s.fine ? until : s.fine;
}

// --- Super Sound I/O ---

static int32_t through(void* of, const int32_t level[3]) {
	const uint8_t* const duty = of;
	return s.muted ? 0 : (level[0] * hw.loud[duty[0]] + level[1] * hw.loud[duty[1]] + level[2] * hw.loud[duty[2]]) / 160;
}

static const struct PsgWiring psgWiring = { .steps = PSG_STEPS };

static void psgsTo(int64_t clock) {
	for (unsigned i = 0; i < 2; i++) {
		psgToThrough(&s.psg[i], &psgWiring, (clock + s.psgRest) / PSG_CLOCKS, &sides[i], through, s.duty[i]);
	}
}

static void pins(unsigned which, unsigned port, uint8_t data) {    // four bits for each voice
	s.duty[which][port ? 2 : 0] = data & 15;
	if (!port) {
		s.duty[which][1] = data >> 4;
	} else if (which) {
		s.muted = data >> 7;
	}
}

static void pinsSet(unsigned which) {                              // (a port that the chip only listens to is pulled up)
	uint8_t const how = s.psg[which].chip.regs[7];
	for (unsigned port = 0; port < 2; port++) {
		pins(which, port, how >> (6 + port) & 1 ? s.psg[which].chip.regs[14 + port] : 0xFF);
	}
}

static uint8_t ssioRead(uint16_t at) {
	switch (at >> 12) {
	case 0x8: return s.ram[at & 0x3FF];
	case 0x9: return s.data[at & 3];
	case 0xA: case 0xB:
		if ((at & 3) != 1) {
			return 0xFF;
		}
		psgsTo(arcZ80Now());
		return psgRead(&s.psg[at >> 12 & 1], &psgWiring);
	case 0xE: s.count = 0, s.ssio.irq = 0; return 0xFF;
	case 0xF: return (uint8_t) *arcPort("ssio:DIP");
	default: return 0xFF;
	}
}

static void ssioWrite(uint16_t at, uint8_t data) {
	switch (at >> 12) {
	case 0x8: s.ram[at & 0x3FF] = data; break;
	case 0xA: case 0xB: {
		unsigned const which = at >> 12 & 1;
		if (!(at & 3)) {
			psgAddress(&s.psg[which], data);
		} else if ((at & 3) == 2) {
			psgsTo(arcZ80Now());
			psgWrite(&s.psg[which], &psgWiring, data);
			pinsSet(which);
		}
		break;
	}
	case 0xC: s.status[MIDWAY_SSIO] = data; break;
	}
}

// --- The DAC of ten bits, whose upper eight and lower two a PIA's ports hold ---

static void dacTo(unsigned which, int64_t clock) {
	unsigned const steps = (which == DAC_GOOD ? GOOD_HERTZ : SQUEAK_HERTZ) / DAC_RATE;
	raw.count = 0;
	arcDacTo(&s.dac[which], steps, clock, &raw);
	struct ArcPoleOf const first = { -104612987, 0, 163822469 };   // 4,912 Hz, then 5,311 Hz and 5,405 Hz, each turning it over
	struct ArcPairOf const second = { -16127520, -399039629, 195114254 }, third = { -13675125, -325126925, 111391967 };
	for (uint32_t i = 0; i < raw.count; i++) {
		int32_t level = raw.left[i];
		if (which == DAC_SQUEAK || !has(MIDWAY_DELUXE)) {
			level = arcPole(&s.pole[which], &first, level);
			level = arcPair(&s.pair[which][1], &third, arcPair(&s.pair[which][0], &second, level));
		}
		arcStreamAdd(&voices[which], level, level);
	}
}

static void dacOut(unsigned which, unsigned port, uint8_t data) {
	uint16_t const before = s.dacs[which], now = (uint16_t) (port ? (before & 0x3FC) | data >> 6 : (before & 3) | data << 2);
	unsigned const cpu = which == DAC_GOOD ? GOOD : SQUEAK;
	if (now != before) {
		dacTo(which, clockNow(cpu));
		s.dacs[which] = now;
		int16_t const level = (int16_t) ((now - 0x200) * 64);
		arcDacLevels(&s.dac[which], level, level);
	}
}

static uint8_t swapped(unsigned at) {                              // (its address lines are crossed)
	return (uint8_t) ((at << 1 & 2) | (at >> 1 & 1));
}

// --- Turbo Cheap Squeak ---

static uint8_t squeakIn(unsigned port) {
	return port ? s.command[SQUEAK_PIA] : 0xFF;
}

static void squeakOut(unsigned port, uint8_t data, uint8_t driven) {
	dacOut(DAC_SQUEAK, port, port ? data & driven : data);
	if (port) {
		s.status[MIDWAY_SQUEAK] = (data & driven) >> 4 & 3;
	}
}

static void squeakAsks(void) {
	s.squeak.irq = piaAsks(&s.pia[SQUEAK_PIA], 0) || piaAsks(&s.pia[SQUEAK_PIA], 1);
	if (s.asks[SQUEAK_PIA] != s.squeak.irq) {
		s.asks[SQUEAK_PIA] = s.squeak.irq;
		stop();
	}
}
static const struct PiaBus squeakPia = { squeakIn, squeakOut, NULL, squeakAsks, false };

static uint8_t squeakRead(uint16_t at) {
	return at >> 14 == 1 ? piaRead(&s.pia[SQUEAK_PIA], &squeakPia, swapped(at & 3)) : 0xFF;
}

static void squeakWrite(uint16_t at, uint8_t data) {
	if (at >> 14 == 1) {
		piaWrite(&s.pia[SQUEAK_PIA], &squeakPia, swapped(at & 3), data);
	}
}

// --- Sounds Good and Cheap Squeak Deluxe ---

static uint8_t goodIn(unsigned port) {
	return port ? s.command[GOOD_PIA] : 0xFF;
}

static void goodOut(unsigned port, uint8_t data, uint8_t driven) {
	if (port) {
		uint8_t* const status = &s.status[has(MIDWAY_GOOD) ? MIDWAY_GOOD : MIDWAY_DELUXE];
		uint8_t const told = driven >> 4 & 3;
		*status = (uint8_t) ((*status & ~told) | (data >> 4 & told));
	}
	dacOut(DAC_GOOD, port, port ? data & driven : data);
}

static void goodAsks(void) {
	uint8_t const asks = piaAsks(&s.pia[GOOD_PIA], 0) || piaAsks(&s.pia[GOOD_PIA], 1);
	if (s.asks[GOOD_PIA] != asks) {
		s.asks[GOOD_PIA] = asks;
		arc68kIrq(&s.good, asks ? 4 : 0);
		stop();
	}
}
static const struct PiaBus goodPia = { goodIn, goodOut, NULL, goodAsks, false };

static bool isGoodPia(uint32_t at) {
	return has(MIDWAY_GOOD) ? (at & 0x70008) == 0x60000 : (at & 0x1C000) == 0x18000;
}

static uint16_t goodRead(uint32_t at, uint16_t mask) {
	unsigned data = 0xFFFF;
	if (isGoodPia(at)) {
		if (mask & 0xFF00) {
			data = (data & 0xFF) | (unsigned) piaRead(&s.pia[GOOD_PIA], &goodPia, swapped(at >> 1 & 3)) << 8;
		}
		if (mask & 0x00FF && has(MIDWAY_DELUXE)) {
			data = (data & 0xFF00) | piaRead(&s.pia[GOOD_PIA], &goodPia, swapped(at >> 1 & 3));
		}
	}
	return (uint16_t) data;
}

static void goodWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (isGoodPia(at)) {
		if (mask & 0xFF00) {
			piaWrite(&s.pia[GOOD_PIA], &goodPia, swapped(at >> 1 & 3), (uint8_t) (data >> 8));
		}
		if (mask & 0x00FF && has(MIDWAY_DELUXE)) {
			piaWrite(&s.pia[GOOD_PIA], &goodPia, swapped(at >> 1 & 3), (uint8_t) data);
		}
	}
}

// --- Squawk & Talk ---

static const struct Tms5220Wiring wordsWiring = { .kind = TI_5200 };

static void talkAsks(void) {
	uint8_t asks = 0;
	for (unsigned i = TALK_PIA; i <= TALK_WORDS; i++) {
		asks |= piaAsks(&s.pia[i], 0) || piaAsks(&s.pia[i], 1);
	}
	if (s.asks[TALK_PIA] != asks) {
		s.asks[TALK_PIA] = asks;
		arc6801Line(&s.talk, asks);
		stop();
	}
}

static uint8_t numberIn(unsigned port) {
	return port ? 0 : (uint8_t) (~s.command[TALK_PIA] & 0x1F);
}
static const struct PiaBus numberPia = { numberIn, NULL, NULL, talkAsks, false };

static void wordsTo(int64_t units) {
	tms5220To(&s.words, &wordsWiring, arcCycles(&s.wordsClock, (uint64_t) (units > 0 ? units : 0)), &speech);
}

static uint8_t wordsIn(unsigned port) {
	return port ? 0 : tms5220Read(&s.words);
}

static void wordsOut(unsigned port, uint8_t data, uint8_t driven) {
	if (!port) {
		tms5220Write(&s.words, &wordsWiring, data);
	} else {                                                      // its two strobes, one after the other
		uint8_t const pinsNow = data & driven, read = pinsNow & 1 ? TMS5220_RS : 0, write = pinsNow & 2 ? TMS5220_WS : 0;
		tms5220Strobes(&s.words, (s.strobes & TMS5220_WS) | read);
		tms5220Strobes(&s.words, write | read);
		s.strobes = write | read;
	}
}
static const struct PiaBus wordsPia = { wordsIn, wordsOut, NULL, talkAsks, false };

static void wordsLines(void) {
	piaSecond(&s.pia[TALK_WORDS], &wordsPia, 0, !tms5220Ready(&s.words));
	piaFirst(&s.pia[TALK_WORDS], &wordsPia, 1, !tms5220Irq(&s.words));
}

static bool isTalkPia(uint16_t at) {
	return (at & 0xB080) == 0x0080;
}

static uint8_t talkRead(uint16_t at) {
	if (!isTalkPia(at)) {
		return 0xFF;
	} else if (!(at & 0x10)) {
		return piaRead(&s.pia[TALK_PIA], &numberPia, at & 3);
	}
	wordsTo(unitsOf(TALK, s.talk.clock));
	wordsLines();
	uint8_t const data = piaRead(&s.pia[TALK_WORDS], &wordsPia, at & 3);
	wordsLines();
	return data;
}

static void talkWrite(uint16_t at, uint8_t data) {
	if ((at & 0xBF00) == 0x1000) {
		arcDacTo(&s.dac[DAC_TALK], TALK_STEPS, s.talk.clock, &voices[DAC_TALK]);
		arcDacWrite(&s.dac[DAC_TALK], data);
	} else if (isTalkPia(at)) {
		if (!(at & 0x10)) {
			piaWrite(&s.pia[TALK_PIA], &numberPia, at & 3, data);
			return;
		}
		wordsTo(unitsOf(TALK, s.talk.clock));
		wordsLines();
		piaWrite(&s.pia[TALK_WORDS], &wordsPia, at & 3, data);
		wordsLines();
	}
}

// --- From the game ---

enum What { DATA0, DATA3 = DATA0 + 3, SQUEAK_NUMBER, GOOD_NUMBER, GOOD_HELD, DELUXE_ASKS, TALK_NUMBER, TALK_ASKS };

void midwayWrite(enum MidwayBoard board, unsigned offset, uint8_t data, int64_t at) {
	switch (board) {
	case MIDWAY_SSIO: laterAdd(&s.later, at, DATA0 + (offset & 3), data); break;
	case MIDWAY_SQUEAK: laterAdd(&s.later, at, SQUEAK_NUMBER, data); break;
	case MIDWAY_GOOD: laterAdd(&s.later, at, GOOD_NUMBER, data); break;
	case MIDWAY_DELUXE: s.command[GOOD_PIA] = data & 15; break;     // (at once)
	case MIDWAY_TALK: laterAdd(&s.later, at, TALK_NUMBER, data); break;
	default: break;
	}
}

void midwayHold(enum MidwayBoard board, bool held, int64_t at) {
	if (board == MIDWAY_GOOD) {
		laterAdd(&s.later, at, GOOD_HELD, held);
	}
}

void midwayAsk(enum MidwayBoard board, bool asks, int64_t at) {
	laterAdd(&s.later, at, board == MIDWAY_DELUXE ? DELUXE_ASKS : TALK_ASKS, asks);
}

uint8_t midwayStatus(enum MidwayBoard board) {
	return s.status[board];
}

static void take(const struct LaterOne* one) {
	uint8_t const data = one->data;
	switch (one->what) {
	case SQUEAK_NUMBER:
		s.command[SQUEAK_PIA] = data >> 1 & 15;
		piaFirst(&s.pia[SQUEAK_PIA], &squeakPia, 0, !(data & 1));
		fine(one->at, 100);
		break;
	case GOOD_NUMBER:
		s.command[GOOD_PIA] = data >> 1 & 15;
		piaFirst(&s.pia[GOOD_PIA], &goodPia, 0, !(data & 1));
		fine(one->at, 250);
		break;
	case GOOD_HELD:
		if (s.good.held && !data) {
			arc68kReset(&s.good, &goodBus);
		}
		s.good.held = data & 1;
		break;
	case DELUXE_ASKS:
		piaFirst(&s.pia[GOOD_PIA], &goodPia, 0, !data);
		fine(one->at, 100);
		break;
	case TALK_NUMBER: s.command[TALK_PIA] = data & 15; break;
	case TALK_ASKS: piaFirst(&s.pia[TALK_PIA], &numberPia, 1, !data); break;
	default: s.data[one->what & 3] = data; break;
	}
}

// --- Turns ---

static int64_t wordsAt(void) {
	int64_t const at = has(MIDWAY_TALK) ? tms5220Next(&s.words) : NEVER;
	return at == NEVER ? at : (int64_t) arcTicks(&s.wordsClock, at);
}

int64_t midwayNext(void) {
	int64_t next = laterNext(&s.later);
	next = has(MIDWAY_SSIO) && s.beat < next ? s.beat : next;
	int64_t const words = wordsAt();
	return words < next ? words : next;
}

void midwayHappen(int64_t now) {
	running = CPUS;
	struct LaterOne one;
	while (laterTake(&s.later, now, &one)) {
		take(&one);
	}
	while (has(MIDWAY_SSIO) && s.beat <= now) {
		s.beat += hw.w.units / BEATS;
		if (!(hw.w.still >> MIDWAY_SSIO & 1)) {
			s.count = (s.count + 1) & 0x7F;
			if (!(s.count & 0x3F)) {
				s.ssio.irq = s.count >> 6;
			}
		}
	}
	for (int64_t at = wordsAt(); at <= now; at = wordsAt()) {
		wordsTo(at);
		wordsLines();
	}
}

static void runSsio(int64_t until) {
	running = SSIO;
	arcZ80Run(&s.ssio, &ssioBus, until);
	running = CPUS;
}

static void runSqueak(int64_t until) {
	running = SQUEAK;
	arc6809Run(&s.squeak, &squeakBus, until);
	running = CPUS;
}

static void runGood(int64_t until) {
	running = GOOD;
	arc68kRun(&s.good, &goodBus, until);
	running = CPUS;
}

static void runTalk(int64_t until) {
	running = TALK;
	arc6801Run(&s.talk, &talkBus, until);
	running = CPUS;
}

unsigned midwayCpus(struct TurnsCpu* cpus) {
	unsigned n = 0;
	if (has(MIDWAY_SSIO)) {
		cpus[n++] = (struct TurnsCpu) { runSsio, &s.ssio.clock, (int32_t) hw.cycle[SSIO], &s.ssio.held, (int32_t) s.early[SSIO] };
	}
	if (has(MIDWAY_GOOD) || has(MIDWAY_DELUXE)) {
		cpus[n++] = (struct TurnsCpu) { runGood, &s.good.clock, (int32_t) hw.cycle[GOOD], &s.good.held, (int32_t) s.early[GOOD] };
	}
	if (has(MIDWAY_SQUEAK)) {
		cpus[n++] = (struct TurnsCpu) { runSqueak, &s.squeak.clock, (int32_t) hw.cycle[SQUEAK], &s.squeak.held, (int32_t) s.early[SQUEAK] };
	}
	if (has(MIDWAY_TALK)) {
		cpus[n++] = (struct TurnsCpu) { runTalk, &s.talk.clock, (int32_t) hw.cycle[TALK], NULL, (int32_t) s.early[TALK] };
	}
	return n;
}

// --- The boards ---

static void loaded(void) {
	s.wordsClock.hertz = WORDS_HERTZ, s.wordsClock.base = (uint64_t) hw.w.units;
	arcZ80Loaded(&s.ssio);
	arc6809Loaded(&s.squeak);
	arc68kLoaded(&s.good);
	arc6801Loaded(&s.talk);
	for (unsigned i = 0; i < 2; i++) {
		psgLoaded(&s.psg[i]);
	}
	if (has(MIDWAY_TALK)) {
		tms5220Loaded(&s.words, &wordsWiring);
	}
	for (unsigned i = 0; i < PIAS; i++) {
		piaLoaded(&s.pia[i]);
	}
	for (unsigned i = 0; i < DACS; i++) {
		arcDacLoaded(&s.dac[i], i == DAC_TALK ? TALK_STEPS : (i == DAC_GOOD ? GOOD_HERTZ : SQUEAK_HERTZ) / DAC_RATE);
	}
	laterLoaded(&s.later);
	for (unsigned i = 0; i < CPUS; i++) {
		s.early[i] = s.early[i] < 0 || (hw.cycle[i] && s.early[i] >= hw.cycle[i]) ? 0 : s.early[i];
	}
	for (unsigned i = 0; i < 6; i++) {
		s.duty[i / 3][i % 3] &= 15;
	}
	s.beat = has(MIDWAY_SSIO) && s.beat < 0 ? 0 : s.beat;
	s.dacs[0] &= 0x3FF, s.dacs[1] &= 0x3FF;
	s.count &= 0x7F, s.muted &= 1, s.psgRest &= 7, s.strobes &= TMS5220_RS | TMS5220_WS;
	midwayFineUntil = s.fine;
}

bool midwayLoad(const struct MidwayWiring* w, char* problem, size_t size) {
	static const struct { const char* tag; enum MidwayBoard board; uint8_t cpu; uint32_t least; } roms[] = {
		{ "ssio:cpu", MIDWAY_SSIO, SSIO, 0x4000 }, { "tcs:cpu", MIDWAY_SQUEAK, SQUEAK, 0x10000 }, { "sg:cpu", MIDWAY_GOOD, GOOD, 0x40000 },
		{ "csd:cpu", MIDWAY_DELUXE, GOOD, 0x8000 }, { "snt:cpu", MIDWAY_TALK, TALK, 0xC000 },
	};
	memset(&hw, 0, sizeof(hw));
	hw.w = *w;
	for (unsigned i = 0; i < sizeof(roms) / sizeof(roms[0]); i++) {
		if (!has(roms[i].board)) {
			continue;
		}
		struct ArcMemory* const rom = arcMemory(roms[i].tag);
		if (!rom || rom->size < roms[i].least) {
			snprintf(problem, size, "this set has no program for its sound (%s)", roms[i].tag);
			return false;
		}
		if (roms[i].cpu == GOOD) {
			arcWordsToHost(rom->data, rom->size);
		}
		hw.rom[roms[i].cpu] = rom->data;
	}
	hw.cycle[SSIO] = w->units / SSIO_HERTZ, hw.cycle[SQUEAK] = w->units / SQUEAK_HERTZ, hw.cycle[GOOD] = w->units / GOOD_HERTZ;
	hw.cycle[TALK] = w->units * 4 / TALK_CRYSTAL;

	// How much of the time each voice is let through: a PROM's bits clock a counter down, 160 of them, until it has come to nothing. Without the
	// PROM, which is in a zip of its own (midssio), it is taken to be even
	uint8_t* const prom = has(MIDWAY_SSIO) ? arcChipFile("midssio", 0xE1281EE9, 0x20) : NULL;
	for (unsigned i = 0; i < 16; i++) {
		unsigned left = i, clocks = 0;
		uint8_t before = 1;
		for (; prom && clocks < 160 && left; clocks++) {
			uint8_t const now = prom[clocks / 8] >> (7 - clocks % 8) & 1;
			left -= before && !now;
			before = now;
		}
		hw.loud[15 - i] = (uint8_t) (prom ? clocks : i * 160 / 15);
	}
	free(prom);

	memset(&ssioBus, 0, sizeof(ssioBus));
	ssioBus.readOther = ssioRead, ssioBus.writeOther = ssioWrite;
	arcZ80Map(&ssioBus, 0, 0x3FFF, hw.rom[SSIO], NULL);
	memset(&squeakBus, 0, sizeof(squeakBus));
	squeakBus.readOther = squeakRead, squeakBus.writeOther = squeakWrite;
	if (has(MIDWAY_SQUEAK)) {
		for (unsigned at = 0; at < 0x4000; at += 0x800) {
			arc6809Map(&squeakBus, (uint16_t) at, (uint16_t) (at + 0x7FF), s.ram, s.ram);
		}
		arc6809Map(&squeakBus, 0x8000, 0xFFFF, hw.rom[SQUEAK] + 0x8000, NULL);
	}
	memset(&goodBus, 0, sizeof(goodBus));
	goodBus.readOther = goodRead, goodBus.writeOther = goodWrite;
	for (uint32_t page = 0; hw.rom[GOOD] && page < ARC_68K_PAGES; page++) {
		uint32_t const at = page << ARC_68K_PAGE, within = at & (has(MIDWAY_GOOD) ? 0x7FFFF : 0x1FFFF);
		if (within < roms[has(MIDWAY_GOOD) ? 2 : 3].least) {
			arc68kMap(&goodBus, at, at + 0xFFF, hw.rom[GOOD] + within, NULL);
		} else if (has(MIDWAY_GOOD) ? within >= 0x70000 : within == 0x1C000) {
			arc68kMap(&goodBus, at, at + 0xFFF, s.goodRam, s.goodRam);
		}
	}
	memset(&talkBus, 0, sizeof(talkBus));
	talkBus.kind = ARC_6802, talkBus.read = talkRead, talkBus.write = talkWrite;
	for (unsigned page = 0x80; has(MIDWAY_TALK) && page < 0x100; page++) {
		talkBus.pages[page] = hw.rom[TALK] + ((page & 0xBF) << 8);
	}

	arcStatePart(&s, sizeof(s), loaded);
	for (unsigned i = 0; i < 2; i++) {
		if (has(MIDWAY_SSIO)) {
			arcStreamPart(&sides[i]);
		}
	}
	for (unsigned i = 0; i < DACS; i++) {
		if (i == DAC_SQUEAK ? has(MIDWAY_SQUEAK) : i == DAC_TALK ? has(MIDWAY_TALK) : has(MIDWAY_GOOD) || has(MIDWAY_DELUXE)) {
			arcStreamPart(&voices[i]);
		}
	}
	if (has(MIDWAY_TALK)) {
		arcStreamPart(&speech);
	}
	return true;
}

void midwayReset(void) {
	if (has(MIDWAY_SSIO)) {
		psgsTo(s.ssio.clock);
		memset(s.data, 0, sizeof(s.data));
		s.status[MIDWAY_SSIO] = s.count = 0;
		s.ssio.irq = 0;
		arcZ80Reset(&s.ssio);
		for (unsigned i = 0; i < 2; i++) {
			int64_t const at = s.psg[i].at;
			psgPower(&s.psg[i]);
			s.psg[i].at = at;
			pinsSet(i);
		}
	}
	if (has(MIDWAY_SQUEAK)) {
		piaReset(&s.pia[SQUEAK_PIA], &squeakPia);
		arc6809Reset(&s.squeak, &squeakBus);
	}
	if (has(MIDWAY_GOOD) || has(MIDWAY_DELUXE)) {
		piaReset(&s.pia[GOOD_PIA], &goodPia);
		arc68kReset(&s.good, &goodBus);
		s.good.held = 0;
	}
	if (has(MIDWAY_TALK)) {
		piaReset(&s.pia[TALK_PIA], &numberPia);
		piaReset(&s.pia[TALK_WORDS], &wordsPia);
		wordsLines();
		arc6801Reset(&s.talk, &talkBus);
	}
	s.ssio.held = hw.w.still >> MIDWAY_SSIO & 1;
	s.good.held |= hw.w.still >> MIDWAY_DELUXE & 1;
}

void midwayPower(void) {
	memset(&s, 0, sizeof(s));
	s.wordsClock.hertz = WORDS_HERTZ, s.wordsClock.base = (uint64_t) hw.w.units;
	midwayFineUntil = s.fine = 0;
	running = CPUS;
	s.beat = hw.w.units / BEATS;
	arcZ80Power(&s.ssio);
	if (has(MIDWAY_SQUEAK)) {
		arc6809Power(&s.squeak, &squeakBus);
	}
	if (has(MIDWAY_GOOD) || has(MIDWAY_DELUXE)) {
		arc68kPower(&s.good, &goodBus);
	}
	if (has(MIDWAY_TALK)) {
		arc6801Power(&s.talk, &talkBus);
	}
	for (unsigned i = 0; i < 2; i++) {
		psgPower(&s.psg[i]);
	}
	for (unsigned i = 0; i < PIAS; i++) {
		piaPower(&s.pia[i]);
	}
	for (unsigned i = 0; i < DACS; i++) {
		arcDacPower(&s.dac[i]);
	}
	s.dac[DAC_TALK].slow = 8;                                      // 2,000 ohms and 2 microfarads
	tms5220Power(&s.words);
	midwayReset();
	double const rate = arcOutput.soundRate;
	for (unsigned i = 0; i < 2; i++) {
		arcStreamSet(&sides[i], (double) SSIO_HERTZ / PSG_CLOCKS / PSG_STEPS, rate, 0.165 * hw.w.gain[MIDWAY_SSIO]);
	}
	arcStreamSet(&voices[DAC_SQUEAK], DAC_RATE, rate, 0.5 * hw.w.gain[MIDWAY_SQUEAK]);
	arcStreamSet(&voices[DAC_GOOD], DAC_RATE, rate, 0.5 * hw.w.gain[has(MIDWAY_GOOD) ? MIDWAY_GOOD : MIDWAY_DELUXE]);
	arcStreamSet(&voices[DAC_TALK], TALK_CRYSTAL / 4.0 / TALK_STEPS, rate, 0.375 * hw.w.gain[MIDWAY_TALK]);
	arcStreamSet(&speech, (double) WORDS_HERTZ / TMS5220_CLOCKS, rate, hw.w.gain[MIDWAY_TALK]);
}

// --- The frame's end ---

static int64_t cyclesOf(unsigned cpu) {
	return hw.cycle[cpu] ? (hw.w.frame + s.early[cpu]) / hw.cycle[cpu] : 0;
}

void midwayMix(int32_t* sums, unsigned n) {
	enum { MOST = 2048 };
	static int32_t side[2 * MOST];
	n = n < MOST ? n : MOST;
	if (has(MIDWAY_SSIO)) {
		psgsTo(cyclesOf(SSIO));
		for (unsigned i = 0; i < 2; i++) {
			memset(side, 0, sizeof(side));
			arcStreamMix(&sides[i], side, n);
			for (unsigned k = 0; k < n; k++) {
				sums[2 * k + i] += side[2 * k + i];
			}
		}
	}
	if (has(MIDWAY_SQUEAK)) {
		dacTo(DAC_SQUEAK, cyclesOf(SQUEAK));
		arcStreamMix(&voices[DAC_SQUEAK], sums, n);
	}
	if (has(MIDWAY_GOOD) || has(MIDWAY_DELUXE)) {
		dacTo(DAC_GOOD, cyclesOf(GOOD));
		arcStreamMix(&voices[DAC_GOOD], sums, n);
	}
	if (has(MIDWAY_TALK)) {
		arcDacTo(&s.dac[DAC_TALK], TALK_STEPS, cyclesOf(TALK), &voices[DAC_TALK]);
		arcStreamMix(&voices[DAC_TALK], sums, n);
		wordsTo(hw.w.frame);
		arcStreamMix(&speech, sums, n);
	}
}

void midwayFrame(void) {
	int64_t cycles[CPUS];
	for (unsigned i = 0; i < CPUS; i++) {
		cycles[i] = cyclesOf(i);
		s.early[i] = hw.cycle[i] ? (hw.w.frame + s.early[i]) % hw.cycle[i] : 0;
	}
	if (has(MIDWAY_SSIO)) {
		int64_t const whole = cycles[SSIO] + s.psgRest;
		for (unsigned i = 0; i < 2; i++) {
			psgFrame(&s.psg[i], whole / PSG_CLOCKS);
		}
		s.psgRest = (uint8_t) (whole % PSG_CLOCKS);
		arcZ80Frame(&s.ssio, cycles[SSIO]);
		s.beat -= hw.w.frame;
	}
	if (has(MIDWAY_SQUEAK)) {
		arcDacFrame(&s.dac[DAC_SQUEAK], cycles[SQUEAK]);
		s.squeak.clock -= cycles[SQUEAK];
	}
	if (has(MIDWAY_GOOD) || has(MIDWAY_DELUXE)) {
		arcDacFrame(&s.dac[DAC_GOOD], cycles[GOOD]);
		arc68kFrame(&s.good, cycles[GOOD]);
	}
	if (has(MIDWAY_TALK)) {
		arcDacFrame(&s.dac[DAC_TALK], cycles[TALK]);
		arc6801Frame(&s.talk, cycles[TALK]);
		tms5220Frame(&s.words, arcClockFrame(&s.wordsClock, (uint64_t) hw.w.frame));
	}
	laterFrame(&s.later, hw.w.frame);
	s.fine -= s.fine > hw.w.frame ? hw.w.frame : s.fine;
	midwayFineUntil = s.fine;
}
