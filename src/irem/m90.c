/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's irem/m90.cpp and m90_v.cpp (BSD-3-Clause). */

// Irem's M90 of 1991, and the M97 and M99 after it: a V35, most of them with opcodes of their own, and one video chip with two maps of
// tiles, 64 or 128 of them wide, whose lines can be moved one by one, and a list of sprites, all in its 64 KiB. The sound is the M72's (z80sound.h).
// Two makers' copies have a V30 in its place, circuits of their own for the maps' registers, which are in the same memory, and a memory apart for the
// sprites.

#include "m90.h"
#include "../cpunec.h"
#include "iremcpu.h"
#include "planes.h"
#include "z80sound.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 48000000,           // a tick, of which the V35's clock has three
	TICKS_FRAME = BASE_HERTZ / 60,   // (measured on an M99, with lines at 15.42 kHz. For the boards with wider pictures it is MAME's guess)
	LINES = 257,
	MAME_SAMPLE = BASE_HERTZ / (128 * 60),
	MAIN_HERTZ = 16000000, COPY_HERTZ = 8000000,
	WIDEST = 384, HIGHEST = 256,
	WORK = 0x4000, VIDEO = 0x10000, COLORS = 0x400, SOUND_RAM = 0x1000, BANK = 0x10000, BANKS = 16, COPY_LIST = 0x1000,
	SPRITES_AT = 0xEE00, SPRITES = 84, ACROSS_AT = 0xF000, DOWN_AT = 0xF800,  // in the video chip's memory; each map has 1 KiB of the last two
};
enum Port { PLAYERS12, SYSTEM, SWITCHES, PLAYERS34, PORTS };
enum Kind { BANKED = 1, BY_HAND = 2, COPY_A = 4, COPY_B = 8, COPY = COPY_A | COPY_B };  // 1 MiB more, a bank at a time; samples played without the Z80
static const struct Machine {
	const char* name;
	uint8_t cipher, kind;
	uint16_t left, top, width, height;
} machines[] = {
	{ "hasamu", IREM_011, 0, 48, 136, 384, 240 }, { "bombrman", IREM_012, 0, 80, 136, 320, 240 }, { "bbmanwj", IREM_015, 0, 80, 136, 320, 240 },
	{ "bbmanw", IREM_015, BY_HAND, 80, 136, 320, 240 }, { "quizf1", IREM_014, BANKED, 48, 128, 384, 256 }, { "matchit2", IREM_023, 0, 48, 128, 384, 256 },
	{ "riskchal", IREM_022, 0, 80, 136, 320, 240 }, { "dicegame", IREM_CIPHERS, 0, 80, 136, 320, 240 },
	{ "dynablsb", IREM_CIPHERS, COPY_A, 0, 0, 320, 240 }, { "bomblord", IREM_CIPHERS, COPY_B | BY_HAND, 80, 136, 320, 240 },
};

enum Control { SCROLL_Y = 0, SCROLL_X = 1, LAYER = 5, ORDER = 7, CONTROLS = 8 };  // two for each map, one more for each, and what sprites lie above
static struct {
	struct ArcNec cpu;
	struct ArcClock clock;
	uint8_t work[WORK], video[VIDEO], colors[COLORS], soundRam[SOUND_RAM];
	uint16_t control[CONTROLS];
	uint8_t bank, late;
	uint8_t spare[6];
	uint8_t list[COPY_LIST];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t* banks;
	struct ArcTiles tiles, bodies;
} hw;
static struct ArcNecBus bus;

static inline unsigned word(const uint8_t* at) {
	return at[0] | (unsigned) at[1] << 8;
}

// --- The picture ---

// Of a dot's number: a map has none here (it's black where nobody has); it's above sprites; nothing is above this sprite
enum { CLEAR = 0x8200, HIDES = 0x4000, FREE = 0x8000, BODIES = 0x100, BLACK = 0x200, NUMBER = 0x3FF };
static uint16_t bodies[HIGHEST][WIDEST];

// The switch alone turns the picture round, as on the M92 and the M107. (MAME's stays as it is.)
static bool turned(void) {
	return !arcMameLike && !(hw.machine->kind & COPY) && !(*hw.port[SWITCHES] & 0x100);
}

static void bodyDraw(struct ArcCanvas* c, unsigned tile, int h, unsigned color, bool above, bool flipX, bool flipY, int x, int y) {
	uint16_t pens[16] = { ARC_CLEAR };
	for (unsigned i = 1; i < 16; i++) {
		pens[i] = (uint16_t) (BODIES | color << 4 | i | (above ? FREE : 0));
	}
	for (int i = 0; i < h; i++) {
		arcDraw(c, &hw.bodies, tile + (unsigned) (flipY ? h - 1 - i : i), pens, flipX, flipY, x - hw.machine->left, y + 16 * i - hw.machine->top);
	}
}

