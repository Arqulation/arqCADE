/* Copyright (c) Zsolt Vasvari
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/roundup.cpp (BSD-3-Clause). */

// Taito's board of 1981 with two Z80s and two PSGs, on which other makers' games ran too: a map of characters whose columns scroll by
// themselves, and eight objects. Behind each character is a color of its own, which may also cover the objects.

#include "roundup.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 18432000, DOT = 3, LINE = 384 * DOT, LINES = 264, TICKS_FRAME = LINE * LINES, SYNC = 16 * LINE,  // sync: line 256, when the sound's Z80 is called
	CPU_HERTZ = BASE_HERTZ / 6, SOUND_HERTZ = 2500000, STEP_HERTZ = BASE_HERTZ / 12 / PSG_CLOCKS, STEPS = 4, SOUND_RATE = STEP_HERTZ / STEPS,
	WIDTH = 256, HEIGHT = 224, TOP = 16,
	RAM = 0x800, MAP = 0x400, LOW = 0x100, OBJECTS = 0x40, OBJECTS_END = 0x60, SOUND_RAM = 0x400, SHADES = 32, COLORS = SHADES + 8, QUESTIONS = 0x40000,
};
enum Port { IN0, IN1, IN2, SWITCHES, PORTS };
enum Latch { NMI = 0x01, COINS_OPEN = 0x04, SOUND_ON = 0x08, BANK = 0x20, TURN_X = 0x40, TURN_Y = 0x80 };

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, stepClock;
	struct Psg psg[2];
	uint8_t ram[RAM], codes[MAP], looks[MAP], soundRam[SOUND_RAM];
	uint8_t low[LOW];                        // the columns' scrolls (every second byte of the first 64), the objects, and more RAM
	uint8_t latch, command;
	uint8_t nmi, sync;                       // the NMI line; whether the sound's Z80 is still to be called in this frame
	uint8_t late;
	uint8_t remap[16];                       // the quiz's questions
	uint8_t question, spare;
	uint16_t part;
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* questions;
	struct ArcTiles characters, objects;
	uint16_t pens[8][8];                     // with holes
	uint8_t sets;                            // how many color sets there are
	uint8_t firstObject;                     // the three-bit sets have their objects in the second half
	bool banked, twoBanks, locks;            // a latch chooses the half; characters come from the first and objects from the second; there is a coin lock
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct PsgWiring wiring[2];
static struct ArcStream notes[2];

// --- The sound ---

static uint8_t commandIn(unsigned port) {
	return port ? 0xFF : board.command;
}

static void psgsTo(uint64_t ticks) {
	int64_t const step = arcCycles(&board.stepClock, ticks);
	for (unsigned n = 0; n < 2; n++) {
		uint32_t const from = notes[n].count;
		psgTo(&board.psg[n], &wiring[n], step, &notes[n]);
		for (uint32_t i = from; i < notes[n].count && !(board.latch & SOUND_ON); i++) {
			notes[n].left[i] = notes[n].right[i] = 0;
		}
	}
}

static void soundTo(uint64_t ticks) {
	if (board.sync && ticks >= SYNC) {
		arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, SYNC));
		board.sync = 0, board.sound.irq = 1;
	}
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t soundIn(uint16_t port) {
	unsigned const which = (port & 0xFF) == 0x8F ? 0 : 1;
	return (port & 0xFD) == 0x8D ? psgRead(&board.psg[which], &wiring[which]) : 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	unsigned const at = port & 0xFF, which = at & 2 ? 0 : 1;
	if (!at) {
		board.command = 0;
	} else if ((at & 0xFC) == 0x8C) {
		if (at & 1) {
			psgsTo(arcTicks(&board.soundClock, arcZ80Now()));
			psgWrite(&board.psg[which], &wiring[which], data);
		} else {
			psgAddress(&board.psg[which], data);
		}
	}
}

static void soundAcknowledge(void) {
	board.sound.irq = 0;
}

// --- The bus ---

