/* Copyright (c) Paul Hampson, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's technos/spdodgeb.cpp (BSD-3-Clause). */

// Technos' board of 1987 with a 6502: one map of tiles, sprites one or two blocks high, colors out of PROMs. A 63701 looks at the players' controls,
// and a 6809 plays a YM3812 and two MSM5205s.

#include "spdodgeb.h"

#include <stdio.h>
#include <string.h>

#include "../cpu6502.h"
#include "../cpu6801.h"
#include "../tiles.h"
#include "decosound.h"
#include "msmpair.h"

enum {
	CRYSTAL = 12000000, HERTZ = CRYSTAL / 6, OPL_HERTZ = CRYSTAL / 4, GUARD_TICKS = CRYSTAL / 1000000, VOICE_TICKS = CRYSTAL / 8000,
	LINES = 272, TICKS_LINE = 768, TICKS_FRAME = LINES * TICKS_LINE, WIDTH = 256, HEIGHT = 240, BLANK = (LINES - HEIGHT) * TICKS_LINE,
	RAM = 0x1000, OBJECTS = 0x100, MAP = 0x1000, MAP_AT = 0x2000, HUES = 0x400, PALETTES = 32, PENS = 16, ANSWERS = 5,
};
enum Port { IN, SWITCHES, P1, P2, MORE, PORTS };

static struct {
	struct Arc6502 cpu;
	struct Arc6801 guard;
	struct ArcClock clock;
	struct MsmPair voices;
	uint8_t ram[RAM], objects[OBJECTS], map[MAP];
	uint8_t guardRam[0x40];             // the upper part of what it has inside
	uint8_t answers[ANSWERS + 3];       // what the guard has found the controls to be
	uint8_t toGuard, scroll, control;
	uint8_t data[2], drives[2];         // the guard's ports 5 and 6
	uint8_t late;
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* program;
	struct ArcTiles tiles, sprites;
	uint32_t hues[HUES];
	unsigned drawn;                     // up to this line of the picture
} hw;
static struct Arc6502Bus bus;
static struct Arc6801Bus guardBus;
static uint8_t player[0x10000];
static uint16_t dots[WIDTH * HEIGHT], tilePens[PALETTES][PENS], spritePens[PALETTES][PENS];
static struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT, .right = WIDTH };

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, board.cpu.clock);
}

// --- The picture ---

static struct ArcCell cell(unsigned column, unsigned row) {
	unsigned const at = (column & 31) | row << 5 | (column & 32) << 5;
	uint8_t const more = board.map[MAP / 2 + at];
	return (struct ArcCell) { .tile = board.map[at] | (more & 31u) << 8, .pens = tilePens[more >> 5 | (board.control >> 4 & 3) << 3] };
}

static void objectsDraw(void) {
	enum { TALL = 0x80, NOT_MIRRORED = 0x40 };
	for (const uint8_t* s = board.objects; s < board.objects + OBJECTS; s += 4) {
		uint8_t const how = s[1];
		bool const tall = how & TALL;
		uint32_t const tile = (s[2] | (how & 7u) << 8) & ~(uint32_t) tall;
		const uint16_t* const pens = spritePens[(how >> 3 & 7) | (board.control >> 6) << 3];
		int const x = s[3] > 248 ? s[3] - 256 : s[3];
		int y = 240 - s[0];
		y += (tall ? y < 0 : y < -8) ? 256 : 0;
		if (tall) {
			arcDraw(&canvas, &hw.sprites, tile, pens, !(how & NOT_MIRRORED), false, x, y - 16);
		}
		arcDraw(&canvas, &hw.sprites, tile + tall, pens, !(how & NOT_MIRRORED), false, x, y);
	}
}

static void drawTo(unsigned line) {     // the picture up to that line, without it, with what is set now
	enum { TURNED = 1, SCROLL_HIGH = 4, AHEAD = 5 };
	unsigned const from = hw.drawn, to = line > HEIGHT ? HEIGHT : line;
	if (from >= to) {
		return;
	}
	hw.drawn = to;
	bool const turned = board.control & TURNED;
	canvas.top = (int) (turned ? HEIGHT - to : from), canvas.bottom = (int) (turned ? HEIGHT - from : to);
	arcMap(&canvas, &hw.tiles, 64, 32, (board.scroll | (board.control & SCROLL_HIGH) << 6) + AHEAD, 0, false, false, cell);
	objectsDraw();
	for (unsigned y = from; y < to; y++) {
		const uint16_t* const at = dots + (turned ? HEIGHT - 1 - y : y) * WIDTH;
		uint32_t* const out = arcPicture + y * WIDTH;
		for (unsigned x = 0; x < WIDTH; x++) {
			out[x] = hw.hues[at[turned ? WIDTH - 1 - x : x]];
		}
	}
}

// --- The 63701 ---

static void guardTo(uint64_t ticks) {
	arc6801Run(&board.guard, &guardBus, (int64_t) ticks / GUARD_TICKS);
}

