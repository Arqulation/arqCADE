/* Copyright (c) Nicola Salmoria, Takahiro Nogi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sanritsu/bankp.cpp and mrjong.cpp (BSD-3-Clause). */

// Sanritsu's boards of 1983 and 1984: a Z80, two or three SN76489As, and tiles. mrjong has a map and 16 sprites, whose list is the map's
// last corner; bankp two maps, either of which can be in front, and one of which scrolls.

#include "sanritsu.h"
#include "../sn.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH_MAX = 240, HEIGHT = 224, TOP = 16, LINES = 256, BLANK = 240,
	WORK = 0x1000, VIDEO = 0x1000, BODIES = 0x40, CHIPS = 3, STEPS = 3, BLACK = 32,
};
enum Port { IN0, IN1, IN2, SWITCHES, PORTS };
enum Control { BEHIND = 0x02, SHOWN = 0x04, UPPER = 0x08, ASKS = 0x10, TURNED = 0x20 };  // bankp's: the scrolling map is behind; the upper 16 colors
struct Machine {
	const char* name;
	uint32_t base, hertz;               // the board's ticks and the Z80's cycles in a second
	uint16_t line, left, width;         // ticks in a line; the first dot that is shown, and how many are
	uint8_t chips;
	const char* tags[PORTS];
};
static const struct Machine machines[] = {
	{ "bankp", 5156160, 2578080, 330, 24, 224, 3, { "IN0", "IN1", "IN2", "DSW1" } },
	{ "mrjong", 7680000, 2578000, 500, 0, 240, 2, { "P2", "P1", "DSW", NULL } },  // (60 Hz and 256 lines are guesses of MAME's)
};

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, stepClock;
	struct Sn chip[CHIPS];
	uint8_t work[WORK], video[VIDEO];
	uint8_t scroll, control;
	uint8_t late;
	uint8_t spare[5];
} board;
static struct {
	const struct Machine* machine;
	bool pair;                          // bankp's two maps
	const uint32_t* port[PORTS];
	uint32_t frame;
	struct ArcTiles front, back, bodies;
	uint32_t colors[BLACK + 1];
	uint16_t frontPens[2][64][4];       // solid, and with the dots that let see what is behind; mrjong's too
	uint16_t backPens[2][32][8];
} hw;
static struct ArcZ80Bus bus;
static uint16_t dots[HEIGHT * WIDTH_MAX];
static struct ArcStream noises[CHIPS];
static int drawn;                       // the lines that are, since the last blank

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- Drawing ---

static bool clear;

static struct ArcCell frontCell(unsigned column, unsigned row) {
	unsigned const at = row * 32 + column, look = board.video[0x400 + at];
	return (struct ArcCell) { board.video[at] | (look & 3) << 8, hw.frontPens[clear][look >> 3 | (board.control & UPPER ? 32 : 0)], look & 4, false };
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	unsigned const at = 0x800 + row * 32 + column, look = board.video[0x400 + at];
	return (struct ArcCell) { board.video[at] | (look & 7) << 8, hw.backPens[clear][look >> 4 | (board.control & UPPER ? 16 : 0)], look & 8, false };
}

static struct ArcCell onlyCell(unsigned column, unsigned row) {
	unsigned const at = (31 - row) * 32 + 31 - column, look = board.video[0x400 + at];
	return (struct ArcCell) { board.video[at] | (look & 0x20) << 3, hw.frontPens[0][look & 31], look & 0x40, look & 0x80 };
}

static void bodiesDraw(struct ArcCanvas* c, bool turned) {
	for (int at = BODIES - 4; at >= 0; at -= 4) {
		const uint8_t* const s = board.video + at;
		int const x = 224 - s[2], y = s[0] - TOP;
		arcDraw(c, &hw.bodies, s[1] >> 2 | (s[3] & 0x20u) << 1, hw.frontPens[1][s[3] & 31], !(s[1] & 1) == turned, !(s[1] & 2) == turned,
			turned ? hw.machine->width - 16 - x : x, turned ? HEIGHT - 16 - y : y);
	}
}

