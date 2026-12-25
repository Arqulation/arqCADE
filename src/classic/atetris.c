/* Copyright (c) Zsolt Vasvari, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/atetris.cpp (BSD-3-Clause). */

// Atari's board of 1988: a 6502, one map of 8 x 8 tiles in 256 colors, two POKEYs, an EEPROM that a write unlocks for the next one, and a SLAPSTIC
// that picks one of two halves of the program. The copies have three SN76489s in the POKEYs' places, or an 8749 that plays on four of them what the
// program means for the POKEYs.

#include "atetris.h"
#include "turns.h"
#include "../cpu6502.h"
#include "../cpu8048.h"
#include "../pokey.h"
#include "../slapstic.h"
#include "../sn.h"

#include <stdio.h>
#include <string.h>

enum { MAIN, SOUND, CPUS };
enum { WIDTH = 336, HEIGHT = 240, LINES = 262, LINE_DOTS = 456, COLUMNS = 64, SAMPLES = 800, POKEYS = 2, CHIPS = 4, KEPT = 0x200, WATCHDOG = 180 };
enum { ASKINGS = 8, FIRST_ASKING = 2, ASKING_LINES = 32, SECOND_ASKING = 38 };  // the interrupt's line changes at lines 240, 16, 48 ... 208
enum { LATER_PLACE, LATER_DATA };                                              // what the program sends to the 8749
enum { PLACE_BASE = 0x20 };
#define NEVER INT64_MAX

enum Sound { SOUND_POKEYS, SOUND_THREE, SOUND_MCU };
// Units of time: how many of them a dot, a cycle of either processor, and a step of the SN76489s has
struct Pace {
	int64_t second;
	int32_t dot, cycle[CPUS], step;
};
struct Machine {
	const char* name;
	uint8_t sound;
	bool hasSwitch;                // a write to the coin counters picks the program's half too
	bool isBare;                   // MAME knows nothing but the picture of it
	struct Pace pace, mame;        // MAME's clocks are whole hertz
};
#define CRYSTAL 14318181
#define ATARI { CRYSTAL * 22000000ll, 44000000, { 176000000, 0 }, 0 }
#define ATARI_MAME { 7159090 * 894886ll, 894886, { 3579545, 0 }, 0 }
static const struct Machine machines[] = {
	{ "atetris", SOUND_POKEYS, false, false, ATARI, ATARI_MAME },
	{ "atetrisbp", SOUND_POKEYS, true, false, ATARI, ATARI_MAME },
	{ "atetrisb5", SOUND_POKEYS, false, true, ATARI, ATARI_MAME },   // (its program is the first set's to the byte, so it can only be the same board)
	{ "atetrisb2", SOUND_THREE, false, false, { CRYSTAL * 1843200ll, 3686400, { CRYSTAL, 0 }, 16 * CRYSTAL },
		{ 7159090 * 184320ll, 184320, { 715909, 0 }, 16 * 715909 } },
	{ "atetrisb3", SOUND_MCU, false, false, { CRYSTAL * 22000000ll, 44000000, { 176000000, CRYSTAL * 33 }, CRYSTAL * 88 },
		{ 7159090 * 894886ll, 894886, { 3579545, 9609849 }, 25626278 } },
	{ "atetrisb3_11mhz", SOUND_MCU, false, false, { CRYSTAL * 22000000ll, 44000000, { 176000000, CRYSTAL * 30 }, CRYSTAL * 88 },
		{ 7159090 * 894886ll, 894886, { 3579545, 8736223 }, 25626278 } },
	{ "atetb5205", SOUND_MCU, false, false, { CRYSTAL * 22000000ll, 44000000, { 176000000, CRYSTAL * 30 }, CRYSTAL * 88 },
		{ 7159090 * 894886ll, 894886, { 3579545, 8736223 }, 25626278 } },
};

static struct {
	struct Arc6502 cpu;
	struct Arc8048 mcu;
	int64_t at[CPUS], early[CPUS];         // the processors' clocks at their usual pace, and the part of a cycle that the frame before left
	int64_t stepEarly;
	struct Later later;
	struct Slapstic guard;
	struct Pokey pokey[POKEYS];
	struct PokeySound pokeySound[POKEYS];
	struct Sn sn[CHIPS];
	uint8_t ram[0x1000], video[0x1000];
	uint8_t palette[0x100];
	uint8_t kept[KEPT];
	uint8_t place, data;                   // the 8749's two latches
	uint8_t bank, unlocked, dog, late, askings, spare;
} board;

