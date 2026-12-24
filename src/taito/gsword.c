/* Copyright (c) Steve Ellenoff, Jarek Parchanski, Vas Crabb
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/gsword.cpp and taito/gsword_v.cpp (BSD-3-Clause). */

// Allumer's boards of 1983 and 1984, which Taito sold, of two halves that only their controllers join: a Z80 with the picture, a map with 64
// objects over it; and a Z80 with the controls and two PSGs. The later one has a third Z80, without any RAM, that plays voices on an
// MSM5205 by hand.

#include "gsword.h"
#include "../dac.h"
#include "../msm5205.h"
#include "../ppi.h"
#include "../psg.h"
#include "../tiles.h"
#include "../upi41.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 18000000, TICKS_FRAME = BASE_HERTZ / 60,    // (60 frames a second is a guess)
	SUB_HERTZ = 3000000, CHIP_HERTZ = 6000000 / 15, FAST_CHIP_HERTZ = 9000000 / 15,  // (an 8041 has 15 of its crystal's to a cycle)
	STEP_HERTZ = 1500000 / PSG_CLOCKS, STEPS = 4, SOUND_RATE = STEP_HERTZ / STEPS, VOICE_STEPS = SUB_HERTZ / SOUND_RATE,
	VOICE_LATE = 45,                                         // its cycles until the MSM5205 takes a nibble: six of that one's
	SLICE = 150, SLICES = TICKS_FRAME / SLICE, BEAT = SLICES / 4,  // (of the later board's sub: 240 a second)
	SERIAL = 1536,                                           // half a turn of the clock for the two wires (a guess after another board)
	WIDTH = 256, HEIGHT = 224, TOP = 16,
	RAM = 0x1000, LISTS = 0x800, TEXT = 0x800, SUB_RAM = 0x400, OBJECTS = 0x80, TILES_AT = 0x380, PLACES_AT = 0x780,
	COLORS = 256, GONE = 0xF1, UNSEEN = 0x8F,
};
enum Chip { MAIN, SUB, HANDS, CHIPS };                       // the main half's, the sub's, and the later board's for the controls
enum Port { PINS_1, IN0, IN1, IN2, DSW0, DSW1, DSW2, PORTS };
enum Pins { SPEECH_CLOCK = 0x10, SPEECH_RESET = 0x20 };
enum Lines { NO_BEAT = 1, CHIPS_RUN = 2 };                   // the second PSG's port A on the later board

