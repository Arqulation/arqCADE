/* Copyright (c) Mike Appolo
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/mhavoc.cpp (BSD-3-Clause). */

// An Atari vector board with two 6502s: one plays and draws, the other has the switches, four POKEYs and an EEPROM, and each leaves the other
// a byte. The board that came before it has the first only, with two POKEYs. A later program for it speaks.

#include "mhavoc.h"
#include "avgdvg.h"
#include "turns.h"
#include "../cpu6502.h"
#include "../pokey.h"
#include "../tms5220.h"

#include <stdio.h>
#include <string.h>

// Units: 7,560,000,000 a second, of which one of the first processor's cycles has 3024, one of the second's 6048 and one of the vector generator's
// clocks 625
enum { ALPHA, GAMMA, CPUS };
enum { ALPHA_CYCLE = 3024, GAMMA_CYCLE = 6048, BEAM = 625, FRAME = 151200000, SAMPLES = 960, POKEYS = 4, KEPT = 0x200, MOST_LINES = 8 };
enum { KEPT_BUSY = 13230000, TALKS = 1890000, WATCHDOG = 150 };  // 1.75 ms, 250 us, and frames
#define NEVER INT64_MAX
#define UNITS INT64_C(7560000000)

enum { LATER_TO_GAMMA, LATER_GAMMA_HELD };
enum Answer { BEAM_DONE, CLOCK, GAMMA_SENT, GAMMA_TOOK, ALPHA_SENT, ALPHA_TOOK, COINS, SPEECH_BUSY };

static struct {
	struct Arc6502 cpu[CPUS];
	int64_t at[CPUS];                // their clocks at their nominal pace
	struct Avg avg;
	struct Pokey pokey[POKEYS];
	struct PokeySound pokeySound[POKEYS];
	struct Tms5220 speech;
	struct ArcClock speechClock, wakeClock;
	struct Later later;
	int64_t wakes;                   // how many times the timer has been through, from the frame's start
	int64_t fineUntil;               // the two run side by side until then
	int64_t busy;                    // the EEPROM writes until then
	uint64_t before;                 // the first processor's cycles before this frame, of which its program sees a clock
	uint8_t zero[0x200], stack[0x200], bank[2][0x600], ram[0x800], list[0x1000], gamma[0x800], colors[0x20], kept[KEPT];
	uint8_t ramBank, romBank;
	uint8_t alphaCount, alphaCounts, gammaCount;
	uint8_t toGamma, gammaTook, alphaSent;  // MAME's alpha_data, gamma_rcvd and alpha_xmtd
	uint8_t toAlpha, alphaTook, gammaSent;
	uint8_t second, words, gammaHeld;
	uint8_t dog, late, spare[3];
} board;

static struct {
	bool isTwo, talks;
	const uint8_t *rom, *banks, *vectors, *gammaRom;
	unsigned vectorSize;
	const uint32_t *in0, *in1, *dial, *option1, *option2, *coin, *service;
	struct Wire {
		uint8_t mask, low, what;
	} wires[2][MOST_LINES];
	unsigned wireCount[2];
	struct PokeyWiring pokey[POKEYS];
	struct Turns turns;
} hw;
static struct Arc6502Bus bus[CPUS];
static struct ArcStream voices[POKEYS], speech;
static const struct Tms5220Wiring words = { .kind = TI_5220 };

// --- Time ---

static int running = -1;             // which processor is on

