/* Copyright (c) Mirko Buffoni
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/citycon.cpp (BSD-3-Clause). */

// Jaleco's board of 1985: a 6809 at 2 MHz, a second one at 625 kHz with an AY-3-8910 and a YM2203, at whose ports it hears from the first. A map of 128 by 32
// tiles out of ROMs, one of twelve, moves half as fast as the one above it, whose tiles have three colors that go by the line. 64 sprites of 8 by 16 dots.

#include "citycon.h"
#include "../cpu6809.h"
#include "../psg.h"
#include "../tiles.h"
#include "../ym2203.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 40000000, MAIN_TICKS = 20, SOUND_TICKS = 64, CHIP_TICKS = 32,  // the board's ticks: a whole number of them for either crystal's
	TICKS_FRAME = 320 * 262 * 8,             // (320 by 262 dots of 5 MHz are MAME's guess)
	WIDTH = 240, HEIGHT = 224, LEFT = 8, TOP = 16, WHOLE = 256,
	SAMPLE = SSG_SAMPLE / 2, STILL = 48,     // the first lines, that don't move
	PALETTE = 0x500, IMAGES = 12, LINES_FROM = 0x280, BACK = 0x100,
};
enum Port { P1, P2, DSW1, DSW2, PORTS };

static struct {
	struct Arc6809 cpu, sound;
	struct ArcClock clock;
	struct Psg psg;
	struct Ym2203 opn;
	uint8_t image, turned, latch[2], scroll[2], late;
	uint8_t spare[1];
	uint8_t work[0x1000], text[0x1000], lines[0x100], sprites[0x100], palette[PALETTE], soundRam[0x1000];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* maps;                     // the images', and behind them the colors of their tiles
	struct ArcTiles text, bodies[2], back[IMAGES];
	uint16_t body[16][16], rear[16][16];
} hw;
static struct Arc6809Bus bus, soundBus;
static struct ArcStream fm, tones, psg;
static uint16_t dots[WHOLE * WHOLE];
static uint32_t colors[LINES_FROM + 4 * WHOLE];

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, board.cpu.clock);
}

// --- The picture ---

static struct ArcCell backCell(unsigned column, unsigned row) {
	unsigned const image = board.image % IMAGES, tile = hw.maps[image * 0x1000 + (column & 0x1F) + (row << 5) + ((column & 0x60) << 5)];
	return (struct ArcCell) { tile, hw.rear[hw.maps[0xC000 + image * 0x100 + tile] & 15], false, false };
}

static void textDraw(void) {
	unsigned const scroll = board.scroll[0] * 256u + board.scroll[1];
	for (unsigned y = 0; y < WHOLE; y++) {
		uint16_t* const to = dots + (board.turned ? WHOLE - 1 - y : y) * WHOLE;
		for (unsigned x = 0; x < WHOLE; x++) {
			unsigned const from = (x + (y < STILL ? 0 : scroll)) & 0x3FF, column = from >> 3;
			unsigned const tile = board.text[(column & 0x1F) + (y >> 3 << 5) + ((column & 0x60) << 5)];
			unsigned const dot = hw.text.dots[tile * 64 + (y & 7) * 8 + (from & 7)];
			if (dot) {
				to[board.turned ? WHOLE - 1 - x : x] = (uint16_t) (LINES_FROM + 4 * y + dot);
			}
		}
	}
}

static void bodiesDraw(struct ArcCanvas* c) {
	for (unsigned at = sizeof(board.sprites); at > 0; at -= 4) {
		const uint8_t* const o = board.sprites + at - 4;
		int const x = o[3], y = 239 - o[0];
		arcDraw(c, &hw.bodies[o[1] >> 7], o[1] & 0x7F, hw.body[o[2] & 15], (o[2] & 0x10 ? 0 : 1) ^ board.turned, board.turned,
			board.turned ? 240 - x : x, board.turned ? 238 - y : y);
	}
}

static uint32_t colorAt(unsigned n) {        // two bytes to a color: red and green, then blue
	unsigned const at = 2 * n;
	unsigned const first = at < PALETTE ? board.palette[at] : 0, second = at < PALETTE ? board.palette[at + 1] : 0;
	return (first >> 4) * 0x11u << 16 | (first & 15) * 0x11u << 8 | (second >> 4) * 0x11u;
}