static uint8_t portNow(unsigned n) {    // its ports 5 and 6
	return (uint8_t) ((*hw.port[n ? P2 : MORE] & ~(uint32_t) board.drives[n]) | (board.data[n] & board.drives[n]));
}

static uint8_t guardRead(uint16_t a) {
	switch (a) {
	case 0x15: return portNow(0);
	case 0x17: return portNow(1);
	case 0x8080: return board.toGuard;
	default: return a >= 0x100 && a < 0x140 ? board.guardRam[a - 0x100] : 0xFF;
	}
}

static void guardWrite(uint16_t a, uint8_t data) {
	if (a == 0x15) {
		board.data[0] = data;
	} else if (a == 0x16) {
		board.drives[1] = data;
	} else if (a == 0x17) {
		board.data[1] = data;
	} else if (a == 0x20) {
		board.drives[0] = data;
	} else if (a >= 0x100 && a < 0x140) {
		board.guardRam[a - 0x100] = data;
	} else if (a > 0x8080 && a <= 0x8080 + ANSWERS) {
		board.answers[a - 0x8081] = data;
	}
}

static uint8_t guardIn(unsigned port) {
	return port == 1 ? (uint8_t) *hw.port[P1] : 0xFF;
}

static void guardOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) port, (void) data, (void) driven;
}

static bool guardBusy(void) {           // its port 5's highest bit, which is 0 until it is first written
	return (board.data[0] | ~board.drives[0]) & 0x80 && (board.drives[0] || board.data[0]);
}

// --- The 6502's bus ---

static void bankMap(void) {
	enum { LOWER = 2 };
	arc6502Map(&bus, 0x4000, 0x7FFF, hw.program + (board.control & LOWER ? 0 : 0x4000), NULL);
}

static uint8_t readOther(uint16_t a) {
	enum { IN_BLANK = 1, BUSY = 2 };
	switch (a) {
	case 0x3000:
		guardTo(nowTicks());
		return (uint8_t) ((*hw.port[IN] & ~(uint32_t) (IN_BLANK | BUSY)) | (nowTicks() < BLANK ? IN_BLANK : 0) | (guardBusy() ? BUSY : 0));
	case 0x3001: return (uint8_t) *hw.port[SWITCHES];
	case 0x3801: case 0x3802: case 0x3803: case 0x3804: case 0x3805:
		guardTo(nowTicks());
		return board.answers[a - 0x3801];
	default: return 0;
	}
}

static void writeOther(uint16_t a, uint8_t data) {
	switch (a) {
	case 0x3002: decoSoundLatch(nowTicks(), data); break;
	case 0x3004: board.scroll = data; break;
	case 0x3005:
		guardTo(nowTicks());
		arc6801Nmi(&board.guard);
		break;
	case 0x3006:
		board.control = data;
		bankMap();
		break;
	case 0x3800:
		guardTo(nowTicks());
		board.toGuard = data;
		break;
	default: break;
	}
}

static void taken(void) {
	board.cpu.cpu.irq = 0;
}

static void voiceWrite(uint32_t address, uint8_t data) {
	msmPairWrite(&board.voices, decoSoundNow(), address & 7, data);
}

static const struct DecoPlace places[] = { { 0x1000, 0x1000, DECO_LATCH }, { 0x2800, 0x2801, DECO_OPL }, { 0x3800, 0x3807, DECO_BOARD } };
static const struct DecoSound sounds = { .cpu = DECO_6809, .hertz = CRYSTAL / 8, .programFrom = 0x8000, .ramSize = 0x1000, .places = places,
	.count = sizeof(places) / sizeof(places[0]), .opl = OPL_HERTZ, .opl2 = true, .oplGain = 1.0, .oplAsks = true, .latchIrq = true, .chipsFast = true, .write = voiceWrite };

// --- Loading ---

static bool tilesLoad(void) {
	const struct ArcMemory *const tiles = arcMemory("text"), *const sprites = arcMemory("sprites");
	if (!tiles || !sprites) {
		return false;
	}
	uint32_t const half = (uint32_t) (sprites->size / 2) * 8;
	struct ArcLayout tile = { .width = 8, .height = 8, .planes = 4, .step = 32 * 8, .count = (uint32_t) (tiles->size / 32), .plane = { 0, 2, 4, 6 } };
	struct ArcLayout sprite = { .width = 16, .height = 16, .planes = 4, .step = 64 * 8, .count = half / (64 * 8), .plane = { half, half + 4, 0, 4 } };
	for (unsigned i = 0; i < 16; i++) {
		tile.x[i % 8] = i % 8 / 2 * 64 + 1 - i % 2, tile.y[i % 8] = i % 8 * 8;
		sprite.x[i] = i / 4 * 128 + 3 - i % 4, sprite.y[i] = i * 8;
	}
	return arcTilesLoad(&hw.tiles, tiles, &tile) && arcTilesLoad(&hw.sprites, sprites, &sprite);
}