static struct {
	const struct Machine* m;
	struct Pace pace;
	int64_t frame, line;
	bool isBare;
	const uint8_t *rom, *tiles;
	const uint32_t* in[2];
	struct PokeyWiring pokey[POKEYS];
	struct Turns turns;
} hw;
static struct Arc6502Bus bus;
static struct ArcStream voices[CHIPS];
static const struct SlapsticWiring guard = { .chip = 101, .start = 0x6000, .end = 0x7FFF };
static int running = -1;                   // the processor that does

// --- Time ---

static int64_t paced(int64_t clock) {
	return arcCpuPercent == 100 ? clock : (clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}
static int64_t unitsNow(void) {            // of the access under way
	int64_t const cycle = running == MAIN ? paced(board.cpu.clock - 1) : running == SOUND ? board.mcu.clock : 0;
	return running < 0 ? 0 : (cycle > 0 ? cycle : 0) * hw.pace.cycle[running] - board.early[running];
}
static void pokeysTo(int64_t units) {      // (their clock is the processor's)
	int64_t const cycles = (units + board.early[MAIN]) / hw.pace.cycle[MAIN];
	for (unsigned n = 0; n < POKEYS && !hw.isBare; n++) {
		pokeyTo(&board.pokey[n], &board.pokeySound[n], &hw.pokey[n], cycles > 0 ? cycles : 0, &voices[n]);
	}
}
static unsigned chips(void) {
	return hw.m->sound == SOUND_THREE ? 3 : CHIPS;
}
static void chipsTo(int64_t units) {
	for (unsigned n = 0; n < chips(); n++) {
		snTo(&board.sn[n], hw.m->sound == SOUND_THREE ? 1 : 4, (units + board.stepEarly) / hw.pace.step, &voices[n]);
	}
}

// --- The 6502's memory ---

static uint8_t switches0(void) {
	return (uint8_t) ((*hw.in[0] & ~0x40u) | (unitsNow() < (LINES - HEIGHT) * hw.line ? 0 : 0x40));
}
static uint8_t switches1(void) {
	return (uint8_t) *hw.in[1];
}

static void bankSet(void) {
	arc6502Map(&bus, 0x4000, 0x5FFF, hw.isBare ? NULL : hw.rom + board.bank * 0x4000, NULL);
}

static void guardSees(uint16_t at) {
	bool const wasOn = board.guard.state != 0;
	slapsticSee(&board.guard, &guard, at);
	if (wasOn && !board.guard.state) {     // (it has set its bank, even if it is the one before)
		board.bank = board.guard.bank & 1;
		bankSet();
	}
	// The program goes on elsewhere, which the chip sees as well where it matters
	uint16_t const pc = board.cpu.cpu.pc;
	for (unsigned i = 0; i < 2 && (pc & 0xE000) != 0x6000 && slapsticListens(&board.guard, &guard); i++) {
		slapsticSee(&board.guard, &guard, pc);
	}
}

static uint8_t mainRead(uint16_t at) {
	if (at >= 0x6000 && at < 0x8000 && !hw.isBare) {
		uint8_t const data = hw.rom[board.bank * 0x4000 + (at & 0x3FFF)];
		guardSees(at);
		return data;
	}
	if (at >= 0x2400 && at < 0x2800) {
		return board.unlocked || hw.isBare ? 0 : board.kept[at & (KEPT - 1)];
	}
	if (at >= 0x2800 && at < 0x2C00) {
		if (hw.m->sound != SOUND_POKEYS) {
			return at == 0x2808 ? switches0() : at == 0x2818 ? switches1() : 0;
		}
		if (!hw.isBare) {
			pokeysTo(unitsNow());
			return pokeyBoardRead(&board.pokey[at >> 4 & 1], &hw.pokey[at >> 4 & 1], at & 15);
		}
	}
	return 0;
}

static void mainWrite(uint16_t at, uint8_t data) {
	if (at >= 0x6000 && at < 0x8000 && !hw.isBare) {
		guardSees(at);
		return;
	}
	switch (at >> 10) {
	case 0x2400 >> 10:
		if (board.unlocked) {
			board.kept[at & (KEPT - 1)] = data;
			board.unlocked = 0;
		}
		break;
	case 0x2800 >> 10:
		if (hw.m->sound == SOUND_POKEYS && !hw.isBare) {
			pokeysTo(unitsNow());
			pokeyBoardWrite(&board.pokey[at >> 4 & 1], &hw.pokey[at >> 4 & 1], at & 15, data);
		} else if (hw.m->sound == SOUND_THREE && at >= 0x2802 && at < 0x2808 && !(at & 1)) {
			chipsTo(unitsNow());
			snWrite(&board.sn[(at - 0x2802) >> 1], data);
		} else if (hw.m->sound == SOUND_MCU && at < 0x2820) {
			laterAdd(&board.later, unitsNow(), LATER_PLACE, (uint8_t) ((at & 0x1F) | PLACE_BASE));
			laterAdd(&board.later, unitsNow(), LATER_DATA, data);
			arc6502Stop();
		}
		break;
	case 0x3000 >> 10: board.dog = WATCHDOG; break;
	case 0x3400 >> 10: board.unlocked = !hw.isBare; break;
	case 0x3800 >> 10: board.cpu.cpu.irq = 0; break;
	case 0x3C00 >> 10:
		if (hw.m->hasSwitch && data & 4) {
			board.bank = data & 1;
			bankSet();
		}
		break;
	default: break;
	}
}

// --- The 8749's pins ---

static uint8_t mcuIn(unsigned port) {
	if (port) {
		return 0xFF;
	}
	unsigned const what = board.mcu.cpu.p2 >> 4;
	return what == 4 ? board.data : what == 15 ? board.place : 0xFF;
}
static void mcuOut(unsigned port, uint8_t data) {
	if (!port) {
		board.mcu.irq = 0;
	} else if (port == 2 && data >> 6 == 2) {
		chipsTo(unitsNow());
		snWrite(&board.sn[data >> 4 & 3], board.mcu.cpu.p1);
	}
}
static struct Arc8048Bus mcuBus = { .lines = 0x7FF, .ram = 0x7F, .in = mcuIn, .out = mcuOut };

// --- Picture ---

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	uint32_t colors[0x100];
	for (unsigned i = 0; i < 0x100; i++) {
		unsigned const c = board.palette[i], red = c >> 5, green = c >> 2 & 7;
		colors[i] = (red << 5 | red << 2 | red >> 1) << 16 | (green << 5 | green << 2 | green >> 1) << 8 | (c & 3) * 0x55;
	}
	for (unsigned y = 0; y < HEIGHT; y++) {
		const uint8_t* cell = board.video + (y >> 3) * COLUMNS * 2;
		uint32_t* to = arcPicture + y * WIDTH;
		for (unsigned x = 0; x < WIDTH; x += 8, cell += 2) {
			const uint8_t* const dots = hw.tiles + ((cell[0] | (cell[1] & 7u) << 8) << 5 | (y & 7) << 2);
			const uint32_t* const pens = colors + (cell[1] & 0xF0);
			for (unsigned i = 0; i < 4; i++) {
				*to++ = pens[dots[i] >> 4];
				*to++ = pens[dots[i] & 15];
			}
		}
	}
}

