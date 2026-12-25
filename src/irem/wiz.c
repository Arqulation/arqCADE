/* Copyright (c) Zsolt Vasvari
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seibu/wiz.cpp (BSD-3-Clause). */

// Seibu's boards of 1983 to 1985 (stinger, scion, kungfut, wiz): two Z80s, two maps of 32 by 32 letters, each column of which scrolls by itself, two
// lists of eight sprites, colors from PROMs, and three AY-3-8910s, or two and a few parts for shots and explosions.

#include "wiz.h"
#include "../discrete/discrete.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 3072000, SOUND_HERTZ = 1536000, STEPS = 4,
	LINE = 200, LINES = 256, TICKS_FRAME = LINE * LINES, BEATS = 4, BEAT = TICKS_FRAME / BEATS,
	WIDTH = 256, HEIGHT = 224, TOP = 16, EDGE = 16,
	PROGRAM = 0xC000, OWN = 0x2000, WORK = 0x800, SOUND_WORK = 0x400, COLORS = 256, CHIPS = 3, LAYERS = 2, LIST = 0x20,
};
enum Kind { WIZ, KUNGFUT, KUNGFUTA, STINGER, SCION };
enum Port { IN0, IN1, DSW0, DSW1, PORTS };
enum Bank { FAR, OWN_PICTURES, UPPER, BANKS };       // of tiles: the first ROMs, the second ones, and what wiz has in those beyond 6000

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, stepClock;
	struct Psg psg[CHIPS];
	uint8_t work[WORK], soundWork[SOUND_WORK];
	uint8_t layer[LAYERS][0x900];                    // each 400 of codes, 400 of colors, 40 of the columns' places and colors, 20 of sprites
	uint8_t tileBank[2], colorBank[2], bodyBank;
	uint8_t ground, turnedX, turnedY, asks, soundAsks, latch, late;
	uint8_t shots, bangs;                            // which of its two halves a shot and an explosion were last made with
	uint8_t spare[2];
} board;
static struct {
	enum Kind kind;
	const uint32_t* port[PORTS];
	struct ArcTiles tiles[BANKS], bodies[BANKS];
	uint32_t colors[COLORS];
	uint16_t pens[COLORS];
	uint8_t opcodes[PROGRAM];
	struct ArcStream* circuit;
	unsigned chips;
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct ArcStream noises[CHIPS];
static const struct PsgWiring wiring = { .steps = STEPS };

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- The picture ---

static void layerDraw(struct ArcCanvas* c, unsigned which, const struct ArcTiles* tiles, unsigned bank) {
	const uint8_t *const codes = board.layer[which], *const looks = codes + 0x400, *const columns = codes + 0x800;
	bool const rich = hw.kind < STINGER;             // (more colors on the screen)
	unsigned const palette = board.colorBank[1] << 4 | board.colorBank[0] << 3;
	for (int at = 0x3FF; at >= 0; at--) {
		int const column = at & 31, row = at >> 5;
		unsigned color = columns[2 * column + 1] & 7;
		if (rich) {
			color = which ? looks[at] & 7u : (color & 4) | (codes[at] & 3);
		}
		int const y = (8 * row - columns[2 * column]) & 0xFF;
		arcDraw(c, tiles, codes[at] | bank << 8, hw.pens + (palette | color) * 8, board.turnedX, board.turnedY,
			8 * (board.turnedX ? 31 - column : column), (board.turnedY ? (248 - y) & 0xFF : y) - TOP);
	}
}

static void bodiesDraw(struct ArcCanvas* c, unsigned which, const struct ArcTiles* tiles) {
	unsigned const palette = board.colorBank[1] << 4 | board.colorBank[0] << 3;
	for (int at = LIST - 4; at >= 0; at -= 4) {
		const uint8_t* const s = board.layer[which] + 0x840 + at;
		int x = s[3], y = s[0];
		if (x && y) {
			y += which == 0 && at <= 8 ? board.turnedY ? 1 : -1 : 0;  // (the first three of this list are a line further, as on Galaxian's boards)
			x = board.turnedX ? 240 - x : x, y = board.turnedY ? y : 240 - y;
			arcDraw(c, tiles, s[1], hw.pens + (palette | (s[2] & 7)) * 8, board.turnedX, board.turnedY, x, y - TOP);
		}
	}
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, board.ground);
	if (hw.kind == WIZ) {                            // (both banks count for the first map: 6000, 0000, 0800, 6800)
		static const uint8_t from[4] = { UPPER, OWN_PICTURES, OWN_PICTURES, UPPER }, half[4] = { 0, 0, 1, 1 };
		unsigned const bank = board.tileBank[0] << 1 | board.tileBank[1];
		layerDraw(&canvas, 0, &hw.tiles[from[bank]], half[bank]);
	} else {
		layerDraw(&canvas, 0, &hw.tiles[OWN_PICTURES], board.tileBank[0]);
	}
	layerDraw(&canvas, 1, &hw.tiles[FAR], board.tileBank[1]);
	if (hw.kind == WIZ) {
		canvas.left = board.turnedX ? 0 : EDGE, canvas.right = board.turnedX ? WIDTH - EDGE : WIDTH;
	}
	bodiesDraw(&canvas, 1, &hw.bodies[FAR]);
	bodiesDraw(&canvas, 0, &hw.bodies[hw.kind == WIZ && board.bodyBank ? UPPER : OWN_PICTURES]);
	int const left = hw.kind == SCION ? EDGE : 0, width = arcOutput.width;
	for (int y = 0; y < HEIGHT; y++) {
		for (int x = 0; x < width; x++) {
			arcPicture[y * width + x] = hw.colors[dots[y * WIDTH + left + x]];
		}
	}
}

