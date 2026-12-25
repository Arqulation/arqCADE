/* Copyright (c) Aaron Giles, Barry Rodewald, Jonathan Gevaryahu
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/williamssound.cpp and shared/s11c_bg.cpp (BSD-3-Clause). */

#include "williamssound.h"
#include "../board.h"
#include "../cpu6809.h"
#include "../cvsd.h"
#include "../dac.h"
#include "../filter.h"
#include "../oki6295.h"
#include "../pia.h"
#include "../ym2151.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { CPU_HERTZ = 2000000, FM_HERTZ = 3579545, OKI_HERTZ = 1000000, DAC_STEPS = 32, LATE = 4 };  // LATE: when in its instruction a store writes
enum { FIRST_DAC, SECOND_DAC, WORDS, DACS };
enum { PROGRAM = 0x10000, BANK = 0x8000, HIDDEN = 64, OKI_HALF = 0x20000, OKI_BANKS = 8 };
enum { HOLD = 1, SECOND, COMMAND = 0x100 };  // what happens later; a command has its two lines in the bits above
#define NEVER INT64_MAX

static struct {
	struct Arc6809 cpu[2];
	struct Ym2151 fm;
	struct ArcClock fmClock;
	struct Oki6295 oki;
	struct ArcClock okiClock;      // of its samples
	struct ArcCvsd voice;
	struct Pia pia;
	struct ArcDac dac[DACS];
	struct Later later;
	int64_t early[2];              // how far each processor's first cycle lies before the frame's start, in units
	int64_t fine;                  // williamsFineUntil
	int64_t taken;                 // when a command that was read stops being one that waits
	int64_t told[2];               // how long the game sees that a program has told it something
	uint8_t ram[2][0x2000];
	uint8_t hidden[HIDDEN];
	uint8_t bank[2], okiBank;
	uint8_t command, second;       // from the game, and from the first processor to the second
	uint8_t answer, tells;
	uint8_t waits;
	uint8_t fmAsks, fmHeld;
	uint8_t digit, clock;          // at the voice's pins
	uint8_t asked[2];              // what the 6821 last had on its interrupt lines
	uint8_t runs;                  // MUSIC: its reset line, as it was last
	uint8_t spare[5];
	int64_t wordsAt;               // and how far the voice is, on its way through two filters
	int32_t wordsLevel;
	struct ArcPole pole;
	struct ArcPair pair;
} s;
int64_t williamsFineUntil;

static struct {
	struct WilliamsWiring w;
	int64_t cycle;                 // in units
	const uint8_t* rom[2];         // from the first bank on
	uint32_t upper;                // where in it the last 16 KiB begin that every bank has behind it
	uint8_t* okiRom;               // a view of its own for each bank
	unsigned cpus;
} hw;
static struct Arc6809Bus bus[2];
static struct ArcStream notes, samples, dacs[DACS];
static unsigned running = 2;

// --- Time ---

static int64_t clockNow(unsigned n) {
	return s.cpu[n].clock + (running == n ? LATE : 0);
}

static int64_t unitsNow(void) {    // of the one that runs
	int64_t const at = clockNow(running & 1) * hw.cycle - s.early[running & 1];
	return at > 0 ? at : 0;
}

static int64_t fmCycles(int64_t at) {
	return arcCycles(&s.fmClock, (uint64_t) at);
}

static int64_t fmAt(void) {        // when it next asks for an interrupt
	int64_t const at = ym2151Next(&s.fm);
	return at == NEVER ? at : (int64_t) arcTicks(&s.fmClock, at);
}

// --- Memory ---

static bool isMusic(void) {
	return hw.w.kind >= WILLIAMS_MUSIC;
}

static bool hasPia(void) {
	return hw.w.kind == WILLIAMS_CVSD || isMusic();
}

static unsigned bankAt(unsigned n) {  // where in the ROM the processor's bank begins
	unsigned const bank = s.bank[n];
	switch (hw.w.kind) {
	case WILLIAMS_CVSD: case WILLIAMS_MUSIC: case WILLIAMS_MUSIC_B: case WILLIAMS_MUSIC_C: return BANK * (bank >> 2 & 3) + 0x20000 * (bank & 3);
	case WILLIAMS_NARC: return BANK * (bank & 1) + 0x10000 * (bank >> 3 & 1) + 0x20000 * (bank >> 1 & 3);
	default: return BANK * (bank & 7);
	}
}