static uint8_t readOther(uint16_t at) {
	if (at >= 0x9900 && at < 0xA000) {
		return at & 0xC0 ? 0 : board.low[at & 0x3F];
	}
	switch (at) {
	case 0xA000: return (uint8_t) ~*hw.port[board.latch & TURN_X ? IN2 : IN0];
	case 0xA800: return (uint8_t) *hw.port[IN1];
	case 0xB000: return (uint8_t) *hw.port[SWITCHES];
	default: break;  // (B800: the watchdog, whose time isn't known)
	}
	if (hw.questions && at >= 0x4000 && at < 0x5000) {
		// Reads give the addresses: 16 numbers for the lowest four bits, the ROM and the highest five; then the question
		switch (at >> 10 & 3) {
		case 1:
			board.question = at >> 4 & 7, board.part = (uint16_t) ((at & 0x80) << 3 | (at & 0x0F) << 11);
			break;
		case 2:
			board.remap[at & 15] = (at >> 4 & 15) ^ 15;
			break;
		case 3:
			return hw.questions[(uint32_t) board.question << 15 | board.part | (at & 0x3F0) | board.remap[at & 15]];
		default:
			break;
		}
	}
	return 0;
}

static void latchWrite(unsigned bit, bool on) {
	uint8_t const mask = (uint8_t) (1u << bit);
	if (mask == SOUND_ON) {
		uint64_t const now = arcTicks(&board.clock, arcZ80Now());
		soundTo(now);
		psgsTo(now);
	}
	board.latch = on ? board.latch | mask : board.latch & (uint8_t) ~mask;
	if (mask == NMI && !on) {
		board.nmi = 0;
	} else if (mask == COINS_OPEN && hw.locks) {
		arcCoinLocks(1, on ? 0 : 1);
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0x9900 && at < 0xA000 && !(at & 0xC0)) {
		board.low[at & 0x3F] = data;
	} else if ((at & 0xFFF8) == 0xB000) {
		latchWrite(at & 7, data & 1);
	} else if (at == 0xB800) {
		soundTo(arcTicks(&board.clock, arcZ80Now()));
		board.command = data;
	}
}

// --- The picture ---

static void fill(struct ArcCanvas* c, int x, int y, uint16_t color) {
	for (int row = y < 0 ? 0 : y; row < y + 8 && row < c->height; row++) {
		for (int i = 0; i < 8; i++) {
			c->dots[row * c->width + x + i] = color;
		}
	}
}

// The map: the characters, each over its color; or the colors alone where they cover the objects
static void drawMap(struct ArcCanvas* c, bool covers) {
	bool const turnX = board.latch & TURN_X, turnY = board.latch & TURN_Y;
	unsigned const bank = hw.banked && board.latch & BANK ? 256 : 0;
	for (unsigned at = 0; at < MAP; at++) {
		unsigned const column = at & 31, look = board.looks[at], shade = look >> 4 & 7;
		if ((shade && !(look & 0x80)) != covers) {
			continue;
		}
		int const down = (int) (((at >> 5) * 8 - board.low[column * 2]) & 0xFF), x = (int) (turnX ? 31 - column : column) * 8;
		for (int y = (turnY ? 248 - down : down) - TOP, again = 0; again < 2; again++, y += turnY ? 256 : -256) {
			fill(c, x, y, (uint16_t) (SHADES + shade));
			if (!covers) {
				arcDraw(c, &hw.characters, board.codes[at] + bank, hw.pens[look % hw.sets], turnX, turnY, x, y);
			}
		}
	}
}

