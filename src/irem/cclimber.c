/* Copyright (c) Nicola Salmoria, hap
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nichibutsu/cclimber.cpp and shared/cclimber_a.cpp (BSD-3-Clause). */

// Nichibutsu's board of 1980, and what others made of it until 1983: a Z80, a map whose columns scroll by themselves, eight sprites and one
// large one of 128 by 128 dots. The first ones have an AY-3-8910, whose ports tell where a sample of 4 bits a step begins, the later ones a
// second Z80 with two AY-3-8910s.

#include "cclimber.h"
#include "../dac.h"
#include "../psg.h"
#include "../sega/segacrpt.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 256, HEIGHT = 224, TOP = 16, MAME_RATE = 6000, SWIMMER_RATE = 6057,  // (frames a second, in hundredths)
	NMI_EVERY = 0x4000,
	VIDEO = 0x8000,                                                              // video[]: 8000 to 9FFF
	BIG = 0x800, BACK = 0xC00, MAP = 0x1000, BACK_LOOKS = 0x1400, LIST = 0x1800, SPRITES = 0x1880, LOOKS = 0x1C00,
	COLORS = 0x120, SIDE = COLORS, FILL = 0x200, SKY = 0x300, PENS = SKY + 0x800,  // the canvas' colors: 256 of one register, 16 skies of 128
	BANK = 0x6000, ENDED = 0x70,
};
enum Kind { CLIMBER, CANNON, PATROL, PUZZLE, SHIP, ROLLER, SWIMMER, GUZZLER, PALETTE };
enum Port { FIRST, SECOND, THIRD, FOURTH, SYSTEM_1, SYSTEM_2, PORTS };
static const struct Machine {
	char name[12];
	uint8_t kind;
	uint8_t samples;                  // its PSG's clock is that many times the samples' (0: no samples)
	uint8_t steps;                    // of the PSG, to a sample of the mix
	uint8_t nmiEvery;                 // the second Z80 has an NMI every 4000h of its crystal's cycles, which are that many to one of the PSG's
	uint32_t dots, line, lines;       // a second, and how many there are
	uint32_t psg, second;             // the clocks of the AY-3-8910s and of the second Z80
	float gain;
} machines[] = {
	{ "cclimber", CLIMBER, 2, 4, 0, 6144000, 384, 264, 1536000, 0, 0.5F },
	{ "cclimberx", CLIMBER, 2, 4, 0, 6144000, 384, 264, 1536000, 0, 0.5F },
	{ "ckongb", CLIMBER, 2, 4, 0, 6144000, 384, 264, 1536000, 0, 0.5F },
	{ "cannonb", CANNON, 2, 4, 0, 6144000, 384, 264, 1536000, 0, 0.5F },
	{ "rpatrol", PATROL, 0, 4, 0, 6144000, 384, 264, 1536000, 0, 0.5F },
	{ "tangramq", PUZZLE, 0, 5, 2, 6144000, 384, 264, 2000000, 4000000, 0.35F },
	{ "yamato", SHIP, 0, 4, 0, 6000000, 396, 256, 1500000, 1500000, 0.25F },  // (lines of 15.14 kHz, 59.15 Hz were measured)
	{ "toprollr", ROLLER, 4, 4, 0, 6000000, 396, 256, 1500000, 0, 0.5F },
	{ "swimmer", SWIMMER, 0, 5, 2, 6144000, 384, 264, 2000000, 2000000, 0.25F },
	{ "guzzler", GUZZLER, 0, 5, 2, 6144000, 384, 264, 2000000, 2000000, 0.25F },
	{ "au", PALETTE, 0, 4, 0, 6144000, 384, 264, 1536000, 3072000, 0.25F },
};

static struct {
	struct ArcZ80 cpu, second;
	struct ArcClock clock, secondClock, stepClock, talkClock;
	struct Psg psg[2];
	struct ArcDac dac;
	struct {                          // The samples' address counts nibbles
		int64_t next;                 // when the next one is due, in cycles of their clock
		uint16_t at;
		uint8_t start, loop, rate, volume, level;
		uint8_t spare;
	} talk;
	int64_t nmiNext;                  // in cycles of the second Z80
	uint8_t work[0x1000];
	uint8_t video[0x2000];
	uint8_t secondRam[0x400];
	uint8_t palette[0x80];
	uint8_t outputs;                  // the latch, a bit each
	uint8_t nmiOn;
	uint8_t nmiLine;                  // the second Z80's
	uint8_t fill;                     // the color of what is behind all
	uint8_t latch[2], latchFull;
	uint8_t late;
	uint32_t over;                    // MAME's frames: what is left of a tick, in hundredths of a frame's rate
	uint32_t spare;
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint32_t* second;  // the second slot's switches, where a board has them: two each are among the first and the second player's
	struct ArcTiles tiles, bodies, large, back;
	uint32_t colors[PENS];
	uint16_t pens[32][8], largePens[8][8], backPens[16][4];
	const uint8_t *program, *opcodes, *samples;
	uint8_t decoded[3 * BANK];
	struct PsgWiring wiring;
} hw;
static struct ArcZ80Bus bus, secondBus;
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcStream noises[2], spoken;
static int drawn;                     // the lines that are, since the last blank

