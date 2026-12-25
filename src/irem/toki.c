/* Copyright (c) Jarek Parchanski
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seibu/toki.cpp (BSD-3-Clause). */

// TAD's board of toki (1989) with a 68000: two maps of 32 by 32 tiles of 16 dots, either of which can lie before the other and whose scroll registers
// the program changes from line to line, 256 sprites before them, a map of text over all, and Seibu's sound side with a YM3812 and an MSM6295. Its
// copies (tokib, jujub) have a picture and a sound side of their own; jujuba is nearly the first board.

#include "toki.h"
#include "../tiles.h"
#include "datsu.h"
#include "seibusound.h"

#include <stdio.h>
#include <string.h>

enum {
	MAIN_HERTZ = 10000000, SOUND_HERTZ = 14318181 / 4, OKI_HERTZ = 1000000, SOUND_BANK = 0x4007,
	BASE_HERTZ = 30000000, DOT = BASE_HERTZ / 6000000, LINE = 390 * DOT, LINES = 258, TICKS_FRAME = LINE * LINES, TICKS_COPY = BASE_HERTZ / 60,
	WIDTH = 256, HEIGHT = 224, TOP = 16, BLANK = LINES - HEIGHT - TOP,  // lines from the blank's start to line 0
	PROGRAM = 0x60000, RAM_AT = 0x60000, RAM = 0x10000, PART = 0x800, SPRITES = 0xD800, PALETTE = 0xE000, REAR = 0xE800, FRONT = 0xF000, TEXT = 0xF800,
	COPY_SPRITES = 0x638, COLORS = 1024, COLORS_TEXT = 256, COLORS_REAR = 512, COLORS_FRONT = 768, CLEAR = 15,
	SCROLLS = 0x30, LOOKS = 0x28, REAR_BEHIND = 0x100, UPRIGHT = 0x8000,
};
enum Port { DSW, INPUTS, SYSTEM, PORTS };

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	uint16_t ram[RAM / 2];
	uint16_t bodies[PART / 2], shown[PART / 2];  // the copies' sprites; and any board's, as they were at the last blank's start
	uint16_t scrolls[SCROLLS];
	uint8_t late, spare[7];
} board;
static struct {
	const uint32_t* port[PORTS];
	uint16_t* program;
	bool copy;
	struct ArcTiles letters, bodies, rear, front;
	uint16_t pens[COLORS], all[COLORS];
} hw;
static struct Arc68kBus bus;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The picture ---

static uint16_t dots[WIDTH * HEIGHT], picture[WIDTH * HEIGHT];
static int drawn;                            // the lines that are, since the last blank
static bool solid;                           // the map that is being drawn lies behind the other, and has no clear dots

static struct ArcCell cellOf(unsigned at, unsigned colors) {
	unsigned const cell = board.ram[at];
	return (struct ArcCell) { cell & 0xFFF, (solid ? hw.all : hw.pens) + colors + (cell >> 12) * 16, false, false };
}

static struct ArcCell rearCell(unsigned column, unsigned row) {
	return cellOf(REAR / 2 + row * 32 + column, COLORS_REAR);
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return cellOf(FRONT / 2 + row * 32 + column, COLORS_FRONT);
}

static struct ArcCell letterCell(unsigned column, unsigned row) {
	return cellOf(TEXT / 2 + row * 32 + column, COLORS_TEXT);
}

static unsigned scroll(unsigned at) {
	const uint16_t* const s = &board.scrolls[at];
	return (s[1] & 0x10) << 4 | (s[2] & 0x7F) << 1 | (s[2] >> 7 & 1);
}

static int signedPlace(unsigned place) {
	place &= 0x1FF;
	return place > 256 ? (int) place - 512 : (int) place;
}

static void bodiesDraw(struct ArcCanvas* c) {
	for (int i = PART / 2 - 4; i >= 0; i -= 4) {  // the first one lies on top
		const uint16_t* const s = &board.shown[i];
		if (s[2] != 0xF000 && s[0] != 0xFFFF) {
			arcDraw(c, &hw.bodies, (s[1] & 0xFFF) | (s[2] & 0x8000u) >> 3, hw.pens + (s[1] >> 12) * 16, s[0] & 0x100, false,
				signedPlace(s[2] + (s[0] & 0xF0u)), signedPlace(s[3] + (s[0] & 15u) * 16) - TOP);
		}
	}
}