static void draw(void) {
	struct ArcCanvas c = { .dots = dots, .width = WHOLE, .height = WHOLE };
	for (unsigned i = 0; i < LINES_FROM; i++) {
		colors[i] = colorAt(i);
	}
	for (unsigned i = 0; i < 4 * WHOLE; i++) {
		colors[LINES_FROM + i] = colorAt(0x200 + 4 * board.lines[i >> 2] + (i & 3));
	}
	arcCanvasStart(&c, 0);
	arcMap(&c, &hw.back[board.image % IMAGES], 128, 32, (board.scroll[0] * 256u + board.scroll[1]) >> 1, 0, board.turned, board.turned, backCell);
	textDraw();
	bodiesDraw(&c);
	arcCanvasShow(&c, LEFT, TOP, colors);
}

// --- Sound ---

static uint8_t latches(unsigned port) {      // at the YM2203's ports
	return board.latch[port];
}
static const struct PsgWiring psgWiring = { .steps = SAMPLE / PSG_CLOCKS };

static void chipsTo(uint64_t ticks) {
	psgTo(&board.psg, &psgWiring, (int64_t) (ticks / (CHIP_TICKS * PSG_CLOCKS)), &psg);
	ym2203To(&board.opn, (int64_t) (ticks / CHIP_TICKS), &fm, &tones);
}

static uint8_t soundRead(uint16_t at) {
	uint64_t const ticks = (uint64_t) board.sound.clock * SOUND_TICKS;
	int64_t const now = (int64_t) (ticks / CHIP_TICKS);
	switch (at) {
	case 0x4002: chipsTo(ticks); return psgRead(&board.psg, &psgWiring);
	case 0x6000: chipsTo(ticks); return ym2203Read(&board.opn, 0, now);
	case 0x6001: chipsTo(ticks); return (board.opn.address & 0xFE) == 0x0E ? latches(board.opn.address & 1) : ym2203Read(&board.opn, 1, now);
	default: return 0;
	}
}

static void soundWrite(uint16_t at, uint8_t data) {
	uint64_t const ticks = (uint64_t) board.sound.clock * SOUND_TICKS;
	switch (at) {
	case 0x4000: psgAddress(&board.psg, data); break;
	case 0x4001: chipsTo(ticks), psgWrite(&board.psg, &psgWiring, data); break;
	case 0x6000: case 0x6001: chipsTo(ticks), ym2203Write(&board.opn, at & 1, data, (int64_t) (ticks / CHIP_TICKS)); break;
	default: break;
	}
}

static void soundTo(uint64_t ticks) {
	arc6809Run(&board.sound, &soundBus, (int64_t) (ticks / SOUND_TICKS));
}

// --- The first 6809's bus ---

static uint8_t readOther(uint16_t at) {
	if (at >= 0x2000 && at < 0x3000) {
		return at < 0x2800 ? board.lines[at & 0xFF] : board.sprites[at & 0xFF];
	}
	switch (at) {
	case 0x3000: return (uint8_t) *hw.port[board.turned ? P2 : P1];
	case 0x3001: return (uint8_t) *hw.port[DSW1];
	case 0x3002: return (uint8_t) *hw.port[DSW2];
	case 0x3007: board.cpu.irq = 0; return 0;
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0x2000 && at < 0x3000) {
		(at < 0x2800 ? board.lines : board.sprites)[at & 0xFF] = data;
		return;
	}
	switch (at) {
	case 0x3000: board.image = data >> 4, board.turned = data & 1; break;
	case 0x3001: case 0x3002: soundTo(nowTicks()), board.latch[at - 0x3001] = data; break;
	case 0x3004: case 0x3005: board.scroll[at & 1] = data; break;
	default: break;
	}
}

// --- Loading ---

static void clockSet(void) {
	board.clock.hertz = (uint64_t) (HERTZ / MAIN_TICKS) * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.clock.rest %= HERTZ;
}

