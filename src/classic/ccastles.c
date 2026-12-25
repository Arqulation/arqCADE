/* Copyright (c) Mike Balfour, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/ccastles.cpp (Aaron Giles) and cloud9.cpp (Mike Balfour, Aaron Giles; both BSD-3-Clause). */

// Atari's two boards of 1983 whose background is a bitmap, with sprites over it: ccastles and the prototypes cloud9 and firebeas. A 6502, two POKEYs
// and an X2212 or two that keep the best scores. The program writes the bitmap through a PROM that says which dots are meant, a byte's or one that
// two counters point at.

#include "ccastles.h"
#include "x2212.h"
#include "../cpu6502.h"
#include "../pokey.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

// Time is in cycles of 1.25 MHz, as the processor has them: a frame begins with line 0, and so with the blank
enum { HERTZ = 1250000, LINE = 80, LINES = 256, FRAME = LINE * LINES, WIDTH = 256, TOP = 24, HEIGHT = LINES - TOP, SAMPLES = 786, WATCHDOG = 8 };
enum { SCREEN = 0x8000 };
#define NEVER INT64_MAX

static struct {
	struct Arc6502 cpu;
	struct ArcClock clock;
	struct X2212 kept;               // both of ccastles' as one
	struct Pokey pokey[2];
	struct PokeySound pokeySound[2];
	int64_t asksAt;                  // when the next interrupt comes,
	uint8_t asksLine;                // and at which line
	uint8_t late, dog;
	uint8_t place[2];                // the counters that point at a dot
	uint8_t across, down;            // how far ccastles' bitmap is moved
	uint8_t latch[2][8];
	uint16_t row;                    // the next line to be drawn
	uint8_t spare[7];
	uint8_t screen[SCREEN], ram[0x1000], paletteRam[0x80];
	uint32_t colors[64];
} board;

static struct {
	bool isCloud;                    // cloud9 and firebeas
	const uint8_t *rom, *sync, *writes, *first;  // the program's ROM; the PROMs: of the lines, of what is written, of what is seen
	struct ArcTiles sprites;
	const uint32_t *in[2], *switches, *ball[4];
	struct ArcPortLine blank;
	struct PokeyWiring pokey[2];
	uint8_t levels[3][256];
} hw;
static struct Arc6502Bus bus;
static struct ArcStream voices[2];

// --- Time ---

static int64_t now(void) {           // of the access under way
	return arcTicks(&board.clock, board.cpu.clock - 1);
}
static unsigned lineNow(void) {
	return (unsigned) (now() / LINE) & (LINES - 1);
}
static bool isBlank(unsigned line) {
	return hw.isCloud ? !(hw.sync[line] & 2) : hw.sync[line] & 1;
}
static unsigned nextAsking(unsigned line) {  // the line after that one at which an interrupt comes
	if (hw.isCloud) {
		return (line + 64) & (LINES - 1);
	}
	do {
		line = (line + 1) & (LINES - 1);
	} while (hw.sync[(line - 1) & (LINES - 1)] & 8 || !(hw.sync[line] & 8));
	return line;
}

static void soundTo(int64_t at) {
	for (unsigned n = 0; n < 2; n++) {
		pokeyTo(&board.pokey[n], &board.pokeySound[n], &hw.pokey[n], at, &voices[n]);
	}
}

// --- Picture ---

static uint16_t dots[WIDTH * LINES];         // the sprites', and then what is seen
static struct ArcCanvas canvas = { dots, WIDTH, LINES, 0, 0, 0, 0 };
enum { BLACK = 64 };

static void ccastlesSprites(void) {
	static const uint16_t pens[2][8] = { { 0, 1, 2, 3, 4, 5, 6, ARC_CLEAR }, { 8, 9, 10, 11, 12, 13, 14, ARC_CLEAR } };
	const uint8_t* const list = board.ram + 0xE00 + board.latch[1][7] * 0x100;
	bool const isTurned = board.latch[1][4];
	for (unsigned n = 0; n < 160; n += 4) {
		arcDraw(&canvas, &hw.sprites, list[n], pens[list[n + 2] >> 7], isTurned, isTurned, list[n + 3], 240 - list[n + 1]);
	}
}

