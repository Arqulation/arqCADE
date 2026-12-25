/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/exerion.cpp (BSD-3-Clause). */

// Jaleco's EX-8313 and EX-8315 of 1983: a Z80 for the game, and another that does nothing but change the background from line to line. That is made
// of four strips of 128 by 256 dots out of ROMs, each of which begins and ends where counters say; a PROM picks which of them is seen where they
// overlap. Before them are sprites, some of them twice as large, and letters. Two AY-3-8910s make the sound, and one of them answers questions.

#include "exerion.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	HERTZ = 6656000, CPU_HERTZ = 3328000, SOUND_HERTZ = 1664000,  // a tick is a dot, a third of the crystal's
	LINE = 424, LINES = 256, BLANKED = 32, TICKS_FRAME = LINE * LINES,  // (the first lines are the blank)
	STEPS = 4,
	LEFT = 96, TOP = 16, WIDTH = 320, HEIGHT = 224,
	WORK = 0x800, TEXT = 0x800, LIST = 0x80, SUB_WORK = 0x800,
	STRIPS = 4, STRIP_LINE = 256, STRIP_LEFT = 32,                // the dot of a line that the strips' counters begin at
	LETTERS = 0, BODIES = 0x100, GROUND = 0x200, PENS = 0x300, HIDDEN = 0x10,
	QUESTION = 0x4142,                                            // the CP (HL) that compares four bytes of the RAM with some of the program's
};
enum Port { IN0, SWITCHES, COINAGE, COIN, PLAYER1, PLAYER2, PORTS };
// What the second Z80 sets for each strip: a dot and a line of it (2 bytes each), then where it begins (the lower half) and ends; and the colors
enum Latch { SPANS = 8, MIXING = 12, LATCHES };

static struct {
	struct ArcZ80 cpu, sub;
	struct ArcClock clock, subClock, stepClock;
	struct Psg psg[2];
	uint8_t work[WORK], text[TEXT], list[0x400], subWork[SUB_WORK];
	uint8_t latches[LATCHES];
	uint8_t command;                   // for the second Z80
	uint8_t control;                   // bit 0 turned round, 1 to 2 the letters' colors, 3 their upper half, 6 to 7 the sprites' colors
	uint8_t answer;                    // on the second AY-3-8910's port A
	uint8_t asked;                     // the last byte that was read of the program's page 41
	uint8_t coin;
	uint8_t spare[7];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcMemory* program;
	const uint8_t* mixer;
	struct ArcTiles letters, bodies, large;
	uint16_t* strips;                  // a dot's two bits at 2n, and whether one of them is set at 8 + n
	uint32_t colors[PENS];
	uint16_t pens[2][64][4];           // the letters' and the sprites'
	bool alone;                        // a copy without the second Z80
} hw;
static struct ArcZ80Bus bus, subBus;
static struct ArcStream noise[2];
static uint16_t dots[LINES][WIDTH];    // the letters and sprites are put into the lines TOP and on
static int drawn;                      // the lines that are, since the last blank

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static uint64_t subTicks(void) {
	return arcTicks(&board.subClock, arcZ80Now());
}

static void subTo(uint64_t ticks) {
	if (!hw.alone) {
		arcZ80Run(&board.sub, &subBus, arcCycles(&board.subClock, ticks));
	}
}

// --- Drawing ---

static void groundLine(uint16_t* to) {
	bool const turned = board.control & 1;
	const uint8_t *const l = board.latches, *const mixer = hw.mixer + (l[MIXING] << 4 & 0xF0);
	unsigned const colors = GROUND + (l[MIXING] & 0xF0u);
	for (int x = 0; x < WIDTH; x++) {
		int const passed = LEFT - STRIP_LEFT + x;
		unsigned joined = 0;
		for (unsigned i = 0; i < STRIPS; i++) {
			// A strip is seen between the carries of two counters, which go on with every 32nd dot of it
			int const start = l[2 * i], dot = turned ? start - passed : start + passed;
			int const blocks = turned ? (start >> 5) - (dot >> 5) : (dot >> 5) - (start >> 5);
			int const begins = (l[SPANS + i] & 15) + blocks, ends = (l[SPANS + i] >> 4) + blocks;
			if ((begins ^ ends) & 16) {
				joined |= hw.strips[(i * LINES + l[2 * i + 1]) * STRIP_LINE + (dot & 255)];
			}
		}
		unsigned const which = mixer[joined >> 8] & 3;
		to[x] = (uint16_t) (colors | which << 2 | (joined >> 2 * which & 3));
	}
}