static uint8_t romByte(unsigned n, uint16_t at) {
	return hasPia() ? hw.rom[n][bankAt(n) + (at & 0x7FFF)] : at >= 0xC000 ? hw.rom[n][hw.upper + (at & 0x3FFF)] : hw.rom[n][bankAt(n) + (at - 0x4000)];
}

static bool isHidden(unsigned n, uint16_t at) {
	return !n && hw.w.last && at >= hw.w.first && at <= hw.w.last;
}

static uint8_t romRead(unsigned n, uint16_t at) {
	return isHidden(n, at) && !(hw.w.isWritten && s.bank[0]) ? s.hidden[at - hw.w.first] : romByte(n, at);
}

static void banksMap(unsigned n) {
	if (hasPia()) {
		arc6809Map(&bus[n], 0x8000, 0xFFFF, hw.rom[n] + bankAt(n), NULL);
	} else {
		arc6809Map(&bus[n], 0x4000, 0xBFFF, hw.rom[n] + bankAt(n), NULL);
		arc6809Map(&bus[n], 0xC000, 0xFFFF, hw.rom[n] + hw.upper, NULL);
	}
	for (unsigned page = hw.w.first >> 8; !n && hw.w.last && page <= hw.w.last >> 8; page++) {
		bus[n].read[page] = NULL;
	}
}

static void bankSet(unsigned n, uint8_t data) {
	s.bank[n] = data & (hw.w.kind == WILLIAMS_ADPCM ? 7 : 15);
	banksMap(n);
}

// --- Its chips ---

static void dacTo(unsigned which, int64_t clock) {
	arcDacTo(&s.dac[which], DAC_STEPS, clock, &dacs[which]);
}

static void dacSet(unsigned which, uint8_t data) {
	dacTo(which, clockNow(running & 1));
	arcDacWrite(&s.dac[which], data);
}

static void wordsTo(int64_t clock) {  // MUSIC: through two filters
	static struct ArcPoleOf const first = { 241884877, 0, 210651847 };
	static struct ArcPairOf const second = { 6032822, -410543639, 166239473 };
	while (s.wordsAt + DAC_STEPS <= clock) {
		int32_t const level = arcPair(&s.pair, &second, arcPole(&s.pole, &first, s.wordsLevel));
		arcStreamAdd(&dacs[WORDS], level, level);
		s.wordsAt += DAC_STEPS;
	}
}

static void voiceClock(bool high) {
	if (high == s.clock) {
		return;
	}
	s.clock = high;
	int16_t const level = (int16_t) (high ? arcCvsdRise(&s.voice, s.digit) : arcCvsdFall(&s.voice));
	if (isMusic()) {
		wordsTo(clockNow(0));
		s.wordsLevel = level / 4;
		return;
	}
	dacTo(WORDS, clockNow(running & 1));
	arcDacLevels(&s.dac[WORDS], level, level);
}

static void digitSet(uint8_t data) {
	voiceClock(false);
	s.digit = data & 1;
}

static void fmTo(int64_t at) {
	ym2151ToOne(&s.fm, fmCycles(at), &notes);
}

static uint8_t piaIn(unsigned port) {
	return port ? s.command : 0xFF;
}

static void piaOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	if (!port) {
		dacSet(FIRST_DAC, data);
	} else {
		s.answer = data;
	}
}

static void piaLineChanged(unsigned port, bool high) {
	if (!port && high == s.fmHeld) {
		fmTo(running < 2 ? unitsNow() : (int64_t) arcTicks(&s.fmClock, s.fm.at));
		s.fmHeld = !high;
		if (high) {
			ym2151Reset(&s.fm);
		}
	}
}