static void drawObjects(struct ArcCanvas* c, bool over) {
	bool const turnX = board.latch & TURN_X, turnY = board.latch & TURN_Y;
	unsigned const bank = hw.twoBanks || (hw.banked && board.latch & BANK) ? 64 : hw.firstObject;
	// (Some columns on one side of the picture show no objects.)
	if (hw.twoBanks) {
		c->left = turnY ? 64 : 1, c->right = turnY ? 255 : 192;
	} else {
		c->left = turnX ? 0 : 17, c->right = turnX ? 239 : 256;
	}
	for (int n = OBJECTS_END - 4; n >= OBJECTS; n -= 4) {
		const uint8_t* const o = board.low + n;
		if (!(o[2] & 8) == over || !o[0] || !o[3]) {
			continue;
		}
		uint8_t const x = (uint8_t) (turnX ? 241 - o[3] : o[3] + 1), y = (uint8_t) ((turnY ? o[0] : 240 - o[0]) + (n < OBJECTS + 16));
		for (int again = 0; again <= 256; again += 256) {
			arcDraw(c, &hw.objects, (o[1] & 0x3Fu) + bank, hw.pens[o[2] % hw.sets], !(o[1] & 0x40) == turnX, !(o[1] & 0x80) == turnY, x - again, y - TOP);
		}
	}
	c->left = 0, c->right = WIDTH;
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, SHADES);
	drawMap(&canvas, false);
	drawObjects(&canvas, false);
	drawMap(&canvas, true);
	drawObjects(&canvas, true);
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.soundClock.hertz = SOUND_HERTZ, board.stepClock.hertz = STEP_HERTZ;
	board.clock.base = board.soundClock.base = board.stepClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	board.clock.rest %= BASE_HERTZ, board.soundClock.rest %= BASE_HERTZ, board.stepClock.rest %= BASE_HERTZ;
	clocksSet();
	for (unsigned n = 0; n < 2; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
	board.nmi &= 1, board.sync &= 1, board.late &= 1, board.question &= 7, board.part &= 0x7C00;
}