static void listDraw(struct ArcCanvas* c) {  // (the last lies above the others)
	unsigned const order = board.control[ORDER];
	for (const uint8_t* s = board.video + SPRITES_AT; s < board.video + SPRITES_AT + SPRITES * 6; s += 6) {
		unsigned const first = word(s), last = word(s + 4), color = first >> 9 & 15;
		int const h = 1 << (first >> 13 & 3);
		bool const above = order & 1 ? color & 8 : order & 2 && (color & 12) == 12;
		bodyDraw(c, word(s + 2), h, color, above, last & 0x200, first & 0x8000, (int) (last & 511) - 16, 512 - (int) (first & 511) - 16 * h);
	}
}

static void copyListDraw(struct ArcCanvas* c) {  // from the eighth word on, up to one that ends it
	bool const a = hw.machine->kind & COPY_A;
	for (const uint8_t* s = board.list + 14; s < board.list + COPY_LIST - 6 && word(s) != (a ? 0xFFFF : 0x8000); s += 8) {
		unsigned const color = word(s + 4) >> 9 & 15, last = word(s + 6);
		int const x = (int) (last & 511) - (a ? 80 : 0), y = (a ? 224 : 360) - (int) (word(s) & 511);
		bodyDraw(c, word(s + 2), 1, color, color & 8, last & 0x200, word(s + 4) & 0x8000, x, y < 0 ? y + 512 : y);
	}
}

// A line of a map, from this dot on
static void mapLine(uint16_t* to, const uint8_t* map, bool wide, unsigned across, unsigned down, bool solid) {
	int const width = hw.machine->width;
	const uint8_t* const row = map + (down >> 3 & 63) * (wide ? 512 : 256);
	for (int x = 0; x < width;) {
		const uint8_t* const cell = row + (across >> 3 & (wide ? 127 : 63)) * 4;
		unsigned const look = word(cell + 2), color = (look & 15) << 4 | (look & 0x30 ? HIDES : 0);
		const uint8_t* const from = hw.tiles.dots + (size_t) (word(cell) % hw.tiles.count) * 64 + (look & 0x80 ? ~down & 7 : down & 7) * 8;
		int n = 8 - (int) (across & 7), at = look & 0x40 ? (int) (~across & 7) : (int) (across & 7);
		int const move = look & 0x40 ? -1 : 1;
		n = n < width - x ? n : width - x;
		for (int i = 0; i < n; i++, at += move) {
			to[x + i] = (uint16_t) (from[at] || solid ? color | from[at] : CLEAR);
		}
		x += n, across += (unsigned) n;
	}
}

static void layerLine(uint16_t* to, unsigned layer, unsigned line) {
	unsigned const how = board.control[LAYER + layer], table = 0x400 * layer;
	bool const wide = how & 4;
	if (how & 0x10) {
		for (int x = 0; x < hw.machine->width; x++) {
			to[x] = layer ? 0 : CLEAR;
		}
		return;
	}
	unsigned const down = (line + (how & 0x40 ? word(board.video + DOWN_AT + table + 2 * line) : board.control[2 * layer + SCROLL_Y])) & 511;
	unsigned const moved = how & 0x20 ? word(board.video + ACROSS_AT + table + 2 * down) : board.control[2 * layer + SCROLL_X];
	unsigned const across = moved + iremDot(turned(), hw.machine->left, hw.machine->width, layer ? 2 : -2) + (wide ? 256 : 0);
	mapLine(to, board.video + (how & (wide ? 2 : 3)) * 0x4000, wide, across, down, layer);
}