static struct {
	struct ArcZ80 cpu, sub, voice;
	struct Upi41 chip[CHIPS];
	struct ArcClock clock, subClock, chipClock[2], stepClock;  // (the main half's controller has a crystal of its own on the first board)
	struct Psg psg[2];
	struct Msm5205 msm;
	struct ArcDac dac;
	struct ArcPpi ppi;
	int64_t due;                     // when the MSM5205 takes its nibble, in its Z80's cycles; or never
	uint8_t ram[RAM], lists[LISTS], looks[OBJECTS], text[TEXT], subRam[SUB_RAM];
	uint8_t bank, control, scroll;
	uint8_t wires[2];                // what each of the two that talk puts on its port 1
	uint8_t ready;                   // and the main half's on its port 2
	uint8_t held;                    // a bit for each controller that is in reset
	uint8_t beats;                   // the sub's NMI gets through
	uint8_t outputs;                 // the second PSG's port A is one
	uint8_t hack;                    // MAME's, for a time-out
	uint8_t toVoice, pins;           // the voice's latch, and what it last wrote
	uint8_t late;
	uint16_t serial;                 // where in its turn the two wires' clock was at the frame's start
	uint8_t spare[4];
} board;
static struct {
	const uint32_t* port[PORTS];
	bool first;                      // the board of 1983
	uint8_t chipProgram[CHIPS][0x800];
	struct ArcTiles characters, small, large;
	uint16_t pens[64][4], objectPens[64][4];
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus, subBus, voiceBus;
static struct Upi41Bus chipBus[CHIPS];
static struct PsgWiring wiring;
static struct ArcStream notes[2], spoken;

static uint8_t input(enum Port n) {
	return (uint8_t) *hw.port[n];
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static uint64_t subTicks(void) {
	return arcTicks(&board.subClock, arcZ80Now());
}

// --- The controllers ---

static const struct ArcClock* clockOf(unsigned n) {
	return &board.chipClock[n != MAIN];
}

static uint8_t mainIn(unsigned port) {
	if (hw.first) {
		return port == 1 ? board.wires[MAIN] & board.wires[SUB] : 0x80 | input(DSW1);
	}
	return port == 1 ? input(PINS_1) | (board.wires[SUB] & 1) : input(DSW2);
}

static uint8_t subIn(unsigned port) {
	if (hw.first) {
		return port == 1 ? board.wires[MAIN] & board.wires[SUB] : 0x7F & input(DSW2);
	}
	return port == 1 ? (input(DSW0) & 0xFC) | 2 | (board.wires[MAIN] & 1) : input(DSW1);
}

static uint8_t handsIn(unsigned port) {
	return input(port == 1 ? IN0 : IN1);
}

static void mainOut(unsigned port, uint8_t data) {
	if (port == 1) {
		board.wires[MAIN] = data;
	} else {
		if (hw.first && board.beats && data & ~board.ready & 1) {  // (the sub's NMI as there is something for it: MAME's guess)
			board.sub.nmi = 1, board.beats = 0;
		}
		board.ready = data;
	}
}

static void subOut(unsigned port, uint8_t data) {
	board.wires[SUB] = port == 1 ? data : board.wires[SUB];
}

static void handsOut(unsigned port, uint8_t data) {  // (the coin counters)
	(void) port, (void) data;
}

static bool serialNow(unsigned n) {
	return (board.serial + arcTicks(clockOf(n), board.chip[n].clock)) / SERIAL & 1;
}

static bool mainTest(unsigned n) {
	return !hw.first && (n ? board.wires[SUB] >> 1 & 1 : serialNow(MAIN));
}

static bool subTest(unsigned n) {
	return hw.first ? board.ready >> n & 1 : n ? board.wires[MAIN] >> 1 & 1 : serialNow(SUB);
}

static bool handsTest(unsigned n) {
	return input(IN2) >> n & 1;
}

static void chipsTo(uint64_t ticks) {
	struct Upi41 *const a = &board.chip[MAIN], *const b = &board.chip[SUB];
	int64_t until[CHIPS];
	for (unsigned n = 0; n < CHIPS; n++) {
		struct Upi41* const u = &board.chip[n];
		until[n] = arcCycles(clockOf(n), ticks);
		if (board.held >> n & 1) {
			u->clock = u->clock < until[n] ? until[n] : u->clock;
		} else if (n == HANDS) {
			upi41Run(u, &chipBus[n], until[n]);
		}
	}
	while (a->clock < until[MAIN] || b->clock < until[SUB]) {  // (each looks at what the other puts on the wires: an instruction at a time)
		unsigned const n = b->clock >= until[SUB] || (a->clock < until[MAIN] && arcTicks(clockOf(MAIN), a->clock) <= arcTicks(clockOf(SUB), b->clock)) ? MAIN : SUB;
		upi41Run(&board.chip[n], &chipBus[n], board.chip[n].clock + 1);
	}
}

static uint8_t chipRead(enum Chip n, unsigned a0, uint64_t ticks) {
	chipsTo(ticks);
	return upi41Read(&board.chip[n], &chipBus[n], a0);
}

static void chipWrite(enum Chip n, unsigned a0, uint8_t data, uint64_t ticks) {
	chipsTo(ticks);
	upi41Write(&board.chip[n], &chipBus[n], a0, data);
}

static void chipHold(enum Chip n, bool hold) {  // after chipsTo
	if (hold && !(board.held >> n & 1)) {
		upi41Reset(&board.chip[n], &chipBus[n]);
	}
	board.held = (uint8_t) (hold ? board.held | 1 << n : board.held & ~(1 << n));
}

// --- The voices ---

static void speechTo(int64_t cycle) {
	if (board.due <= cycle) {
		int level = 0;
		arcDacTo(&board.dac, VOICE_STEPS, board.due, &spoken);
		if (board.pins & SPEECH_RESET) {
			msm5205Reset(&board.msm);
		} else {
			level = msm5205Next(&board.msm, board.pins & 15);
		}
		arcDacLevels(&board.dac, (int16_t) (level * 8), (int16_t) (level * 8));
		board.due = INT64_MAX;
	}
	arcDacTo(&board.dac, VOICE_STEPS, cycle, &spoken);
}

static uint8_t voiceRead(uint16_t at) {
	return at == 0xA000 ? board.toVoice : 0;
}

static void voiceWrite(uint16_t at, uint8_t data) {
	if (at == 0x8000) {
		int64_t const now = arcZ80Now();
		uint8_t const was = board.pins;
		speechTo(now);
		board.pins = data;
		board.due = was & ~data & SPEECH_CLOCK ? now + VOICE_LATE : board.due;
	}
}

static void voiceTo(uint64_t ticks) {
	arcZ80Run(&board.voice, &voiceBus, arcCycles(&board.subClock, ticks));
}

// --- The sub's Z80 ---

static void subPageSet(void) {
	arcZ80Map(&subBus, 0x4000, 0x40FF, board.hack ? NULL : board.subRam, board.subRam);
}

// The later board: its second PSG's port A lets the beat through, or not, and resets the controllers of this half. Its program does that when
// one has gone quiet, ten times, and then waits for the watchdog. MAME knows the one use as some values, and of the other nothing: as its read
// of the port (see below) isn't the port's value, that is a value for which it has a way out of the ten.
static void lines(uint8_t data) {
	if (arcMameLike) {
		board.hack = !(data & 0x80);
		board.beats = data == 0x0D || data == 0x0F || data == 0xFE || (board.beats && data != 0xFF && data != 2);
		subPageSet();
	} else {
		board.beats = !(data & NO_BEAT);
		chipsTo(subTicks());
		chipHold(SUB, !(data & CHIPS_RUN));
		chipHold(HANDS, !(data & CHIPS_RUN));
	}
}

static void psgTicks(uint64_t ticks) {
	int64_t const step = arcCycles(&board.stepClock, ticks);
	psgTo(&board.psg[0], &wiring, step, &notes[0]);
	psgTo(&board.psg[1], &wiring, step, &notes[1]);
}

static void psgOut(unsigned n, unsigned a0, uint8_t data) {
	struct Psg* const p = &board.psg[n];
	if (!a0) {
		psgAddress(p, data);
		return;
	}
	psgTicks(subTicks());
	psgWrite(p, &wiring, data);
	if (n && !hw.first) {
		bool const outputs = p->chip.regs[7] >> 6 & 1;
		if (p->chip.address == 14 ? outputs : p->chip.address == 7 && outputs != board.outputs) {
			lines(outputs ? p->chip.regs[14] : 0xFF);
		}
		board.outputs = outputs;
	}
}

// The program reads a register at the address where it writes a register's number. (MAME gives the number back, and one more.)
static uint8_t psgIn(unsigned n, unsigned a0) {
	return arcMameLike && !a0 ? (uint8_t) (board.psg[n].chip.address + 1) : psgRead(&board.psg[n], &wiring);
}

static uint8_t subPortRead(uint16_t port) {
	unsigned const a0 = port & 1;
	switch (port & 0xFE) {
	case 0x00: return hw.first ? psgIn(0, a0) : chipRead(HANDS, a0, subTicks());
	case 0x40: return hw.first ? psgIn(1, a0) : chipRead(SUB, a0, subTicks());
	case 0x60: return hw.first ? 0 : psgIn(0, a0);
	case 0x80: return hw.first ? 0 : psgIn(1, a0);
	default: return 0;
	}
}

static void subPortWrite(uint16_t port, uint8_t data) {
	unsigned const at = port & 0xFF, a0 = port & 1;
	if (hw.first) {
		if (at < 2) {
			psgOut(0, a0, data);
		} else if ((at & 0xFE) == 0x40) {
			psgOut(1, a0, data);
		} else if (at == 0x81) {
			board.beats = 1;
		} else if (at == 0xC1) {
			board.sub.irq = 0;
		}
		return;
	}
	switch (at & 0xFE) {
	case 0x00:
		chipWrite(HANDS, a0, data, subTicks());
		break;
	case 0x40:
		chipWrite(SUB, a0, data, subTicks());
		break;
	case 0x60:
		psgOut(0, a0, data);
		break;
	case 0x80:
		psgOut(1, a0, data);
		break;
	default:  // (A0: after each beat. E0: the watchdog, whose time isn't known)
		break;
	}
}

static uint8_t subRead(uint16_t at) {
	if (hw.first) {
		if (at >= 0x8000 && at < 0x8004) {
			return arcPpiRead(&board.ppi, at & 3, input((const enum Port[]) { IN1, IN2, IN0, IN0 }[at & 3]));
		}
		return (at & 0xFFFE) == 0xA000 ? chipRead(SUB, at & 1, subTicks()) : 0;
	}
	if (at >= 0x4000 && at < 0x4100) {  // MAME's way out of the time-outs: they are forgotten sooner
		uint8_t const data = board.subRam[at & 0xFF];
		return at == 0x4004 ? data & 0x7F : at == 0x4005 ? 0 : data;
	}
	return 0;
}

static void subWrite(uint16_t at, uint8_t data) {
	if (hw.first) {
		if (at >= 0x8000 && at < 0x8004) {
			arcPpiWrite(&board.ppi, at & 3, data);
		} else if ((at & 0xFFFE) == 0xA000) {
			chipWrite(SUB, at & 1, data, subTicks());
		}
	} else if (at == 0x6000) {
		voiceTo(subTicks());
		board.toVoice = data, board.voice.nmi = 1;
	}
}

// --- The main Z80 ---

static uint8_t readOther(uint16_t at) {
	(void) at;
	return 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0xAB80 && at < 0xAC00) {
		board.looks[at & (OBJECTS - 1)] = data;
	} else if (at == 0xA980) {
		board.bank = data;
	} else if (at == 0xAA80) {
		board.control = data;
	} else if (at == 0xAB00) {
		board.scroll = data;
	}
}

static uint8_t portRead(uint16_t port) {
	return (port & 0xFE) == 0x7E ? chipRead(MAIN, port & 1, nowTicks()) : 0;
}

static void portWrite(uint16_t port, uint8_t data) {
	if ((port & 0xFE) == 0x7E) {
		chipWrite(MAIN, port & 1, data, nowTicks());
	}
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static bool turned(void) {
	return board.control >> 4 & 1;
}

static struct ArcCell cell(unsigned column, unsigned row) {  // (its program turns the map round: only the characters are here)
	unsigned const code = board.text[row * 32 + column] | (board.bank & 3u) << 8;
	return (struct ArcCell) { code, hw.pens[code >> 6 | (board.control >> 5 & 3u) << 4], turned(), turned() };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.characters, 32, 64, 0, TOP + board.scroll, false, false, cell);
	for (unsigned i = 0; i < OBJECTS; i += 2) {
		const uint8_t *const place = board.lists + PLACES_AT + i, *const what = board.lists + TILES_AT + i;
		if (place[0] != GONE) {
			bool const large = what[0] >> 7, flipX = (board.looks[i] >> 1 & 1) != turned(), flipY = (board.looks[i] & 1) != turned();
			int const x = place[1] - 56, y = 241 - place[0] - (large ? 16 : 0) - TOP;
			arcDraw(&canvas, large ? &hw.large : &hw.small, what[0] & 0x7F, hw.objectPens[what[1] & 0x3F], flipX, flipY, x < 0 ? x + 256 : x, y);
		}
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) (hw.first ? BASE_HERTZ / 4 : BASE_HERTZ / 6) * arcCpuPercent / 100, board.subClock.hertz = SUB_HERTZ;
	board.chipClock[0].hertz = hw.first ? FAST_CHIP_HERTZ : CHIP_HERTZ, board.chipClock[1].hertz = CHIP_HERTZ;
	board.stepClock.hertz = STEP_HERTZ;
	board.clock.base = board.subClock.base = board.chipClock[0].base = board.chipClock[1].base = board.stepClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sub);
	arcZ80Loaded(&board.voice);
	for (unsigned n = 0; n < CHIPS; n++) {
		upi41Loaded(&board.chip[n]);
	}
	board.clock.rest %= BASE_HERTZ, board.subClock.rest %= BASE_HERTZ, board.stepClock.rest %= BASE_HERTZ;
	board.chipClock[0].rest %= BASE_HERTZ, board.chipClock[1].rest %= BASE_HERTZ;
	clocksSet();
	psgLoaded(&board.psg[0]);
	psgLoaded(&board.psg[1]);
	msm5205Loaded(&board.msm);
	arcDacLoaded(&board.dac, VOICE_STEPS);
	arcStreamLoaded(&notes[0]);
	arcStreamLoaded(&notes[1]);
	arcStreamLoaded(&spoken);
	board.due = board.due < 0 ? 0 : board.due, board.serial %= 2 * SERIAL;
	board.beats &= 1, board.outputs &= 1, board.hack &= arcMameLike && !hw.first, board.late &= 1;
	board.voice.held = hw.first, board.held = hw.first ? 1 << HANDS : board.held & 6;
	subPageSet();
}

