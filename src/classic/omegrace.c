/* Copyright (c) Bernd Wiebelt
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's bally/omegrace.cpp (BSD-3-Clause). */

// Midway's vector board of 1981: a Z80, which a counter calls 244 times a second, and Atari's digital vector generator with its PROM wired another way. A
// second Z80 plays two AY-3-8912s.

#include "avgdvg.h"
#include "omegrace.h"
#include "turns.h"
#include "../psg.h"

#include <stdio.h>
#include <string.h>

// Units: 1,512,000,000 a second, of which the processors' cycles and the generator's clock are whole numbers
enum {
	SECOND = 1512000000, RATE = 40, FRAME = SECOND / RATE, MAIN_UNIT = 504, SOUND_UNIT = 1008, BEAM_UNIT = SECOND / AVG_HERTZ,
	CALL = 12288 * MAIN_UNIT, WATCHDOG = 262144 * MAIN_UNIT, PSG_UNIT = 12 * SOUND_UNIT, SAMPLES = 1200,
	RAM = 0xC00, KEPT = 0x100, LIST = 0x1000, IO_EARLY = 3,        // (the cycles before the end of an IN or an OUT at which it is on the bus)
};
#define NEVER INT64_MAX
enum { MAIN, SOUND, CPUS };

static struct {
	struct ArcZ80 main, sound;
	struct Avg avg;
	struct Psg psg[2];
	struct Later later;
	int64_t at[CPUS];
	int64_t call, dog;           // when these come, in units from the frame's start
	uint8_t ram[RAM], list[LIST], soundRam[0x400];
	uint8_t kept[KEPT];
	uint8_t command, late, spare[6];
} board;
static struct {
	const uint8_t *rom, *pictures;
	const uint32_t *in[2], *switches[2], *dial[2], *done;
	uint32_t doneBit;
	bool doneLow;
	uint8_t steps[0x100];        // the generator's PROM
	struct Turns turns;
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct ArcStream tones[2];
static int running = -1;

static int64_t paced(int64_t clock) {
	return arcCpuPercent == 100 ? clock : (clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}

static int64_t unitsNow(void) {  // of the IN or the OUT that the processor makes
	int64_t const cycles = arcZ80Now() - IO_EARLY;
	return cycles < 0 ? 0 : running == SOUND ? cycles * SOUND_UNIT : paced(cycles) * MAIN_UNIT;
}

// --- The main processor ---

static void taken(void) {
	board.main.irq = 0;
}

static uint8_t mainIn(uint16_t port) {
	switch (port & 0xFF) {
	case 0x08:                   // (the generator is started by a read)
		avgGo(&board.avg, unitsNow() / BEAM_UNIT);
		arcZ80Stop();
		return 0;
	case 0x09:
		board.dog = unitsNow() + WATCHDOG;
		return 0;
	case 0x0B: return (uint8_t) ((*hw.done & ~hw.doneBit) | (avgDone(&board.avg) != hw.doneLow ? hw.doneBit : 0));
	case 0x10: return (uint8_t) *hw.switches[0];
	case 0x11: return (uint8_t) *hw.in[0];
	case 0x12: return (uint8_t) *hw.in[1];
	case 0x15: case 0x16: {      // a disk with holes, in Gray's code
		unsigned const place = *hw.dial[(port & 0xFF) - 0x15] & 0x3F, code = place ^ place >> 1 ^ 0x3F;
		return (uint8_t) ((port & 0xFF) == 0x15 ? code << 2 : code);
	}
	case 0x17: return (uint8_t) *hw.switches[1];
	default: return 0;
	}
}

static void mainOut(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 0x0A: avgReset(&board.avg); break;
	case 0x13: board.avg.flipX = board.avg.flipY = !(data >> 6 & 1); break;
	case 0x14:
		laterAdd(&board.later, unitsNow(), 0, data);
		arcZ80Stop();
		break;
	default: break;
	}
}

static uint8_t nothing(uint16_t address) {
	(void) address;
	return 0;
}

static void nowhere(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

static uint16_t listRead(unsigned at) {  // for the vector generator, which sees what the processor does from 8000 on
	unsigned const from = (0x8000 + at) & 0xFFFF;
	const uint8_t* const page = bus.read[from >> 8];
	return page ? page[from & 0xFF] : 0;
}

// --- The sound's ---

static const struct PsgWiring wiring = { .steps = 1 };

static uint8_t soundIn(uint16_t port) {
	if (port & 0xFF) {
		return 0;
	}
	board.sound.irq = 0;
	return board.command;
}

static void soundOut(uint16_t port, uint8_t data) {
	unsigned const at = port & 0xFF, n = at >> 1;
	if (n > 1) {
		return;
	}
	if (at & 1) {
		psgTo(&board.psg[n], &wiring, unitsNow() / PSG_UNIT, &tones[n]);
		psgWrite(&board.psg[n], &wiring, data);
	} else {
		psgAddress(&board.psg[n], data);
	}
}

// --- Turns ---

static void reset(void) {
	arcZ80Reset(&board.main);
	arcZ80Reset(&board.sound);
	avgReset(&board.avg);
}

static int64_t next(void) {
	int64_t const beam = avgNext(&board.avg), command = laterNext(&board.later);
	int64_t first = board.call < board.dog ? board.call : board.dog;
	first = command < first ? command : first;
	return beam != NEVER && beam * BEAM_UNIT < first ? beam * BEAM_UNIT : first;
}

static void happen(int64_t now) {
	struct LaterOne one;
	for (int64_t at = next(); at <= now; at = next()) {
		if (laterTake(&board.later, at, &one)) {
			board.command = one.data, board.sound.irq = 1;
		} else if (board.call <= at) {
			board.main.irq = 1, board.sound.nmi = 1;
			board.call += CALL;
		} else if (board.dog <= at) {
			for (unsigned n = 0; n < 2; n++) {
				psgTo(&board.psg[n], &wiring, at / PSG_UNIT, &tones[n]);
				for (unsigned i = 0; i < 16; i++) {
					psgAddress(&board.psg[n], (uint8_t) i);
					psgWrite(&board.psg[n], &wiring, 0);
				}
			}
			reset();
			board.dog += WATCHDOG;
		} else {
			avgTo(&board.avg, at / BEAM_UNIT);
		}
	}
}

static void runMain(int64_t until) {
	running = MAIN;
	arcZ80Run(&board.main, &bus, (until * arcCpuPercent + 99) / 100);
	running = -1;
	board.at[MAIN] = paced(board.main.clock);
}

static void runSound(int64_t until) {
	running = SOUND;
	arcZ80Run(&board.sound, &soundBus, until);
	running = -1;
	board.at[SOUND] = board.sound.clock;
}

// --- The board ---

static void stateLoaded(void) {
	arcZ80Loaded(&board.main);
	arcZ80Loaded(&board.sound);
	avgLoaded(&board.avg);
	laterLoaded(&board.later);
	for (unsigned n = 0; n < 2; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&tones[n]);
	}
	board.at[MAIN] = paced(board.main.clock), board.at[SOUND] = board.sound.clock;
	board.call = board.call < 0 || board.call > CALL ? CALL : board.call;
	board.dog = board.dog < 0 || board.dog > WATCHDOG ? WATCHDOG : board.dog;
	board.late &= 1;
}

static void unload(void) {
	arcVectorFree();
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const program = arcMemory("maincpu"), *const pictures = arcMemory("vectorrom"), *const sound = arcMemory("audiocpu");
	const struct ArcMemory* const steps = arcMemory("dvg:prom");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x4000 || !pictures || pictures->size < 0x1000 || !sound || sound->size < 0x800 || !steps || steps->size < sizeof(hw.steps)) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < sizeof(hw.steps); i++) {      // two wires each of its lower four are the other way round
		uint8_t const step = steps->data[i];
		hw.steps[i] = (uint8_t) ((step & 0xF0) | (step << 2 & 0x0C) | (step >> 2 & 0x03));
	}
	hw.rom = program->data, hw.pictures = pictures->data;
	hw.in[0] = arcPort("IN0"), hw.in[1] = arcPort("IN1"), hw.switches[0] = arcPort("DSW1"), hw.switches[1] = arcPort("DSW2");
	hw.dial[0] = arcPort("SPIN0"), hw.dial[1] = arcPort("SPIN1"), hw.done = arcPort("AVGDVG");
	struct ArcPortLine line;
	if (arcPortLines("AVGDVG", &line, 1)) {
		hw.doneBit = line.mask, hw.doneLow = line.low;
	}
	struct AvgWiring const beam = { .kind = AVG_DIGITAL, .read = listRead, .steps = hw.steps, .area = { 522, 1566, 522, 1566 } };
	avgLoad(&beam);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = nothing, bus.writeOther = nowhere, bus.in = mainIn, bus.out = mainOut, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0x3FFF, hw.rom, NULL);
	arcZ80Map(&bus, 0x4000, 0x4BFF, board.ram, board.ram);
	arcZ80Map(&bus, 0x5C00, 0x5CFF, board.kept, board.kept);
	arcZ80Map(&bus, 0x8000, 0x8FFF, board.list, board.list);
	arcZ80Map(&bus, 0x9000, 0x9FFF, hw.pictures, NULL);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = nothing, soundBus.writeOther = nowhere, soundBus.in = soundIn, soundBus.out = soundOut;
	arcZ80Map(&soundBus, 0x0000, 0x07FF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x0800, 0x0FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x1000, 0x13FF, board.soundRam, board.soundRam);

	arcOutput.frameRate = RATE, arcOutput.soundRate = SAMPLES * RATE;
	arcWork = (struct ArcWork) { board.ram, RAM, 0x4000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.list, LIST, 0x8000 };
	arcWatched[2] = (struct ArcWork) { board.kept, KEPT, 0x5C00 };
	arcWatched[3] = (struct ArcWork) { board.soundRam, sizeof(board.soundRam), 0x1000 };
	arcKept = (struct ArcKept) { board.kept, KEPT };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&tones[0]);
	arcStreamPart(&tones[1]);
	return true;
}