static void stateLoaded(void) {
	clockSet();
	arc6809Loaded(&board.cpu), arc6809Loaded(&board.sound);
	psgLoaded(&board.psg);
	ym2203Loaded(&board.opn);
	arcStreamLoaded(&fm), arcStreamLoaded(&tones), arcStreamLoaded(&psg);
	board.image &= 15, board.turned &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.text), arcTilesFree(&hw.bodies[0]), arcTilesFree(&hw.bodies[1]);
	for (unsigned i = 0; i < IMAGES; i++) {
		arcTilesFree(&hw.back[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	const struct ArcMemory *const text = arcMemory("chars"), *const bodies = arcMemory("sprites"), *const back = arcMemory("bgtiles1");
	struct ArcLayout t = { .width = 8, .height = 8, .planes = 2, .count = 0x100, .step = 64, .plane = { 4, 0 } };
	struct ArcLayout b = { .width = 8, .height = 16, .planes = 4, .count = 0x80, .step = 128, .plane = { 4, 0, 0x2000 * 8 + 4, 0x2000 * 8 } };
	struct ArcLayout r = { .width = 8, .height = 8, .planes = 4, .count = 0x100, .step = 64, .plane = { 4, 0, 0xC000 * 8 + 4, 0xC000 * 8 } };
	for (unsigned i = 0; i < 16; i++) {
		t.y[i] = b.y[i] = r.y[i] = i * 8;
		t.x[i] = b.x[i] = r.x[i] = (i & 3) + (i >> 2 & 1) * 0x800 * 8;
	}
	bool good = text && text->size >= 0x1000 && bodies && bodies->size >= 0x4000 && back && back->size >= 0x18000 && arcTilesLoad(&hw.text, text, &t);
	for (unsigned i = 0; i < 2 && good; i++) {
		good = arcTilesLoad(&hw.bodies[i], &(struct ArcMemory) { .data = bodies->data + i * 0x1000, .size = bodies->size - i * 0x1000 }, &b);
	}
	for (unsigned i = 0; i < IMAGES && good; i++) {
		good = arcTilesLoad(&hw.back[i], &(struct ArcMemory) { .data = back->data + i * 0x1000, .size = back->size - i * 0x1000 }, &r);
	}
	return good;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "DSW1", "DSW2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const maps = arcMemory("bgtiles2");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x10000 || !sound || sound->size < 0x10000 || !maps || maps->size < 0xE000 || !tilesLoad()) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	hw.maps = maps->data;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < 256; i++) {
		hw.body[i >> 4][i & 15] = i & 15 ? (uint16_t) i : ARC_CLEAR, hw.rear[i >> 4][i & 15] = (uint16_t) (BACK + i);
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc6809Map(&bus, 0x0000, 0x0FFF, board.work, board.work);
	arc6809Map(&bus, 0x1000, 0x1FFF, board.text, board.text);
	arc6809Map(&bus, 0x3800, 0x3CFF, board.palette, board.palette);
	arc6809Map(&bus, 0x4000, 0xFFFF, program->data + 0x4000, NULL);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite;
	arc6809Map(&soundBus, 0x0000, 0x0FFF, board.soundRam, board.soundRam);
	arc6809Map(&soundBus, 0x8000, 0xFFFF, sound->data + 0x8000, NULL);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.soundRate = (double) HERTZ / CHIP_TICKS / SAMPLE;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, sizeof(board.work), 0x0000 };
	arcWatched[1] = (struct ArcWork) { board.text, sizeof(board.text), 0x1000 };
	arcWatched[2] = (struct ArcWork) { board.palette, PALETTE, 0x3800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&fm), arcStreamPart(&tones), arcStreamPart(&psg);
	return true;
}

// --- Running ---

static void power(void) {
	double const rate = arcOutput.soundRate;
	memset(&board, 0, sizeof(board));
	clockSet();
	arc6809Power(&board.cpu, &bus), arc6809Power(&board.sound, &soundBus);
	board.cpu.clock = board.sound.clock = 4;    // (a 6809's cycles for the fetch of its reset vector)
	psgPower(&board.psg);
	ym2203Power(&board.opn);
	board.opn.ssg.sample = SAMPLE;
	arcStreamSet(&psg, rate, rate, 0.40 * 0.5);
	arcStreamSet(&tones, rate, rate, 0.40);
	arcStreamSet(&fm, (double) HERTZ / CHIP_TICKS / YM2203_FM, rate, 0.20);
	board.late = arcMameLike;                // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next. (The second 6809 gets an interrupt there too, but its program has no use for it, as MAME's notes say.)
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clockSet();
	board.cpu.irq |= !board.late;
	board.late = 0;
	arc6809Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	soundTo(TICKS_FRAME);
	chipsTo(TICKS_FRAME);
	unsigned const n = tones.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&psg, sums, n), arcStreamMix(&tones, sums, n), arcStreamMix(&fm, sums, n);
	arcSoundFinish(sums, n);
	board.cpu.clock -= arcClockFrame(&board.clock, TICKS_FRAME), board.sound.clock -= TICKS_FRAME / SOUND_TICKS;
	psgFrame(&board.psg, TICKS_FRAME / (CHIP_TICKS * PSG_CLOCKS));
	ym2203Frame(&board.opn, TICKS_FRAME / CHIP_TICKS);
}

static void mode(void) {
}

const struct ArcBoard cityconBoard = { "Jaleco's board with two 6809s", load, unload, power, frame, mode };