static void copiesBodiesDraw(struct ArcCanvas* c) {
	for (unsigned i = 0; i + 4 <= COPY_SPRITES / 2 && board.shown[i] != 0xF100; i += 4) {  // the last one lies on top
		const uint16_t* const s = &board.shown[i];
		unsigned const y = s[0] & 0x1FF;
		if (s[2]) {
			arcDraw(c, &hw.bodies, s[1] & 0x1FFF, hw.pens + (s[2] >> 12) * 16, s[1] & 0x4000, false, signedPlace(s[3]),
				(y > 256 ? 512 : 0) + 240 - (int) y - 1 - TOP);
		}
	}
}

static void drawTo(int end) {
	end = end < HEIGHT ? end : HEIGHT;
	if (end <= drawn) {
		return;
	}
	bool const turned = !hw.copy && !(board.scrolls[LOOKS] & UPRIGHT);
	bool const rearBehind = hw.copy ? board.scrolls[3] & 0x2000 : board.scrolls[LOOKS] & REAR_BEHIND;
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT, .right = WIDTH };
	canvas.top = turned ? HEIGHT - end : drawn, canvas.bottom = turned ? HEIGHT - drawn : end;
	for (unsigned part = 0; part < 2; part++) {
		solid = part == 0;
		if (solid == rearBehind) {
			unsigned const x = hw.copy ? board.scrolls[1] - 0x103u : scroll(0x04), y = hw.copy ? board.scrolls[0] + 1u : scroll(0x0C);
			arcMap(&canvas, &hw.rear, 32, 32, x, y + TOP, false, false, rearCell);
		} else {
			unsigned const x = hw.copy ? board.scrolls[3] - 0x101u : scroll(0x14), y = hw.copy ? board.scrolls[2] + 1u : scroll(0x1C);
			arcMap(&canvas, &hw.front, 32, 32, x, y + TOP, false, false, frontCell);
		}
	}
	if (hw.copy) {
		copiesBodiesDraw(&canvas);
	} else {
		bodiesDraw(&canvas);
	}
	arcMap(&canvas, &hw.letters, 32, 32, 0, TOP, false, false, letterCell);
	for (int i = drawn * WIDTH; i < end * WIDTH; i++) {
		picture[i] = dots[turned ? WIDTH * HEIGHT - 1 - i : i];
	}
	drawn = end;
}

static void pictureShow(void) {
	if (arcPictureSkipped) {
		return;
	}
	uint32_t colors[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.ram[PALETTE / 2 + i];
		colors[i] = (c & 15) * 0x11u << 16 | (c >> 4 & 15) * 0x11u << 8 | (c >> 8 & 15) * 0x11u;
	}
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		arcPicture[i] = colors[picture[i]];
	}
}

// --- The 68000's bus ---

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	if (!hw.copy && at >= 0x80000 && at < 0x8000E) {
		return seibuSoundRead(nowTicks(), (at - 0x80000) >> 1);
	}
	switch (at) {
	case 0xC0000: return (uint16_t) *hw.port[DSW];
	case 0xC0002: return (uint16_t) *hw.port[INPUTS];
	case 0xC0004: return (uint16_t) *hw.port[SYSTEM];
	case 0xC000E: return hw.copy ? 0xFFFF : 0;   // (whether the sound's program has taken the last command, it seems)
	default: return 0;
	}
}

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static void copyWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (at >= 0x7180E && at < 0x7180E + COPY_SPRITES) {
		put(&board.bodies[(at - 0x7180E) / 2], data, mask);
	} else if (at >= 0x75004 && at < 0x7500C) {
		put(&board.scrolls[(at - 0x75004) / 2], data, mask);
	} else if (at == 0x75000 && mask & 0xFF) {
		datsuSend(nowTicks(), (uint8_t) data);
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	if (hw.copy) {
		copyWrite(at, data, mask);
	} else if (at >= 0xA0000 && at < 0xA0000 + 2 * SCROLLS) {
		drawTo((int) (nowTicks() / LINE) - BLANK - TOP);  // (a line that has begun has the new place already, as in MAME)
		put(&board.scrolls[(at - 0xA0000) / 2], data, mask);
	} else if (at >= 0x80000 && at < 0x8000E && mask & 0xFF) {
		seibuSoundWrite(nowTicks(), (at - 0x80000) >> 1, (uint8_t) data);
	}
}

