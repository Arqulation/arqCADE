/* Copyright (c) Steve Baines, Frank Palazzolo
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/starwars.cpp and starwars_m.cpp (BSD-3-Clause). */

// Atari's vector boards of 1983 and 1985 with two 6809s: one has a matrix processor made of TTL parts and a PROM beside it, and a divider; the other
// makes the sound with four POKEYs, a TMS5220 and a 6532.

#include "starwars.h"
#include "avgdvg.h"
#include "turns.h"
#include "x2212.h"
#include "../adc0808.h"
#include "../cpu6809.h"
#include "../pokey.h"
#include "../riot.h"
#include "../slapstic.h"
#include "../tms5220.h"

#include <stdio.h>
#include <string.h>

// Units are the crystal's, 12.096 MHz
enum { MAIN, SOUND, CPUS };
enum { CYCLE = 8, WAKE = 4096 * 12, FRAME = 6 * WAKE, POKEYS = 4, SPEECH_CLOCK = 18, CONVERSION = ADC0808_CLOCKS * 16, WATCHDOG = 128 * 4096, TALKS = 1210 };
enum { SAMPLES = 1170, ACCESS = 5 };     // an access of the usual kind comes that many cycles into its instruction
#define NEVER INT64_MAX

enum { LATER_TO_SOUND, LATER_TO_MAIN, LATER_SOUND_RESET };
enum Wire { BEAM_DONE, MATH_RUNS };
enum Strobe { M_LOADS = 1, M_READS = 2, M_HALTS = 4, M_COUNTS = 8, M_CLEARS = 0x10, M_C = 0x20, M_B = 0x40, M_A = 0x80 };

static struct {
	struct Arc6809 cpu[CPUS];
	int64_t at[CPUS];                // their clocks at their nominal pace
	struct Avg avg;
	struct Pokey pokey[POKEYS];
	struct PokeySound pokeySound[POKEYS];
	struct Tms5220 speech;
	struct Riot riot;
	struct Adc0808 converter;
	struct Later later;
	struct X2212 kept;
	struct Slapstic guard;
	int64_t wake, bark, fineUntil;
	int64_t mathEnds;                // when the matrix processor says that it is through
	int32_t sum;                     // and its registers
	int16_t a, b, c;
	uint16_t step, block;
	uint16_t divisor, dividend, rest, quotient;
	uint32_t random;                 // MAME's
	uint32_t shifter;                // the board's, which moves by a quarter of the crystal
	int64_t shifted;
	uint8_t ram[0x3000], ram2[0x800], math[0x1000], soundRam[0x800];
	uint8_t toSound, soundAsked, toMain, mainAsked;
	uint8_t bank, mathRuns, late;
	uint8_t outputs, spare[4];
} board;

static struct {
	bool isLater;                    // the one with a SLAPSTIC
	const uint8_t *rom, *vectors;
	uint8_t strobes[0x400], places[0x400];  // the matrix processor's program: what it does, and with which word
	const uint32_t *in0, *in1, *option0, *option1, *stick[2];
	struct ArcPortLine lines[2];
	unsigned lineCount;
	uint8_t wires[2];
	struct PokeyWiring pokey;
	struct Turns turns;
} hw;
static struct Arc6809Bus bus[CPUS];
static struct ArcStream voices[POKEYS], speech;
static const struct Tms5220Wiring words = { .kind = TI_5220 };
static const struct SlapsticWiring guard = { 101, 0x8000, 0x9FFF, 0, false };

// --- Time ---

static int running = -1;             // which processor is on

