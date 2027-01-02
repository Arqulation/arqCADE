/* Copyright (c) Phil Stroffolino, Paul Swan
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/tsamurai.cpp, tsamurai.h and tsamurai_v.cpp (BSD-3-Clause). */

// Kaneko's boards of 1984 to 1986 that Taito sold: a Z80 for the game, and one more for each voice of samples, which it plays on a DAC of
// its own. The first of them has a map of characters and 16 objects. The later ones have 32, a second map behind them, and characters
// whose columns move by themselves.

#include "tsamurai.h"
#include "../dac.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, TICKS_FRAME = BASE_HERTZ / 60,  // (60 frames a second is a guess)
	CPU_HERTZ = BASE_HERTZ / 8, STEP_HERTZ = CPU_HERTZ / PSG_CLOCKS, SOUND_RATE = CPU_HERTZ / 64,
	WIDTH = 256, TOP = 16, HEIGHT = 224, SETS = 32, COLORS = 256,
	RAM = 0x1000, TEXT = 0x800, BACK = 0x800, OBJECTS = 0x400, SOUND_RAM = 0x800, PAGE = 0x100,
	COLUMNS = 0x400,                                        // in the text's RAM: how far each column is moved and its colors; or the first board's objects
};
enum { MAIN, VOICE_1, VOICE_2, MUSIC, CPUS, SOUNDS = CPUS - 1 };
enum Machine { TSAMURAI, M660, VSGONGF };
enum Port { P1, P2, SYSTEM, DSW1, DSW2, PORTS };
enum Switch { TURNED = 0, ASKS = 1, BANK = 2, FIRST_BANK = 4, UPPER_BANK = 7 };  // (FC00-FC07, a bit each)

static struct {
	struct ArcZ80 cpu[CPUS];
	struct ArcClock clock, soundClock, stepClock;
	struct Psg psg;
	struct ArcDac dac[2];
	uint8_t ram[RAM], text[TEXT], back[BACK], objects[OBJECTS], soundRam[SOUNDS][SOUND_RAM], end[PAGE];
	uint8_t command[SOUNDS];
	uint8_t switches, backdrop, scrollX, scrollY, color;
	uint8_t soundAsks, beat;                  // the first board's: its sound program wants its interrupts, and which of three came last
	uint8_t late, spare;
} board;
static struct {
	enum Machine machine;
	const uint32_t* port[PORTS];
	struct ArcTiles text, back, objects;
	uint16_t pens[SETS][8], seen[SETS][8];    // all of a set of colors, and without its first
	uint32_t colors[COLORS];
	uint8_t marks[2];                         // what two reads give that guard the program
} hw;
static struct ArcZ80Bus bus[CPUS];
static struct PsgWiring sound;
static struct ArcStream notes, voices[2];

// --- The sound ---

static void soundTo(unsigned n, uint64_t ticks) {
	arcZ80Run(&board.cpu[n], &bus[n], arcCycles(&board.soundClock, ticks));
}

static void tell(unsigned n, uint8_t data) {
	soundTo(n, arcTicks(&board.clock, arcZ80Now()));
	board.command[n - VOICE_1] = data;
	if (hw.machine == VSGONGF) {
		board.cpu[n].nmi = 1;
	} else {
		board.cpu[n].irq = 1;
	}
}

static void taken1(void) {
	board.cpu[VOICE_1].irq = 0;
}

static void taken2(void) {
	board.cpu[VOICE_2].irq = 0;
}

static void taken3(void) {
	board.cpu[MUSIC].irq = 0;
}

static uint8_t soundRead(uint16_t at, unsigned n) {
	uint16_t const from = hw.machine == TSAMURAI ? 0x6000 : hw.machine == M660 ? 0xC000 : 0x8000;
	return at == from ? board.command[n - VOICE_1] : 0;
}

static uint8_t read1(uint16_t at) {
	return soundRead(at, VOICE_1);
}

static uint8_t read2(uint16_t at) {
	return soundRead(at, VOICE_2);
}

static uint8_t read3(uint16_t at) {
	return soundRead(at, MUSIC);
}