static void taken(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- The board's side ---

static void clockSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	clockSet();
	board.clock.rest %= BASE_HERTZ;
	board.late &= 1;
	arc68kLoaded(&board.cpu);
}

static void unload(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.bodies), arcTilesFree(&hw.rear), arcTilesFree(&hw.front);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(struct ArcTiles* to, const char* tag) {
	const struct ArcMemory* const m = arcMemory(tag);
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 4, .step = 1024, .plane = { 8, 12, 0, 4 } };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = 3 - (i & 3) + (i & 4) * 4 + (i & 8) * 64, l.y[i] = i * 32;
	}
	l.count = m ? m->size / 128 : 0;
	return l.count && arcTilesLoad(to, m, &l);
}

static bool lettersLoad(void) {
	const struct ArcMemory* const m = arcMemory("chars");
	uint32_t const half = m ? m->size / 2 * 8 : 0;
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 4, .count = half / 128, .step = 128, .plane = { half, half + 4, 0, 4 } };
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = 3 - (i & 3) + (i & 4) * 2, l.y[i] = i * 16;
	}
	return l.count && arcTilesLoad(&hw.letters, m, &l);
}

// The copies' pictures: a bit of a dot's number in each quarter of the ROMs, a tile of 16 dots in its four quarters of 8: upper left, lower left, and
// so on. A map's ROMs hold 256 of each quarter one after the other.
static bool copyLoad(struct ArcTiles* to, const char* tag, unsigned side, uint32_t across, uint32_t down, uint32_t step) {
	const struct ArcMemory* const m = arcMemory(tag);
	uint32_t const quarter = m ? m->size / 4 * 8 : 0;
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = 4, .count = quarter / (side * side), .step = step,
		.plane = { 3 * quarter, 2 * quarter, quarter, 0 } };
	for (unsigned i = 0; i < side; i++) {
		l.x[i] = i / 8 * across + i % 8, l.y[i] = i / 8 * down + i % 8 * 8;
	}
	return l.count && arcTilesLoad(to, m, &l);
}

static bool copysMapLoad(struct ArcTiles* to, const char* tag) {
	enum { BLOCK = 0x20000, EACH = 0x800 };
	static const uint32_t at[4] = { 0x00000, 0x10000, 0x08000, 0x18000 };
	static uint8_t old[BLOCK];
	struct ArcMemory* const m = (struct ArcMemory*) arcMemory(tag);
	for (uint32_t block = 0; m && block + BLOCK <= m->size; block += BLOCK) {
		memcpy(old, m->data + block, BLOCK);
		for (unsigned i = 0; i < BLOCK / EACH; i++) {  // (so that each quarter of all tiles is in one piece)
			memcpy(m->data + block + at[i % 4] + i / 4 * EACH, old + i * EACH, EACH);
		}
	}
	return copyLoad(to, tag, 16, 0x8000 * 8, 0x10000 * 8, 64);
}

static uint16_t exchanged(uint16_t word, unsigned a, unsigned b) {  // with two of its bits exchanged
	unsigned const differ = (word >> a ^ word >> b) & 1;
	return (uint16_t) (word ^ (differ << a | differ << b));
}

// The address lines 13 and 15 of the samples are crossed
static void samplesSort(struct ArcMemory* m) {
	for (uint32_t i = 0; i < 0x20000; i++) {
		uint32_t const other = (i & ~0xA000u) | (i >> 2 & 0x2000) | (i << 2 & 0x8000);
		if (other > i) {
			uint8_t const byte = m->data[i];
			m->data[i] = m->data[other], m->data[other] = byte;
		}
	}
}