static int64_t paced(int64_t clock) {
	return arcCpuPercent == 100 ? clock : (clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}
static int64_t unitsNow(void) {
	if (running < 0) {
		return 0;
	}
	int64_t const clock = board.cpu[running].clock + ACCESS;
	return (running == MAIN ? paced(clock) : clock) * CYCLE;
}

// --- Sound ---

static void soundTo(int64_t units) {
	for (unsigned n = 0; n < POKEYS; n++) {
		pokeyTo(&board.pokey[n], &board.pokeySound[n], &hw.pokey, units / CYCLE, &voices[n]);
	}
	tms5220To(&board.speech, &words, units / SPEECH_CLOCK, &speech);
}

static uint8_t riotIn(unsigned port) {
	soundTo(unitsNow());
	if (port) {
		return tms5220Read(&board.speech);
	}
	return (uint8_t) ((board.riot.pins[0] & 0xEB) | 0x10 | (tms5220Ready(&board.speech) ? 0 : 4));
}
static void riotOut(unsigned port, uint8_t data) {
	soundTo(unitsNow());
	if (port) {
		tms5220Write(&board.speech, &words, data);
	} else {
		tms5220Strobes(&board.speech, (uint8_t) ((data & 1 ? TMS5220_WS : 0) | (data & 2 ? TMS5220_RS : 0)));
	}
}
static void riotAsked(void) {
	board.cpu[SOUND].irq = riotAsks(&board.riot);
}
static const struct RiotBus riot = { riotIn, riotOut, riotAsked };

static void asked(void) {              // both latches' flags are lines of the 6532's port, one of which can interrupt
	riotPins(&board.riot, &riot, 0, (uint8_t) ((board.riot.pins[0] & 0x3F) | board.soundAsked << 7 | board.mainAsked << 6));
}

// --- The matrix processor ---

static void mathGoes(int64_t now) {
	unsigned clocks = 0;
	for (unsigned left = 100000; left; left--) {
		clocks += 5;
		uint8_t const does = hw.strobes[board.step], place = hw.places[board.step];
		uint8_t* const at = &board.math[(place & 0x80 ? place & 0x7F : (place & 3u) | board.block << 2) << 1];
		uint16_t const word = (uint16_t) (at[0] << 8 | at[1]);
		if (does & M_CLEARS) {
			board.sum = 0;
		}
		if (does & M_LOADS) {
			board.sum = (int32_t) ((uint32_t) word << 16);
		}
		if (does & M_READS) {
			at[0] = (uint8_t) ((uint32_t) board.sum >> 24), at[1] = (uint8_t) ((uint32_t) board.sum >> 16);
		}
		if (does & M_COUNTS) {
			board.block = (board.block + 1) & 0x1FF;
		}
		if (does & M_C) {
			board.c = (int16_t) word;
			board.sum = (int32_t) ((uint32_t) board.sum + (uint32_t) ((int64_t) (board.a - board.b) * board.c * 4));
			board.a = board.a < 0 ? -1 : 0, board.b = board.b < 0 ? -1 : 0;
			clocks += 33;
		}
		if (does & M_B) {
			board.b = (int16_t) word;
		}
		if (does & M_A) {
			board.a = (int16_t) word;
		}
		board.step = (board.step & 0x300) | ((board.step + 1) & 0xFF);
		if (does & M_HALTS) {
			break;
		}
	}
	board.mathRuns = 1, board.mathEnds = now + clocks;
}

static void divide(void) {             // (which gives wrong results where the board does)
	for (unsigned i = 1; i < 16; i++) {
		uint32_t const less = board.rest + (uint32_t) (board.divisor ^ 0xFFFF) + 1;
		board.quotient = (uint16_t) (board.quotient << 1 | (less >> 16 & 1));
		board.rest = (uint16_t) ((less & 0x10000 ? less : board.rest) << 1);
	}
}

static void mathWrite(unsigned at, uint8_t data) {
	switch (at) {
	case 0:
		board.step = (uint16_t) (data << 2);
		mathGoes(unitsNow());
		arc6809Stop();
		break;
	case 1: board.block = (uint16_t) ((board.block & 0xFF) | (data & 1) << 8); break;
	case 2: board.block = (board.block & 0x100) | data; break;
	case 4:
		board.divisor = (uint16_t) ((board.divisor & 0xFF) | data << 8);
		board.rest = board.dividend, board.quotient = 0;
		break;
	case 5:
		board.divisor = (board.divisor & 0xFF00) | data;
		divide();
		break;
	case 6: board.dividend = (uint16_t) ((board.dividend & 0xFF) | data << 8); break;
	case 7: board.dividend = (board.dividend & 0xFF00) | data; break;
	default: break;
	}
}

static void randomTo(int64_t steps) {   // 23 bits that move by themselves: five steps at a time, and then the last ones
	for (; board.shifted + 5 <= steps; board.shifted += 5) {
		board.shifter = (board.shifter << 5 | (~(board.shifter >> 18 ^ board.shifter) & 31)) & 0x7FFFFF;
	}
	for (; board.shifted < steps; board.shifted++) {
		board.shifter = (board.shifter << 1 | (~(board.shifter >> 22 ^ board.shifter >> 4) & 1)) & 0x7FFFFF;
	}
}
static uint8_t randomRead(void) {
	if (arcMameLike) {
		board.random = 1664525 * board.random + 1013904223;
		return (uint8_t) (board.random >> 16);
	}
	randomTo(unitsNow() / 4);
	return (uint8_t) (board.shifter >> 8);
}

// --- The first processor ---

static void banksSet(void) {
	struct Arc6809Bus* const b = &bus[MAIN];
	arc6809Map(b, 0x6000, 0x7FFF, hw.rom + (board.bank ? 0x10000 : 0x6000), NULL);
	if (hw.isLater) {
		arc6809Map(b, 0xA000, 0xFFFF, hw.rom + (board.bank ? 0x1C000 : 0xA000), NULL);
	}
}

static uint8_t guardedRead(uint16_t at) {    // the ROM that the SLAPSTIC guards
	uint16_t const pc = board.cpu[MAIN].cpu.pc;
	const uint8_t* const rom = hw.rom + 0x14000 + board.guard.bank * 0x2000;
	if (at != (uint16_t) (pc - 1) && pc >= 0x8002 && pc < 0xA000) {
		// Data that an instruction of this ROM's reads: with a short offset, its address takes the 6809 two cycles, in which the next byte of the
		// program and then FFFF are on its bus. That is what one of the ways to another bank waits for
		uint8_t const op = rom[pc - 0x8002], how = rom[pc - 0x8001];
		if ((op >> 4 == 6 || op >> 4 == 10 || op >> 4 == 14) && !(how & 0x80)) {
			slapsticSee(&board.guard, &guard, pc);
			slapsticSee(&board.guard, &guard, 0xFFFF);
		}
	}
	uint8_t const data = rom[at & 0x1FFF];   // (the bank changes behind what was read)
	slapsticSee(&board.guard, &guard, at);
	return data;
}

static uint8_t mainRead(uint16_t at) {
	if (at >= 0x8000) {
		return guardedRead(at);
	}
	if (at >= 0x4500 && at < 0x4600) {
		return board.kept.ram[at & 0xFF] & 0x0F;
	}
	switch (at) {
	case 0x4400:
		board.mainAsked = 0;
		asked();
		return board.toMain;
	case 0x4401: return (uint8_t) (board.soundAsked << 7 | board.mainAsked << 6);
	case 0x4700: return (uint8_t) (board.quotient >> 8);
	case 0x4701: return (uint8_t) board.quotient;
	case 0x4703: return randomRead();
	default: break;
	}
	switch (at >> 5) {
	case 0x4300 >> 5: return (uint8_t) *hw.in0;
	case 0x4320 >> 5: {
		uint8_t data = (uint8_t) *hw.in1;
		for (unsigned i = 0; i < hw.lineCount; i++) {
			bool const isHigh = hw.wires[i] == BEAM_DONE ? avgDone(&board.avg) : board.mathRuns;
			data = (uint8_t) (isHigh != hw.lines[i].low ? data | hw.lines[i].mask : data & ~hw.lines[i].mask);
		}
		return data;
	}
	case 0x4340 >> 5: return (uint8_t) *hw.option0;
	case 0x4360 >> 5: return (uint8_t) *hw.option1;
	case 0x4380 >> 5: return adc0808Read(&board.converter);
	default: return 0;
	}
}

static void outputWrite(unsigned at, bool high) {
	uint8_t const before = board.outputs;
	board.outputs = (uint8_t) (high ? before | 1u << at : before & ~(1u << at));
	if (at == 4 && board.outputs != before) {
		board.bank = high;
		banksSet();
	} else if (at == 7) {
		x2212Recall(&board.kept, !high);
	}
}

static void mainWrite(uint16_t at, uint8_t data) {
	if (at >= 0x8000) {
		if (hw.isLater) {
			slapsticSee(&board.guard, &guard, at);
		}
		return;
	}
	if (at >= 0x4500 && at < 0x4600) {
		board.kept.ram[at & 0xFF] = data & 0x0F;
		return;
	}
	if (at >= 0x4700 && at < 0x4708) {
		mathWrite(at & 7, data);
		return;
	}
	switch (at >> 5) {
	case 0x4400 >> 5:
		if (at == 0x4400) {
			laterAdd(&board.later, unitsNow(), LATER_TO_SOUND, data);
			arc6809Stop();
		}
		break;
	case 0x4600 >> 5:
		avgGo(&board.avg, unitsNow());
		arc6809Stop();
		break;
	case 0x4620 >> 5:
		avgReset(&board.avg);
		arc6809Stop();
		break;
	case 0x4640 >> 5: board.bark = unitsNow() + WATCHDOG; break;
	case 0x4660 >> 5: board.cpu[MAIN].irq = 0; break;
	case 0x4680 >> 5: outputWrite(at & 7, data & 0x80); break;
	case 0x46A0 >> 5:
		x2212Store(&board.kept, true);
		x2212Store(&board.kept, false);
		break;
	case 0x46C0 >> 5:
		if (at < 0x46C4) {
			adc0808Start(&board.converter, at & 3, unitsNow(), CONVERSION);
			arc6809Stop();
		}
		break;
	case 0x46E0 >> 5:
		if (at == 0x46E0) {
			board.soundAsked = board.mainAsked = 0;
			asked();
			laterAdd(&board.later, unitsNow(), LATER_SOUND_RESET, 0);
			arc6809Stop();
		}
		break;
	default: break;
	}
}

static uint16_t listRead(unsigned at) {   // for the vector generator: this processor's RAM, and a ROM behind it
	at &= 0x3FFF;
	return at < 0x3000 ? board.ram[at] : hw.vectors[at & 0xFFF];
}

// --- The second ---

static uint8_t soundRead(uint16_t at) {
	if (at >= 0x0800 && at < 0x1000) {
		board.soundAsked = 0;
		asked();
		return board.toSound;
	} else if (at >= 0x1000 && at < 0x1080) {
		return board.riot.ram[at & 0x7F];
	} else if (at >= 0x1080 && at < 0x10A0) {
		return riotRead(&board.riot, &riot, at & 0x1F, unitsNow() / CYCLE);
	}
	return 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at < 0x0800) {
		laterAdd(&board.later, unitsNow(), LATER_TO_MAIN, data);
		arc6809Stop();
	} else if (at >= 0x1000 && at < 0x1080) {
		board.riot.ram[at & 0x7F] = data;
	} else if (at >= 0x1080 && at < 0x10A0) {
		riotWrite(&board.riot, &riot, at & 0x1F, data, unitsNow() / CYCLE);
		arc6809Stop();
	} else if (at >= 0x1800 && at < 0x1840) {
		soundTo(unitsNow());
		pokeyBoardWrite(&board.pokey[at >> 3 & 3], &hw.pokey, (at & 7) | (at >> 2 & 8), data);
	}
}