static void bodiesDraw(struct ArcCanvas* c) {
	bool const turned = board.control & 1;
	for (unsigned n = 0; n < LIST; n += 4) {
		const uint8_t* const s = board.list + n;
		bool const large = s[0] & 0x10, two = s[0] & 0x08;  // (two: one above the other)
		const struct ArcTiles* const t = large ? &hw.large : &hw.bodies;
		unsigned const code = s[2], color = (s[0] >> 1 & 3u) | (code >> 5 & 4) | (code & 8) | (board.control >> 6) * 16u;
		int x = s[3] * 2 + 72, y = s[1] ^ 255;
		bool flipX = s[0] & 0x80, flipY = s[0] & 0x40;
		if (turned) {
			x = 512 - t->width - x, y = LINES - (two ? 2 : 1) * t->height - y;
			flipX = !flipX, flipY = !flipY;
		}
		if (two) {
			unsigned const upper = code & ~0x10u, lower = code | 0x10;
			arcDraw(c, t, flipY ? upper : lower, hw.pens[1][color], flipX, flipY, x - LEFT, y + t->height);
			arcDraw(c, t, flipY ? lower : upper, hw.pens[1][color], flipX, flipY, x - LEFT, y);
		} else {
			arcDraw(c, t, code, hw.pens[1][color], flipX, flipY, x - LEFT, y);
		}
		n += large ? 4 : 0;
	}
}

static void lettersDraw(struct ArcCanvas* c) {
	bool const turned = board.control & 1;
	for (int row = 0; row < LINES / 8; row++) {
		int const y = (turned ? LINES / 8 - 1 - row : row) * 8;
		for (int column = LEFT / 8; y < c->bottom && y + 8 > c->top && column < (LEFT + WIDTH) / 8; column++) {
			unsigned const code = board.text[row * 64 + column];
			arcDraw(c, &hw.letters, code + (board.control & 8u) * 32, hw.pens[0][code >> 4 | (board.control >> 1 & 3u) << 4], turned, turned,
				(turned ? 63 - column : column) * 8 - LEFT, y);
		}
	}
}

static void drawTo(int end) {
	if (arcPictureSkipped) {
		return;
	}
	end = end < TOP + HEIGHT ? end : TOP + HEIGHT;
	if (end <= drawn) {
		return;
	}
	struct ArcCanvas c = { .dots = dots[0], .width = WIDTH, .height = LINES, .left = 0, .top = drawn, .right = WIDTH, .bottom = end };
	for (int y = drawn; y < end; y++) {
		groundLine(dots[y]);
	}
	bodiesDraw(&c);
	lettersDraw(&c);
	for (int y = drawn; y < end; y++) {
		for (int x = 0; x < WIDTH; x++) {
			arcPicture[(y - TOP) * WIDTH + x] = hw.colors[dots[y][x]];
		}
	}
	drawn = end;
}

// --- The first Z80's bus ---

static uint8_t answers(unsigned port) {
	board.answer ^= port ? 0 : 0x40;
	return port ? 0xFF : board.answer;
}

// What it is asked isn't known, but what the program compares the answer with, which is what MAME has it answer.
static void asks(unsigned port, uint8_t data) {
	(void) data;
	board.answer = port ? hw.program->data[0x5F76] : board.answer;
}

static const struct PsgWiring wiring[2] = { { .steps = STEPS }, { .steps = STEPS, .in = answers, .out = asks } };

static void psgOut(unsigned n, unsigned port, uint8_t data) {
	if (port) {
		psgTo(&board.psg[n], &wiring[n], arcCycles(&board.stepClock, nowTicks()), &noise[n]);
		psgWrite(&board.psg[n], &wiring[n], data);
	} else {
		psgAddress(&board.psg[n], data);
	}
}

// The second Z80 gets as far as the first, and what the screen has shown by now is drawn.
static void changes(void) {
	uint64_t const now = nowTicks();
	subTo(now);
	if (!arcMameLike) {
		drawTo((int) (now / LINE) - BLANKED + TOP);
	}
}