static void copyLines(uint16_t* front, uint16_t* rear, unsigned line) {
	const uint8_t *const low = board.video, *const high = low + 0x8000, *const at = low + ACROSS_AT;
	unsigned const left = hw.machine->left;
	if (hw.machine->kind & COPY_A) {
		bool const wide = !(word(at + 8) & 0x4000), frontWide = !(word(at + 8) & 0x8000);
		mapLine(rear, low, wide, word(at + 4) + left + 64, line + word(at + 6) + (wide ? 0 : 4), true);
		mapLine(front, high, frontWide, word(at) + left + 68, line + word(at + 2) + (frontWide ? 0 : 4), false);
		return;
	}
	unsigned const how = board.control[LAYER + 1];
	bool const wide = how & 2, frontWide = how & 4;
	unsigned const down = line + word(at + 12) - (frontWide ? 120 : 116);
	unsigned const across = how & 0x20 ? word(at + 0x400 + 2 * (down & 511)) + (frontWide ? 256 : 0) : word(at + 4);
	mapLine(rear, high, wide, word(at) + left - 16, line + word(at + 8) - (wide ? 124 : 120), false);
	mapLine(front, low, frontWide, across + left - 12, down, false);
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	int const width = hw.machine->width, height = hw.machine->height;
	bool const round = turned();
	uint32_t colors[NUMBER + 1];
	bool const copy = hw.machine->kind & COPY;
	if (board.control[ORDER] & 4 && !copy) {
		memset(arcPicture, 0, sizeof(uint32_t) * (size_t) (width * height));
		return;
	}
	colors[BLACK] = 0;
	for (unsigned i = 0; i < BLACK; i++) {
		uint32_t const c = word(board.colors + 2 * i), rgb = (c & 31) << 16 | (c >> 5 & 31) << 8 | (c >> 10 & 31);
		colors[i] = rgb << 3 | (rgb >> 2 & 0x070707);
	}
	struct ArcCanvas c = { .dots = bodies[0], .width = WIDEST, .height = HIGHEST, .left = 0, .top = 0, .right = width, .bottom = height };
	memset(bodies, 0, sizeof(bodies));
	if (copy) {
		copyListDraw(&c);
	} else {
		listDraw(&c);
	}
	for (int y = 0; y < height; y++) {
		uint16_t front[WIDEST], rear[WIDEST];
		uint32_t* const line = arcPicture + (round ? height - 1 - y : y) * width;
		if (copy) {
			copyLines(front, rear, (unsigned) (hw.machine->top + y));
		} else {
			layerLine(front, 0, (unsigned) (hw.machine->top + y));
			layerLine(rear, 1, (unsigned) (hw.machine->top + y));
		}
		for (int x = 0; x < width; x++) {
			uint16_t const a = front[x], b = rear[x], body = bodies[y][x];
			line[round ? width - 1 - x : x] = colors[(body && (body & FREE || !((a | b) & HIDES)) ? body : a & CLEAR ? b : a) & NUMBER];
		}
	}
}

// --- The processor's bus ---

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) address, (void) mask;
	return 0;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	(void) address, (void) data, (void) mask;
}

static uint8_t taken(void) {  // (a copy's)
	board.cpu.irq = 0;
	return hw.machine->kind & COPY_A ? 0x18 : 0x14;
}

static void bankSet(void) {
	if (hw.machine->kind & BANKED) {
		arcNecMap(&bus, 0x80000, 0x8FFFF, hw.banks + board.bank * BANK, NULL);
	}
}

static uint16_t portIn(uint16_t port, uint16_t mask) {
	(void) mask;
	return port < 8 ? (uint16_t) *hw.port[port >> 1] : 0;
}

static void portOut(uint16_t port, uint16_t data, uint16_t mask) {
	bool const low = mask & 0x00FF;
	if (port == 0 && low) {
		z80SoundSend(arcTicks(&board.clock, arcNecNow()), (uint8_t) data);
	} else if (port == 4 && low) {
		board.bank = data & (BANKS - 1);
		bankSet();
	} else if (port >= 0x80 && port < 0x90) {
		uint16_t* const to = &board.control[port >> 1 & 7];
		*to = (uint16_t) ((*to & ~mask) | (data & mask));
	}
}

// --- Loading ---

// From one NMI for the samples to the next: two lines. (A copy has interrupts at half that rate.)
static uint32_t sampleTicks(void) {
	uint32_t const ticks = arcMameLike ? MAME_SAMPLE : 2 * TICKS_FRAME / LINES;
	return hw.machine->kind & COPY_A ? 2 * ticks : ticks;
}