// --- The board ---

static void run(unsigned n, int64_t until) {
	running = (int) n;
	arc6809Run(&board.cpu[n], &bus[n], n == MAIN ? (until * arcCpuPercent + 99) / 100 : until);
	running = -1;
	board.at[n] = n == MAIN ? paced(board.cpu[n].clock) : board.cpu[n].clock;
}
static void runMain(int64_t until) {
	run(MAIN, until);
}
static void runSound(int64_t until) {
	run(SOUND, until);
}

static int64_t least(int64_t a, int64_t b) {
	return a < b ? a : b;
}
static int64_t riotTime(void) {
	int64_t const at = riotNext(&board.riot);
	return at == NEVER ? NEVER : at * CYCLE;
}
static int64_t speechTime(void) {
	int64_t const at = tms5220Next(&board.speech);
	return at == NEVER ? NEVER : at * SPEECH_CLOCK;
}
static int64_t next(void) {
	int64_t first = least(laterNext(&board.later), least(board.wake, board.bark));
	first = least(first, least(board.mathRuns ? board.mathEnds : NEVER, board.converter.busy ? board.converter.done : NEVER));
	return least(first, least(avgNext(&board.avg), least(riotTime(), speechTime())));
}

static void reset(int64_t now) {
	board.outputs = 0, board.bank = 0;
	banksSet();
	x2212Recall(&board.kept, true);
	slapsticReset(&board.guard, &guard);
	arc6809Reset(&board.cpu[MAIN], &bus[MAIN]);
	arc6809Reset(&board.cpu[SOUND], &bus[SOUND]);
	board.cpu[MAIN].irq = 0;
	riotReset(&board.riot, &riot);
	avgReset(&board.avg);
	board.soundAsked = board.mainAsked = 0;
	asked();
	board.step = board.block = 0, board.mathRuns = 0;
	board.wake = now + WAKE, board.bark = now + WATCHDOG;
}