static bool is(enum Kind kind) {
	return hw.machine->kind == kind;
}

static bool swims(void) {
	return hw.machine->kind >= SWIMMER;
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- Drawing ---

static bool turnedX(void) {
	return board.outputs >> 1 & 1;
}

static bool turnedY(void) {
	return board.outputs >> (is(CANNON) ? 1 : 2) & 1;
}

static struct ArcCell cell(unsigned column, unsigned row) {
	const uint8_t *const map = board.video + MAP, *const looks = board.video + LOOKS;
	unsigned at = row * 32 + column, look = looks[at];
	bool const flipX = !is(ROLLER) && look & 0x40, flipY = !is(ROLLER) && look & 0x80;
	at ^= flipY ? 32 : 0, look = looks[at];  // (that turns a pair of characters over)
	if (swims()) {
		return (struct ArcCell) { map[at] | (look & 0x30) << 4, hw.pens[(is(PALETTE) ? 0 : board.outputs & 0x10) | (look & 15)], flipX, flipY };
	}
	return (struct ArcCell) { map[at] | (look & 0x10) << 5 | (look & 0x20) << 3, hw.pens[look & 15], flipX, flipY };
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	unsigned const at = row * 32 + column, look = board.video[BACK_LOOKS + at];
	return (struct ArcCell) { board.video[BACK + at] | (look & 0x40) << 2, hw.backPens[look & 15], true, false };
}

static void mapDraw(const struct ArcCanvas* whole) {
	if (is(ROLLER)) {
		struct ArcCanvas c = *whole;
		arcMap(&c, &hw.tiles, 32, 32, 0, TOP, turnedX(), turnedY(), cell);
		return;
	}
	for (int column = 0; column < 32; column++) {
		struct ArcCanvas c = *whole;
		c.left = turnedX() ? WIDTH - 8 - column * 8 : column * 8, c.right = c.left + 8;
		arcMap(&c, &hw.tiles, 32, 32, 0, TOP + board.video[LIST + column], turnedX(), turnedY(), cell);
	}
}

static void largeDraw(struct ArcCanvas* c) {
	const uint8_t* const r = board.video + (is(ROLLER) ? 0x19DC : swims() ? 0x18FC : 0x18DC);
	bool const roller = is(ROLLER), flipX = roller ? turnedX() : r[1] & 0x10, flipY = roller ? turnedY() : turnedY() != !!(r[1] & 0x20);
	unsigned const codes = (r[1] & (roller ? 0x18u : 0x08u)) << 5, left = 136u - r[3], top = turnedY() ? r[2] : 128u - r[2];
	const uint16_t* const pens = hw.largePens[r[1] & 7];
	for (unsigned at = 0; at < 256; at++) {
		int const x = (int) ((left + (flipX ? 15 - at % 16 : at % 16) * 8) & 255), y = (int) ((top + (flipY ? 15 - at / 16 : at / 16) * 8) & 255);
		uint32_t const code = codes | board.video[BIG + at];
		for (int i = 0; i < 4; i++) {         // (it goes on at the other edges)
			if ((!(i & 1) || x > 248) && (!(i & 2) || y > 248)) {
				arcDraw(c, &hw.large, code, pens, flipX, flipY, x - (i & 1) * 256, y - (i >> 1) * 256 - TOP);
			}
		}
	}
}

static void bodiesDraw(struct ArcCanvas* c) {
	int const across = is(SHIP) || is(ROLLER) || swims() ? 0 : 1;
	for (int at = is(ROLLER) ? 0xDC : 0x1C; at >= 0; at -= 4) {
		const uint8_t* const s = board.video + SPRITES + at;
		uint32_t const code = (s[0] & 63) | (uint32_t) (swims() ? (s[1] & 0x30) << 2 : (s[1] & 0x10) << 3 | (s[1] & 0x20) << 1);
		unsigned const color = (swims() && !is(PALETTE) ? board.outputs & 0x10 : 0) | (s[1] & 15);
		int const x = turnedX() ? 240 + across - s[3] : s[3] + across, y = turnedY() ? s[2] : 240 - s[2];
		arcDraw(c, &hw.bodies, code, hw.pens[color], !(s[0] & 0x40) == turnedX(), !(s[0] & 0x80) == turnedY(), x, y - TOP);
	}
}

static void behind(struct ArcCanvas* c) {
	for (int y = c->top; y < c->bottom; y++) {
		uint16_t* const to = dots + y * WIDTH;
		if (is(SHIP)) {                       // A sky of 128 colors across, one of eight, and another eight for the other player
			unsigned const o = board.outputs, sky = (o >> 3 & 1) << 2 | (o >> 5 & 1) << 1 | (o >> 6 & 1);
			for (unsigned x = 0; x < WIDTH; x++) {
				to[x] = (uint16_t) (SKY + sky * 256 + (turnedX() ? 128 : 0) + ((x + 8) >> 1 & 127));
			}
			continue;
		}
		uint16_t const fill = (uint16_t) (swims() && !is(PALETTE) ? FILL + board.fill : 0);
		bool const sides = swims() && !is(PALETTE) && board.outputs & 8;
		for (int x = 0; x < WIDTH; x++) {     // (the last quarter of the picture has a color of its own)
			to[x] = sides && (turnedX() ? x < WIDTH / 4 : x >= WIDTH * 3 / 4) ? SIDE : fill;
		}
	}
}

static void drawTo(int end) {
	end = end < HEIGHT ? end : HEIGHT;
	if (end <= drawn) {
		return;
	}
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT, .left = 0, .top = drawn, .right = WIDTH, .bottom = end };
	struct ArcCanvas inner = c;
	drawn = end;
	behind(&c);
	if (is(ROLLER)) {                         // Its map in front of all, and what moves only between the picture's sides
		inner.left = turnedX() ? 24 : 40, inner.right = turnedX() ? 216 : 232;
		arcMap(&inner, &hw.back, 32, 32, board.video[BACK], TOP, turnedX(), turnedY(), backCell);
		bool const above = board.video[0x19DD] & 0x20;
		if (!above) {
			largeDraw(&inner);
		}
		bodiesDraw(&inner);
		if (above) {
			largeDraw(&inner);
		}
		mapDraw(&c);
		return;
	}
	mapDraw(&c);
	bool const below = board.video[swims() ? 0x18FC : 0x18DC] & 1;
	if (below) {
		largeDraw(&c);
	}
	bodiesDraw(&c);
	if (!below) {
		largeDraw(&c);
	}
}