// --- The first Z80's bus ---

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// What wiz' and kungfuta's protection makes of the byte that their programs write there isn't known, but what the programs compare it with
static uint8_t guarded(uint8_t byte) {
	static const uint8_t wiz[][2] = { { 0x35, 0x25 }, { 0x8F, 0x1F }, { 0xA0, 0x00 } };
	static const uint8_t taikun[][2] = { { 0x3A, 0x0A }, { 0x5A, 0xDA }, { 0x7A, 0xFA }, { 0xAA, 0x0A }, { 0xBA, 0x0A } };
	const uint8_t(*const list)[2] = hw.kind == WIZ ? wiz : taikun;
	unsigned const count = hw.kind == WIZ ? sizeof(wiz) / 2 : hw.kind == KUNGFUTA ? sizeof(taikun) / 2 : 0;
	for (unsigned i = 0; i < count; i++) {
		if (list[i][0] == byte) {
			return list[i][1];
		}
	}
	return byte;
}

// The maps and sprites: D000 to D85F are the second's, E000 to E85F the first's
static uint8_t* layerAt(uint16_t at) {
	bool const there = at >= 0xD000 && at < 0xF000 && (at & 0xFFF) < 0x860;
	return there ? &board.layer[at < 0xE000][at & 0xFFF] : NULL;
}

static uint8_t readOther(uint16_t at) {
	const uint8_t* const layer = layerAt(at);
	if (layer) {
		return at == 0xD400 ? guarded(*layer) : *layer;
	}
	switch (at) {
	case 0xF000: return (uint8_t) *hw.port[DSW0];
	case 0xF008: return (uint8_t) *hw.port[DSW1];
	case 0xF010: return (uint8_t) *hw.port[IN0];
	case 0xF018: return (uint8_t) *hw.port[IN1];
	default: return 0;
	}
}

// A shot or an explosion: its two halves take turns, so that each has the time to fall silent
static void bang(uint8_t* half, int first, int second) {
	uint64_t const now = nowTicks();
	arcDiscreteWrite(now, first, *half);
	*half ^= 1;
	arcDiscreteWrite(now, second, *half);
}