static void happen(int64_t now) {
	struct LaterOne one;
	for (int64_t at = next(); at <= now; at = next()) {
		if (laterTake(&board.later, at, &one)) {
			switch (one.what) {
			case LATER_TO_SOUND:
				board.toSound = one.data, board.soundAsked = 1;
				asked();
				board.fineUntil = at + TALKS;
				break;
			case LATER_TO_MAIN:
				board.toMain = one.data, board.mainAsked = 1;
				asked();
				board.fineUntil = at + TALKS;
				break;
			default: arc6809Reset(&board.cpu[SOUND], &bus[SOUND]); break;
			}
		} else if (board.wake <= at) {
			board.wake += WAKE;
			board.cpu[MAIN].irq = 1;
		} else if (board.bark <= at) {
			reset(at);
		} else if (board.mathRuns && board.mathEnds <= at) {
			board.mathRuns = 0;
		} else if (board.converter.busy && board.converter.done <= at) {
			adc0808Done(&board.converter, board.converter.input < 2 ? (uint8_t) *hw.stick[board.converter.input] : 0);
		} else if (avgNext(&board.avg) <= at) {
			avgTo(&board.avg, at);
		} else if (riotTime() <= at) {
			riotTo(&board.riot, &riot, at / CYCLE);
		} else {
			soundTo(at);
		}
	}
}