static void changes(void) {
	if (!arcMameLike) {
		drawTo((int) (nowTicks() / hw.machine->line) - (int) (hw.machine->lines - HEIGHT));
	}
}

// --- Sound ---

static void talkLevel(void) {
	int const level = (board.talk.level - 8) * 4096 * board.talk.volume / 31;  // (the volume acts on the whole swing of it)
	arcDacLevels(&board.dac, (int16_t) level, (int16_t) level);
}

static void talkTo(int64_t cycle) {
	unsigned const samples = hw.machine->steps * PSG_CLOCKS / hw.machine->samples;
	for (; board.talk.next < cycle; board.talk.next += 256 - board.talk.rate) {
		arcDacTo(&board.dac, samples, board.talk.next, &spoken);
		uint8_t const data = hw.samples[board.talk.at >> 1 & 0x1FFF];
		board.talk.level = board.talk.at & 1 ? data & 15 : data >> 4;
		talkLevel();
		board.talk.at += board.outputs >> 4 & 1;
		if (data == ENDED) {
			board.talk.at = (uint16_t) (board.talk.loop * 64);
		}
	}
	arcDacTo(&board.dac, samples, cycle, &spoken);
}

static void talkNow(void) {
	talkTo(arcCycles(&board.talkClock, nowTicks()));
}

static void toldWhere(unsigned port, uint8_t data) {
	talkNow();
	*(port ? &board.talk.loop : &board.talk.start) = data;
}

static void psgOut(unsigned chip, uint64_t ticks, bool address, uint8_t data) {
	if (address) {
		psgAddress(&board.psg[chip], data);
	} else {
		psgTo(&board.psg[chip], &hw.wiring, arcCycles(&board.stepClock, ticks), &noises[chip]);
		psgWrite(&board.psg[chip], &hw.wiring, data);
	}
}

static void secondTo(uint64_t ticks) {
	arcZ80Run(&board.second, &secondBus, arcCycles(&board.secondClock, ticks));
}

static void sent(unsigned which, uint8_t data) {
	secondTo(nowTicks());
	board.latch[which] = data;
	if (!is(SHIP) && !board.latchFull) {      // (one that it hasn't read yet asks for nothing more)
		board.latchFull = 1, board.second.irq = 1;
	}
}

static uint8_t taken(void) {
	uint8_t const data = board.latch[0];
	board.latchFull = 0;
	board.latch[0] = is(PUZZLE) ? data : 0;
	return data;
}

static uint8_t secondRead(uint16_t address) {
	if (is(PUZZLE)) {
		return address == 0x4000 ? taken() : 0;
	}
	if (swims() && address >> 12 == 4) {
		board.nmiLine = 0;
		return 0xFF;
	}
	return swims() && address >> 12 == 3 ? taken() : 0;
}