// --- The board ---

static void runMain(int64_t until) {
	running = MAIN;
	arc6502Run(&board.cpu, &bus, (until * arcCpuPercent + 99) / 100);
	board.at[MAIN] = paced(board.cpu.clock);
	running = -1;
}
static void runSound(int64_t until) {
	running = SOUND;
	arc8048Run(&board.mcu, &mcuBus, until);
	board.at[SOUND] = board.mcu.clock;
	running = -1;
}

static int64_t askingTime(void) {
	return board.askings >= ASKINGS ? NEVER : !board.askings ? 0 : (SECOND_ASKING + (board.askings - 1) * ASKING_LINES) * hw.line;
}
static int64_t next(void) {
	int64_t const first = laterNext(&board.later), asking = askingTime();
	return asking < first ? asking : first;
}
static void happen(int64_t now) {
	struct LaterOne one;
	for (int64_t at = next(); at <= now; at = next()) {
		if (laterTake(&board.later, at, &one)) {
			if (one.what == LATER_PLACE) {
				board.place = one.data, board.mcu.irq = 1;
			} else {
				board.data = one.data;
			}
		} else {
			board.cpu.cpu.irq = !(board.askings++ & 1);
			arc6502Seen(&board.cpu);
		}
	}
}

static void reset(void) {
	arc6502Reset(&board.cpu, &bus);
	board.cpu.cpu.irq = 0;
	if (hw.m->sound == SOUND_MCU) {
		arc8048Reset(&board.mcu);
	}
	slapsticReset(&board.guard, &guard);
	board.bank = board.guard.bank & 1;
	bankSet();
	board.unlocked = 0;
	board.askings = FIRST_ASKING;
	board.dog = 0;                         // (it only runs once it is kicked)
}