static void clockSet(void) {
	board.clock.hertz = (uint64_t) (hw.machine->kind & COPY ? COPY_HERTZ : MAIN_HERTZ) * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	clockSet();
	board.clock.rest %= BASE_HERTZ, board.bank &= BANKS - 1, board.late &= 1;
	arcNecLoaded(&board.cpu, &bus);
	bankSet();
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

// A copy's program has its bits mixed up, in another order for each of four words
static void unmix(struct ArcMemory* program) {
	static const uint8_t from[4][16] = {  // the bit that each comes from, the highest first
		{ 12, 8, 13, 14, 15, 11, 10, 9, 6, 4, 7, 3, 1, 2, 0, 5 }, { 12, 11, 13, 10, 14, 9, 15, 8, 0, 6, 1, 5, 3, 4, 2, 7 },
		{ 13, 9, 12, 8, 14, 15, 10, 11, 4, 7, 3, 2, 5, 6, 1, 0 }, { 14, 13, 15, 8, 11, 10, 9, 12, 6, 3, 7, 5, 0, 1, 4, 2 },
	};
	for (size_t i = 0; i + 1 < program->size; i += 2) {
		unsigned const mixed = word(program->data + i);
		unsigned data = 0;
		for (unsigned bit = 0; bit < 16; bit++) {
			data = data << 1 | (mixed >> from[i >> 1 & 3][bit] & 1);
		}
		program->data[i] = (uint8_t) data, program->data[i + 1] = (uint8_t) (data >> 8);
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1_P2", "SYSTEM", "DSW", "P3_P4" };
	struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("soundcpu"), *const samples = arcMemory("m72"), *const banks = arcMemory("user1");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, arcGame.set->machine) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	bool good = m && program && program->size >= 0x100000 && sound && sound->size >= 0xF000 && samples;
	good = good && (!(m->kind & BANKED) || (banks && banks->size >= BANKS * BANK));
	if (!good || !iremPlanes(&hw.tiles, "gfx1", IREM_TILES) || !iremPlanes(&hw.bodies, "gfx1", IREM_BODIES)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.banks = banks ? banks->data : NULL;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}

	memset(&bus, 0, sizeof(bus));
	bus.kind = m->kind & COPY ? ARC_V30 : ARC_V35, bus.opcodes = m->cipher < IREM_CIPHERS ? iremOpcodes[m->cipher] : NULL;
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut;
	bus.vector = m->kind & COPY ? taken : NULL;
	if (m->kind & COPY_B) {
		unmix(program);
	}
	arcNecMap(&bus, 0x00000, m->kind & COPY_A ? 0x3FFFF : 0x7FFFF, program->data, NULL);
	if (m->kind & COPY) {
		uint32_t const list = m->kind & COPY_A ? 0x60000 : 0xC0000;
		arcNecMap(&bus, list, list + COPY_LIST - 1, board.list, board.list);
	}
	arcNecMap(&bus, 0xA0000, 0xA3FFF, board.work, board.work);
	arcNecMap(&bus, 0xD0000, 0xDFFFF, board.video, board.video);
	arcNecMap(&bus, 0xE0000, 0xE03FF, board.colors, board.colors);
	arcNecMap(&bus, 0xFFC00, 0xFFFFF, program->data + 0xFFC00, NULL);
	bankSet();

	arcOutput.width = m->width, arcOutput.height = m->height;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, 0xA0000 };
	arcWatched[1] = (struct ArcWork) { board.video, VIDEO, 0xD0000 };
	arcWatched[2] = (struct ArcWork) { board.colors, COLORS, 0xE0000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.control, sizeof(board.control), 0x80 };
	arcStatePart(&board, sizeof(board), stateLoaded);

	struct Z80SoundWires wires = { .chip = 0x00, .latch = 0x80, .heard = 0x83, .place = 0x80, .shift = 5, .sample = 0x84, .dac = 0x82 };
	if (m->kind & BY_HAND) {
		wires = (struct Z80SoundWires) { .chip = 0x40, .latch = 0x42, .heard = 0x42, .place = 0x00, .shift = 4, .sample = Z80SOUND_NONE, .dac = Z80SOUND_NONE,
			.byHand = true, .last = m->kind & COPY_B ? 0x80 : 0 };
	}
	if (m->kind & COPY_A) {  // (its samples are in the Z80's program)
		wires = (struct Z80SoundWires) { .chip = 0x00, .latch = 0x80, .heard = Z80SOUND_NONE, .place = Z80SOUND_NONE, .sample = Z80SOUND_NONE,
			.dac = 0x82, .swapped = true };
	}
	wires.one = true, wires.fm = 0.15, wires.voice = 0.1, wires.hertz = Z80SOUND_HERTZ;
	z80SoundLoad(&wires, samples, BASE_HERTZ, sampleTicks());
	arcZ80Map(&z80SoundBus, 0x0000, 0xEFFF, sound->data, NULL);
	arcZ80Map(&z80SoundBus, 0xF000, 0xFFFF, board.soundRam, board.soundRam);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clockSet();
	bankSet();
	arcNecPower(&board.cpu, &bus);
	board.cpu.event = INT64_MAX;
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
	z80SoundPower(sampleTicks());
}

// From one blank's start to the next
static void frame(void) {
	clockSet();
	if (hw.machine->kind & COPY) {
		board.cpu.irq |= !board.late;
	} else if (!board.late) {
		arcNecPin(&board.cpu, 0, true);
		arcNecPin(&board.cpu, 0, false);
	}
	board.late = 0;
	for (uint32_t at = sampleTicks(); arcMameLike && at < TICKS_FRAME; at += sampleTicks()) {
		arcNecRun(&board.cpu, &bus, arcCycles(&board.clock, at));  // (MAME's turns end here too, which costs what cpunec.inc says)
	}
	arcNecRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	z80SoundFrame(TICKS_FRAME);
	arcNecFrame(&board.cpu, &bus, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard m90Board = { "Irem's M90, M97 and M99", load, unload, power, frame, mode };