static void secondWrite(uint16_t address, uint8_t data) {
	if (is(PUZZLE) && (address & ~9) == 0x8000) {
		psgOut(address >> 3 & 1, arcTicks(&board.secondClock, arcZ80Now()), !(address & 1), data);
	} else if (is(PUZZLE) ? address == 0xA000 : swims() && address >> 12 == 4) {
		board.nmiLine = 0;
	}
}

static uint8_t secondIn(uint16_t port) {
	port &= 0xFF;
	return is(SHIP) && (port == 4 || port == 8) ? board.latch[port >> 3] : 0;
}

static void secondOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	uint64_t const ticks = arcTicks(&board.secondClock, arcZ80Now());
	if (is(SHIP) && port < 4) {
		psgOut(port >> 1, ticks, !(port & 1), data);
	} else if (swims() && (port & 0x7E) == 0) {
		psgOut(port >> 7, ticks, port & 1, data);
	}
}

static void secondTaken(void) {
	board.second.irq = 0;
}

static void secondEvent(int64_t now) {
	while (now >= board.nmiNext) {
		board.nmiNext += (int64_t) NMI_EVERY * hw.machine->second / (hw.machine->psg * hw.machine->nmiEvery);
		board.second.nmi |= !board.nmiLine;
		board.nmiLine = 1;
	}
	board.second.event = board.nmiNext;
}

static uint8_t playersRead(unsigned n) {
	uint8_t const port = (uint8_t) *hw.port[n];
	return hw.second && n < 2 ? (uint8_t) ((port & ~3) | (*hw.second >> 2 * n & 3)) : port;
}

// --- The first Z80's bus ---

static uint8_t readOther(uint16_t address) {
	if (is(PUZZLE) && (address & ~0x20) == VIDEO) {
		return (uint8_t) *hw.port[address & 0x20 ? SYSTEM_2 : SYSTEM_1];
	}
	bool const mirrors = swims() || is(SHIP);
	return address < 0xA000 || address >= 0xC000 || (!mirrors && address & 0x7FF) ? 0 : playersRead(address >> 11 & 3);
}

static void banked(void) {
	unsigned const bank = board.outputs >> 5 & 3;
	if (is(ROLLER) && bank < 3) {
		arcZ80Map(&bus, 0x0000, 0x5FFF, hw.program + bank * BANK, NULL);
		for (unsigned page = 0; page < BANK >> 8; page++) {
			bus.fetch[page] = hw.opcodes + bank * BANK + page * 256;
		}
	}
}

static void latched(unsigned bit, bool on) {
	uint8_t const before = board.outputs, mask = (uint8_t) (1u << bit);
	if (!!(before & mask) == on) {
		return;
	}
	if (hw.machine->samples && bit == 4) {
		talkNow();
	} else if (bit) {
		changes();
	}
	board.outputs ^= mask;
	if (bit == 0 || (bit == 3 && !strcmp(hw.machine->name, "ckongb"))) {
		board.nmiOn = on;
	} else if (hw.machine->samples && bit == 4 && on) {
		board.talk.at = (uint16_t) (board.talk.start * 64);
	}
	banked();
}

static void writeOther(uint16_t address, uint8_t data) {
	if (address >= VIDEO + LOOKS && address < 0xA000) {  // (512 bytes: A5 goes nowhere)
		address &= 0x3DF;
		board.video[LOOKS + address] = board.video[LOOKS + 0x20 + address] = data;
		return;
	}
	switch (address >> 11) {
	case 0xA000 >> 11:
		if (address < 0xA008) {
			latched(address & 7, data & 1);
		}
		break;
	case 0xA800 >> 11:
		if (swims()) {
			sent(0, data);
		} else if (hw.machine->samples && address == 0xA800) {
			talkNow();
			board.talk.rate = data;
		}
		break;
	case 0xB000 >> 11:
		if (is(PUZZLE) && address == 0xB000) {
			sent(0, data);
		} else if (hw.machine->samples && address == 0xB000) {
			talkNow();
			board.talk.volume = data & 31;
			talkLevel();
		}
		break;
	case 0xB800 >> 11:
		if (is(PALETTE)) {
			board.palette[address & 0x7F] = data;
		} else if (swims()) {
			changes();
			board.fill = data;
		}
	}
}

static uint8_t portIn(uint16_t port) {
	return (port & 0xFF) == 12 && hw.machine->kind <= ROLLER && !is(PUZZLE) && !is(SHIP) ? psgRead(&board.psg[0], &hw.wiring) : 0;
}

static void portOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (is(SHIP) && port < 2) {
		sent(port, data);
	} else if ((port & ~1) == 8 && hw.machine->kind <= ROLLER && !is(PUZZLE) && !is(SHIP)) {
		psgOut(0, nowTicks(), !(port & 1), data);
	}
}

// --- Loading ---