static int64_t paced(int64_t clock) {
	return arcCpuPercent == 100 ? clock : (clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}
static int64_t cycleNow(unsigned n) {   // an access lies in the cycle that has just been counted
	int64_t const clock = board.cpu[n].clock - (running == (int) n);
	return n == ALPHA ? paced(clock) : clock;
}
static int64_t unitsNow(void) {
	return running < 0 ? 0 : cycleNow((unsigned) running) * (running == ALPHA ? ALPHA_CYCLE : GAMMA_CYCLE);
}

// --- Sound ---

static void soundTo(int64_t units) {
	for (unsigned n = 0; n < (hw.isTwo ? 4u : 2u); n++) {
		pokeyTo(&board.pokey[n], &board.pokeySound[n], &hw.pokey[n], units / GAMMA_CYCLE, &voices[n]);
	}
	if (hw.talks) {
		tms5220To(&board.speech, &words, arcCycles(&board.speechClock, (uint64_t) units), &speech);
	}
}

static uint8_t options(void) {
	return (uint8_t) *hw.option1;
}

static unsigned pokeyOf(unsigned at, unsigned* which) {  // which: its register
	*which = (at & 7) | (hw.isTwo ? at >> 2 & 8 : at >> 1 & 8);
	return at >> 3 & (hw.isTwo ? 3 : 1);
}
static uint8_t pokeysRead(unsigned at) {
	unsigned which, n = pokeyOf(at, &which);
	soundTo(unitsNow());
	return pokeyBoardRead(&board.pokey[n], &hw.pokey[n], which);
}
static void pokeysWrite(unsigned at, uint8_t data) {
	unsigned which, n = pokeyOf(at, &which);
	soundTo(unitsNow());
	pokeyBoardWrite(&board.pokey[n], &hw.pokey[n], which, data);
}

// --- What both boards have ---

static uint8_t port(unsigned n) {        // the switches, and what the board itself has on their lines
	uint8_t data = (uint8_t) (n ? *hw.in1 : *hw.in0);
	for (unsigned i = 0; i < hw.wireCount[n]; i++) {
		struct Wire const w = hw.wires[n][i];
		unsigned high = 0;
		switch (w.what) {
		case BEAM_DONE: high = avgDone(&board.avg); break;
		case CLOCK: high = !((board.before + (uint64_t) cycleNow(ALPHA)) & 0x400); break;
		case GAMMA_SENT: high = board.gammaSent; break;
		case GAMMA_TOOK: high = board.gammaTook; break;
		case ALPHA_SENT: high = board.alphaSent; break;
		case ALPHA_TOOK: high = board.alphaTook; break;
		case SPEECH_BUSY:
			soundTo(unitsNow());
			high = !tms5220Ready(&board.speech);
			break;
		default:
			data = (uint8_t) ((data & ~w.mask) | (*(board.second ? hw.service : hw.coin) & 3) << 6);
			continue;
		}
		data = (uint8_t) ((high != 0) != w.low ? data | w.mask : data & ~w.mask);
	}
	return data;
}

static uint8_t keptRead(unsigned at) {   // while it writes, it gives the last byte's highest bit the other way round
	return unitsNow() < board.busy ? (uint8_t) (~board.kept[at] & 0x80) : board.kept[at];
}
static void keptWrite(unsigned at, uint8_t data) {
	board.kept[at] = data;
	board.busy = unitsNow() + KEPT_BUSY;
}

static void banksSet(void) {
	for (unsigned i = 0; i < 6; i++) {
		uint8_t* const page = &board.bank[board.ramBank][i << 8];
		bus[ALPHA].read[2 + i] = bus[ALPHA].write[2 + i] = page;
		bus[ALPHA].read[10 + i] = bus[ALPHA].write[10 + i] = page;
	}
	for (unsigned i = 0; i < 0x20; i++) {
		bus[ALPHA].read[0x20 + i] = hw.banks + board.romBank * 0x2000 + (i << 8);
	}
}

static void beamStarts(bool isGo) {
	if (isGo) {
		avgGo(&board.avg, unitsNow() / BEAM);
	} else {
		avgReset(&board.avg);
	}
	arc6502Stop();
}

static void wakeSeen(void) {
	board.cpu[ALPHA].cpu.irq = 0;
	board.alphaCount = 0, board.alphaCounts = 1;
}

// --- The first processor ---

static uint8_t alphaRead(uint16_t at) {
	if (!hw.isTwo) {
		switch (at) {
		case 0x1040: return port(0);
		case 0x1060: return port(1);
		case 0x1080: return (uint8_t) *hw.dial;
		default: return at >= 0x1020 && at < 0x1040 ? pokeysRead(at & 0x1F) : at >= 0x1800 && at < 0x1900 ? keptRead(at & 0xFF) : 0;
		}
	}
	switch (at) {
	case 0x1000:
		board.alphaTook = 1, board.gammaSent = 0;
		return board.toAlpha;
	case 0x1200: return port(0);
	default: return at >= 0x1400 && at < 0x1420 ? board.colors[at & 0x1F] : 0;
	}
}

static void lamps(uint8_t data) {         // and the other processor's reset
	board.second = data >> 5 & 1;
	if (!(data & 8)) {
		board.alphaTook = board.alphaSent = board.gammaTook = board.gammaSent = 0;
	}
	if (board.gammaHeld != !(data & 8)) {
		laterAdd(&board.later, unitsNow(), LATER_GAMMA_HELD, !(data & 8));
		arc6502Stop();
	}
}

static void alphaWrite(uint16_t at, uint8_t data) {
	if (!hw.isTwo) {                       // the same places, but nearer to one another
		if (at >= 0x1020 && at < 0x1040) {
			pokeysWrite(at & 0x1F, data);
		} else if (at >= 0x10E0 && at < 0x1100) {
			board.colors[at & 0x1F] = data;
		} else if (at >= 0x1800 && at < 0x1900) {
			keptWrite(at & 0xFF, data);
		}
		at = at >= 0x10A4 && at <= 0x10B8 && !(at & 3) ? (uint16_t) (0x1640 + (at - 0x10A4) * 16) : 0;
	} else if (at >= 0x1400 && at < 0x1420) {
		board.colors[at & 0x1F] = data;
	}
	switch (at) {
	case 0x1600: lamps(data); break;
	case 0x1640: beamStarts(true); break;
	case 0x1680: board.dog = WATCHDOG; break;
	case 0x16C0: beamStarts(false); break;
	case 0x1700: wakeSeen(); break;
	case 0x1740:
		board.romBank = data & 3;
		banksSet();
		break;
	case 0x1780:
		board.ramBank = data & 1;
		banksSet();
		break;
	case 0x17C0:
		laterAdd(&board.later, unitsNow(), LATER_TO_GAMMA, data);
		arc6502Stop();
		break;
	default: break;
	}
}

static uint16_t listRead(unsigned at) {   // for the vector generator: what this processor sees from 4000 on
	return bus[ALPHA].read[(0x4000 + at) >> 8 & 0xFF][at & 0xFF];
}

// --- The second ---

static uint8_t gammaRead(uint16_t at) {
	switch (at >> 11) {
	case 4: return pokeysRead(at & 0x3F);
	case 5: return port(1);
	case 6:
		board.gammaTook = 1, board.alphaSent = 0;
		return board.toGamma;
	case 7: return (uint8_t) *hw.dial;
	case 8: return (uint8_t) *hw.option2;
	case 12: case 13: case 14: case 15: return keptRead(at & 0x1FF);
	default: return 0;
	}
}

static void gammaWrite(uint16_t at, uint8_t data) {
	switch (at >> 11) {
	case 4: pokeysWrite(at & 0x3F, data); break;
	case 8:
		board.cpu[GAMMA].cpu.irq = 0;
		board.gammaCount = 0;
		break;
	case 10:
		board.alphaTook = 0, board.gammaSent = 1;
		board.toAlpha = data;
		break;
	case 11:                               // its words are written, and then taken
		if (hw.talks && at >> 8 & 1) {
			soundTo(unitsNow());
			tms5220Write(&board.speech, &words, board.words);
		} else if (hw.talks) {
			board.words = data;
		}
		break;
	case 12: case 13: case 14: case 15: keptWrite(at & 0x1FF, data); break;
	default: break;
	}
}

// --- The board ---

static void run(unsigned n, int64_t until) {
	running = (int) n;
	arc6502Run(&board.cpu[n], &bus[n], n == ALPHA ? (until * arcCpuPercent + 99) / 100 : until);
	running = -1;
	board.at[n] = n == ALPHA ? paced(board.cpu[n].clock) : board.cpu[n].clock;
}
static void runAlpha(int64_t until) {
	run(ALPHA, until);
}
static void runGamma(int64_t until) {
	run(GAMMA, until);
}

static int64_t wakeTime(void) {
	return (int64_t) arcTicks(&board.wakeClock, board.wakes + 1);
}
static int64_t beamTime(void) {
	int64_t const at = avgNext(&board.avg);
	return at == NEVER ? NEVER : at * BEAM;
}
static int64_t next(void) {
	int64_t first = laterNext(&board.later);
	int64_t const wake = wakeTime(), beam = beamTime();
	first = wake < first ? wake : first;
	return beam < first ? beam : first;
}

static void wake(void) {
	board.wakes++;
	if (board.alphaCounts) {
		board.alphaCount++;
		if ((board.alphaCount & 0x0C) == 0x0C) {
			board.cpu[ALPHA].cpu.irq = 1;
			arc6502Seen(&board.cpu[ALPHA]);
			board.alphaCounts = 0;
		}
	}
	if (hw.isTwo) {
		board.gammaCount++;
		board.cpu[GAMMA].cpu.irq = board.gammaCount >> 3 & 1;
		arc6502Seen(&board.cpu[GAMMA]);
	}
}

static void happen(int64_t now) {
	struct LaterOne one;
	for (int64_t at = next(); at <= now; at = next()) {
		pokeySlice(at / GAMMA_CYCLE);
		if (laterTake(&board.later, at, &one)) {
			if (one.what == LATER_TO_GAMMA) {
				board.gammaTook = 0, board.alphaSent = 1;
				board.toGamma = one.data;
				if (!board.gammaHeld) {
					board.cpu[GAMMA].cpu.nmi = true;
					arc6502Seen(&board.cpu[GAMMA]);
				}
				board.fineUntil = at + TALKS;
			} else {
				if (board.gammaHeld && !one.data) {
					arc6502Reset(&board.cpu[GAMMA], &bus[GAMMA]);
				}
				board.gammaHeld = one.data;
			}
		} else if (wakeTime() <= at) {
			wake();
		} else {
			avgTo(&board.avg, at / BEAM);
		}
	}
}

static void reset(void) {
	arc6502Reset(&board.cpu[ALPHA], &bus[ALPHA]);
	board.cpu[ALPHA].cpu.irq = 0;
	if (hw.isTwo) {
		arc6502Reset(&board.cpu[GAMMA], &bus[GAMMA]);
		board.cpu[GAMMA].cpu.irq = 0;
	}
	board.gammaHeld = 0;
	board.ramBank = board.romBank = 0;
	banksSet();
	board.alphaCount = 0, board.alphaCounts = 1, board.gammaCount = 0;
	board.toGamma = board.gammaTook = board.alphaSent = board.toAlpha = board.alphaTook = board.gammaSent = 0;
	board.second = 0;
	board.dog = 0;
	avgReset(&board.avg);
}

static void clocksSet(void) {             // the timer's counts are of 4,882.8 Hz: beside MAME, 4,882
	board.wakeClock.hertz = arcMameLike ? 4882 : 78125, board.wakeClock.base = (uint64_t) UNITS * (arcMameLike ? 1 : 16);
	board.speechClock.hertz = 5000000, board.speechClock.base = (uint64_t) UNITS * 9;
}

static void stateLoaded(void) {
	for (unsigned n = 0; n < (hw.isTwo ? 2u : 1u); n++) {
		arc6502Loaded(&board.cpu[n]);
	}
	clocksSet();
	avgLoaded(&board.avg);
	laterLoaded(&board.later);
	for (unsigned n = 0; n < (hw.isTwo ? 4u : 2u); n++) {
		pokeyBoardLoaded(&board.pokey[n], &board.pokeySound[n]);
	}
	if (hw.talks) {
		tms5220Loaded(&board.speech, &words);
	}
	board.ramBank &= 1, board.romBank &= 3, board.gammaHeld = board.gammaHeld != 0, board.late &= 1;
	banksSet();
}

static void unload(void) {
	arcVectorFree();
	memset(&hw, 0, sizeof(hw));
}

static bool wiresLoad(char* problem, size_t size) {
	static const struct { const char* name; uint8_t what; } known[] = {
		{ "avg:done_r", BEAM_DONE }, { "clock_r", CLOCK }, { "gamma_xmtd_r", GAMMA_SENT }, { "gamma_rcvd_r", GAMMA_TOOK }, { "alpha_xmtd_r", ALPHA_SENT },
		{ "alpha_rcvd_r", ALPHA_TOOK }, { "coin_service_r", COINS }, { "tms:readyq_r", SPEECH_BUSY },
	};
	for (unsigned n = 0; n < 2; n++) {
		struct ArcPortLine lines[MOST_LINES];
		hw.wireCount[n] = arcPortLines(n ? "IN1" : "IN0", lines, MOST_LINES);
		for (unsigned i = 0; i < hw.wireCount[n]; i++) {
			unsigned k = 0;
			while (k < sizeof(known) / sizeof(known[0]) && strcmp(lines[i].name, known[k].name)) {
				k++;
			}
			if (k == sizeof(known) / sizeof(known[0])) {
				snprintf(problem, size, "arqCADE doesn't know what is on a wire of this set's (%s)", lines[i].name);
				return false;
			}
			hw.wires[n][i] = (struct Wire) { (uint8_t) lines[i].mask, lines[i].low, known[k].what };
		}
	}
	return true;
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	hw.isTwo = strcmp(arcGame.set->machine, "alphaone") != 0;
	hw.talks = !strcmp(arcGame.set->machine, "mhavocrv");
	const struct ArcMemory *const rom = arcMemory("alpha"), *const vectors = arcMemory("vectorrom"), *const beam = arcMemory("avg"), *const gamma = arcMemory("gamma"),
		*const steps = arcMemory("avg:prom");
	if (!rom || rom->size < 0x18000 || !vectors || vectors->size < (hw.isTwo ? 0x2000u : 0x1000u) || !beam || beam->size < 0x8000 || !steps || steps->size < 0x100
			|| (hw.isTwo && (!gamma || gamma->size < 0x4000))) {
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	}
	hw.in0 = arcPort("IN0"), hw.in1 = arcPort("IN1"), hw.dial = arcPort("DIAL"), hw.option1 = arcPort("DSW1"), hw.option2 = arcPort("DSW2");
	hw.coin = arcPort("COIN"), hw.service = arcPort("SERVICE");
	if (!wiresLoad(problem, size)) {
		return false;
	}
	hw.banks = rom->data + 0x10000;
	arcOutput.frameRate = 50;
	arcOutput.soundRate = SAMPLES * 50;
	struct AvgWiring wiring = { .kind = AVG_SPARKLING, .read = listRead, .steps = steps->data, .colors = board.colors, .bank = beam->data,
		.area = { 0, hw.isTwo ? 300 : 580, 0, hw.isTwo ? 260 : 500 } };
	avgLoad(&wiring);
	for (unsigned n = 0; n < POKEYS; n++) {
		pokeyWire(&hw.pokey[n], hw.isTwo ? POKEY_AMPLIFIED : POKEY_LINEAR, 1e3, 0, 5.0, 1250000);
		hw.pokey[n].coupled = true;
	}
	hw.pokey[0].all = hw.isTwo ? options : NULL;

	memset(bus, 0, sizeof(bus));
	struct Arc6502Bus* const a = &bus[ALPHA];
	a->kind = ARC_6502, a->readOther = alphaRead, a->writeOther = alphaWrite;
	arc6502Map(a, 0x0000, 0x01FF, board.zero, board.zero);
	arc6502Map(a, 0x0800, 0x09FF, board.stack, board.stack);
	if (hw.isTwo) {
		arc6502Map(a, 0x1800, 0x1FFF, board.ram, board.ram);
	}
	arc6502Map(a, 0x4000, 0x4FFF, board.list, board.list);
	arc6502Map(a, 0x5000, 0x5FFF, vectors->data, NULL);
	arc6502Map(a, 0x6000, 0x6FFF, vectors->data + (hw.isTwo ? 0x1000 : 0), NULL);
	arc6502Map(a, 0x7000, 0x7FFF, vectors->data + (hw.isTwo ? 0x1000 : 0), NULL);
	arc6502Map(a, 0x8000, 0xFFFF, rom->data + 0x8000, NULL);
	struct Arc6502Bus* const g = &bus[GAMMA];
	g->kind = ARC_6502, g->readOther = gammaRead, g->writeOther = gammaWrite;
	for (unsigned at = 0; at < 0x2000; at += 0x800) {
		arc6502Map(g, at, at + 0x7FF, board.gamma, board.gamma);
	}
	if (hw.isTwo) {
		arc6502Map(g, 0x8000, 0xBFFF, gamma->data, NULL);
		arc6502Map(g, 0xC000, 0xFFFF, gamma->data, NULL);
	}
	banksSet();
	hw.turns = (struct Turns) { .cpus = { { runAlpha, &board.at[ALPHA], ALPHA_CYCLE, NULL, 0 }, { runGamma, &board.at[GAMMA], GAMMA_CYCLE, &board.gammaHeld, 0 } },
		.count = hw.isTwo ? 2 : 1, .longest = FRAME, .fine = GAMMA_CYCLE, .fineUntil = &board.fineUntil, .next = next, .happen = happen };

	arcWork = (struct ArcWork) { board.zero, 0x200, 0 };
	arcWatched[0] = (struct ArcWork) { board.zero, 0x200, 0 };
	arcWatched[1] = (struct ArcWork) { board.bank[0], 0x600, 0x200 };
	arcWatched[2] = (struct ArcWork) { board.bank[1], 0x600, 0x10200 };
	arcWatched[3] = (struct ArcWork) { board.stack, 0x200, 0x800 };
	arcWatched[4] = (struct ArcWork) { hw.isTwo ? board.ram : NULL, hw.isTwo ? 0x800 : 0, 0x1800 };
	arcWatched[5] = (struct ArcWork) { board.list, 0x1000, 0x4000 };
	arcWatched[6] = (struct ArcWork) { hw.isTwo ? board.gamma : NULL, hw.isTwo ? 0x800 : 0, 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	memset(board.kept, 0xFF, sizeof(board.kept));
	arcKept.data = board.kept, arcKept.size = KEPT;
	for (unsigned n = 0; n < POKEYS; n++) {
		arcStreamPart(&voices[n]);
	}
	arcStreamPart(&speech);
	return true;
}

static void power(void) {
	uint8_t kept[KEPT];
	memcpy(kept, board.kept, sizeof(kept));
	memset(&board, 0, sizeof(board));
	memcpy(board.kept, kept, sizeof(kept));
	clocksSet();
	avgPower(&board.avg);
	for (unsigned n = 0; n < POKEYS; n++) {
		pokeyPower(&board.pokey[n], &board.pokeySound[n]);
		arcStreamSet(&voices[n], 1250000.0 / POKEY_SAMPLE, arcOutput.soundRate, 32768.0 / POKEY_FULL * (hw.isTwo ? 0.25 : 0.5));
	}
	tms5220Power(&board.speech);
	arcStreamSet(&speech, 5000000.0 / 9 / TMS5220_CLOCKS, arcOutput.soundRate, 1.0);
	for (unsigned n = 0; n < (hw.isTwo ? 2u : 1u); n++) {
		board.cpu[n].event = NEVER;
		arc6502Power(&board.cpu[n], &bus[n]);
		board.cpu[n].event = NEVER;
	}
	reset();
	board.late = arcMameLike;
}

static void frame(void) {
	if (!board.late && board.dog && !--board.dog) {
		reset();
	}
	turnsRun(&hw.turns, 0, FRAME);
	arcVectorShow();

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	soundTo(FRAME);
	for (unsigned n = 0; n < (hw.isTwo ? 4u : 2u); n++) {
		arcStreamMix(&voices[n], sums, SAMPLES);
		pokeyBoardFrame(&board.pokeySound[n], FRAME / GAMMA_CYCLE);
	}
	if (hw.talks) {
		arcStreamMix(&speech, sums, SAMPLES);
		tms5220Frame(&board.speech, arcClockFrame(&board.speechClock, FRAME));
	}
	arcSoundFinish(sums, SAMPLES);

	arc6502Frame(&board.cpu[ALPHA], (int64_t) FRAME / ALPHA_CYCLE * arcCpuPercent / 100);
	board.at[ALPHA] = paced(board.cpu[ALPHA].clock);
	if (hw.isTwo) {
		arc6502Frame(&board.cpu[GAMMA], FRAME / GAMMA_CYCLE);
		board.at[GAMMA] = board.cpu[GAMMA].clock;
	}
	board.wakes -= arcClockFrame(&board.wakeClock, FRAME);
	board.fineUntil -= board.fineUntil > 0 ? FRAME : 0;
	board.busy -= board.busy > 0 ? FRAME : 0;
	avgFrame(&board.avg, FRAME / BEAM);
	laterFrame(&board.later, FRAME);
	board.before += FRAME / ALPHA_CYCLE;
	board.late = 0;
}

static void mode(void) {
}

const struct ArcBoard mhavocBoard = { "Atari's vector boards with two processors", load, unload, power, frame, mode };