static void drawTo(int end) {
	end = end < HEIGHT ? end : HEIGHT;
	if (end <= drawn) {
		return;
	}
	bool const turned = board.control & TURNED;
	struct ArcCanvas c = { .dots = dots, .width = hw.machine->width, .height = HEIGHT, .left = 0, .top = turned ? HEIGHT - end : drawn, .right = hw.machine->width,
		.bottom = turned ? HEIGHT - drawn : end };
	drawn = end;
	unsigned const left = hw.machine->left;
	if (!hw.pair) {
		arcMap(&c, &hw.front, 32, 32, left, TOP, turned, turned, onlyCell);
		bodiesDraw(&c, turned);
	} else if (!(board.control & SHOWN)) {
		for (int i = c.top * c.width; i < c.bottom * c.width; i++) {
			dots[i] = BLACK;
		}
	} else {
		for (unsigned i = 0; i < 2; i++) {
			bool const scrolling = !(board.control & BEHIND) == (i == 1);
			clear = i;
			arcMap(&c, scrolling ? &hw.front : &hw.back, 32, 32, scrolling ? left + board.scroll : left, TOP, turned, turned, scrolling ? frontCell : backCell);
		}
	}
}

// --- The Z80's bus ---

static uint8_t nothing(uint16_t address) {
	(void) address;
	return 0;
}