static void clocksSet(void) {
	const struct Machine* const m = hw.machine;
	board.clock.hertz = (uint64_t) m->dots / 2 * arcCpuPercent / 100, board.clock.base = m->dots;
	board.secondClock.hertz = m->second, board.secondClock.base = m->dots;
	board.stepClock.hertz = m->psg, board.stepClock.base = (uint64_t) m->dots * PSG_CLOCKS;
	board.talkClock.hertz = m->samples ? m->psg / m->samples : 0, board.talkClock.base = m->dots;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base, board.secondClock.rest %= board.secondClock.base;
	board.stepClock.rest %= board.stepClock.base, board.talkClock.rest %= board.talkClock.base;
	arcZ80Loaded(&board.cpu), arcZ80Loaded(&board.second);
	for (unsigned i = 0; i < 2; i++) {
		psgLoaded(&board.psg[i]);
		arcStreamLoaded(&noises[i]);
	}
	arcDacLoaded(&board.dac, hw.machine->samples ? hw.machine->steps * PSG_CLOCKS / hw.machine->samples : 1);
	arcStreamLoaded(&spoken);
	if (board.talk.next < -65536 || board.talk.next > 65536) {
		board.talk.next = 0;
	}
	if (hw.machine->nmiEvery && (board.nmiNext < -65536 || board.nmiNext > 65536)) {
		board.nmiNext = 0;
	}
	board.talk.volume &= 31, board.talk.level &= 15;
	board.nmiOn &= 1, board.late &= 1, board.over %= SWIMMER_RATE;
	banked();
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies), arcTilesFree(&hw.large), arcTilesFree(&hw.back);
	memset(&hw, 0, sizeof(hw));
}

// Tiles whose planes lie `apart` bytes from each other, the first with the highest bits
static bool planesLoad(struct ArcTiles* to, const struct ArcMemory* from, uint32_t start, uint32_t apart, unsigned planes, unsigned side, uint32_t count) {
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = (uint8_t) planes, .count = count, .step = side * side };
	if (!from || from->size < start + apart * (planes - 1) + count * side * side / 8) {
		return false;
	}
	for (unsigned i = 0; i < side; i++) {
		l.x[i] = i / 8 * 64 + i % 8, l.y[i] = i / 8 * 128 + i % 8 * 8;
	}
	for (unsigned i = 0; i < planes; i++) {
		l.plane[i] = (start + i * apart) * 8;
	}
	return arcTilesLoad(to, from, &l);
}

static bool tilesLoad(void) {
	const struct ArcMemory *const tile = arcMemory("tile"), *const large = arcMemory("bigsprite"), *const back = arcMemory("gfx3");
	unsigned const planes = swims() ? 3 : 2;
	if (!tile || !large) {
		return false;
	}
	uint32_t const part = (uint32_t) tile->size / planes, largePart = (uint32_t) large->size / planes;
	bool const cannon = is(CANNON);
	return planesLoad(&hw.tiles, tile, 0, part, planes, 8, cannon ? 512 : part / 8)
		&& planesLoad(&hw.bodies, tile, cannon ? 0x1000 : 0, part, planes, 16, cannon ? 64 : part / 32)
		&& planesLoad(&hw.large, large, 0, largePart, planes, 8, largePart / 8)
		&& (!is(ROLLER) || planesLoad(&hw.back, back, 0, 0x1000, 2, 8, 512));
}

static uint32_t rgb(unsigned red, unsigned green, unsigned blue) {
	return (uint32_t) red << 16 | (uint32_t) green << 8 | blue;
}

// Three bits of red, three of green and two of blue, through resistors of 1 K, 470 and 220 ohms, or (the later boards) 1 K, 500 and 250
static uint32_t eight(unsigned c) {
	static const uint8_t three[8] = { 0x00, 0x21, 0x47, 0x68, 0x97, 0xB8, 0xDE, 0xFF }, two[2][4] = { { 0x00, 0x51, 0xAE, 0xFF }, { 0x00, 0x47, 0x97, 0xDE } };
	if (swims()) {
		return rgb((c & 7) << 5, (c >> 3 & 7) << 5, c >> 6 << 6);
	}
	return rgb(three[c & 7], three[c >> 3 & 7], two[is(SHIP) || is(ROLLER)][c >> 6]);
}

