/* Copyright (c) Hedley Rainnie, Aaron Giles, Couriersud, Paul Forgey
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/quantum.cpp (BSD-3-Clause). */

// An Atari vector board with a 68000: a vector generator that reads 16 bits at a time, two POKEYs, and a trackball

#include "quantum.h"
#include "avgdvg.h"
#include "turns.h"
#include "x2212.h"
#include "../discrete/discrete.h"
#include "../pokey.h"

#include <stdio.h>
#include <string.h>

// Units are the vector generator's clocks, two to a cycle of the 68000
enum { CYCLE = 2, FRAME = AVG_HERTZ / 60, WAKE = 4096 * 12, SAMPLES = 800, POKEY_HERTZ = 600000, ROM = 0x14000, WATCHDOG = 180 };
#define NEVER INT64_MAX

static struct {
	struct Arc68k cpu;
	int64_t at;                  // its clock at its nominal pace
	struct Avg avg;
	struct Pokey pokey[2];
	struct PokeySound pokeySound[2];
	struct X2212 kept;
	int64_t wake;
	uint16_t ram[0x5000 / 2], list[0x2000 / 2];
	uint8_t colors[16];
	uint8_t dog, late, spare[6];
} board;

static struct {
	uint16_t rom[ROM / 2];
	const uint32_t *system, *trackX, *trackY, *options[2];
	struct ArcPortLine done;
	struct PokeyWiring pokey[2];
	struct ArcStream* circuit;
	struct Turns turns;
} hw;
static struct Arc68kBus bus;
static struct ArcStream voices[2];

// --- Sound ---

static const discrete_op_amp_filt_info pokeyFilter = { RES_K(220), 0, 0, 0, RES_K(220), CAP_U(0.022), CAP_U(0.1), 0, 0, 15, -15 };
static const discrete_mixer_desc mixer = { DISC_MIXER_IS_OP_AMP, { RES_K(220), RES_K(220) }, { 0 }, { CAP_U(0.1), CAP_U(0.1) }, 0, RES_K(220), 0, 0, 0, 1 };
DISCRETE_SOUND_START(amplifiers)
	DISCRETE_INPUTX_STREAM(NODE_100, 0, 5.0 / 32768, 5.0)
	DISCRETE_INPUTX_STREAM(NODE_110, 1, 5.0 / 32768, 5.0)
	DISCRETE_OP_AMP_FILTER(NODE_150, 1, NODE_100, 0, DISC_OP_AMP_FILTER_IS_BAND_PASS_1, &pokeyFilter)
	DISCRETE_MIXER2(NODE_290, 1, NODE_150, NODE_110, &mixer)
	DISCRETE_OUTPUT(NODE_290, 8192)
DISCRETE_SOUND_END

static uint8_t pot0(unsigned n) {
	return *hw.options[0] >> n & 1 ? 0x80 : 0;
}
static uint8_t pot1(unsigned n) {
	return *hw.options[1] >> n & 1 ? 0x80 : 0;
}

// --- Memory ---

static bool running;

static int64_t paced(int64_t clock) {
	return arcCpuPercent == 100 ? clock : (clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}
static int64_t unitsNow(void) {
	return running ? paced(arc68kNow()) * CYCLE : 0;
}

static void soundTo(int64_t units) {
	for (unsigned n = 0; n < 2; n++) {
		pokeyTo(&board.pokey[n], &board.pokeySound[n], &hw.pokey[n], units * (POKEY_HERTZ / 60) / FRAME, &voices[n]);
	}
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	address &= 0xFFFFFE;
	if (address >= 0x840000 && address < 0x840040) {
		if (!(mask & 0xFF)) {
			return 0;
		}
		unsigned const n = address >> 5 & 1;
		soundTo(unitsNow());
		return pokeyBoardRead(&board.pokey[n], &hw.pokey[n], address >> 1 & 15);
	} else if (address >= 0x900000 && address < 0x900200) {
		return board.kept.ram[address >> 1 & 0xFF] & 0x0F;
	} else if (address == 0x940000) {
		return (uint16_t) (*hw.trackY << 4 | *hw.trackX);
	} else if (address == 0x948000) {
		return (uint16_t) ((*hw.system & ~hw.done.mask) | (avgDone(&board.avg) ? hw.done.mask : 0));
	}
	return 0;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	address &= 0xFFFFFE;
	bool const isLow = mask & 0xFF;
	if (address >= 0x840000 && address < 0x840040 && isLow) {
		unsigned const n = address >> 5 & 1;
		soundTo(unitsNow());
		pokeyBoardWrite(&board.pokey[n], &hw.pokey[n], address >> 1 & 15, (uint8_t) data);
	} else if (address >= 0x900000 && address < 0x900200 && isLow) {
		board.kept.ram[address >> 1 & 0xFF] = data & 0x0F;
	} else if (address >= 0x950000 && address < 0x950020 && isLow) {
		board.colors[address >> 1 & 15] = (uint8_t) data;
	} else if (address == 0x958000 && isLow) {
		x2212Store(&board.kept, data >> 2 & 1);
		board.avg.flipX = data >> 6 & 1, board.avg.flipY = data >> 7 & 1;
	} else if (address == 0x960000) {
		x2212Recall(&board.kept, true);
		x2212Recall(&board.kept, false);
	} else if (address == 0x968000) {
		avgReset(&board.avg);
		arc68kStop();
	} else if (address == 0x970000) {
		avgGo(&board.avg, unitsNow());
		arc68kStop();
	} else if (address == 0x978000) {
		board.dog = WATCHDOG;
	}
}

static uint16_t listRead(unsigned at) {
	return board.list[(at & 0x1FFF) >> 1];
}

static void acknowledge(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- The board ---

static void run(int64_t until) {
	running = true;
	arc68kRun(&board.cpu, &bus, (until * arcCpuPercent + 99) / 100);
	running = false;
	board.at = paced(board.cpu.clock);
}

static int64_t next(void) {
	int64_t const beam = avgNext(&board.avg);
	return beam < board.wake ? beam : board.wake;
}
static void happen(int64_t now) {
	for (int64_t at = next(); at <= now; at = next()) {
		if (board.wake <= at) {
			board.wake += WAKE;
			arc68kIrq(&board.cpu, 1);
		} else {
			avgTo(&board.avg, at);
		}
	}
}

static void reset(void) {
	arc68kReset(&board.cpu, &bus);
	arc68kIrq(&board.cpu, 0);
	avgReset(&board.avg);
	board.dog = 0;
}

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu);
	avgLoaded(&board.avg);
	for (unsigned n = 0; n < 2; n++) {
		pokeyBoardLoaded(&board.pokey[n], &board.pokeySound[n]);
	}
	board.wake = board.wake < -WAKE || board.wake > 2 * WAKE ? WAKE : board.wake;
	board.late &= 1;
}