static void piaAsked(void) {
	for (unsigned port = 0; port < 2; port++) {
		bool const asks = piaAsks(&s.pia, port);
		if (asks != s.asked[port]) {
			s.asked[port] = asks;
			if (!port) {
				s.cpu[0].firq = asks;
			} else if (asks) {
				arc6809Nmi(&s.cpu[0]);
			}
		}
	}
}

static const struct PiaBus piaBus = { piaIn, piaOut, piaLineChanged, piaAsked, false };

static void fmLook(int64_t at) {
	bool const asks = ym2151Irq(&s.fm, fmCycles(at));
	if (asks != s.fmAsks) {
		s.fmAsks = asks;
		if (hasPia()) {
			piaFirst(&s.pia, &piaBus, 0, !asks);
		} else {
			s.cpu[0].firq = asks;
		}
	}
}

static void fmWrite(unsigned port, uint8_t data) {
	int64_t const at = unitsNow();
	fmTo(at);
	if (!s.fmHeld) {
		ym2151Write(&s.fm, port, data);
	}
	fmLook(at);
}

static uint8_t fmRead(unsigned port) {
	return ym2151Read(&s.fm, port, fmCycles(unitsNow()));
}

static struct Oki6295Rom okiRom;

static void okiTo(int64_t at) {
	oki6295To(&s.oki, &okiRom, arcCycles(&s.okiClock, (uint64_t) at), &samples);
}

// --- What the processors see ---

static uint8_t cvsdRead(uint16_t at) {
	return at >= 0x8000 ? romRead(0, at) : at >= 0x6000 ? 0 : at >= 0x4000 ? piaRead(&s.pia, &piaBus, at & 3) : at >= 0x2000 ? fmRead(at & 1) : 0;
}

static void cvsdWrite(uint16_t at, uint8_t data) {
	if (isHidden(0, at)) {
		s.hidden[at - hw.w.first] = data;
	} else if (at < 0x4000) {
		fmWrite(at & 1, data);
	} else if (at < 0x6000) {
		piaWrite(&s.pia, &piaBus, at & 3, data);
	} else if (at < 0x7000) {      // (the two are the other way round on the older board)
		if ((at < 0x6800) == isMusic()) {
			voiceClock(true);
		} else {
			digitSet(data);
		}
	} else if (at >= 0x7800 && at < 0x8000) {
		bankSet(0, data);
	}
}

static uint8_t narcRead(uint16_t at) {
	if (at >= 0x4000) {
		return romRead(0, at);
	}
	switch (at >> 10) {
	case 0x2000 >> 10: return fmRead(at & 1);
	case 0x3400 >> 10:
		s.cpu[0].irq = 0;
		return s.command;
	default: return 0;
	}
}

static void tell(unsigned which) {  // a one-shot shows the game for a while that there is an answer (MAME has one for both)
	s.tells |= (uint8_t) (1 << which);
	s.told[which] = unitsNow() + hw.w.units / 1000 * 81;
	if (arcMameLike) {
		s.told[!which] = NEVER;
	}
	arc6809Stop();
}

static void narcWrite(uint16_t at, uint8_t data) {
	if (isHidden(0, at)) {
		s.hidden[at - hw.w.first] = data;
		return;
	}
	switch (at >> 10) {
	case 0x2000 >> 10: fmWrite(at & 1, data); break;
	case 0x2800 >> 10: s.answer = data; break;
	case 0x2C00 >> 10:
		laterAdd(&s.later, unitsNow(), SECOND, data);
		arc6809Stop();
		break;
	case 0x3000 >> 10: dacSet(FIRST_DAC, data); break;
	case 0x3800 >> 10: bankSet(0, data); break;
	case 0x3C00 >> 10: tell(0); break;
	default: break;
	}
}

static uint8_t secondRead(uint16_t at) {
	if (at >> 10 == 0x3400 >> 10) {
		s.cpu[1].firq = 0;
		return s.second;
	}
	return 0;
}

static void secondWrite(uint16_t at, uint8_t data) {
	switch (at >> 10) {
	case 0x2000 >> 10: voiceClock(true); break;
	case 0x2400 >> 10: digitSet(data); break;
	case 0x3000 >> 10: dacSet(SECOND_DAC, data); break;
	case 0x3800 >> 10: bankSet(1, data); break;
	case 0x3C00 >> 10: tell(1); break;
	default: break;
	}
}