static bool colorsLoad(void) {
	const struct ArcMemory *const proms = arcMemory("proms"), *const sky = arcMemory("gradient");
	static const uint8_t sizes[] = { [CLIMBER] = 0x60, [CANNON] = 0x60, [PATROL] = 0x60, [PUZZLE] = 0x60, [SHIP] = 0xA0, [ROLLER] = 0xA0 };
	bool const wide = swims();
	for (unsigned i = 0; i < 32 * 8; i++) {
		hw.pens[i / 8][i % 8] = i % 8 && (wide || i % 8 < 4) ? (uint16_t) (is(PALETTE) ? i & 63 : i / 8 * (wide ? 8 : 4) + i % 8) : ARC_CLEAR;
	}
	for (unsigned i = 0; i < 8 * 8; i++) {
		unsigned const first = is(PALETTE) ? 0 : wide ? 0x100 : 0x40, color = is(PALETTE) || !wide ? i / 8 : i / 8 % 4;
		hw.largePens[i / 8][i % 8] = i % 8 && (wide || i % 8 < 4) ? (uint16_t) (first + color * (wide ? 8 : 4) + i % 8) : ARC_CLEAR;
	}
	for (unsigned i = 0; i < 16 * 4; i++) {
		hw.backPens[i / 4][i % 4] = (uint16_t) (0x60 + i);
	}
	if (is(PALETTE)) {
		return true;
	}
	if (!proms || proms->size < (wide ? 0x220u : sizes[hw.machine->kind]) || (is(SHIP) && (!sky || sky->size < 0x2000))) {
		return false;
	}
	const uint8_t* const p = proms->data;
	if (wide) {
		for (unsigned i = 0; i < 256; i++) {
			hw.colors[i] = eight((p[i] & 15) | (p[0x100 + i] & 15) << 4);
			hw.colors[FILL + i] = rgb(i >> 6 << 6, (i >> 3 & 7) << 5, (i & 7) << 5);
		}
		for (unsigned i = 0; i < 0x20; i++) {
			hw.colors[0x100 + i] = eight(p[0x200 + i]);
		}
		hw.colors[SIDE] = 0x209879;           // (as a board shows it, MAME says; its resistors give another color)
		return true;
	}
	if (!is(SHIP)) {
		for (unsigned i = 0; i < sizes[hw.machine->kind]; i++) {
			hw.colors[i] = eight(p[i]);
		}
		return true;
	}
	for (unsigned i = 0; i < 0x40; i++) {
		static const uint8_t four[16] = { 0x00, 0x0E, 0x1F, 0x2D, 0x43, 0x51, 0x62, 0x70, 0x8F, 0x9D, 0xAE, 0xBC, 0xD2, 0xE0, 0xF1, 0xFF };
		hw.colors[i] = rgb(four[p[i] & 15], four[p[i] >> 4], four[p[0x40 + i] & 15]);
	}
	for (unsigned i = 0; i < 0x20; i++) {
		hw.colors[0x40 + i] = eight(p[0x80 + i]);
	}
	for (unsigned i = 0; i < 0x800; i++) {    // Five bits of red, five of green, six of blue
		unsigned const c = sky->data[i] | (unsigned) sky->data[0x1000 + i] << 8, r = c & 31, g = c >> 5 & 31, b = c >> 10;
		hw.colors[SKY + i] = rgb(r << 3 | r >> 2, g << 3 | g >> 2, b << 2 | b >> 4);
	}
	return true;
}

// What some makers did to their programs
static bool programLoad(struct ArcMemory* memory) {
	const char* const init = arcGame.set->init;
	uint8_t* const p = memory->data;
	hw.program = p, hw.opcodes = NULL;
	if (!strcmp(init, "ckongb")) {
		for (unsigned i = 0; i < 0x6000; i++) {
			p[i] ^= 0xF0;
		}
	} else if (!strcmp(init, "dking")) {      // (the last quarter of every 2 KiB but for 256 bytes before it)
		for (unsigned i = 0; i < 0x5000; i++) {
			p[i] ^= (i & 0x7FF) >= 0x500 ? 0xFF : 0;
		}
	} else if (!strcmp(init, "rpatrol")) {
		for (unsigned i = 0; i < 0x5000; i++) {
			p[i] ^= i & 1 ? 0x5B : 0x79;
		}
	} else if (!strcmp(init, "cannonb")) {
		static const uint8_t keys[4] = { 0x92, 0x82, 0x12, 0x10 };
		if (memory->size < 0x11000) {
			return false;
		}
		for (unsigned i = 0; i < 0x1000; i++) {
			p[i] = p[0x10000 + i] ^ keys[(i >> 8 & 2) | (i >> 7 & 1)];
		}
	} else if (!strcmp(init, "cclimber") && !strcmp(hw.machine->name, "cclimberx")) {
		// A PROM between the ROMs and the Z80: from four bits of an opcode, three more and A0 it makes the four anew
		const struct ArcMemory* const prom = arcMemory("decryption_prom");
		if (!prom || prom->size < 0x100) {
			return false;
		}
		for (unsigned i = 0; i < 0x6000; i++) {
			unsigned const c = p[i], at = (c & 1) | (c & 4) >> 1 | (c & 0x40) >> 4 | (c & 0x10) >> 1 | (c & 2) << 3 | (c & 0x80) >> 2 | (i & 1) << 6;
			unsigned const n = prom->data[at];
			hw.decoded[i] = (uint8_t) ((c & 0xAA) | (n & 1) | (n & 2) << 1 | (n & 4) << 4 | (n & 8) << 1);
		}
		hw.opcodes = hw.decoded;
	} else if (is(SHIP)) {
		hw.opcodes = hw.decoded;
		return memory->size >= 0x8000 && segacrptDecrypt(5018, p, hw.decoded, 0x8000);
	} else if (is(ROLLER)) {
		const struct ArcMemory* const banks = arcMemory("user1");
		if (!banks || banks->size < 3 * BANK) {
			return false;
		}
		hw.program = banks->data, hw.opcodes = hw.decoded;
		for (unsigned i = 0; i < 3; i++) {
			if (!segacrptDecrypt(5018, banks->data + i * BANK, hw.decoded + i * BANK, BANK)) {
				return false;
			}
		}
	}
	return true;
}