static void stateLoaded(void) {
	arc6502Loaded(&board.cpu);
	board.cpu.event = NEVER;
	board.at[MAIN] = paced(board.cpu.clock);
	if (hw.m->sound == SOUND_MCU) {
		arc8048Loaded(&board.mcu);
		board.at[SOUND] = board.mcu.clock;
	}
	for (unsigned n = 0; n < CPUS; n++) {
		board.early[n] = board.early[n] < 0 || board.early[n] >= hw.pace.cycle[n] ? 0 : board.early[n];
	}
	board.stepEarly = board.stepEarly < 0 || board.stepEarly >= hw.pace.step ? 0 : board.stepEarly;
	for (unsigned n = 0; n < POKEYS && hw.m->sound == SOUND_POKEYS; n++) {
		pokeyBoardLoaded(&board.pokey[n], &board.pokeySound[n]);
	}
	for (unsigned n = 0; n < CHIPS && hw.m->sound != SOUND_POKEYS; n++) {
		snLoaded(&board.sn[n]);
	}
	laterLoaded(&board.later);
	slapsticLoaded(&board.guard);
	board.bank &= 1, board.unlocked &= 1, board.late &= 1, board.askings = 0;
	bankSet();
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		if (!strcmp(machines[i].name, arcGame.set->machine)) {
			hw.m = &machines[i];
		}
	}
	const struct ArcMemory *const rom = arcMemory("maincpu"), *const tiles = arcMemory("tiles"), *const mcu = arcMemory("mcu");
	if (!hw.m || !rom || rom->size < 0x10000 || !tiles || tiles->size < 0x10000 || (hw.m->sound == SOUND_MCU && (!mcu || mcu->size < 0x800))) {
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	}
	hw.rom = rom->data, hw.tiles = tiles->data;
	hw.in[0] = arcPort("IN0"), hw.in[1] = arcPort("IN1");
	mcuBus.program = hw.m->sound == SOUND_MCU ? mcu->data : NULL;
	for (unsigned n = 0; n < POKEYS; n++) {
		pokeyWire(&hw.pokey[n], POKEY_LINEAR, 0, 0, 0, CRYSTAL / 8.0);
		hw.pokey[n].all = n ? switches1 : switches0, hw.pokey[n].coupled = true;
	}

	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_6502;
	bus.readOther = mainRead, bus.writeOther = mainWrite;
	arc6502Map(&bus, 0x0000, 0x0FFF, board.ram, board.ram);
	arc6502Map(&bus, 0x1000, 0x1FFF, board.video, board.video);
	for (unsigned mirror = 0; mirror < (hw.m->sound == SOUND_POKEYS ? 0x400 : 0x100); mirror += 0x100) {
		arc6502Map(&bus, 0x2000 + mirror, 0x20FF + mirror, board.palette, board.palette);
	}
	arc6502Map(&bus, 0x8000, 0xFFFF, hw.rom + 0x8000, NULL);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.frameRate = CRYSTAL / 2.0 / (LINES * LINE_DOTS);
	arcOutput.soundRate = arcOutput.frameRate * SAMPLES;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.ram, sizeof(board.ram), 0 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.video, sizeof(board.video), 0x1000 };
	arcWatched[2] = (struct ArcWork) { board.palette, sizeof(board.palette), 0x2000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned n = 0; n < CHIPS; n++) {
		arcStreamPart(&voices[n]);
	}
	memset(board.kept, 0xFF, sizeof(board.kept));
	arcKept.data = board.kept, arcKept.size = KEPT;
	return true;
}