static uint8_t adpcmRead(uint16_t at) {
	if (at >= 0x4000) {
		return romRead(0, at);
	}
	switch (at >> 10) {
	case 0x2400 >> 10: return fmRead(at & 1);
	case 0x2C00 >> 10:
		okiTo(unitsNow());
		return oki6295Read(&s.oki);
	case 0x3000 >> 10:
		s.cpu[0].irq = 0;
		s.taken = unitsNow() + hw.w.units / 100000;
		arc6809Stop();
		return s.command;
	default: return 0;
	}
}

static void adpcmWrite(uint16_t at, uint8_t data) {
	if (isHidden(0, at)) {
		s.hidden[at - hw.w.first] = data;
		return;
	}
	switch (at >> 10) {
	case 0x2000 >> 10: bankSet(0, data); break;
	case 0x2400 >> 10: fmWrite(at & 1, data); break;
	case 0x2800 >> 10: dacSet(FIRST_DAC, data); break;
	case 0x2C00 >> 10:
		okiTo(unitsNow());
		oki6295Write(&s.oki, &okiRom, data);
		break;
	case 0x3400 >> 10:
		okiTo(unitsNow());
		s.okiBank = data & 7, s.oki.bank = s.okiBank * 2 * OKI_HALF;
		break;
	case 0x3C00 >> 10: s.answer = data; break;
	default: break;
	}
}

// --- From the game ---

void williamsWrite(uint16_t data, int64_t at) {
	laterAdd(&s.later, at, COMMAND | (data >> 8 & 7) << 9, (uint8_t) data);
}

void williamsHold(bool held, int64_t at) {
	laterAdd(&s.later, at, HOLD, held);
}

uint16_t williamsRead(void) {
	return (uint16_t) (s.answer | s.tells << 8);
}

bool williamsBusy(void) {
	return s.waits;
}

static void holdSet(bool held) {
	if (held) {                    // the lines that its processors look at are let go too
		for (unsigned n = 0; n < hw.cpus; n++) {
			s.cpu[n].held = 1, s.cpu[n].irq = s.cpu[n].firq = 0;
			bankSet(n, 0);
		}
		s.waits = 0, s.taken = NEVER;
		s.asked[0] = hw.w.kind == WILLIAMS_NARC ? 0 : s.asked[0];
		return;
	}
	for (unsigned n = 0; n < hw.cpus; n++) {
		if (s.cpu[n].held) {
			s.cpu[n].held = 0;
			arc6809Reset(&s.cpu[n], &bus[n]);
		}
	}
}

static void commandSet(uint8_t data, unsigned lines, int64_t at) {
	s.command = data;
	switch (hw.w.kind) {
	case WILLIAMS_MUSIC: case WILLIAMS_MUSIC_B: case WILLIAMS_MUSIC_C:
		if (s.runs && !(lines & 4)) {  // (it goes on at once)
			bankSet(0, 0);
			arc6809Reset(&s.cpu[0], &bus[0]);
		}
		s.runs = lines >> 2 & 1;
		// fall through
	case WILLIAMS_CVSD:
		piaFirst(&s.pia, &piaBus, 1, lines & 1);
		piaSecond(&s.pia, &piaBus, 1, lines >> 1 & 1);
		break;
	case WILLIAMS_NARC:
		if (!(lines & 1) && !s.asked[0]) {
			arc6809Nmi(&s.cpu[0]);
		}
		s.asked[0] = !(lines & 1);
		s.cpu[0].irq |= !(lines & 2);
		break;
	case WILLIAMS_ADPCM:
		if (!(lines & 2)) {
			s.cpu[0].irq = s.waits = 1;
			s.fine = williamsFineUntil = at + hw.w.units / 10000;
		}
		break;
	}
}

// --- Turns ---

int64_t williamsNext(void) {
	int64_t const times[5] = { laterNext(&s.later), fmAt(), s.taken, s.told[0], s.told[1] };
	int64_t next = NEVER;
	for (unsigned i = 0; i < 5; i++) {
		next = times[i] < next ? times[i] : next;
	}
	return next;
}