static bool boardLoad(bool jujuba) {
	struct SeibuWires const wires = {
		.chip = SEIBU_YM3812, .hertz = SOUND_HERTZ, .okiHertz = OKI_HERTZ, .voices = 1, .bank = SOUND_BANK, .lock = jujuba ? SEIBU_COPY : SEIBU_START,
		.fm = 1.0, .spoken = 1.0,
	};
	struct ArcMemory *const program = (struct ArcMemory*) arcMemory("maincpu"), *const samples = (struct ArcMemory*) arcMemory("oki");
	if (!program || program->size < PROGRAM) {
		return false;
	}
	arcWordsToHost(program->data, program->size);
	hw.program = (uint16_t*) (void*) program->data;
	if (hw.copy) {
		return copyLoad(&hw.letters, "chars", 8, 0, 0, 64) && copyLoad(&hw.bodies, "sprites", 16, 128, 64, 256) && copysMapLoad(&hw.rear, "bgtiles")
			&& copysMapLoad(&hw.front, "fgtiles") && datsuLoad(BASE_HERTZ);
	}
	if (!samples || samples->size < 0x20000 || !lettersLoad() || !tilesLoad(&hw.bodies, "sprites") || !tilesLoad(&hw.rear, "bgtiles")
		|| !tilesLoad(&hw.front, "fgtiles") || !seibuSoundLoad(&wires, BASE_HERTZ)) {
		return false;
	}
	samplesSort(samples);
	for (unsigned i = 0; jujuba && i < PROGRAM / 2; i++) {
		hw.program[i] = exchanged(exchanged(hw.program[i], 12, 14), 3, 4);
	}
	return true;
}

static bool load(char* problem, size_t size) {
	static const char* const portNames[PORTS] = { "DSW", "INPUTS", "SYSTEM" };
	const char* const name = arcGame.set->machine;
	bool const jujuba = !strcmp(name, "jujuba");
	memset(&hw, 0, sizeof(hw));
	hw.copy = !strcmp(name, "tokib");
	if (!hw.copy && !jujuba && strcmp(name, "toki")) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", name);
		return false;
	}
	if (!boardLoad(jujuba)) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	for (unsigned i = 0; i < COLORS; i++) {
		hw.all[i] = (uint16_t) i, hw.pens[i] = i % 16 == CLEAR ? ARC_CLEAR : (uint16_t) i;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(portNames[i]);
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	arc68kMap(&bus, 0, PROGRAM - 1, hw.program, NULL);
	arc68kMap(&bus, RAM_AT, RAM_AT + RAM - 1, board.ram, board.ram);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = (double) BASE_HERTZ / (hw.copy ? TICKS_COPY : TICKS_FRAME);
	arcWork = (struct ArcWork) { ARC_BIG(board.ram), SPRITES, RAM_AT };
	arcWatched[0] = arcWork;
	static const uint32_t parts[] = { SPRITES, PALETTE, REAR, FRONT, TEXT };
	for (unsigned i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
		arcWatched[1 + i] = (struct ArcWork) { (uint8_t*) board.ram + parts[i], PART, RAM_AT + parts[i] };
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.late = arcMameLike;                // (MAME's screens start at a blank that nobody is told of)
	clockSet();
	if (hw.copy) {
		datsuPower();
	} else {
		seibuSoundPower();
	}
	arc68kPower(&board.cpu, &bus);
}

// From one blank's start to the next. The sprites are copied then, so what is seen of them is a frame old.
static void frame(void) {
	uint32_t const length = hw.copy ? TICKS_COPY : TICKS_FRAME;
	clockSet();
	drawn = 0;
	if (!board.late) {
		arc68kIrq(&board.cpu, hw.copy ? 6 : 1);  // (until it is taken)
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, length));
	drawTo(HEIGHT);
	pictureShow();
	memcpy(board.shown, hw.copy ? board.bodies : &board.ram[SPRITES / 2], PART);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, length));
	if (hw.copy) {
		datsuFrame(length);
	} else {
		seibuSoundFrame(length);
	}
}

static void mode(void) {
}

const struct ArcBoard tokiBoard = { "TAD's board of toki, and its copies", load, unload, power, frame, mode };