static void huesMake(const uint8_t* proms) {
	static const uint8_t bright[16] = { 0x00, 0x0E, 0x1F, 0x2D, 0x43, 0x51, 0x62, 0x70, 0x8F, 0x9D, 0xAE, 0xBC, 0xD2, 0xE0, 0xF1, 0xFF };
	for (unsigned i = 0; i < HUES; i++) {
		hw.hues[i] = (uint32_t) bright[proms[i] & 15] << 16 | (uint32_t) bright[proms[i] >> 4] << 8 | bright[proms[HUES + i] & 15];
	}
	for (unsigned i = 0; i < PALETTES * PENS; i++) {
		tilePens[i / PENS][i % PENS] = (uint16_t) i;
		spritePens[i / PENS][i % PENS] = i % PENS ? (uint16_t) (HUES / 2 + i) : ARC_CLEAR;
	}
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = CRYSTAL;
}

static void stateLoaded(void) {
	arc6502Loaded(&board.cpu);
	arc6801Loaded(&board.guard);
	msmPairLoaded(&board.voices);
	clocksSet();
	board.clock.rest %= CRYSTAL;
	bankMap();
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	enum { GUARD = 0x4000, PLAYER = 0x8000, SAMPLES = 0x10000 };
	static const char* const tags[PORTS] = { "IN0", "DSW", "P1", "P2", "IN1" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const guard = arcMemory("mcu"), *const samples = arcMemory("adpcm"),
		*const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x10000 || !sound || sound->size < PLAYER || !guard || guard->size < GUARD || !samples || samples->size < 2 * SAMPLES
		|| !proms || proms->size < 2 * HUES || !tilesLoad()) {
		unload();
		snprintf(problem, size, "the set lacks a ROM");
		return false;
	}
	hw.program = program->data;
	huesMake(proms->data);
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	arc6502Map(&bus, 0x0000, RAM - 1, board.ram, board.ram);
	arc6502Map(&bus, RAM, RAM + OBJECTS - 1, NULL, board.objects);
	arc6502Map(&bus, MAP_AT, MAP_AT + MAP - 1, board.map, board.map);
	arc6502Map(&bus, 0x8000, 0xFFFF, program->data + 0x8000, NULL);
	guardBus = (struct Arc6801Bus) { .kind = ARC_63701, .program = guard->data, .size = GUARD, .read = guardRead, .write = guardWrite, .in = guardIn, .out = guardOut };

	memcpy(player + sizeof(player) - PLAYER, sound->data, PLAYER);
	struct DecoSound with = sounds;
	with.program = player;
	decoSoundLoad(&with, CRYSTAL);
	msmPairLoad(&(struct MsmPairWiring) { { samples->data, samples->data + SAMPLES }, { SAMPLES, SAMPLES }, VOICE_TICKS, 0.50 });
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = (double) CRYSTAL / TICKS_FRAME;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0 };
	arcWatched[1] = (struct ArcWork) { board.objects, OBJECTS, RAM };
	arcWatched[2] = (struct ArcWork) { board.map, MAP, MAP_AT };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	board.control = 2;                  // (the lower bank)
	bankMap();
	arc6502Power(&board.cpu, &bus);
	board.cpu.event = INT64_MAX;
	arc6801Power(&board.guard, &guardBus);
	decoSoundPower();
	msmPairPower(&board.voices, CRYSTAL, false);
	board.late = arcMameLike;           // (MAME's counter of lines starts with the first picture, after the blank that it begins in)
}

// From one blank's start to the next. An interrupt every eight lines lets the program divide the picture into strips, of which one that it sets up now is
// shown some 16 lines later.
static void frame(void) {
	enum { NMI_LINE = 256, EACH = 8, LATER = 17 };
	clocksSet();
	hw.drawn = 0;
	for (unsigned i = 0; i < LINES; i++) {
		unsigned const line = (i + HEIGHT) % LINES;
		board.late = board.late && line;
		if (!board.late && line == NMI_LINE) {
			board.cpu.cpu.nmi = true;
		} else if (!board.late && line % EACH == 0) {
			board.cpu.cpu.irq = 1;
			if (line < HEIGHT) {
				drawTo(line + LATER);
			}
		}
		uint64_t const to = (uint64_t) (i + 1) * TICKS_LINE;
		arc6502Run(&board.cpu, &bus, arcCycles(&board.clock, to));
		guardTo(to);
		decoSoundTo(to);
	}
	drawTo(HEIGHT);
	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const n = decoSoundFrame(TICKS_FRAME, sums);
	msmPairFrame(&board.voices, TICKS_FRAME, sums, n);
	arcSoundFinish(sums, n);
	arc6502Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	board.cpu.event = INT64_MAX;
	arc6801Frame(&board.guard, TICKS_FRAME / GUARD_TICKS);
}

static void mode(void) {
}

const struct ArcBoard spdodgebBoard = { "Technos' 6502 board of 1987", load, unload, power, frame, mode };