static void power(void) {
	uint8_t kept[KEPT];
	memcpy(kept, board.kept, KEPT);
	memset(&board, 0, sizeof(board));
	memcpy(board.kept, kept, KEPT);
	hw.isBare = hw.m->isBare && arcMameLike;
	hw.pace = arcMameLike ? hw.m->mame : hw.m->pace;
	hw.line = (int64_t) LINE_DOTS * hw.pace.dot, hw.frame = LINES * hw.line;
	bankSet();
	arc6502Power(&board.cpu, &bus);
	board.cpu.event = NEVER;
	arc8048Power(&board.mcu);
	for (unsigned n = 0; n < CHIPS; n++) {
		snPower(&board.sn[n]);
		double const rate = hw.m->sound == SOUND_THREE ? 1843200.0 / SN_CLOCKS : 4e6 / SN_CLOCKS / 4;
		arcStreamSet(&voices[n], hw.m->sound == SOUND_POKEYS ? CRYSTAL / 8.0 / POKEY_SAMPLE : rate, arcOutput.soundRate,
			hw.m->sound == SOUND_POKEYS ? 0.5 * 32768.0 / POKEY_FULL : 0.5);
	}
	for (unsigned n = 0; n < POKEYS; n++) {
		pokeyPower(&board.pokey[n], &board.pokeySound[n]);
	}
	reset();
	board.late = arcMameLike;
}

static void frame(void) {
	board.askings = board.late ? FIRST_ASKING : 0;   // (when it is switched on, line 48 is the first)
	if (!board.late && board.dog && !--board.dog) {
		reset();
	}
	hw.turns = (struct Turns) { .cpus = { { runMain, &board.at[MAIN], hw.pace.cycle[MAIN], NULL, (int32_t) board.early[MAIN] },
		{ runSound, &board.at[SOUND], hw.pace.cycle[SOUND], NULL, (int32_t) board.early[SOUND] } },
		.count = hw.m->sound == SOUND_MCU ? 2 : 1, .longest = hw.pace.second / 60, .next = next, .happen = happen };
	turnsRun(&hw.turns, 0, hw.frame);
	show();

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	if (hw.m->sound == SOUND_POKEYS) {
		pokeysTo(hw.frame);
		for (unsigned n = 0; n < POKEYS && !hw.isBare; n++) {
			arcStreamMix(&voices[n], sums, SAMPLES);
			pokeyBoardFrame(&board.pokeySound[n], (hw.frame + board.early[MAIN]) / hw.pace.cycle[MAIN]);
		}
	} else {
		chipsTo(hw.frame);
		for (unsigned n = 0; n < chips(); n++) {
			arcStreamMix(&voices[n], sums, SAMPLES);
			snFrame(&board.sn[n], (hw.frame + board.stepEarly) / hw.pace.step);
		}
		board.stepEarly = (hw.frame + board.stepEarly) % hw.pace.step;
	}
	arcSoundFinish(sums, SAMPLES);

	arc6502Frame(&board.cpu, (hw.frame + board.early[MAIN]) / hw.pace.cycle[MAIN] * arcCpuPercent / 100);
	board.at[MAIN] = paced(board.cpu.clock);
	board.early[MAIN] = (hw.frame + board.early[MAIN]) % hw.pace.cycle[MAIN];
	if (hw.m->sound == SOUND_MCU) {
		arc8048Frame(&board.mcu, (hw.frame + board.early[SOUND]) / hw.pace.cycle[SOUND]);
		board.at[SOUND] = board.mcu.clock;
		board.early[SOUND] = (hw.frame + board.early[SOUND]) % hw.pace.cycle[SOUND];
	}
	laterFrame(&board.later, hw.frame);
	board.askings = 0, board.late = 0;
}

static void mode(void) {
}

const struct ArcBoard atetrisBoard = { "Atari's board of 1988 with a 6502 and a SLAPSTIC", load, unload, power, frame, mode };