static uint8_t player(void) {
	return (uint8_t) (*hw.port[IN0] & 0xC0) | (uint8_t) (*hw.port[board.control & 1 ? PLAYER2 : PLAYER1] & 0x3F);
}

static uint8_t readOther(uint16_t at) {
	if (at >> 8 == QUESTION >> 8) {
		board.asked = (uint8_t) at;
		return hw.program->data[at];
	}
	if (at >> 8 == 0x60) {             // (how those four bytes get there isn't known either: they read as the program wants them)
		bool const other = (at & 0xFC) == 8 && board.asked == (QUESTION & 0xFF);
		return other ? hw.program->data[0x33C0 + board.work[13] * 4 + (at & 3)] : board.work[at & 0xFF];
	}
	switch (at) {
	case 0xA000: return player();
	case 0xA800: return (uint8_t) *hw.port[SWITCHES];
	case 0xB000: return (uint8_t) (*hw.port[COINAGE] & 0xFE) | (nowTicks() < BLANKED * LINE);
	case 0xD802: return psgRead(&board.psg[1], &wiring[1]);
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if ((at & 0xF800) == 0x8000) {
		changes();
		board.text[at & (TEXT - 1)] = data;
	} else if (at >= 0x8800 && at < 0x8C00) {
		changes();
		board.list[at & 0x3FF] = data;
	} else if (at == 0xC000) {
		changes();
		board.control = data;
	} else if (at == 0xC800) {
		subTo(nowTicks());
		board.command = data;
	} else if ((at & 0xF7FE) == 0xD000) {
		psgOut(at >> 11 & 1, at & 1, data);
	}
}

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

// --- The second's ---

static uint8_t subRead(uint16_t at) {
	if (at == 0x6000) {
		return board.command;
	}
	if (at == 0xA000) {
		uint64_t const now = subTicks();
		bool const blank = now < BLANKED * LINE;
		unsigned const across = (unsigned) (now % LINE) + 512 - LINE;  // (a line's count begins there)
		return (uint8_t) (blank << 1 | (blank || (across & 0x1C0) != 0x1C0));
	}
	return 0;
}

static void subWrite(uint16_t at, uint8_t data) {
	if (at >= 0x8000 && at < 0x8000 + LATCHES) {
		drawTo((int) (subTicks() / LINE) - BLANKED + TOP);
		board.latches[at & 15] = data;
	}
}

// --- Loading ---

// The ROMs' address lines aren't in the tiles' order: which of them each of a tile's is, from the lowest on
void exerionOrder(const struct ArcMemory* m, bool bodies) {
	static const uint8_t letterLines[] = { 0, 5, 6, 7, 1, 2, 3, 4 }, bodyLines[] = { 0, 1, 5, 6, 7, 8, 2, 3, 4, 13, 9, 10, 11, 12 };
	const uint8_t* const lines = bodies ? bodyLines : letterLines;
	unsigned const count = bodies ? sizeof(bodyLines) : sizeof(letterLines);
	uint8_t* const was = malloc(m->size);
	if (!was) {
		return;
	}
	memcpy(was, m->data, m->size);
	for (size_t to = 0; to < m->size; to++) {
		size_t from = to >> count << count;
		for (unsigned i = 0; i < count; i++) {
			from |= (to >> i & 1) << lines[i];
		}
		m->data[to] = was[from];
	}
	free(was);
}

bool exerionTiles(struct ArcTiles* t, const struct ArcMemory* from, bool bodies) {
	struct ArcLayout const letter = { 8, 8, 2, (uint32_t) (from->size / 16), 128, { 0, 4 }, { 3, 2, 1, 0, 11, 10, 9, 8 }, { 0, 16, 32, 48, 64, 80, 96, 112 } };
	struct ArcLayout const body = { 16, 16, 2, (uint32_t) (from->size / 64), 512, { 0, 4 }, { 3, 2, 1, 0, 11, 10, 9, 8, 19, 18, 17, 16, 27, 26, 25, 24 },
		{ 0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448, 480 } };
	return arcTilesLoad(t, from, bodies ? &body : &letter);
}

static bool enlarge(void) {
	struct ArcTiles* const t = &hw.large;
	*t = (struct ArcTiles) { malloc(hw.bodies.count * 32 * 32), hw.bodies.count, 32, 32 };
	for (size_t i = 0; t->dots && i < (size_t) t->count * 32 * 32; i++) {
		t->dots[i] = hw.bodies.dots[(i >> 10) * 256 + (i >> 6 & 15) * 16 + (i >> 1 & 15)];
	}
	return t->dots;
}

static bool stripsLoad(const uint8_t* rom) {
	hw.strips = calloc(STRIPS * LINES * STRIP_LINE, sizeof(*hw.strips));
	for (unsigned i = 0; hw.strips && i < STRIPS * LINES * 128; i++) {
		unsigned const strip = i / (LINES * 128), pair = rom[i / 4] >> (i & 3), two = (pair & 1) | (pair >> 3 & 2);
		hw.strips[(i / 128) * STRIP_LINE + i % 128] = (uint16_t) (two << 2 * strip | (two ? 0x100u << strip : 0));
	}
	return hw.strips;
}

void exerionColors(const uint8_t* prom, uint32_t all[32]) {
	static const struct ArcWire wires[] = { { 3, { 1000, 470, 220 }, 0, 0 }, { 3, { 1000, 470, 220 }, 0, 0 }, { 2, { 470, 220 }, 0, 0 } };
	uint8_t levels[3][256];
	arcWires(wires, 3, levels);
	for (unsigned i = 0; i < 32; i++) {
		all[i] = (uint32_t) levels[0][prom[i] & 7] << 16 | (uint32_t) levels[1][prom[i] >> 3 & 7] << 8 | levels[2][prom[i] >> 6];
	}
}

static void colorsLoad(const uint8_t* proms) {
	uint32_t all[32];
	exerionColors(proms, all);
	for (unsigned i = 0; i < GROUND; i++) {
		uint8_t const color = 0x10 | (proms[0x20 + ((i & 0x1C0) | (i & 3) << 4 | (i >> 2 & 15))] & 15);
		hw.colors[i] = all[color];
		// (Of the letters the dots with the number 0 aren't drawn; of the sprites those whose color is the first)
		bool const clear = i < BODIES ? !(i & 3) : color == HIDDEN;
		hw.pens[i >= BODIES][i >> 2 & 63][i & 3] = clear ? (uint16_t) ARC_CLEAR : (uint16_t) i;
	}
	for (unsigned i = GROUND; i < PENS; i++) {
		hw.colors[i] = all[proms[0x20 + i] & 15];
	}
}

static void clocksSet(void) {
	board.clock.hertz = board.subClock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = board.subClock.base = HERTZ;
	board.stepClock.hertz = SOUND_HERTZ, board.stepClock.base = (uint64_t) HERTZ * PSG_CLOCKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= HERTZ, board.subClock.rest %= HERTZ, board.stepClock.rest %= board.stepClock.base;
	arcZ80Loaded(&board.cpu), arcZ80Loaded(&board.sub);
	for (unsigned i = 0; i < 2; i++) {
		psgLoaded(&board.psg[i]), arcStreamLoaded(&noise[i]);
	}
	board.coin &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.bodies), arcTilesFree(&hw.large);
	free(hw.strips);
	memset(&hw, 0, sizeof(hw));
}