static void nowhere(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

static uint8_t portIn(uint16_t port) {
	port &= 0xFF;
	unsigned const n = hw.pair && port == 4 ? SWITCHES : port;
	return n < PORTS && (n != 3 || port == 4) && hw.port[n] ? (uint8_t) *hw.port[n] : 0;
}

static void changes(void) {
	if (!arcMameLike) {
		drawTo((int) (nowTicks() / hw.machine->line) - (LINES - BLANK) - TOP);
	}
}

static void portOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	unsigned const n = hw.pair ? port : port - 1u;
	if (n < hw.machine->chips) {
		snTo(&board.chip[n], STEPS, arcCycles(&board.stepClock, nowTicks()), &noises[n]);
		snWrite(&board.chip[n], data);
	} else if (hw.pair && port == 5) {
		changes();
		board.scroll = data;
	} else if (hw.pair ? port == 7 : port == 0) {
		changes();
		board.control = hw.pair ? data & 0x3F : data & 4 ? TURNED : 0;
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.clock.base = hw.machine->base;
	board.stepClock.hertz = hw.machine->hertz, board.stepClock.base = (uint64_t) hw.machine->base * SN_CLOCKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base, board.stepClock.rest %= board.stepClock.base;
	arcZ80Loaded(&board.cpu);
	for (unsigned i = 0; i < hw.machine->chips; i++) {
		snLoaded(&board.chip[i]);
		arcStreamLoaded(&noises[i]);
	}
	board.control &= 0x3F, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.front), arcTilesFree(&hw.back), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool pairLoad(const struct ArcMemory* front, const struct ArcMemory* back) {
	if (!front || front->size < 0x4000 || !back || back->size < 0xC000) {
		return false;
	}
	struct ArcLayout two = { .width = 8, .height = 8, .planes = 2, .count = 1024, .step = 128, .plane = { 0, 4 } };
	struct ArcLayout three = { .width = 8, .height = 8, .planes = 3, .count = 2048, .step = 64, .plane = { 0, 0x4000 * 8, 0x8000 * 8 } };
	for (unsigned i = 0; i < 8; i++) {
		two.x[i] = (i < 4 ? 64 : 0) + 3 - i % 4, three.x[i] = 7 - i;
		two.y[i] = three.y[i] = i * 8;
	}
	return arcTilesLoad(&hw.front, front, &two) && arcTilesLoad(&hw.back, back, &three);
}

static bool oneLoad(const struct ArcMemory* all) {
	if (!all || all->size < 0x2000) {
		return false;
	}
	struct ArcLayout tile = { .width = 8, .height = 8, .planes = 2, .count = 512, .step = 64, .plane = { 0, 0x1000 * 8 } };
	struct ArcLayout body = { .width = 16, .height = 16, .planes = 2, .count = 128, .step = 256, .plane = { 0, 0x1000 * 8 } };
	for (unsigned i = 0; i < 16; i++) {
		tile.x[i] = i & 7, tile.y[i] = (7 - (i & 7)) * 8;
		body.x[i] = i < 8 ? 64 + i : i - 8, body.y[i] = (i < 8 ? 23 - i : 15 - i) * 8;
	}
	return arcTilesLoad(&hw.front, all, &tile) && arcTilesLoad(&hw.bodies, all, &body);
}

static void colorsLoad(const uint8_t* prom) {
	static const uint8_t three[8] = { 0x00, 0x21, 0x47, 0x68, 0x97, 0xB8, 0xDE, 0xFF }, two[4] = { 0x00, 0x52, 0xAD, 0xFF };  // (1 K, 470 and 220 ohms)
	for (unsigned i = 0; i < 32; i++) {
		hw.colors[i] = (uint32_t) three[prom[i] & 7] << 16 | (uint32_t) three[prom[i] >> 3 & 7] << 8 | two[prom[i] >> 6];
	}
	for (unsigned i = 0; i < 256; i++) {
		unsigned const upper = i >> 7 << 4;
		uint16_t const front = prom[0x20 + (i & 127)] & 15, back = hw.pair ? prom[0x120 + (i & 127)] & 15 : 0;
		// On bankp a dot lets see what is behind it when its color is number 0, on mrjong when it is number 0 itself.
		hw.frontPens[0][i >> 2][i & 3] = (uint16_t) (front | upper), hw.frontPens[1][i >> 2][i & 3] = (hw.pair ? front : i & 3) ? (uint16_t) (front | upper) : ARC_CLEAR;
		hw.backPens[0][i >> 3][i & 7] = (uint16_t) (back | upper), hw.backPens[1][i >> 3][i & 7] = back ? (uint16_t) (back | upper) : ARC_CLEAR;
	}
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory* const program = arcMemory("maincpu");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, arcGame.set->machine) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	hw.pair = m == &machines[0];
	const struct ArcMemory* const proms = arcMemory(hw.pair ? "proms" : "color_proms");
	if (!m || !program || program->size < 0x10000 || !proms || proms->size < (hw.pair ? 0x220u : 0x120u)
			|| !(hw.pair ? pairLoad(arcMemory("fgtiles"), arcMemory("bgtiles")) : oneLoad(arcMemory("gfx")))) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.frame = (uint32_t) m->line * LINES;
	colorsLoad(proms->data);
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = m->tags[i] ? arcPort(m->tags[i]) : NULL;
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = nothing, bus.writeOther = nowhere, bus.in = portIn, bus.out = portOut;
	arcZ80Map(&bus, 0x0000, hw.pair ? 0xDFFF : 0x7FFF, program->data, NULL);
	if (hw.pair) {
		arcZ80Map(&bus, 0xE000, 0xEFFF, board.work, board.work);
		arcZ80Map(&bus, 0xF000, 0xFFFF, board.video, board.video);
	} else {
		arcZ80Map(&bus, 0x8000, 0x87FF, board.work, board.work);
		arcZ80Map(&bus, 0xA000, 0xA7FF, board.work + 0x800, board.work + 0x800);
		arcZ80Map(&bus, 0xE000, 0xE7FF, board.video, board.video);
	}

	arcOutput.width = m->width, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) m->base / hw.frame, arcOutput.aspect = 4.0 / 3.0, arcOutput.soundRate = (double) m->hertz / SN_CLOCKS / STEPS;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, hw.pair ? 0x1000 : 0x800, hw.pair ? 0xE000 : 0x8000 };
	arcWatched[1] = (struct ArcWork) { board.video, hw.pair ? 0x1000 : 0x800, hw.pair ? 0xF000 : 0xE000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned i = 0; i < m->chips; i++) {
		arcStreamPart(&noises[i]);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	board.cpu.event = INT64_MAX;
	for (unsigned i = 0; i < hw.machine->chips; i++) {
		snPower(&board.chip[i]);
		arcStreamSet(&noises[i], arcOutput.soundRate, arcOutput.soundRate, 1.0);
	}
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	drawn = 0;
	board.cpu.nmi |= !board.late && (!hw.pair || board.control & ASKS);
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, hw.frame));
	drawTo(HEIGHT);
	struct ArcCanvas const whole = { .dots = dots, .width = hw.machine->width, .height = HEIGHT };
	arcCanvasShow(&whole, 0, 0, hw.colors);

	int64_t const end = arcCycles(&board.stepClock, hw.frame);
	for (unsigned i = 0; i < hw.machine->chips; i++) {
		snTo(&board.chip[i], STEPS, end, &noises[i]);
	}
	unsigned const n = noises[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	int64_t const steps = arcClockFrame(&board.stepClock, hw.frame);
	for (unsigned i = 0; i < hw.machine->chips; i++) {
		arcStreamMix(&noises[i], sums, n);
		snFrame(&board.chip[i], steps);
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, hw.frame));
}

static void mode(void) {
}

const struct ArcBoard sanritsuBoard = { "Sanritsu's boards of 1983 and 1984", load, unload, power, frame, mode };