static void power(void) {
	uint8_t kept[KEPT];
	memcpy(kept, board.kept, KEPT);
	memset(&board, 0, sizeof(board));
	memcpy(board.kept, kept, KEPT);
	arcZ80Power(&board.main);
	arcZ80Power(&board.sound);
	board.main.event = board.sound.event = NEVER;
	board.main.vector = board.sound.vector = 0xFF;
	avgPower(&board.avg);
	for (unsigned n = 0; n < 2; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&tones[n], (double) SECOND / PSG_UNIT, arcOutput.soundRate, 0.125);
	}
	board.call = CALL, board.dog = WATCHDOG;
	reset();
	board.late = arcMameLike;
}

static void frame(void) {
	board.late = 0;
	hw.turns = (struct Turns) { .cpus = { { runMain, &board.at[MAIN], MAIN_UNIT, NULL, 0 }, { runSound, &board.at[SOUND], SOUND_UNIT, NULL, 0 } },
		.count = CPUS, .longest = SECOND / 60, .next = next, .happen = happen };
	turnsRun(&hw.turns, 0, FRAME);
	arcVectorShow();

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	for (unsigned n = 0; n < 2; n++) {
		psgTo(&board.psg[n], &wiring, FRAME / PSG_UNIT, &tones[n]);
		psgFrame(&board.psg[n], FRAME / PSG_UNIT);
		arcStreamMix(&tones[n], sums, SAMPLES);
	}
	arcSoundFinish(sums, SAMPLES);

	arcZ80Frame(&board.main, (int64_t) (FRAME / MAIN_UNIT) * arcCpuPercent / 100);
	arcZ80Frame(&board.sound, FRAME / SOUND_UNIT);
	board.at[MAIN] = paced(board.main.clock), board.at[SOUND] = board.sound.clock;
	avgFrame(&board.avg, FRAME / BEAM_UNIT);
	laterFrame(&board.later, FRAME);
	board.call -= FRAME, board.dog -= FRAME;
}

static void mode(void) {
}

const struct ArcBoard omegraceBoard = { "Midway's vector board", load, unload, power, frame, mode };