static void soundWrite(uint16_t at, uint8_t data, unsigned n) {
	uint16_t const dac = hw.machine == TSAMURAI ? 0x6002 : hw.machine == M660 ? 0xC002 : 0xA000;
	if (at == dac) {
		arcDacTo(&board.dac[n], 64, arcZ80Now(), &voices[n]);
		arcDacWrite(&board.dac[n], data);
	} else if (hw.machine == VSGONGF && at == 0x8000) {
		board.soundAsks = data != 0;
	}
}

static void write1(uint16_t at, uint8_t data) {
	soundWrite(at, data, 0);
}

static void write2(uint16_t at, uint8_t data) {
	soundWrite(at, data, 1);
}

static void write3(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static void psgTicks(uint64_t ticks) {
	psgTo(&board.psg, &sound, arcCycles(&board.stepClock, ticks), &notes);
}

// The PSG is on the ports of whichever Z80 plays the music.
static void out(uint16_t port, uint8_t data, const struct ArcClock* clock) {
	switch (port & 0xFF) {
	case 0:
		psgAddress(&board.psg, data);
		break;
	case 1:
		psgTicks(arcTicks(clock, arcZ80Now()));
		psgWrite(&board.psg, &sound, data);
		break;
	default:
		break;
	}
}

static void mainOut(uint16_t port, uint8_t data) {
	if (hw.machine == TSAMURAI) {
		out(port, data, &board.clock);
	}
}

static void soundOut(uint16_t port, uint8_t data) {
	out(port, data, &board.soundClock);
}

// The first board's: 180 times a second
static void beat(int64_t now) {
	(void) now;
	board.cpu[VOICE_1].nmi |= board.soundAsks;
	board.cpu[VOICE_1].event += CPU_HERTZ / 180 + (board.beat != 2);
	board.beat = (uint8_t) ((board.beat + 1) % 3);
}

// --- The game's bus ---

static uint8_t inputRead(uint16_t at) {
	switch (at) {
	case 0xF800: return (uint8_t) *hw.port[P1];
	case 0xF801: return (uint8_t) *hw.port[P2];
	case 0xF802: return (uint8_t) *hw.port[SYSTEM];
	case 0xF804: return (uint8_t) *hw.port[DSW1];
	case 0xF805: return (uint8_t) *hw.port[DSW2];
	default: return 0;
	}
}

static uint8_t mainRead(uint16_t at) {
	if (hw.machine == VSGONGF) {
		return at == 0xA006 ? hw.marks[0] : at == 0xA100 ? hw.marks[1] : inputRead(at);
	}
	switch (at) {
	case 0xD803: return hw.marks[0];
	case 0xD806: return 0x40;
	case 0xD900: return 0x6A;
	case 0xD938: return 0xFB;
	default: return inputRead(at);
	}
}

static void mainWrite(uint16_t at, uint8_t data) {
	if (at >= 0xFC00 && at < 0xFC08) {
		board.switches = (uint8_t) ((board.switches & ~(1u << (at & 7))) | (data & 1u) << (at & 7));
	} else if (hw.machine == VSGONGF) {
		if (at == 0xE800) {
			tell(VOICE_1, data);
		} else if (at == 0xF000) {
			board.color = data & (SETS - 1);
		}
	} else if (at >= 0xF401 && at <= 0xF403) {
		if (hw.machine == M660) {
			tell(at == 0xF401 ? MUSIC : at == 0xF402 ? VOICE_2 : VOICE_1, data);
		} else if (at < 0xF403) {
			tell(at == 0xF401 ? VOICE_1 : VOICE_2, data);
		}
	} else if (at == 0xF801) {
		board.backdrop = data;
	} else if (at == 0xF802) {
		board.scrollY = data;
	} else if (at == 0xF803) {
		board.scrollX = data;
	}
}

static bool on(enum Switch which) {
	return board.switches >> which & 1;
}

// --- The picture ---

static unsigned character(unsigned at) {
	unsigned const bank = hw.machine == VSGONGF ? on(FIRST_BANK) : hw.machine == M660 ? on(BANK) | on(UPPER_BANK) << 1 : on(BANK);
	return board.text[at] | bank << 8;
}

static struct ArcCell first(unsigned column, unsigned row) {
	return (struct ArcCell) { .tile = character(row * 32 + column), .pens = hw.pens[board.color] };
}

static struct ArcCell behind(unsigned column, unsigned row) {
	const uint8_t* const at = board.back + (row * 32 + column) * 2;
	unsigned const upper = hw.machine == M660 ? at[1] >> 5 & 1 : 0;
	return (struct ArcCell) { .tile = at[0] | (unsigned) at[1] >> 6 << 8 | upper << 10, .pens = hw.seen[at[1] & (SETS - 1)] };
}

static void objects(struct ArcCanvas* c, const uint8_t* list, unsigned count, bool turned) {
	for (const uint8_t* o = list + count * 4 - 4; o >= list; o -= 4) {
		int const across = o[3] - 16, down = 240 - o[0], x = turned ? 224 - across : across;
		int const from = down < -16 ? down + 256 : down, y = turned ? 224 - from : from;
		arcDraw(c, &hw.objects, o[1] & 0x7F, hw.seen[o[2] & (SETS - 1)], turned, !(o[1] & 0x80) == turned, x, y - TOP);
		if (o == list) {
			break;
		}
	}
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	if (hw.machine == VSGONGF) {
		arcCanvasStart(&canvas, 0);
		arcMap(&canvas, &hw.text, 32, 32, 0, TOP, false, false, first);
		objects(&canvas, board.text + COLUMNS, 16, false);
	} else {
		bool const turned = on(TURNED);
		arcCanvasStart(&canvas, board.backdrop);
		arcMap(&canvas, &hw.back, 32, 32, board.scrollX, TOP + board.scrollY, turned, turned, behind);
		objects(&canvas, board.objects, 32, turned);
		for (unsigned column = 0; column < 32; column++) {
			const uint8_t* const how = board.text + COLUMNS + column * 2;
			unsigned const from = TOP + how[0];
			for (int down = -(int) (from & 7), row = (int) (from >> 3); down < HEIGHT; down += 8, row++) {
				arcDraw(&canvas, &hw.text, character(((unsigned) row & 31) * 32 + column), hw.seen[how[1] & (SETS - 1)], turned, turned,
					(int) (turned ? 31 - column : column) * 8, turned ? HEIGHT - 8 - down : down);
			}
		}
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.soundClock.hertz = CPU_HERTZ, board.stepClock.hertz = STEP_HERTZ;
	board.clock.base = board.soundClock.base = board.stepClock.base = BASE_HERTZ;
}

static bool there(unsigned n) {
	return n <= VOICE_1 || hw.machine == M660 || (n == VOICE_2 && hw.machine == TSAMURAI);
}

static void stateLoaded(void) {
	for (unsigned n = 0; n < CPUS; n++) {
		if (there(n)) {
			arcZ80Loaded(&board.cpu[n]);
		}
		board.cpu[n].held = !there(n);
	}
	board.clock.rest %= BASE_HERTZ, board.soundClock.rest %= BASE_HERTZ, board.stepClock.rest %= BASE_HERTZ;
	clocksSet();
	psgLoaded(&board.psg);
	arcStreamLoaded(&notes);
	for (unsigned n = 0; n < 2; n++) {
		arcDacLoaded(&board.dac[n], 64);
		arcStreamLoaded(&voices[n]);
	}
	if (hw.machine == VSGONGF) {
		int64_t* const event = &board.cpu[VOICE_1].event;
		*event = *event < -ARC_Z80_LATE || *event > CPU_HERTZ / 180 + 1 ? CPU_HERTZ / 180 : *event;
	}
	board.color &= SETS - 1, board.soundAsks &= 1, board.beat %= 3, board.late &= 1;
}

static bool colorsSet(const struct ArcMemory* proms) {
	if (!proms || proms->size < 3 * COLORS) {
		return false;
	}
	for (unsigned i = 0; i < COLORS; i++) {
		uint32_t color = 0;
		for (unsigned n = 0; n < 3; n++) {
			unsigned const bits = proms->data[n * COLORS + i];
			color = color << 8 | ((bits & 1) * 0x0E + (bits >> 1 & 1) * 0x1F + (bits >> 2 & 1) * 0x43 + (bits >> 3 & 1) * 0x8F);
		}
		hw.colors[i] = color;
		hw.pens[i >> 3][i & 7] = (uint16_t) i, hw.seen[i >> 3][i & 7] = i & 7 ? (uint16_t) i : ARC_CLEAR;
	}
	return true;
}

static bool smallSet(struct ArcTiles* t, const struct ArcMemory* from) {
	if (!from) {
		return false;
	}
	uint32_t const plane = (uint32_t) from->size / 3 * 8;
	struct ArcLayout const small = { 8, 8, 3, plane / 64, 64, { 2 * plane, plane, 0 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	return arcTilesLoad(t, from, &small);
}

static bool largeSet(struct ArcTiles* t, const struct ArcMemory* from) {
	if (!from) {
		return false;
	}
	uint32_t const plane = (uint32_t) from->size / 3 * 8;
	struct ArcLayout large = { 32, 32, 3, plane / 1024, 1024, { 2 * plane, plane, 0 }, { 0 }, { 0 } };
	for (unsigned i = 0; i < 32; i++) {
		large.x[i] = (i >> 3) * 64 + (i & 7), large.y[i] = (i >> 3) * 256 + (i & 7) * 8;
	}
	return arcTilesLoad(t, from, &large);
}

static void unload(void) {
	arcTilesFree(&hw.text);
	arcTilesFree(&hw.back);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SYSTEM", "DSW1", "DSW2" };
	static const char* const names[CPUS] = { "maincpu", "audiocpu", "audio2", "audio3" };
	static const struct { char name[12]; uint8_t marks[2]; } guards[] = {
		{ "vsgongf", { 0x80, 0xAA } }, { "ringfgt", { 0x80, 0x63 } }, { "ringfgta", { 0xC0, 0x6A } },
	};
	const char* const machine = arcGame.set->machine;
	const struct ArcMemory* programs[CPUS];
	memset(&hw, 0, sizeof(hw));
	hw.machine = !strcmp(machine, "vsgongf") ? VSGONGF : !strcmp(machine, "m660") ? M660 : TSAMURAI;
	bool good = colorsSet(arcMemory("proms")) && smallSet(&hw.text, arcMemory("gfx2")) && largeSet(&hw.objects, arcMemory("gfx3"))
		&& (hw.machine == VSGONGF || smallSet(&hw.back, arcMemory("gfx1")));
	for (unsigned n = 0; n < CPUS; n++) {
		programs[n] = arcMemory(names[n]);
		good = good && (!there(n) || (programs[n] && programs[n]->size >= (n == MAIN ? 0xC000 : n == MUSIC ? 0x8000 : 0x4000)));
	}
	if (!good) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.marks[0] = hw.machine == M660 && strcmp(arcGame.set->init, "the26thz") ? 0x53 : 0x6B;
	for (unsigned i = 0; hw.machine == VSGONGF && i < sizeof(guards) / sizeof(guards[0]); i++) {
		if (!strcmp(arcGame.wiredAs->name, guards[i].name)) {
			memcpy(hw.marks, guards[i].marks, sizeof(hw.marks));
		}
	}

	memset(bus, 0, sizeof(bus));
	bus[MAIN].readOther = mainRead, bus[MAIN].writeOther = mainWrite, bus[MAIN].out = mainOut;
	arcZ80Map(&bus[MAIN], 0x0000, hw.machine == VSGONGF ? 0x7FFF : 0xBFFF, programs[MAIN]->data, NULL);
	arcZ80Map(&bus[MAIN], 0xC000, hw.machine == VSGONGF ? 0xC7FF : 0xCFFF, board.ram, board.ram);
	arcZ80Map(&bus[MAIN], 0xE000, hw.machine == VSGONGF ? 0xE4FF : 0xE7FF, board.text, board.text);
	if (hw.machine != VSGONGF) {
		arcZ80Map(&bus[MAIN], 0xE800, 0xEFFF, board.back, board.back);
		arcZ80Map(&bus[MAIN], 0xF000, 0xF3FF, board.objects, board.objects);
	}
	bus[VOICE_1].readOther = read1, bus[VOICE_1].writeOther = write1, bus[VOICE_1].acknowledge = taken1;
	bus[VOICE_2].readOther = read2, bus[VOICE_2].writeOther = write2, bus[VOICE_2].acknowledge = taken2;
	bus[MUSIC].readOther = read3, bus[MUSIC].writeOther = write3, bus[MUSIC].acknowledge = taken3;
	for (unsigned n = VOICE_1; n < CPUS; n++) {
		uint8_t* const ram = board.soundRam[n - VOICE_1];
		if (there(n)) {
			arcZ80Map(&bus[n], 0x0000, n == MUSIC ? 0x7FFF : 0x3FFF, programs[n]->data, NULL);
			if (hw.machine == TSAMURAI) {
				arcZ80Map(&bus[n], 0x7F00, 0x7FFF, ram, ram);
			} else if (hw.machine == M660) {
				arcZ80Map(&bus[n], 0x8000, 0x87FF, ram, ram);
			} else {
				arcZ80Map(&bus[n], 0x6000, 0x63FF, ram, ram);
			}
		}
	}
	arcZ80Map(&bus[MUSIC], 0xFF00, 0xFFFF, board.end, board.end);
	if (hw.machine != TSAMURAI) {
		bus[hw.machine == M660 ? MUSIC : VOICE_1].out = soundOut;
	}
	bus[VOICE_1].event = beat;
	sound = (struct PsgWiring) { .steps = 8 };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xC000 };
	arcWatched[1] = (struct ArcWork) { board.text, sizeof(board.text), 0xE000 };
	arcWatched[2] = (struct ArcWork) { board.back, sizeof(board.back), 0xE800 };
	arcWatched[3] = (struct ArcWork) { board.objects, sizeof(board.objects), 0xF000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	arcStreamPart(&voices[0]);
	arcStreamPart(&voices[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	for (unsigned n = 0; n < CPUS; n++) {
		arcZ80Power(&board.cpu[n]);
		board.cpu[n].held = !there(n);
	}
	if (hw.machine == VSGONGF) {
		board.cpu[VOICE_1].event = CPU_HERTZ / 180 + 1, board.beat = 1;
	}
	psgPower(&board.psg);
	arcStreamSet(&notes, SOUND_RATE, SOUND_RATE, 0.1 * 0.5);
	for (unsigned n = 0; n < 2; n++) {
		arcDacPower(&board.dac[n]);
		arcStreamSet(&voices[n], SOUND_RATE, SOUND_RATE, 0.1);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (!board.late) {
		board.cpu[MAIN].nmi |= on(ASKS);
		board.cpu[MUSIC].nmi |= hw.machine == M660;
	}
	board.late = 0;
	arcZ80Run(&board.cpu[MAIN], &bus[MAIN], arcCycles(&board.clock, TICKS_FRAME));
	for (unsigned n = VOICE_1; n < CPUS; n++) {
		soundTo(n, TICKS_FRAME);
	}
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	int64_t const cycles = arcCycles(&board.soundClock, TICKS_FRAME);
	psgTicks(TICKS_FRAME);
	arcDacTo(&board.dac[0], 64, cycles, &voices[0]);
	arcDacTo(&board.dac[1], 64, cycles, &voices[1]);
	unsigned const n = notes.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcStreamMix(&voices[0], sums, n);
	arcStreamMix(&voices[1], sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu[MAIN], arcClockFrame(&board.clock, TICKS_FRAME));
	int64_t const passed = arcClockFrame(&board.soundClock, TICKS_FRAME);
	for (unsigned i = VOICE_1; i < CPUS; i++) {
		arcZ80Frame(&board.cpu[i], passed);
	}
	arcDacFrame(&board.dac[0], passed);
	arcDacFrame(&board.dac[1], passed);
	psgFrame(&board.psg, arcClockFrame(&board.stepClock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard tsamuraiBoard = { "Kaneko's boards of 1984 to 1986 with a Z80 for each voice", load, unload, power, frame, mode };