void williamsHappen(int64_t now) {
	running = 2;
	struct LaterOne one;
	while (laterTake(&s.later, now, &one)) {
		if (one.what == HOLD) {
			holdSet(one.data);
		} else if (one.what == SECOND) {
			s.second = one.data, s.cpu[1].firq = 1;
		} else {
			commandSet(one.data, one.what >> 9, one.at);
		}
	}
	for (int64_t at = fmAt(); at <= now; at = fmAt()) {
		fmTo(at);
		fmLook(at);
	}
	if (s.taken <= now) {
		s.taken = NEVER, s.waits = 0;
	}
	for (unsigned i = 0; i < 2; i++) {
		if (s.told[i] <= now) {
			s.told[i] = NEVER, s.tells &= (uint8_t) ~(1u << i);
		}
	}
}

static void run(unsigned n, int64_t until) {
	running = n;
	arc6809Run(&s.cpu[n], &bus[n], until);
	running = 2;
}
static void runFirst(int64_t until) { run(0, until); }
static void runSecond(int64_t until) { run(1, until); }

unsigned williamsCpus(struct TurnsCpu* cpus) {
	for (unsigned n = 0; n < hw.cpus; n++) {
		cpus[n] = (struct TurnsCpu) { n ? runSecond : runFirst, &s.cpu[n].clock, (int32_t) hw.cycle, &s.cpu[n].held, (int32_t) s.early[n] };
	}
	return hw.cpus;
}

// --- The boards ---

static void clocksSet(void) {
	s.fmClock.hertz = FM_HERTZ, s.fmClock.base = (uint64_t) hw.w.units;
	s.okiClock.hertz = OKI_HERTZ, s.okiClock.base = (uint64_t) hw.w.units * oki6295Clocks(true);
}

static void loaded(void) {
	clocksSet();
	s.fmClock.rest %= s.fmClock.base, s.okiClock.rest %= s.okiClock.base;
	for (unsigned n = 0; n < hw.cpus; n++) {
		arc6809Loaded(&s.cpu[n]);
		s.early[n] = s.early[n] < 0 || s.early[n] >= hw.cycle ? 0 : s.early[n];
		bankSet(n, s.bank[n]);
	}
	ym2151Loaded(&s.fm);
	piaLoaded(&s.pia);
	arcCvsdLoaded(&s.voice);
	for (unsigned i = 0; i < DACS; i++) {
		arcDacLoaded(&s.dac[i], DAC_STEPS);
	}
	laterLoaded(&s.later);
	s.okiBank &= 7, s.digit &= 1, s.clock &= 1, s.fmAsks &= 1, s.fmHeld &= 1, s.waits &= 1, s.tells &= 3;
	if (hw.w.kind == WILLIAMS_ADPCM) {
		oki6295Loaded(&s.oki);
		s.oki.bank = s.okiBank * 2 * OKI_HALF;
	}
	s.taken = s.taken < 0 ? NEVER : s.taken;
	for (unsigned i = 0; i < 2; i++) {
		s.told[i] = s.told[i] < 0 ? NEVER : s.told[i];
	}
	s.fine = s.fine < 0 || s.fine > hw.w.units ? 0 : s.fine;
	s.wordsAt = s.wordsAt < -1000 || s.wordsAt > 1000 ? 0 : s.wordsAt;
	williamsFineUntil = s.fine;
	running = 2;
}