static void unload(void) {
	arcTilesFree(&hw.characters);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

static uint8_t mirrored(uint8_t bits) {
	bits = (uint8_t) ((bits & 0x55) << 1 | (bits >> 1 & 0x55));
	bits = (uint8_t) ((bits & 0x33) << 2 | (bits >> 2 & 0x33));
	return (uint8_t) (bits << 4 | bits >> 4);
}

static void colorsLoad(const uint8_t* proms, bool two) {
	for (unsigned i = 0; i < SHADES; i++) {
		unsigned const p = proms[i];
		unsigned red = (p & 1) * 0x21 + (p >> 1 & 1) * 0x47 + (p >> 2 & 1) * 0x97, green = (p >> 3 & 1) * 0x21 + (p >> 4 & 1) * 0x47 + (p >> 5 & 1) * 0x97;
		unsigned blue = (p >> 6 & 1) * 0x47 + (p >> 7 & 1) * 0x97;
		if (two) {  // two PROMs with five bits a color, and nobody knows how much each is worth
			unsigned const b = mirrored(proms[i]), g = mirrored(proms[SHADES + i]), r = (b >> 5 & 7) << 2 | g >> 6;
			red = r << 3 | r >> 2, green = (g & 31) << 3 | (g & 31) >> 2, blue = (b & 15) * 17;
		}
		hw.colors[i] = red << 16 | green << 8 | blue;
	}
	for (unsigned i = 0; i < 8; i++) {  // (where the colors behind the characters come from isn't known)
		hw.colors[SHADES + i] = (i & 4 ? 0xFF0000 : 0) | (i & 2 ? 0xFF00 : 0) | (i & 1 ? 0xFF : 0);
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "DSW" };
	const char* const machine = arcGame.set->machine;
	bool const pit = !strcmp(machine, "thepit"), first = pit || !strcmp(machine, "roundup"), cars = !strcmp(machine, "desertdn"), deep = !strcmp(machine, "suprmous");
	bool const quiz = !strcmp(machine, "rtriv"), porter = !strcmp(machine, "theportr"), dock = porter || !strcmp(machine, "dockmanb");
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const tiles = arcMemory("gfx"), *const proms = arcMemory("proms");
	const struct ArcMemory* const questions = quiz ? arcMemory("questions") : NULL;
	memset(&hw, 0, sizeof(hw));
	unsigned const halves = tiles && tiles->size >= 0x2000 ? 2 : 1;
	uint32_t const plane = 0x1000 * 8;
	struct ArcLayout characters = { 8, 8, 2, 256 * halves, 64, { plane, 0 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	struct ArcLayout objects = { 16, 16, 2, 64 * halves, 256, { plane, 0 }, { 0 }, { 0 } };
	for (unsigned i = 0; i < 16; i++) {
		objects.x[i] = (i & 7) + (i >> 3) * 64, objects.y[i] = (i & 7) * 8 + (i >> 3) * 128;
	}
	if (deep) {
		characters.planes = objects.planes = 3;
		characters.plane[0] = objects.plane[0] = 2 * plane, characters.plane[1] = objects.plane[1] = plane, characters.plane[2] = objects.plane[2] = 0;
	}
	if (!(first || cars || deep || quiz || dock || !strcmp(machine, "intrepid")) || !program || program->size < 0x8000 || !sound || sound->size < 0x2000 || !proms || proms->size < (deep ? 2 * SHADES : SHADES)
			|| (quiz && (!questions || questions->size < QUESTIONS)) || !tiles || !arcTilesLoad(&hw.characters, tiles, &characters) || !arcTilesLoad(&hw.objects, tiles, &objects)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.sets = deep ? 4 : 8, hw.banked = !first && !cars && !deep, hw.twoBanks = cars, hw.firstObject = deep ? 64 : 0, hw.locks = !pit;
	hw.questions = questions ? questions->data : NULL;
	colorsLoad(proms->data, deep);
	for (unsigned i = 0; i < 64; i++) {
		unsigned const dots = deep ? 8 : 4;
		hw.pens[i >> 3][i & 7] = (i & 7) && (i & 7) < dots ? (uint16_t) (((i >> 3) * dots + (i & 7)) % SHADES) : ARC_CLEAR;
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothing, bus.out = nowhere;
	arcZ80Map(&bus, 0x0000, first ? 0x4FFF : quiz || porter ? 0x3FFF : 0x7FFF, program->data, NULL);
	if (quiz || porter) {
		arcZ80Map(&bus, porter ? 0x4800 : 0x5000, 0x7FFF, program->data + (porter ? 0x4800 : 0x5000), NULL);
	}
	arcZ80Map(&bus, porter ? 0x4000 : 0x8000, porter ? 0x47FF : 0x87FF, board.ram, board.ram);
	if (first || cars || dock) {
		arcZ80Map(&bus, 0x8800, 0x8BFF, board.looks, board.looks);
	}
	if (!dock) {
		arcZ80Map(&bus, 0x8C00, 0x8FFF, board.looks, board.looks);
		arcZ80Map(&bus, 0x9400, 0x97FF, first || cars ? board.codes : board.looks, first || cars ? board.codes : board.looks);
	}
	arcZ80Map(&bus, 0x9000, 0x93FF, board.codes, board.codes);
	arcZ80Map(&bus, 0x9800, 0x98FF, board.low, board.low);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = nothing, soundBus.writeOther = nowhere, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.acknowledge = soundAcknowledge;
	arcZ80Map(&soundBus, 0x0000, 0x1FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x3800, 0x3BFF, board.soundRam, board.soundRam);
	wiring[0] = (struct PsgWiring) { .steps = STEPS, .in = commandIn };
	wiring[1] = (struct PsgWiring) { .steps = STEPS };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), porter ? 0x4000 : 0x8000 };
	arcWatched[1] = (struct ArcWork) { board.codes, sizeof(board.codes), 0x9000 };
	arcWatched[2] = (struct ArcWork) { board.looks, sizeof(board.looks), 0x8800 };
	arcWatched[3] = (struct ArcWork) { board.low, OBJECTS, 0x9800 };
	arcWatched[4] = (struct ArcWork) { board.low + OBJECTS, OBJECTS_END - OBJECTS, 0x9840 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	for (unsigned n = 0; n < 2; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], SOUND_RATE, SOUND_RATE, 0.25 * 0.5);
	}
	arcCoinLocks(1, hw.locks ? 1 : 0);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (!board.late && board.latch & NMI) {
		board.cpu.nmi |= !board.nmi, board.nmi = 1;
	}
	board.sync = !board.late, board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	soundTo(TICKS_FRAME);
	psgsTo(TICKS_FRAME);
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const n = notes[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes[0], sums, n);
	arcStreamMix(&notes[1], sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	psgFrame(&board.psg[0], steps);
	psgFrame(&board.psg[1], steps);
}

static void mode(void) {
}

const struct ArcBoard roundupBoard = { "Taito's board of 1981 whose map scrolls by columns", load, unload, power, frame, mode };