static uint32_t three(unsigned lowest, unsigned middle, unsigned highest) {
	return (lowest & 1) * 0x21 + (middle & 1) * 0x47 + (highest & 1) * 0x97;
}

static bool colorsSet(const struct ArcMemory* proms) {
	if (!proms || proms->size < (hw.first ? 4 : 3) * COLORS) {
		return false;
	}
	const uint8_t *const p = proms->data, *const table = p + (hw.first ? 3 : 2) * COLORS;
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const a = p[i], b = p[COLORS + i], from = table[i];
		uint8_t const pen = (uint8_t) (0x80 | (from & 1) << 3 | (from & 2) << 1 | (from & 4) >> 1 | (from & 8) >> 3);
		hw.colors[i] = hw.first ? (a & 15) * 0x110000 + (b & 15) * 0x1100 + (p[2 * COLORS + i] & 15) * 0x11
			: three(b, b >> 1, b >> 2) << 16 | three(b >> 3, a, a >> 1) << 8 | three(0, a >> 2, a >> 3);
		hw.pens[i >> 2][i & 3] = (uint16_t) i, hw.objectPens[i >> 2][i & 3] = pen == UNSEEN ? ARC_CLEAR : pen;
	}
	return true;
}

static bool tilesLoad(void) {
	struct ArcLayout const character = { 8, 8, 2, 1024, 128, { 0, 4 }, { 0, 1, 2, 3, 64, 65, 66, 67 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	struct ArcLayout small = { 16, 16, 2, 128, 512, { 0, 4 }, { 0 }, { 0 } }, large = { 32, 32, 2, 64, 2048, { 0, 4 }, { 0 }, { 0 } };
	const struct ArcMemory *const text = arcMemory("gfx1"), *const some = arcMemory("gfx2"), *const others = arcMemory("gfx3");
	for (unsigned i = 0; i < 32; i++) {
		large.x[i] = (i >> 4) * 512 + (i >> 2 & 3) * 64 + (i & 3), large.y[i] = (i >> 4) * 1024 + (i >> 3 & 1) * 256 + (i & 7) * 8;
		if (i < 16) {
			small.x[i] = large.x[i], small.y[i] = large.y[i];
		}
	}
	return text && some && others && arcTilesLoad(&hw.characters, text, &character) && arcTilesLoad(&hw.small, some, &small) && arcTilesLoad(&hw.large, others, &large);
}

static void unload(void) {
	arcTilesFree(&hw.characters);
	arcTilesFree(&hw.small);
	arcTilesFree(&hw.large);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[2][PORTS] = {
		{ "MCU1.P1", "IN0", "IN1", "COINS", "DSW0", "DSW1", "DSW2" }, { "", "IN0", "IN1", "IN2", "", "DSW1", "DSW2" },
	};
	static const char* const chips[CHIPS] = { "mcu1", "mcu2", "mcu3" };
	memset(&hw, 0, sizeof(hw));
	bool const first = hw.first = !strcmp(arcGame.set->machine, "josvolly");
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sub = arcMemory(first ? "audiocpu" : "sub"), *const voices = first ? NULL : arcMemory("audiocpu");
	bool good = program && program->size >= 0x9000 && sub && sub->size >= 0x4000 && (first || (voices && voices->size >= 0x8000))
		&& colorsSet(arcMemory("proms")) && tilesLoad();
	for (unsigned n = 0; good && n < (first ? HANDS : CHIPS); n++) {
		const struct ArcMemory* const rom = arcMemory(chips[n]);
		good = rom && rom->size == 0x400;
		if (good) {
			memcpy(hw.chipProgram[n], rom->data, 0x400);
			memcpy(hw.chipProgram[n] + 0x400, rom->data, 0x400);
		}
	}
	if (!good) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[first][i]);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portRead, bus.out = portWrite, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x8FFF, program->data, NULL);
	arcZ80Map(&bus, 0x9000, 0x9FFF, board.ram, board.ram);
	arcZ80Map(&bus, 0xA000, 0xA7FF, board.lists, board.lists);
	arcZ80Map(&bus, 0xB000, 0xB7FF, board.text, board.text);
	memset(&subBus, 0, sizeof(subBus));
	subBus.readOther = subRead, subBus.writeOther = subWrite, subBus.in = subPortRead, subBus.out = subPortWrite;
	arcZ80Map(&subBus, 0x0000, 0x3FFF, sub->data, NULL);
	arcZ80Map(&subBus, 0x4000, 0x43FF, board.subRam, board.subRam);
	memset(&voiceBus, 0, sizeof(voiceBus));
	voiceBus.readOther = voiceRead, voiceBus.writeOther = voiceWrite;
	if (!first) {
		arcZ80Map(&voiceBus, 0x0000, 0x7FFF, voices->data, NULL);
	}
	chipBus[MAIN] = (struct Upi41Bus) { hw.chipProgram[MAIN], mainIn, mainOut, mainTest };
	chipBus[SUB] = (struct Upi41Bus) { hw.chipProgram[SUB], subIn, subOut, subTest };
	chipBus[HANDS] = (struct Upi41Bus) { hw.chipProgram[HANDS], handsIn, handsOut, handsTest };
	wiring = (struct PsgWiring) { .steps = STEPS };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0x9000 };
	arcWatched[1] = (struct ArcWork) { board.text, sizeof(board.text), 0xB000 };
	arcWatched[2] = (struct ArcWork) { board.lists, sizeof(board.lists), 0xA000 };
	arcWatched[3] = (struct ArcWork) { board.looks, sizeof(board.looks), 0xAB80 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	arcStreamPart(&spoken);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sub);
	arcZ80Power(&board.voice);
	board.voice.held = hw.first, board.held = hw.first ? 1 << HANDS : 0;
	board.wires[MAIN] = board.wires[SUB] = board.ready = 0xFF;
	for (unsigned n = 0; n < CHIPS; n++) {
		upi41Power(&board.chip[n], &chipBus[n]);
	}
	board.beats = 0;
	arcPpiReset(&board.ppi);
	for (unsigned n = 0; n < 2; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], SOUND_RATE, SOUND_RATE, 0.3 * 0.5);
	}
	msm5205Reset(&board.msm);
	arcDacPower(&board.dac);
	arcStreamSet(&spoken, SOUND_RATE, SOUND_RATE, 0.6);
	board.due = INT64_MAX;
	subPageSet();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	for (unsigned i = 0; i < SLICES; i++) {
		if (i || !board.late) {
			board.cpu.irq |= hw.first ? i % (SLICES / 2) == 0 : i == 0;
			board.sub.irq |= hw.first && i == 0;
			board.sub.nmi |= !hw.first && i % BEAT == 0 && board.beats;
		}
		uint64_t const until = (i + 1) * SLICE;
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, until));
		arcZ80Run(&board.sub, &subBus, arcCycles(&board.subClock, until));
		if (hw.first) {
			chipsTo(until);
		}
	}
	board.late = 0;
	chipsTo(TICKS_FRAME);
	voiceTo(TICKS_FRAME);
	speechTo(arcCycles(&board.subClock, TICKS_FRAME));
	psgTicks(TICKS_FRAME);
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const n = spoken.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes[0], sums, n);
	arcStreamMix(&notes[1], sums, n);
	arcStreamMix(&spoken, sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	int64_t const passed = arcClockFrame(&board.subClock, TICKS_FRAME), steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	arcZ80Frame(&board.sub, passed);
	arcZ80Frame(&board.voice, passed);
	arcDacFrame(&board.dac, passed);
	board.due -= board.due == INT64_MAX ? 0 : passed;
	psgFrame(&board.psg[0], steps);
	psgFrame(&board.psg[1], steps);
	int64_t const turns = arcClockFrame(&board.chipClock[0], TICKS_FRAME), others = arcClockFrame(&board.chipClock[1], TICKS_FRAME);
	for (unsigned i = 0; i < CHIPS; i++) {
		board.chip[i].clock -= i == MAIN ? turns : others;
	}
	board.serial = (uint16_t) ((board.serial + TICKS_FRAME) % (2 * SERIAL));
}

static void mode(void) {
}

const struct ArcBoard gswordBoard = { "Allumer's boards of 1983 and 1984 in two halves", load, unload, power, frame, mode };