bool williamsLoad(const struct WilliamsWiring* w, char* problem, size_t size) {
	williamsUnload();
	memset(&hw, 0, sizeof(hw));
	hw.w = *w;
	hw.cycle = w->units / CPU_HERTZ;
	hw.cpus = w->kind == WILLIAMS_NARC ? 2 : 1;
	hw.upper = w->kind == WILLIAMS_ADPCM ? 0x3C000 : 0x7C000;
	for (unsigned n = 0; n < hw.cpus; n++) {
		char tag[32];
		if (hw.cpus > 1) {
			snprintf(tag, sizeof(tag), "%s:cpu%u", w->tag, n);
		} else {
			snprintf(tag, sizeof(tag), "%s:cpu", w->tag);
		}
		const struct ArcMemory* const program = arcMemory(tag);
		uint32_t const first = isMusic() ? 0 : PROGRAM, least = first + (w->kind == WILLIAMS_ADPCM ? 0x40000 : 0x80000);
		if (!program->data || program->size < least) {
			snprintf(problem, size, "The program of its sound board isn't there.");
			return false;
		}
		hw.rom[n] = program->data + first;
	}
	if (w->kind == WILLIAMS_ADPCM) {
		// The voices' ROM is seen in two halves, of which the first is one of eight, and the second always the same
		static const uint8_t from[OKI_BANKS] = { 2, 2, 1, 0, 7, 6, 5, 4 };
		char tag[32];
		snprintf(tag, sizeof(tag), "%s:oki", w->tag);
		const struct ArcMemory* const voices = arcMemory(tag);
		if (!voices->data || voices->size < 4 * OKI_HALF) {
			snprintf(problem, size, "The recordings of its sound board aren't there.");
			return false;
		}
		hw.okiRom = calloc(OKI_BANKS, 2 * OKI_HALF);
		if (!hw.okiRom) {
			snprintf(problem, size, "There isn't enough memory.");
			return false;
		}
		for (unsigned i = 0; i < OKI_BANKS; i++) {
			if ((from[i] + 1u) * OKI_HALF <= voices->size) {
				memcpy(hw.okiRom + i * 2 * OKI_HALF, voices->data + from[i] * OKI_HALF, OKI_HALF);
			}
			memcpy(hw.okiRom + (i * 2 + 1) * OKI_HALF, voices->data + 3 * OKI_HALF, OKI_HALF);
		}
		okiRom = (struct Oki6295Rom) { hw.okiRom, OKI_BANKS * 2 * OKI_HALF, 0 };
	}
	memset(bus, 0, sizeof(bus));
	for (unsigned n = 0; n < hw.cpus; n++) {
		if (hasPia()) {
			for (unsigned at = 0; at < 0x2000; at += 0x800) {
				arc6809Map(&bus[n], at, at + 0x7FF, s.ram[n], s.ram[n]);
			}
		} else {
			arc6809Map(&bus[n], 0, 0x1FFF, s.ram[n], s.ram[n]);
		}
	}
	bus[0].readOther = hasPia() ? cvsdRead : w->kind == WILLIAMS_NARC ? narcRead : adpcmRead;
	bus[0].writeOther = hasPia() ? cvsdWrite : w->kind == WILLIAMS_NARC ? narcWrite : adpcmWrite;
	bus[1].readOther = secondRead, bus[1].writeOther = secondWrite;
	arcStatePart(&s, sizeof(s), loaded);
	arcStreamPart(&notes);
	if (w->kind == WILLIAMS_ADPCM) {
		arcStreamPart(&samples);
	}
	for (unsigned i = 0; i < DACS; i++) {
		if (i == FIRST_DAC || (i == SECOND_DAC ? w->kind == WILLIAMS_NARC : w->kind != WILLIAMS_ADPCM)) {
			arcStreamPart(&dacs[i]);
		}
	}
	return true;
}

void williamsUnload(void) {
	free(hw.okiRom);
	hw.okiRom = NULL;
}

void williamsReset(void) {
	holdSet(true);
	ym2151Reset(&s.fm);
	s.fmAsks = s.fmHeld = 0;
	if (hasPia()) {
		piaReset(&s.pia, &piaBus);
		piaFirst(&s.pia, &piaBus, 0, true);
		s.asked[0] = s.asked[1] = 0;
	}
	holdSet(false);
}