static void firstMap(const struct ArcMemory* program) {
	uint8_t* const v = board.video;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut;
	arcZ80Map(&bus, 0x9800, 0x9FFF, v + LIST, v + LIST);
	arcZ80Map(&bus, 0x9C00, 0x9FFF, v + LOOKS, NULL);
	arcZ80Map(&bus, 0x9000, 0x93FF, v + MAP, v + MAP);
	if (is(ROLLER)) {
		arcZ80Map(&bus, 0x6000, 0x6BFF, board.work, board.work);
		arcZ80Map(&bus, 0x8800, 0x8FFF, v + BIG, v + BIG);
		arcZ80Map(&bus, 0x9400, 0x97FF, v + BACK_LOOKS, v + BACK_LOOKS);
		arcZ80Map(&bus, 0xC000, 0xFFFF, program->data + 0xC000, NULL);
		banked();
		return;
	}
	arcZ80Map(&bus, 0x9400, 0x97FF, v + MAP, v + MAP);
	if (swims()) {
		arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
		arcZ80Map(&bus, 0x8000, 0x87FF, v, v);
		for (unsigned i = 0; i < 8; i++) {
			arcZ80Map(&bus, (uint16_t) (0x8800 + i * 256), (uint16_t) (0x88FF + i * 256), v + BIG, v + BIG);
		}
		if (!is(SWIMMER)) {
			arcZ80Map(&bus, 0xC000, 0xC7FF, board.work, board.work);
		}
		if (is(GUZZLER)) {
			arcZ80Map(&bus, 0xE000, 0xFFFF, program->data + 0xE000, NULL);
		}
		return;
	}
	arcZ80Map(&bus, 0x0000, 0x5FFF, program->data, NULL);
	arcZ80Map(&bus, 0x6000, is(SHIP) ? 0x6FFF : 0x6BFF, board.work, board.work);
	arcZ80Map(&bus, 0x8800, 0x8BFF, is(CANNON) ? NULL : v + BIG, v + BIG);  // (cannonb's programs count on not reading them)
	if (is(SHIP)) {
		arcZ80Map(&bus, 0x7000, 0x7FFF, program->data + 0x7000, NULL);
	} else if (!is(PUZZLE)) {
		arcZ80Map(&bus, 0x8000, 0x83FF, v, v);
	}
	for (unsigned page = 0; page < (is(SHIP) ? 0x80u : 0x60u) && hw.opcodes; page++) {
		bus.fetch[page] = hw.opcodes + page * 256;
	}
}