static void unload(void) {
	arcVectorFree();
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory *const rom = arcMemory("maincpu"), *const steps = arcMemory("avg:prom");
	if (!rom || rom->size < ROM || !steps || steps->size < 0x100) {
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	}
	memcpy(hw.rom, rom->data, ROM);
	arcWordsToHost((uint8_t*) hw.rom, ROM);
	hw.system = arcPort("SYSTEM"), hw.trackX = arcPort("TRACKX"), hw.trackY = arcPort("TRACKY"), hw.options[0] = arcPort("DSW0"), hw.options[1] = arcPort("DSW1");
	arcPortLines("SYSTEM", &hw.done, 1);
	arcOutput.frameRate = 60;
	arcOutput.soundRate = SAMPLES * 60;
	struct AvgWiring wiring = { .kind = AVG_WORDS, .read = listRead, .steps = steps->data, .colors = board.colors, .area = { 0, 900, 0, 600 } };
	avgLoad(&wiring);
	for (unsigned n = 0; n < 2; n++) {
		pokeyWire(&hw.pokey[n], POKEY_AMPLIFIED, 1e3, 0, 5.0, POKEY_HERTZ);
		hw.pokey[n].pot = n ? pot1 : pot0;
		arcStreamPart(&voices[n]);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0x000000, 0x013FFF, hw.rom, NULL);
	arc68kMap(&bus, 0x018000, 0x01CFFF, board.ram, board.ram);
	arc68kMap(&bus, 0x800000, 0x801FFF, board.list, board.list);
	hw.turns = (struct Turns) { .cpus = { { run, &board.at, CYCLE, NULL, 0 } }, .count = 1, .longest = FRAME, .next = next, .happen = happen };

	arcWork = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), 0x18000 };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), 0x18000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.list, sizeof(board.list), 0x800000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	x2212Blank(&board.kept);
	arcKept.data = board.kept.kept, arcKept.size = X2212_SIZE;
	if (!arcDiscreteLoad(amplifiers, AVG_HERTZ, (void (*)(uint64_t)) NULL, problem, size)) {
		unload();
		return false;
	}
	hw.circuit = arcDiscreteOutput(0, arcOutput.soundRate, 0.5);
	for (unsigned n = 0; n < 2; n++) {
		arcDiscreteStream(n, &voices[n], (double) POKEY_HERTZ / POKEY_SAMPLE, 32768.0 / POKEY_FULL);
	}
	return true;
}

static void power(void) {
	uint8_t kept[X2212_SIZE];
	memcpy(kept, board.kept.kept, sizeof(kept));
	memset(&board, 0, sizeof(board));
	memcpy(board.kept.kept, kept, sizeof(kept));
	x2212Power(&board.kept);
	avgPower(&board.avg);
	for (unsigned n = 0; n < 2; n++) {
		pokeyPower(&board.pokey[n], &board.pokeySound[n]);
		arcStreamSet(&voices[n], (double) POKEY_HERTZ / POKEY_SAMPLE, arcOutput.soundRate, 1.0);
	}
	arcDiscretePower();
	arc68kPower(&board.cpu, &bus);
	reset();
	board.wake = WAKE;
	board.late = arcMameLike;
}

static void frame(void) {
	if (!board.late && board.dog && !--board.dog) {
		reset();
		board.wake = WAKE;
	}
	turnsRun(&hw.turns, 0, FRAME);
	arcVectorShow();

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	soundTo(FRAME);
	arcDiscreteFrame(FRAME);
	arcStreamMix(hw.circuit, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);

	arc68kFrame(&board.cpu, (int64_t) FRAME / CYCLE * arcCpuPercent / 100);
	board.at = paced(board.cpu.clock);
	for (unsigned n = 0; n < 2; n++) {
		pokeyBoardFrame(&board.pokeySound[n], POKEY_HERTZ / 60);
	}
	board.wake -= FRAME;
	avgFrame(&board.avg, FRAME);
	board.late = 0;
}

static void mode(void) {
}

const struct ArcBoard quantumBoard = { "Atari's vector board with a 68000", load, unload, power, frame, mode };