static void writeOther(uint16_t at, uint8_t data) {
	uint8_t* const layer = layerAt(at);
	if (layer) {
		*layer = data;
		return;
	}
	switch (at) {
	case 0xF000: board.bodyBank = data & 1; break;
	case 0xF001: board.asks = data & 1; break;
	case 0xF002: case 0xF003: board.colorBank[at & 1] = data & 1; break;
	case 0xF004: case 0xF005: board.tileBank[at & 1] = data & 1; break;
	case 0xF006: board.turnedX = data & 1; break;
	case 0xF007: board.turnedY = data & 1; break;
	case 0xF800:
		soundTo(nowTicks());
		board.latch = data;
		break;
	case 0xF808: case 0xF80A:
		if (hw.circuit) {
			at == 0xF80A ? bang(&board.shots, NODE_01, NODE_02) : bang(&board.bangs, NODE_03, NODE_04);
		}
		break;
	case 0xF818: board.ground = data; break;
	default: break;
	}
}

// --- The sound's bus ---

static uint8_t soundRead(uint16_t at) {
	return (at & 0x7FFF) == (hw.circuit ? 0x3000 : 0x7000) ? board.latch : 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	at &= 0x7FFF;
	unsigned const chip = at >= 0x5000 ? (at - 0x5000u) >> 12 : 2;
	if (at == (hw.circuit ? 0x3000 : 0x7000)) {
		board.soundAsks = data & 1;
	} else if (at >= 0x4000 && at < 0x7000 && (at & 0xFFF) < 2 && chip < hw.chips) {
		if (at & 1) {
			psgTo(&board.psg[chip], &wiring, arcCycles(&board.stepClock, arcTicks(&board.soundClock, arcZ80Now())), &noises[chip]);
			psgWrite(&board.psg[chip], &wiring, data);
		} else {
			psgAddress(&board.psg[chip], data);
		}
	}
}

// --- The circuit of stinger and scion ---

static const discrete_lfsr_desc noiseShifts = {
	DISC_CLK_IS_FREQ, 16, 0, 6, 14, DISC_LFSR_XNOR, DISC_LFSR_OR, DISC_LFSR_REPLACE, 0x000001, 0, 16
};

DISCRETE_SOUND_START(shotAndBang)
	DISCRETE_INPUT_LOGIC    (NODE_01)
	DISCRETE_INPUT_LOGIC    (NODE_02)
	DISCRETE_INPUT_LOGIC    (NODE_03)
	DISCRETE_INPUT_LOGIC    (NODE_04)
	DISCRETE_RCDISC         (NODE_11, NODE_01, 1.0, 0.2, 1.0)
	DISCRETE_RCDISC         (NODE_12, NODE_02, 1.0, 0.2, 1.0)
	DISCRETE_SWITCH         (NODE_13, 1, NODE_01, NODE_12, NODE_11)
	DISCRETE_MULTIPLY       (NODE_14, NODE_13, 2000)
	DISCRETE_MULTIPLY       (NODE_15, NODE_13,  800)
	DISCRETE_SQUAREWAVE     (NODE_90, 1, NODE_14, NODE_15, 50, 0, 0)
	DISCRETE_RCDISC         (NODE_21, NODE_03, 1.0, 0.25, 1.0)
	DISCRETE_RCDISC         (NODE_22, NODE_04, 1.0, 0.25, 1.0)
	DISCRETE_SWITCH         (NODE_23, 1, NODE_03, NODE_22, NODE_21)
	DISCRETE_MULTIPLY       (NODE_24, NODE_23, 1500)
	DISCRETE_LFSR_NOISE     (NODE_91, 1, 1, 1800, NODE_24, 0, 0, &noiseShifts)
	DISCRETE_ADDER2         (NODE_99, 1, NODE_90, NODE_91)
	DISCRETE_OUTPUT         (NODE_99, 5)
DISCRETE_SOUND_END