static void stateLoaded(void) {
	for (unsigned n = 0; n < CPUS; n++) {
		arc6809Loaded(&board.cpu[n]);
	}
	avgLoaded(&board.avg);
	laterLoaded(&board.later);
	for (unsigned n = 0; n < POKEYS; n++) {
		pokeyBoardLoaded(&board.pokey[n], &board.pokeySound[n]);
	}
	tms5220Loaded(&board.speech, &words);
	riotLoaded(&board.riot);
	slapsticLoaded(&board.guard);
	board.step &= 0x3FF, board.block &= 0x1FF;
	board.wake = board.wake < -WAKE || board.wake > 2 * WAKE ? WAKE : board.wake;
	board.shifted = board.shifted < -8 || board.shifted > FRAME ? 0 : board.shifted, board.shifter &= 0x7FFFFF;
	board.soundAsked &= 1, board.mainAsked &= 1, board.bank &= 1, board.mathRuns &= 1, board.late &= 1;
	banksSet();
}

static void unload(void) {
	arcVectorFree();
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	hw.isLater = !strcmp(arcGame.set->machine, "esb");
	const struct ArcMemory *const rom = arcMemory("maincpu"), *const vectors = arcMemory("vectorrom"), *const program = arcMemory("audiocpu"),
		*const math = arcMemory("user2"), *const steps = arcMemory("avg:prom");
	if (!rom || rom->size < (hw.isLater ? 0x22000u : 0x12000u) || !vectors || vectors->size < 0x1000 || !program || program->size < 0x10000
			|| !math || math->size < 0x1000 || !steps || steps->size < 0x100) {
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	}
	hw.rom = rom->data, hw.vectors = vectors->data;
	for (unsigned i = 0; i < 0x400; i++) {   // four PROMs of four bits
		const uint8_t* const p = math->data + i;
		hw.strobes[i] = (uint8_t) (p[0] << 4 | (p[0x400] & 15));
		hw.places[i] = (uint8_t) (p[0x800] << 4 | (p[0xC00] & 15));
	}
	hw.in0 = arcPort("IN0"), hw.in1 = arcPort("IN1"), hw.option0 = arcPort("DSW0"), hw.option1 = arcPort("DSW1");
	hw.stick[0] = arcPort("STICKY"), hw.stick[1] = arcPort("STICKX");
	hw.lineCount = arcPortLines("IN1", hw.lines, 2);
	for (unsigned i = 0; i < hw.lineCount; i++) {
		hw.wires[i] = strcmp(hw.lines[i].name, "avg:done_r") ? MATH_RUNS : BEAM_DONE;
	}
	arcOutput.frameRate = (double) AVG_HERTZ / FRAME;
	arcOutput.soundRate = SAMPLES * arcOutput.frameRate;
	struct AvgWiring wiring = { .kind = AVG_BRIGHT, .read = listRead, .steps = steps->data, .area = { 0, 250, 0, 280 } };
	avgLoad(&wiring);
	pokeyWire(&hw.pokey, POKEY_LINEAR, 0, 0, 0, AVG_HERTZ / CYCLE);
	hw.pokey.coupled = true;

	memset(bus, 0, sizeof(bus));
	struct Arc6809Bus* const m = &bus[MAIN];
	m->readOther = mainRead, m->writeOther = mainWrite;
	arc6809Map(m, 0x0000, 0x2FFF, board.ram, board.ram);
	arc6809Map(m, 0x3000, 0x3FFF, hw.vectors, NULL);
	arc6809Map(m, 0x4800, 0x4FFF, board.ram2, board.ram2);
	arc6809Map(m, 0x5000, 0x5FFF, board.math, board.math);
	if (!hw.isLater) {
		arc6809Map(m, 0x8000, 0xFFFF, hw.rom + 0x8000, NULL);
	}
	struct Arc6809Bus* const s = &bus[SOUND];
	s->readOther = soundRead, s->writeOther = soundWrite;
	arc6809Map(s, 0x2000, 0x27FF, board.soundRam, board.soundRam);
	arc6809Map(s, 0x4000, 0x7FFF, program->data + 0x4000, NULL);
	arc6809Map(s, 0xB000, 0xFFFF, program->data + 0xB000, NULL);
	banksSet();
	hw.turns = (struct Turns) { .cpus = { { runMain, &board.at[MAIN], CYCLE, NULL, 0 }, { runSound, &board.at[SOUND], CYCLE, NULL, 0 } },
		.count = CPUS, .longest = FRAME, .fine = CYCLE, .fineUntil = &board.fineUntil, .next = next, .happen = happen };

	arcWork = (struct ArcWork) { board.ram2, sizeof(board.ram2), 0x4800 };
	arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0 };
	arcWatched[1] = (struct ArcWork) { board.ram2, sizeof(board.ram2), 0x4800 };
	arcWatched[2] = (struct ArcWork) { board.math, sizeof(board.math), 0x5000 };
	arcWatched[3] = (struct ArcWork) { board.soundRam, sizeof(board.soundRam), 0x12000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	x2212Blank(&board.kept);
	arcKept.data = board.kept.kept, arcKept.size = X2212_SIZE;
	for (unsigned n = 0; n < POKEYS; n++) {
		arcStreamPart(&voices[n]);
	}
	arcStreamPart(&speech);
	return true;
}