static bool secondMap(void) {
	const struct ArcMemory* const program = arcMemory("audiocpu");
	uint32_t const size = is(PUZZLE) ? 0x2000 : is(SHIP) ? 0x800 : 0x1000;
	if (!program || program->size < size) {
		return false;
	}
	memset(&secondBus, 0, sizeof(secondBus));
	secondBus.readOther = secondRead, secondBus.writeOther = secondWrite, secondBus.in = secondIn, secondBus.out = secondOut;
	secondBus.acknowledge = secondTaken, secondBus.event = secondEvent;
	arcZ80Map(&secondBus, 0x0000, (uint16_t) (size - 1), program->data, NULL);
	for (unsigned at = is(PUZZLE) ? 0xE000 : is(SHIP) ? 0x5000 : 0x2000, i = 0; i < (swims() ? 4u : 1u); i++) {
		arcZ80Map(&secondBus, (uint16_t) (at + i * 0x400), (uint16_t) (at + i * 0x400 + 0x3FF), board.secondRam, board.secondRam);
	}
	return true;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[][PORTS] = {
		{ "P1", "P2", "DSW", "SYSTEM", "", "" }, { "P1", "P2", "DSW2", "DSW1", "SYSTEM1", "SYSTEM2" }, { "P1", "P2", "DSW1", "SYSTEM", "", "" },
		{ "P2", "P1", "DSW1", "DSW2", "", "" },
	};
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory* const samples = arcMemory("cclimber_audio:samples");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(arcGame.set->machine, machines[i].name) ? hw.machine : &machines[i];
	}
	const struct Machine* const m = hw.machine;
	if (!m || !program || program->size < (m->kind >= GUZZLER || m->kind == ROLLER ? 0x10000u : m->kind == SWIMMER || m->kind == SHIP ? 0x8000u : 0x6000u)
		|| (m->samples && (!samples || samples->size < 0x2000)) || !programLoad(program) || !tilesLoad() || !colorsLoad() || (m->second && !secondMap())) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[swims() ? 3 : is(SHIP) ? 2 : is(PUZZLE) ? 1 : 0][i]);
	}
	hw.second = is(SHIP) && arcPort("DSW2") != arcPort("") ? arcPort("DSW2") : NULL;  // (no port has an empty name)
	hw.samples = m->samples ? samples->data : NULL;
	hw.wiring = (struct PsgWiring) { .steps = m->steps, .out = m->samples ? toldWhere : NULL };
	firstMap(program);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = arcMameLike ? (swims() ? SWIMMER_RATE : MAME_RATE) / 100.0 : (double) m->dots / (m->line * m->lines);
	arcOutput.soundRate = (double) m->psg / PSG_CLOCKS / m->steps;
	arcWork = swims() ? (struct ArcWork) { board.video, 0x800, VIDEO } : (struct ArcWork) { board.work, is(SHIP) ? 0x1000 : 0xC00, 0x6000 };
	arcWatched[0] = (struct ArcWork) { arcWork.data, 0x1000, arcWork.address };
	arcWatched[1] = (struct ArcWork) { board.video + MAP, 0x400, VIDEO + MAP };
	arcWatched[2] = (struct ArcWork) { board.video + LIST, 0xA0, VIDEO + LIST };
	arcWatched[3] = (struct ArcWork) { board.video + LOOKS, 0x400, VIDEO + LOOKS };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noises[0]), arcStreamPart(&noises[1]), arcStreamPart(&spoken);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu), arcZ80Power(&board.second);
	board.cpu.event = INT64_MAX, board.cpu.vector = board.second.vector = 0xFF;
	board.second.event = board.nmiNext = hw.machine->nmiEvery ? (int64_t) NMI_EVERY * hw.machine->second / (hw.machine->psg * hw.machine->nmiEvery) : INT64_MAX;
	for (unsigned i = 0; i < 2; i++) {
		psgPower(&board.psg[i]);
		arcStreamSet(&noises[i], arcOutput.soundRate, arcOutput.soundRate, hw.machine->gain * 0.5);
	}
	arcDacPower(&board.dac);
	arcStreamSet(&spoken, arcOutput.soundRate, arcOutput.soundRate, 0.5);
	board.late = arcMameLike;             // (MAME's screens start at a blank that nobody is told of)
	banked();
}

static uint32_t frameTicks(void) {
	if (!arcMameLike) {
		return hw.machine->line * hw.machine->lines;
	}
	uint32_t const rate = swims() ? SWIMMER_RATE : MAME_RATE, sum = hw.machine->dots * 100 + board.over;
	board.over = sum % rate;
	return sum / rate;
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	const struct Machine* const m = hw.machine;
	clocksSet();
	uint32_t const ticks = frameTicks();
	unsigned const chips = m->second ? 2 : 1;
	drawn = 0;
	board.cpu.nmi |= board.nmiOn && !board.late;
	board.second.nmi |= is(PALETTE) && !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, ticks));
	drawTo(HEIGHT);
	if (is(PALETTE)) {
		for (unsigned i = 0; i < 64; i++) {   // Three bits to each
			unsigned const c = (unsigned) board.palette[2 * i] << 8 | board.palette[2 * i + 1], r = c & 7, g = c >> 4 & 7, b = c >> 8 & 7;
			hw.colors[i] = rgb(r << 5 | r << 2 | r >> 1, g << 5 | g << 2 | g >> 1, b << 5 | b << 2 | b >> 1);
		}
	}
	struct ArcCanvas const whole = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasShow(&whole, 0, 0, hw.colors);

	if (m->second) {
		secondTo(ticks);
	}
	int64_t const end = arcCycles(&board.stepClock, ticks);
	for (unsigned i = 0; i < chips; i++) {
		psgTo(&board.psg[i], &hw.wiring, end, &noises[i]);
	}
	unsigned const n = noises[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	int64_t const steps = arcClockFrame(&board.stepClock, ticks);
	for (unsigned i = 0; i < chips; i++) {
		arcStreamMix(&noises[i], sums, n);
		psgFrame(&board.psg[i], steps);
	}
	if (m->samples) {
		talkTo(arcCycles(&board.talkClock, ticks));
		arcStreamMix(&spoken, sums, n);
		int64_t const passed = arcClockFrame(&board.talkClock, ticks);
		arcDacFrame(&board.dac, passed);
		board.talk.next -= passed;
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, ticks));
	if (m->second) {
		int64_t const passed = arcClockFrame(&board.secondClock, ticks);
		arcZ80Frame(&board.second, passed);
		board.nmiNext -= m->nmiEvery ? passed : 0;
	}
}

static void mode(void) {
}

const struct ArcBoard cclimberBoard = { "Nichibutsu's cclimber", load, unload, power, frame, mode };