// --- The board's side ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.soundClock.hertz = HERTZ, board.soundClock.base = HERTZ;
	board.stepClock.hertz = SOUND_HERTZ, board.stepClock.base = (uint64_t) HERTZ * PSG_CLOCKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base, board.soundClock.rest %= board.soundClock.base, board.stepClock.rest %= board.stepClock.base;
	arcZ80Loaded(&board.cpu), arcZ80Loaded(&board.sound);
	for (unsigned i = 0; i < hw.chips; i++) {
		psgLoaded(&board.psg[i]);
		arcStreamLoaded(&noises[i]);
	}
	board.tileBank[0] &= 1, board.tileBank[1] &= 1, board.colorBank[0] &= 1, board.colorBank[1] &= 1;
	board.turnedX &= 1, board.turnedY &= 1, board.late &= 1, board.shots &= 1, board.bangs &= 1;
}

static void unload(void) {
	for (unsigned i = 0; i < BANKS; i++) {
		arcTilesFree(&hw.tiles[i]), arcTilesFree(&hw.bodies[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(enum Bank bank) {
	const struct ArcMemory* const m = arcMemory(bank == FAR ? "gfx1" : "gfx2");
	uint32_t const from = bank == UPPER ? 0x6000 : 0, plane = 0x2000;
	if (!m || m->size < from + 3 * plane) {
		return false;
	}
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 3, .count = 512, .step = 64, .plane = { (from + 2 * plane) * 8, (from + plane) * 8, from * 8 } };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i / 8 * 64 + i % 8, l.y[i] = i / 8 * 128 + i % 8 * 8;
	}
	struct ArcLayout b = l;
	b.width = b.height = 16, b.count = 256, b.step = 256;
	return arcTilesLoad(&hw.tiles[bank], m, &l) && arcTilesLoad(&hw.bodies[bank], m, &b);
}

// stinger's opcodes: where bits 6 and 13 of the address are clear, three of their data lines change places and some are turned, as bits 3 and 5 say
static uint8_t opcode(uint8_t byte, unsigned at) {
	static const uint8_t ways[4][4] = { { 7, 3, 5, 0xA0 }, { 3, 7, 5, 0x88 }, { 5, 3, 7, 0x80 }, { 5, 7, 3, 0x28 } };
	const uint8_t* const w = ways[(at >> 3 & 1) | (at >> 4 & 2)];
	if (at & 0x2040) {
		return byte;
	}
	return (uint8_t) (((byte & 0x57) | (byte >> w[0] & 1) << 7 | (byte >> w[1] & 1) << 5 | (byte >> w[2] & 1) << 3) ^ w[3]);
}

static bool load(char* problem, size_t size) {
	static const char* const names[] = { "wiz", "kungfut", "kungfuta", "stinger", "scion" };
	static const char* const portNames[PORTS] = { "IN0", "IN1", "DSW0", "DSW1" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const own = arcMemory("audiocpu"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	unsigned kind = 0;
	while (kind < sizeof(names) / sizeof(names[0]) && strcmp(arcGame.set->machine, names[kind])) {
		kind++;
	}
	if (kind == sizeof(names) / sizeof(names[0])) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.kind = kind;
	if (!program || program->size < PROGRAM || !own || own->size < OWN || !proms || proms->size < 3 * COLORS || !tilesLoad(FAR) || !tilesLoad(OWN_PICTURES)
		|| (hw.kind == WIZ && !tilesLoad(UPPER))) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	hw.chips = hw.kind < STINGER ? 3 : 2;
	for (unsigned i = 0; i < COLORS; i++) {          // each of a PROM's four bits through a resistor of its own
		static const double ohms[4] = { 1000, 470, 220, 100 };
		for (unsigned k = 0; k < 3; k++) {
			double sum = 0, all = 0;
			for (unsigned b = 0; b < 4; b++) {
				all += 1 / ohms[b], sum += proms->data[k * COLORS + i] >> b & 1 ? 1 / ohms[b] : 0;
			}
			hw.colors[i] = hw.colors[i] << 8 | (unsigned) (255 * sum / all + 0.5);
		}
		hw.pens[i] = i % 8 ? (uint16_t) i : ARC_CLEAR;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(portNames[i]);
	}
	memset(&bus, 0, sizeof(bus)), memset(&soundBus, 0, sizeof(soundBus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arcZ80Map(&bus, 0x0000, PROGRAM - 1, program->data, NULL);
	arcZ80Map(&bus, 0xC000, 0xC7FF, board.work, board.work);
	if (hw.kind == STINGER) {
		for (unsigned at = 0; at < PROGRAM; at++) {
			hw.opcodes[at] = opcode(program->data[at], at);
		}
		for (unsigned page = 0; page < PROGRAM >> 8; page++) {
			bus.fetch[page] = hw.opcodes + (page << 8);
		}
	}
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite;
	for (unsigned half = 0; half < 0x10000; half += 0x8000) {
		arcZ80Map(&soundBus, (uint16_t) half, (uint16_t) (half + OWN - 1), own->data, NULL);
		arcZ80Map(&soundBus, (uint16_t) (half + 0x2000), (uint16_t) (half + 0x23FF), board.soundWork, board.soundWork);
	}

	arcOutput.width = hw.kind == SCION ? WIDTH - EDGE : WIDTH, arcOutput.height = HEIGHT;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = (double) HERTZ / TICKS_FRAME;
	arcOutput.soundRate = (double) SOUND_HERTZ / PSG_CLOCKS / STEPS;
	if (hw.kind >= STINGER) {
		if (!arcDiscreteLoad(shotAndBang, HERTZ, NULL, problem, size)) {
			unload();
			return false;
		}
		hw.circuit = arcDiscreteOutput(0, arcOutput.soundRate, 0.5);
	}
	arcWork = (struct ArcWork) { board.work, sizeof(board.work), 0xC000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.layer[1], 0x400, 0xD000 };
	arcWatched[2] = (struct ArcWork) { board.layer[0], 0x400, 0xE000 };
	arcWatched[3] = (struct ArcWork) { board.layer[1] + 0x840, LIST, 0xD840 };
	arcWatched[4] = (struct ArcWork) { board.layer[0] + 0x840, LIST, 0xE840 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned i = 0; i < hw.chips; i++) {
		arcStreamPart(&noises[i]);
	}
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.late = arcMameLike;                        // (MAME's screens start at a blank that nobody is told of)
	board.shots = board.bangs = 1;
	clocksSet();
	arcZ80Power(&board.cpu), arcZ80Power(&board.sound);
	board.cpu.vector = board.sound.vector = 0xFF;
	for (unsigned i = 0; i < hw.chips; i++) {
		psgPower(&board.psg[i]);
		arcStreamSet(&noises[i], arcOutput.soundRate, arcOutput.soundRate, 0.10 * 0.5);
	}
	if (hw.circuit) {
		arcDiscretePower();
	}
}

// From one blank's start to the next. The sound's Z80 has its NMI four times in that time (nobody has measured how often).
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	board.cpu.nmi |= board.asks && !board.late;
	board.late = 0;
	for (unsigned beat = 1; beat <= BEATS; beat++) {
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, beat * BEAT));
		soundTo(beat * BEAT);
		board.sound.nmi |= board.soundAsks;
	}
	draw();
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	unsigned n = ARC_SOUND_MAX;
	for (unsigned i = 0; i < hw.chips; i++) {
		psgTo(&board.psg[i], &wiring, arcCycles(&board.stepClock, TICKS_FRAME), &noises[i]);
		n = noises[i].count - 1 < n ? noises[i].count - 1 : n;
	}
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	for (unsigned i = 0; i < hw.chips; i++) {
		arcStreamMix(&noises[i], sums, n);
		psgFrame(&board.psg[i], steps);
	}
	if (hw.circuit) {
		arcDiscreteFrame(TICKS_FRAME);
		arcStreamMix(hw.circuit, sums, n);
	}
	arcSoundFinish(sums, n);
}

static void mode(void) {
}

const struct ArcBoard wizBoard = { "Seibu's boards of wiz, kungfut, stinger and scion", load, unload, power, frame, mode };