void williamsPower(void) {
	memset(&s, 0, sizeof(s));
	clocksSet();
	williamsFineUntil = 0;
	running = 2;
	s.taken = s.told[0] = s.told[1] = NEVER;
	if (hw.w.isWritten) {
		memcpy(s.hidden, hw.rom[0] + (hw.w.first - 0x8000), hw.w.last - hw.w.first + 1u);
	}
	for (unsigned n = 0; n < hw.cpus; n++) {
		bankSet(n, 0);
		arc6809Power(&s.cpu[n], &bus[n]);
	}
	ym2151Power(&s.fm);
	oki6295Power(&s.oki, true);
	piaPower(&s.pia);
	arcCvsdPower(&s.voice);
	static const struct { double dac, notes, words; } gains[] = {
		[WILLIAMS_CVSD] = { 0.25, 0.10, 0.60 }, [WILLIAMS_NARC] = { 0.25, 0.10, 0.60 }, [WILLIAMS_ADPCM] = { 0.10, 0.10, 0.60 },
		[WILLIAMS_MUSIC] = { 0.1170, 0.1170, 4 * 0.1170 }, [WILLIAMS_MUSIC_B] = { 0.1566, 0.0987, 4 * 0.1977 },
		[WILLIAMS_MUSIC_C] = { 0.1304, 0.08473, 4 * 0.3396 },
	};
	double const rate = arcOutput.soundRate;
	s.runs = 1;
	arcStreamSet(&notes, (double) FM_HERTZ / YM2151_SAMPLE, rate, gains[hw.w.kind].notes * hw.w.gain);
	arcStreamSet(&samples, (double) OKI_HERTZ / oki6295Clocks(true), rate, 16 * 0.15 * hw.w.gain);
	for (unsigned i = 0; i < DACS; i++) {
		arcDacPower(&s.dac[i]);
		arcStreamSet(&dacs[i], (double) CPU_HERTZ / DAC_STEPS, rate, (i == WORDS ? gains[hw.w.kind].words : gains[hw.w.kind].dac) * hw.w.gain);
	}
	williamsReset();
}

// --- The frame's end ---

static int64_t cyclesOf(unsigned n, int64_t frame) {
	return (frame + s.early[n]) / hw.cycle;
}

void williamsMix(int64_t frame, int32_t* sums, unsigned n) {
	fmTo(frame);
	arcStreamMix(&notes, sums, n);
	if (hw.w.kind == WILLIAMS_ADPCM) {
		okiTo(frame);
		arcStreamMix(&samples, sums, n);
	}
	for (unsigned i = 0; i < DACS; i++) {
		if (i == FIRST_DAC || (i == SECOND_DAC ? hw.w.kind == WILLIAMS_NARC : hw.w.kind != WILLIAMS_ADPCM)) {
			unsigned const cpu = i && hw.cpus > 1;
			if (i == WORDS && isMusic()) {
				wordsTo(cyclesOf(0, frame));
			} else {
				dacTo(i, cyclesOf(cpu, frame));
			}
			arcStreamMix(&dacs[i], sums, n);
		}
	}
}

void williamsFrame(int64_t frame) {
	int64_t cycles[2] = { 0 };
	for (unsigned n = 0; n < hw.cpus; n++) {
		cycles[n] = cyclesOf(n, frame);
		s.early[n] = (frame + s.early[n]) % hw.cycle;
		s.cpu[n].clock -= cycles[n];
	}
	for (unsigned i = 0; i < DACS; i++) {
		if (i == FIRST_DAC || (i == SECOND_DAC ? hw.w.kind == WILLIAMS_NARC : hw.w.kind != WILLIAMS_ADPCM && !isMusic())) {  // (a music board's words have a time of their own)
			arcDacFrame(&s.dac[i], cycles[i && hw.cpus > 1]);
		}
	}
	s.wordsAt -= isMusic() ? cycles[0] : 0;
	ym2151Frame(&s.fm, arcClockFrame(&s.fmClock, (uint64_t) frame));
	if (hw.w.kind == WILLIAMS_ADPCM) {
		oki6295Frame(&s.oki, arcClockFrame(&s.okiClock, (uint64_t) frame));
	}
	laterFrame(&s.later, frame);
	int64_t* const times[3] = { &s.taken, &s.told[0], &s.told[1] };
	for (unsigned i = 0; i < 3; i++) {
		*times[i] -= *times[i] == NEVER ? 0 : frame;
	}
	s.fine -= s.fine > frame ? frame : s.fine;
	williamsFineUntil = s.fine;
}