static void ccastlesLine(unsigned y) {
	uint8_t const turn = board.latch[1][4] ? 0xFF : 0;
	uint8_t line = (uint8_t) ((y - TOP + (turn ? 0 : board.down)) ^ turn);
	line = line < 24 ? 24 : line;
	const uint8_t* const from = board.screen + line * 128;
	uint16_t* const to = dots + y * WIDTH;
	for (unsigned x = 0; x < WIDTH; x++) {
		unsigned const at = (board.across + (x ^ turn)) & 0xFF, sprite = to[x];
		unsigned const dot = from[at / 2] >> (at & 1) * 4 & 0x0F;
		uint8_t const what = hw.first[0x40 | (sprite & 7) << 2 | (sprite & 8) >> 2 | dot >> 3];
		to[x] = (uint16_t) ((what & 2 ? sprite : dot) | (what & 1) << 4);
	}
}

static void cloudSprites(void) {
	static const uint16_t pens[16] = { ARC_CLEAR, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
	const uint8_t* const list = board.ram;
	for (unsigned n = 0; n < 0x20; n++) {
		if (list[n]) {
			int const x = list[n + 0x60], y = 241 - list[n];
			bool const flipX = list[n + 0x40] & 0x80, flipY = list[n + 0x40] & 0x40;
			arcDraw(&canvas, &hw.sprites, list[n + 0x20], pens, flipX, flipY, x, y);
			if (x >= WIDTH - 16) {
				arcDraw(&canvas, &hw.sprites, list[n + 0x20], pens, flipX, flipY, x - WIDTH, y);
			}
		}
	}
}

static void cloudLine(unsigned y) {
	unsigned const turn = board.latch[1][5] ? 0xFF : 0, bank = board.latch[1][7] << 5;
	const uint8_t* const from = board.screen + (y ^ turn) * 64;
	uint16_t* const to = dots + y * WIDTH;
	for (unsigned x = 0; x < WIDTH; x++) {
		unsigned const at = x ^ turn, sprite = to[x];
		unsigned const dot = from[at / 4 + (at & 2 ? 0 : 0x4000)] >> (~at & 1) * 4 & 0x0F;
		to[x] = (uint16_t) ((sprite ? sprite | 0x10 : dot) | bank);
	}
}

static void drawTo(unsigned last) {          // the lines up to that one
	if (last < board.row || last < TOP) {
		return;
	}
	unsigned const from = board.row < TOP ? TOP : board.row;
	uint16_t const none = hw.isCloud ? 0 : 0x0F;
	for (unsigned i = from * WIDTH; i < (last + 1) * WIDTH; i++) {
		dots[i] = none;
	}
	canvas.left = 0, canvas.right = WIDTH, canvas.top = (int) from, canvas.bottom = (int) last + 1;
	hw.isCloud ? cloudSprites() : ccastlesSprites();
	for (unsigned y = from; y <= last; y++) {
		if (isBlank(y)) {
			for (unsigned x = 0; x < WIDTH; x++) {
				dots[y * WIDTH + x] = BLACK;
			}
		} else {
			hw.isCloud ? cloudLine(y) : ccastlesLine(y);
		}
	}
	board.row = (uint16_t) (last + 1);
}

static void colorSet(unsigned at, uint8_t data) {
	unsigned r, g, b;
	if (hw.isCloud) {
		r = data >> 5, g = data >> 2 & 7, b = (data & 3) << 1 | (at >> 6 & 1);
		at &= 0x3F;
	} else {
		r = data >> 6 | (at >> 3 & 4), g = data & 7, b = data >> 3 & 7;
		at &= 0x1F;
	}
	board.colors[at] = (uint32_t) hw.levels[0][r ^ 7] << 16 | (uint32_t) hw.levels[1][g ^ 7] << 8 | hw.levels[2][b ^ 7];
}

// --- The bitmap ---

// A byte for the bitmap: of the four dots there, those are written that the PROM allows
static void screenWrite(unsigned at, uint8_t data, bool isDot, unsigned which) {
	unsigned keep;
	uint8_t *first, *second;
	if (hw.isCloud) {
		first = &board.screen[0x4000 | (at & 0x3FFF)], second = &board.screen[at & 0x3FFF];
		keep = hw.writes[isDot << 7 | board.latch[1][4] << 6 | board.latch[1][6] << 5 | ((at & 0xF000) != 0x4000) << 4 | !(at & 0x3800) << 3
			| ((at & 0x0600) == 0x0600) << 2 | which];
		keep = (keep & 0x0A) >> 1 | (keep & 0x05) << 1;  // (the high half of a byte is the first dot here)
	} else {
		first = &board.screen[at & 0x7FFE], second = first + 1;
		keep = hw.writes[!(at & 0xF000) << 7 | (at & 0x0C00) >> 5 | !isDot << 4 | (at & 1) << 2 | which];
	}
	uint8_t const one = (uint8_t) ((keep & 1 ? 0 : 0x0F) | (keep & 2 ? 0 : 0xF0)), two = (uint8_t) ((keep & 4 ? 0 : 0x0F) | (keep & 8 ? 0 : 0xF0));
	*first = (uint8_t) ((*first & ~one) | (data & one));
	*second = (uint8_t) ((*second & ~two) | (data & two));
}

static void placeMove(void) {
	const uint8_t* const latch = board.latch[1];
	for (unsigned n = 0; n < 2; n++) {
		if (!latch[n]) {
			board.place[n] = (uint8_t) (board.place[n] + (!hw.isCloud && latch[n + 2] ? -1 : 1));
		}
	}
}

static uint8_t dotRead(void) {
	unsigned const x = board.place[0], y = board.place[1];
	uint8_t data;
	if (hw.isCloud) {
		data = (uint8_t) (0xF0 | (uint8_t) (board.screen[(x & 2 ? 0 : 0x4000) | y << 6 | x >> 2] << (x & 1) * 4) >> 4);
	} else {
		data = (uint8_t) (0x0F | board.screen[y << 7 | x >> 1] << (~x & 1) * 4);
	}
	placeMove();
	return data;
}

static void dotWrite(uint8_t data) {
	unsigned const x = board.place[0], y = board.place[1];
	if (hw.isCloud) {
		screenWrite(y << 6 | x >> 2, (uint8_t) ((data & 0x0F) | data << 4), true, x & 3);
	} else {
		screenWrite(y << 7 | x >> 1, (uint8_t) ((data & 0xF0) | data >> 4), true, x & 3);
	}
	placeMove();
}

// --- Memory ---

static uint8_t pinsRead(void) {
	return (uint8_t) ((*hw.in[0] & ~hw.blank.mask) | (isBlank(lineNow()) != hw.blank.low ? hw.blank.mask : 0));
}

static uint8_t voiceRead(unsigned at) {      // (the second one's addresses have bit 9, or bit 8 on cloud9)
	unsigned const n = at >> (hw.isCloud ? 8 : 9) & 1;
	soundTo(now());
	return pokeyBoardRead(&board.pokey[n], &hw.pokey[n], at & 15);
}
static void voiceWrite(unsigned at, uint8_t data) {
	unsigned const n = at >> (hw.isCloud ? 8 : 9) & 1;
	soundTo(now());
	pokeyBoardWrite(&board.pokey[n], &hw.pokey[n], at & 15, data);
}

static void latchSet(unsigned which, unsigned at, bool on) {
	board.latch[which][at & 7] = on;
	if (!which && !hw.isCloud) {
		x2212Store(&board.kept, !board.latch[0][2] && board.latch[0][3]);
		if ((at & 7) == 7) {
			arc6502Map(&bus, 0xA000, 0xDFFF, hw.rom + (on ? 0x10000 : 0xA000), NULL);
		}
	}
}

static uint8_t ccastlesRead(uint16_t at) {
	if (at < 0x8000) {
		return at == 2 ? dotRead() : board.screen[at];
	}
	switch (at >> 9 & 7) {                   // from 9000 on
	case 0: case 1: return board.kept.ram[at & 0xFF];
	case 2: return (uint8_t) *hw.ball[at & 3];
	case 3: return pinsRead();
	case 4: case 5: return (at & 0xFF) < 0x10 || at & 0x100 || at & 0xF0 ? voiceRead(at) : 0;
	default: return 0;
	}
}

static void ccastlesWrite(uint16_t at, uint8_t data) {
	if (at < 0x8000) {
		if (at == 2) {
			dotWrite(data);
			return;
		}
		screenWrite(at, data, false, 0);
		if (at < 2) {
			board.place[at] = data;
		}
		return;
	}
	if (at < 0x9400) {
		board.kept.ram[at & 0xFF] = data;
		return;
	}
	if (at >= 0x9800 && at < 0x9C00) {
		voiceWrite(at, data);
		return;
	}
	switch (at >> 7) {
	case 0x9C00 >> 7: x2212Recall(&board.kept, true), x2212Recall(&board.kept, false); break;
	case 0x9C80 >> 7:
		drawTo(lineNow());
		board.across = data;
		break;
	case 0x9D00 >> 7: board.down = data; break;
	case 0x9D80 >> 7: board.cpu.cpu.irq = 0; break;
	case 0x9E00 >> 7: board.dog = WATCHDOG; break;
	case 0x9E80 >> 7: latchSet(0, at, data & 1); break;
	case 0x9F00 >> 7: latchSet(1, at, data & 8); break;
	case 0x9F80 >> 7: colorSet(at & 0x3F, data); break;
	default: break;
	}
}

static uint8_t cloudRead(uint16_t at) {
	if (at < 0x5000) {
		return at == 2 ? dotRead() : board.screen[at];
	}
	switch (at >> 8) {
	case 0x55: return at & 0x80 ? 0 : board.paletteRam[at & 0x7F];
	case 0x58: return at & 0x80 ? 0 : at & 1 ? (uint8_t) *hw.in[1] : pinsRead();
	case 0x59: return at & 0x80 ? 0 : (uint8_t) *hw.ball[at & 3 ? 0 : 1];
	case 0x5A: case 0x5B: return voiceRead(at);
	case 0x5C: case 0x5D: case 0x5E: case 0x5F: return board.kept.ram[at & 0xFF] & 0x0F;
	default: return 0;
	}
}

static void cloudWrite(uint16_t at, uint8_t data) {
	if (at < 0x5000) {
		if (at == 2) {
			dotWrite(data);
			return;
		}
		screenWrite(at, data, false, 0);
		if (at < 2) {
			board.place[at] = data;
		}
		return;
	}
	switch (at >> 7) {
	case 0x5400 >> 7: board.dog = WATCHDOG; break;
	case 0x5480 >> 7: board.cpu.cpu.irq = 0; break;
	case 0x5500 >> 7:
		board.paletteRam[at & 0x7F] = data;
		colorSet(at & 0x7F, data);
		break;
	case 0x5580 >> 7: latchSet(1, at, data & 0x80); break;
	case 0x5600 >> 7: latchSet(0, at, data & 0x80); break;
	case 0x5680 >> 7: x2212Store(&board.kept, true), x2212Store(&board.kept, false); break;
	case 0x5700 >> 7: x2212Recall(&board.kept, true), x2212Recall(&board.kept, false); break;
	case 0x5A00 >> 7: case 0x5A80 >> 7: case 0x5B00 >> 7: case 0x5B80 >> 7: voiceWrite(at, data); break;
	default:
		if (at >= 0x5C00 && at < 0x6000) {
			board.kept.ram[at & 0xFF] = data & 0x0F;
		}
		break;
	}
}

// --- The board ---

static void event(int64_t cycles) {          // a line at which an interrupt comes
	(void) cycles;
	board.cpu.cpu.irq = 1;
	arc6502Seen(&board.cpu);
	drawTo(board.asksLine);
	pokeySlice(board.asksAt);
	unsigned const next = nextAsking(board.asksLine);
	board.asksAt += (((next - board.asksLine - 1) & (LINES - 1)) + 1) * LINE;
	board.asksLine = (uint8_t) next;
	board.cpu.event = board.asksAt < FRAME ? arcCycles(&board.clock, board.asksAt) : NEVER;
}

static void reset(void) {
	arc6502Map(&bus, 0xA000, 0xDFFF, hw.rom + 0xA000, NULL);
	arc6502Reset(&board.cpu, &bus);
	board.cpu.cpu.irq = 0;
	for (unsigned n = 0; n < 8; n++) {
		latchSet(0, n, false), latchSet(1, n, false);
	}
	board.dog = WATCHDOG;
}

static void stateLoaded(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	arc6502Loaded(&board.cpu);
	board.cpu.event = NEVER;
	for (unsigned n = 0; n < 2; n++) {
		pokeyBoardLoaded(&board.pokey[n], &board.pokeySound[n]);
		for (unsigned i = 0; i < 8; i++) {
			board.latch[n][i] &= 1;
		}
	}
	board.late &= 1, board.row = 0;
	board.asksAt = board.asksAt < 0 || board.asksAt > FRAME ? 0 : board.asksAt;
	if (!hw.isCloud) {
		arc6502Map(&bus, 0xA000, 0xDFFF, hw.rom + (board.latch[0][7] ? 0x10000 : 0xA000), NULL);
	}
}

static void unload(void) {
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static uint8_t switches(void) {
	return (uint8_t) *hw.switches;
}

static const uint8_t* promOf(const char* tag) {
	const struct ArcMemory* const m = arcMemory(tag);
	return m && m->size >= 0x100 ? m->data : NULL;
}

static bool spritesLoad(void) {
	const struct ArcMemory* const from = arcMemory(hw.isCloud ? "sprites" : "gfx");
	if (!from || from->size < 0x4000) {
		return false;
	}
	uint32_t const part = from->size * 8 / (hw.isCloud ? 4 : 2);
	struct ArcLayout l;
	if (hw.isCloud) {
		l = (struct ArcLayout) { .width = 16, .height = 16, .planes = 4, .count = part / 256, .step = 256, .plane = { 3 * part, 2 * part, part, 0 } };
	} else {
		l = (struct ArcLayout) { .width = 8, .height = 16, .planes = 3, .count = part / 256, .step = 256, .plane = { 4, part, part + 4 } };
	}
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = hw.isCloud ? i : i + (i & 4);
		l.y[i] = i * 16;
	}
	return arcTilesLoad(&hw.sprites, from, &l);
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	hw.isCloud = !strcmp(arcGame.set->machine, "cloud9");
	const struct ArcMemory* const rom = arcMemory("maincpu");
	hw.sync = promOf("syncprom"), hw.writes = promOf("wpprom"), hw.first = hw.isCloud ? NULL : promOf("priprom");
	if (!rom || rom->size < (hw.isCloud ? 0x10000 : 0x14000) || !hw.sync || !hw.writes || (!hw.isCloud && !hw.first) || !spritesLoad()) {
		unload();
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	}
	hw.rom = rom->data;
	bool asks = hw.isCloud;                  // (or it would be looked for without an end)
	for (unsigned i = 0; i < LINES; i++) {
		asks |= hw.sync[i] & 8 && !(hw.sync[(i - 1) & (LINES - 1)] & 8);
	}
	if (!asks) {
		unload();
		snprintf(problem, size, "its PROM never asks for an interrupt");
		return false;
	}
	struct ArcWire wire = { .count = 3, .ohms = { 22000, 10000, 4700 }, .down = 1000 };
	struct ArcWire const wires[3] = { wire, wire, wire };
	arcWires(wires, 3, hw.levels);
	hw.in[0] = arcPort("IN0"), hw.in[1] = arcPort("IN1"), hw.switches = arcPort(hw.isCloud ? "DSW" : "IN1");
	static const char* const balls[2][4] = { { "LETA0", "LETA1", "LETA2", "LETA3" }, { "TRACKX", "TRACKY", "TRACKX", "TRACKY" } };
	for (unsigned i = 0; i < 4; i++) {
		hw.ball[i] = arcPort(balls[hw.isCloud][i]);
	}
	arcPortLines("IN0", &hw.blank, 1);
	for (unsigned n = 0; n < 2; n++) {
		if (hw.isCloud) {
			pokeyWire(&hw.pokey[n], POKEY_LINEAR, 0, 0, 0, HERTZ);
		} else {
			pokeyWire(&hw.pokey[n], POKEY_AMPLIFIED, 1.2e3, 0, 5.0, HERTZ);
		}
		hw.pokey[n].coupled = true;
		arcStreamPart(&voices[n]);
	}
	hw.pokey[1].all = switches;

	arcOutput.aspect = 4.0 / 3.0;
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / FRAME, arcOutput.soundRate = SAMPLES * arcOutput.frameRate;

	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_6502;
	bus.event = event;
	bus.readOther = hw.isCloud ? cloudRead : ccastlesRead, bus.writeOther = hw.isCloud ? cloudWrite : ccastlesWrite;
	arc6502Map(&bus, 0x0100, hw.isCloud ? 0x4FFF : 0x7FFF, board.screen + 0x100, NULL);
	if (hw.isCloud) {
		arc6502Map(&bus, 0x5000, 0x53FF, board.ram, board.ram);
		arc6502Map(&bus, 0x6000, 0xFFFF, hw.rom + 0x6000, NULL);
	} else {
		arc6502Map(&bus, 0x8000, 0x8FFF, board.ram, board.ram);
		arc6502Map(&bus, 0xE000, 0xFFFF, hw.rom + 0xE000, NULL);
	}

	arcWork = (struct ArcWork) { board.ram, hw.isCloud ? 0x400 : 0x1000, hw.isCloud ? 0x5000 : 0x8000 };
	arcWatched[0] = (struct ArcWork) { board.screen, SCREEN, 0 };
	arcWatched[1] = (struct ArcWork) { board.ram, sizeof(board.ram), hw.isCloud ? 0x5000 : 0x8000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	x2212Blank(&board.kept);
	arcKept.data = board.kept.kept, arcKept.size = X2212_SIZE;
	return true;
}

static void power(void) {
	struct X2212 const kept = board.kept;
	memset(&board, 0, sizeof(board));
	board.kept = kept;
	x2212Power(&board.kept);
	arcClockSet(&board.clock, (uint64_t) HERTZ * arcCpuPercent / 100, HERTZ);
	for (unsigned n = 0; n < 2; n++) {
		pokeyPower(&board.pokey[n], &board.pokeySound[n]);
		arcStreamSet(&voices[n], (double) HERTZ / POKEY_SAMPLE, arcOutput.soundRate, (hw.isCloud ? 0.5 : 1.0) * 32768.0 / POKEY_FULL);
	}
	arc6502Power(&board.cpu, &bus);
	board.cpu.event = NEVER;
	reset();
	board.asksLine = (uint8_t) (hw.isCloud ? 0 : nextAsking(0));
	board.asksAt = board.asksLine ? board.asksLine * LINE : FRAME;
	board.late = arcMameLike;
}

static void frame(void) {
	if (!board.late && board.dog && !--board.dog) {
		reset();
	}
	int64_t const cycles = arcCycles(&board.clock, FRAME);
	board.cpu.event = board.asksAt < FRAME ? arcCycles(&board.clock, board.asksAt) : NEVER;
	arc6502Run(&board.cpu, &bus, cycles);
	drawTo(LINES - 1);
	board.row = 0;
	uint32_t colors[BLACK + 1];
	memcpy(colors, board.colors, sizeof(board.colors));
	colors[BLACK] = 0;
	arcCanvasShow(&canvas, 0, TOP, colors);

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	soundTo(FRAME);
	for (unsigned n = 0; n < 2; n++) {
		arcStreamMix(&voices[n], sums, SAMPLES);
		pokeyBoardFrame(&board.pokeySound[n], FRAME);
	}
	arcSoundFinish(sums, SAMPLES);

	arc6502Frame(&board.cpu, cycles);
	board.cpu.event = NEVER;
	arcClockFrame(&board.clock, FRAME);
	board.asksAt -= FRAME;
	board.late = 0;
}

static void mode(void) {
}

const struct ArcBoard ccastlesBoard = { "Atari's boards with a bitmap and sprites", load, unload, power, frame, mode };