static void power(void) {
	uint8_t kept[X2212_SIZE];
	memcpy(kept, board.kept.kept, sizeof(kept));
	memset(&board, 0, sizeof(board));
	memcpy(board.kept.kept, kept, sizeof(kept));
	x2212Power(&board.kept);
	board.random = 0x9D14ABD7;
	avgPower(&board.avg);
	riotPower(&board.riot);
	for (unsigned n = 0; n < POKEYS; n++) {
		pokeyPower(&board.pokey[n], &board.pokeySound[n]);
		arcStreamSet(&voices[n], (double) AVG_HERTZ / CYCLE / POKEY_SAMPLE, arcOutput.soundRate, 32768.0 / POKEY_FULL * 0.2);
	}
	tms5220Power(&board.speech);
	arcStreamSet(&speech, (double) AVG_HERTZ / SPEECH_CLOCK / TMS5220_CLOCKS, arcOutput.soundRate, 0.5);
	banksSet();
	for (unsigned n = 0; n < CPUS; n++) {
		arc6809Power(&board.cpu[n], &bus[n]);
	}
	reset(0);
	board.late = arcMameLike;
}

static void frame(void) {
	turnsRun(&hw.turns, 0, FRAME);
	arcVectorShow();

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	soundTo(FRAME);
	riotTo(&board.riot, &riot, FRAME / CYCLE);
	for (unsigned n = 0; n < POKEYS; n++) {
		arcStreamMix(&voices[n], sums, SAMPLES);
		pokeyBoardFrame(&board.pokeySound[n], FRAME / CYCLE);
	}
	arcStreamMix(&speech, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);

	board.cpu[MAIN].clock -= (int64_t) FRAME / CYCLE * arcCpuPercent / 100, board.cpu[SOUND].clock -= FRAME / CYCLE;
	board.at[MAIN] = paced(board.cpu[MAIN].clock), board.at[SOUND] = board.cpu[SOUND].clock;
	tms5220Frame(&board.speech, FRAME / SPEECH_CLOCK);
	riotFrame(&board.riot, FRAME / CYCLE);
	avgFrame(&board.avg, FRAME);
	laterFrame(&board.later, FRAME);
	randomTo(FRAME / 4);
	board.shifted -= FRAME / 4;
	board.wake -= FRAME, board.bark -= FRAME;
	board.mathEnds -= board.mathRuns ? FRAME : 0;
	board.converter.done -= board.converter.busy ? FRAME : 0;
	board.fineUntil -= board.fineUntil > 0 ? FRAME : 0;
	board.late = 0;
}

static void mode(void) {
}

const struct ArcBoard starwarsBoard = { "Atari's vector boards with a matrix processor", load, unload, power, frame, mode };