static void busesSet(uint8_t* sub) {
	memset(&bus, 0, sizeof(bus)), memset(&subBus, 0, sizeof(subBus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothing, bus.out = nowhere;
	arcZ80Map(&bus, 0x0000, 0x40FF, hw.program->data, NULL);
	arcZ80Map(&bus, 0x4200, 0x5FFF, hw.program->data + 0x4200, NULL);
	arcZ80Map(&bus, 0x6000, 0x60FF, NULL, board.work);
	arcZ80Map(&bus, 0x6100, 0x67FF, board.work + 0x100, board.work + 0x100);
	arcZ80Map(&bus, 0x8000, 0x87FF, board.text, NULL);
	arcZ80Map(&bus, 0x8800, 0x8BFF, board.list, NULL);
	subBus.readOther = subRead, subBus.writeOther = subWrite, subBus.in = nothing, subBus.out = nowhere;
	if (sub) {
		arcZ80Map(&subBus, 0x0000, 0x1FFF, sub, NULL);
		arcZ80Map(&subBus, 0x4000, 0x47FF, board.subWork, board.subWork);
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "DSW0", "DSW1", "COIN", "P1", "P2" };
	const struct ArcMemory *const sub = arcMemory("subcpu"), *const letters = arcMemory("fgchars"), *const bodies = arcMemory("sprites");
	const struct ArcMemory *const ground = arcMemory("bgdata"), *const proms = arcMemory("proms"), *const mixer = arcMemory("bg_char_mixer_prom");
	memset(&hw, 0, sizeof(hw));
	hw.program = arcMemory("maincpu");
	hw.alone = !strcmp(arcGame.set->machine, "irion");
	bool good = hw.program && hw.program->size >= 0x6000 && (hw.alone || (sub && sub->size >= 0x2000)) && letters && letters->size >= 0x2000;
	good = good && bodies && bodies->size >= 0x4000 && ground && ground->size >= 0x8000 && proms && proms->size >= 0x320 && mixer && mixer->size >= 0x100;
	if (!good) {
		snprintf(problem, size, "%s's ROMs aren't what its board needs", arcGame.set->name);
		return false;
	}
	bool const copy = !strcmp(arcGame.set->init, "exerionb"), half = !strcmp(arcGame.set->init, "irion");
	for (unsigned i = 0; (copy || half) && i < 0x6000; i++) {      // (the copies' data lines 1 and 2 are swapped)
		uint8_t* const p = hw.program->data + i;
		*p = (uint8_t) ((*p & 0xF9) | (*p & 2) << 1 | (*p & 4) >> 1);
	}
	exerionOrder(letters, false), exerionOrder(bodies, true);
	for (unsigned i = 0; half && i < 0x4000; i++) {                // (and irion's sprites' halves)
		uint8_t* const p = bodies->data + i;
		if (!(i & 0x200)) {
			uint8_t const was = p[0];
			p[0] = p[0x200], p[0x200] = was;
		}
	}
	if (!exerionTiles(&hw.letters, letters, false) || !exerionTiles(&hw.bodies, bodies, true) || !enlarge() || !stripsLoad(ground->data)) {
		unload();
		snprintf(problem, size, "Not enough memory");
		return false;
	}
	hw.mixer = mixer->data;
	colorsLoad(proms->data);
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	busesSet(hw.alone ? NULL : sub->data);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.soundRate = (double) SOUND_HERTZ / PSG_CLOCKS / STEPS;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, 0x6000 };
	arcWatched[1] = (struct ArcWork) { board.text, TEXT, 0x8000 };
	arcWatched[2] = (struct ArcWork) { board.list, LIST, 0x8800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noise[0]), arcStreamPart(&noise[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu), arcZ80Power(&board.sub);
	board.cpu.event = board.sub.event = INT64_MAX;
	for (unsigned i = 0; i < 2; i++) {
		psgPower(&board.psg[i]);
		arcStreamSet(&noise[i], arcOutput.soundRate, arcOutput.soundRate, 0.3 * 0.5);
	}
}

// From one blank's start to the next. (Neither Z80 has an interrupt: both of them look at the blank.)
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	uint8_t const coin = *hw.port[COIN] & 1;
	clocksSet();
	drawn = TOP;
	board.cpu.nmi |= board.coin && !coin;  // (MAME has the edge when the coin has passed)
	board.coin = coin;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	subTo(TICKS_FRAME);
	drawTo(TOP + HEIGHT);

	int64_t const end = arcCycles(&board.stepClock, TICKS_FRAME);
	for (unsigned i = 0; i < 2; i++) {
		psgTo(&board.psg[i], &wiring[i], end, &noise[i]);
	}
	unsigned const n = noise[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&noise[0], sums, n), arcStreamMix(&noise[1], sums, n);
	arcSoundFinish(sums, n);
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	psgFrame(&board.psg[0], steps), psgFrame(&board.psg[1], steps);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	int64_t const passed = arcClockFrame(&board.subClock, TICKS_FRAME);
	if (!hw.alone) {
		arcZ80Frame(&board.sub, passed);
	}
}

static void mode(void) {
}

const struct ArcBoard exerionBoard = { "Jaleco's exerion", load, unload, power, frame, mode };
