/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/namcos86.cpp, namcos86_v.cpp and sound/n63701x.cpp (BSD-3-Clause). */

// Namco's System 86: two 6809s, and a 63701 that plays a YM2151 and the eight voices of the CUS30. Four maps and the sprites are in front of each other as
// the program likes. An expansion board adds more banks of the program and a second 63701, which plays recorded sounds from ROMs of its own.

#include "namcos86.h"
#include "cus4x.h"
#include "namcosprites.h"
#include "turns.h"
#include "../cpu6801.h"
#include "../cpu6809.h"
#include "../tiles.h"
#include "../wsg8.h"
#include "../ym2151.h"

#include <stdio.h>
#include <string.h>

enum { MAIN, SECOND, OTHER, CPUS };
enum {
	DOTS = 6144000, LINE = 384, LINES = 264, FRAME = LINE * LINES, WIDTH = 288, HEIGHT = 224, COLUMN = 67, SEEN = 16,  // the first column and line seen
	UNITS = 5, FRAME_UNITS = FRAME * UNITS, CYCLE = 4 * UNITS, CYCLES = FRAME / 4,                   // units (turns.h) to a dot
	FM_HERTZ = 3579545,
	SAMPLE = DOTS / WSG8_RATE, SAMPLES = FRAME / SAMPLE,                                            // dots to a sample
	SAID_RATE = 6000, SAID = DOTS / SAID_RATE, SAIDS = FRAME / SAID,                                // the same of the recorded ones
	SLICE = 4 * CYCLE, MIXED = DOTS / 50 * UNITS,                    // MAME: the longest turn, and when it mixes its sound
	PATIENCE = 182,                                                  // the dog's: blanks in three seconds
	MAPS = 2, SHARED = 0x1800, OWN = 0xC00, BANK = 0x2000, PENS = 4096, TILES_FROM = 0x1400,        // TILES_FROM: the PROM with the tiles' upper bits
	SPEAKERS = 2,
};
enum Place { NONE, MAP_A, MAP_B, SHARING, SPRITES, BANKED };         // what is at 2000h bytes each of the second one's memory
static const struct Machine {
	char name[12];
	uint8_t second[4];             // from 0000, 2000, 4000 and 6000 on: the shared memory has the sprites' behind it
	uint16_t dog, ack, bank;       // what it writes to for the dog, for its interrupt and for its banks
	uint16_t ports;                // where the 63701 has the YM2151 and, 20h and 30h further on, the sticks and the switches
	struct { uint16_t start, size, from; } rom[2];   // and its ROM
	bool expanded;
} machines[] = {
	{ "hopmappy", { NONE, NONE, NONE, NONE }, 0x9000, 0x9400, 0, 0x2000, { { 0x8000, 0x4000, 0 } }, false },
	{ "roishtar", { SHARING, NONE, MAP_B, MAP_A }, 0xA000, 0xB000, 0, 0x6000, { { 0x8000, 0x4000, 0x4000 }, { 0x2000, 0x2000, 0x2000 } }, false },
	{ "genpeitd", { MAP_A, MAP_B, SHARING, NONE }, 0xB000, 0x8800, 0, 0x2800, { { 0x4000, 0x8000, 0 } }, true },
	{ "rthunder", { SHARING, MAP_A, MAP_B, BANKED }, 0x8000, 0x8800, 0xD803, 0x2000, { { 0x4000, 0x8000, 0 } }, true },
	{ "wndrmomo", { NONE, SHARING, MAP_A, MAP_B }, 0xC000, 0xC800, 0, 0x3800, { { 0x4000, 0x8000, 0 } }, true },
};

static struct {
	struct Arc6809 cpus[2];
	struct Arc6801 other;
	int64_t at[CPUS];              // the same clocks, as if they ran at their own pace
	struct Later later;
	struct Wsg8 wsg;
	struct Ym2151 fm;
	struct ArcClock fmClock;
	struct Cus4x maps[MAPS];
	struct NamcoSprites sprites;
	int64_t mixes;                 // when MAME's sound comes next
	uint64_t mixedPart;            // (what is left of the time to it below a unit)
	int64_t said;                  // how far the recorded sounds have got, in samples
	struct Speaker {
		uint32_t place;            // in its ROM of 64 KiB
		uint8_t chosen, base, loud, playing, quiet, spare[3];
	} speakers[SPEAKERS];
	uint8_t shared[SHARED], own[OWN];
	uint8_t bank, secondBank, tileBank, back;
	uint8_t kicks, quiet, kicked, late;
} board;
static struct {
	const struct Machine* m;
	const uint8_t *roms[2], *banks, *said, *upper;
	uint32_t bankCount, saidSize;
	const uint32_t *in[3], *switches[2];
	struct Cus4xView maps[MAPS];
	struct NamcoSpritesView sprites;
	uint32_t colors[PENS];
	int64_t hair;
	struct Turns turns;
	struct Wsg8Wiring waves;
} hw;
static struct Arc6809Bus buses[2];
static struct Arc6801Bus otherBus;
static struct ArcStream voices, tones, recordings;
static unsigned running;           // which processor

static int64_t units(void) {       // when the instruction began
	return running == OTHER ? board.other.clock * CYCLE : board.cpus[running].clock * CYCLE * 100 / arcCpuPercent;
}

static int64_t dotsNow(void) {
	int64_t const at = units() / UNITS;
	return at < 0 ? 0 : at > FRAME ? FRAME : at;
}

// --- Sound ---

static void voicesTo(int64_t dots) {
	wsg8To(&board.wsg, &hw.waves, dots / SAMPLE, &voices);
}

static uint8_t voicesRead(uint16_t at) {
	voicesTo(dotsNow());
	return wsg8Read(&board.wsg, &hw.waves, at);
}

static void voicesWrite(uint16_t at, uint8_t data) {
	if (wsg8Heard(&hw.waves, at & 0x3FF)) {
		voicesTo(dotsNow());
	}
	wsg8Write(&board.wsg, &hw.waves, at, data);
}

static int32_t say(struct Speaker* s) {                 // one sample
	static const uint16_t levels[4] = { 26, 84, 200, 258 };
	if (!s->playing || s->quiet) {
		s->quiet -= s->quiet && s->playing;
		return 0;
	}
	const uint8_t* const rom = &hw.said[((uint32_t) s->base << 16) % hw.saidSize];
	uint8_t const data = rom[s->place++ & 0xFFFF];
	if (data == 0xFF) {
		s->playing = 0;
		return 0;
	}
	if (data == 0) {                                    // then follows how long it is silent
		s->quiet = rom[s->place++ & 0xFFFF];
		return 0;
	}
	return levels[s->loud] * (data - 0x80);
}

static void sayTo(int64_t dots) {
	for (int64_t const until = dots / SAID; board.said < until; board.said++) {
		int32_t const sum = say(&board.speakers[0]) + say(&board.speakers[1]);
		arcStreamAdd(&recordings, sum, sum);
	}
}

static void speakerWrite(unsigned at, uint8_t data) {
	struct Speaker* const s = &board.speakers[at >> 1];
	if (at & 1) {
		s->chosen = data;
	} else if (s->chosen & 0x1F) {
		sayTo(dotsNow());
		const uint8_t* const entry = &hw.said[(((uint32_t) (s->chosen >> 5) << 16) + 2 * ((s->chosen & 0x1Fu) - 1)) % hw.saidSize];
		s->playing = 1, s->base = s->chosen >> 5, s->place = (uint32_t) entry[0] << 8 | entry[1], s->loud = data >> 6, s->quiet = 0;
	}
}

// --- The two 6809s' bus ---

static void banksSet(void) {
	arc6809Map(&buses[MAIN], 0x6000, 0x7FFF, hw.banks + board.bank % hw.bankCount * BANK, NULL);
	if (hw.m->bank) {
		arc6809Map(&buses[SECOND], 0x6000, 0x7FFF, hw.roms[SECOND] + (board.secondBank & 3) * BANK, NULL);
	}
}

static void late(unsigned which) {                      // an interrupt's line is let go of, once the others have come as far
	laterAdd(&board.later, units(), which, 0);
	arc6809Stop();
}

static void kick(unsigned which) {                      // (both have to)
	board.kicks |= (uint8_t) (1 << which);
	if (board.kicks == 3) {
		board.kicks = 0, board.quiet = 0, board.kicked = 1;
	}
}

static uint8_t mainRead(uint16_t at) {
	return at >> 10 == 0x4000 >> 10 ? voicesRead(at) : 0;
}

static void mainWrite(uint16_t at, uint8_t data) {
	switch (at >> 10) {
	case 0x4000 >> 10: voicesWrite(at, data); break;
	case 0x5C00 >> 10: namcoSpritesWrite(&board.sprites, at & 0x7FF, data); break;
	case 0x8400 >> 10:
		if (at == 0x8400) {
			late(MAIN);
		}
		break;
	case 0x8800 >> 10: case 0x8C00 >> 10: board.tileBank = at >> 10 & 1; break;
	case 0x9000 >> 10: case 0x9400 >> 10:
		if ((at & 0x3FB) < 3) {
			cus4xMove(&board.maps[at >> 10 & 1], at >> 2 & 1, at & 3, data);
		} else if (at == 0x9003 && !hw.m->expanded) {
			board.bank = data & 3;
			banksSet();
		}
		break;
	default:
		if (at == 0x8000) {
			kick(MAIN);
		} else if (at == 0xA000) {
			board.back = data;
		} else if (at >> 13 == 3 && hw.m->expanded && at < 0x6800) {
			speakerWrite(at >> 9 & 3, data);
		} else if (at >> 13 == 3 && hw.m->expanded && at < 0x6A00) {
			board.bank = data & 0x1F;
			banksSet();
		}
		break;
	}
}

static uint8_t secondRead(uint16_t at) {
	(void) at;
	return 0;
}

static void secondWrite(uint16_t at, uint8_t data) {
	if (at < 0x8000 && hw.m->second[at >> 13] == SHARING) {   // (the sprites' last page)
		namcoSpritesWrite(&board.sprites, at & 0x7FF, data);
	} else if (at == hw.m->dog) {
		kick(SECOND);
	} else if (at == hw.m->ack) {
		late(SECOND);
	} else if (hw.m->bank && at == hw.m->bank) {
		board.secondBank = data & 3;
		banksSet();
	}
}

// --- The 63701's bus ---

static int64_t fmNow(void) {
	return arcCycles(&board.fmClock, (uint64_t) dotsNow());
}

static uint8_t switches(unsigned odd) {                 // every other one of both rows
	uint8_t value = 0;
	for (unsigned i = 0; i < 4; i++) {
		value |= (uint8_t) ((*hw.switches[0] >> (2 * i + odd) & 1) << (4 + i) | (*hw.switches[1] >> (2 * i + odd) & 1) << i);
	}
	return value;
}

static uint8_t otherRead(uint16_t at) {
	if (at >> 10 == 0x1000 >> 10) {
		return voicesRead(at);
	}
	if (at >= 0x1400 && at < 0x2000) {
		return board.own[at - 0x1400];
	}
	switch (at - hw.m->ports) {
	case 0x00: case 0x01: return ym2151Read(&board.fm, at & 1, fmNow());
	case 0x20: case 0x21: return (uint8_t) *hw.in[at & 1];
	case 0x30: case 0x31: return switches(at & 1);
	default: return 0;
	}
}

static void otherWrite(uint16_t at, uint8_t data) {
	if (at >> 10 == 0x1000 >> 10) {
		voicesWrite(at, data);
	} else if (at >= 0x1400 && at < 0x2000) {
		board.own[at - 0x1400] = data;
	} else if (at >> 1 == hw.m->ports >> 1) {
		ym2151To(&board.fm, fmNow(), &tones);
		ym2151Write(&board.fm, at & 1, data);
	}
}

static uint8_t portIn(unsigned which) {
	return which ? 0xFF : (uint8_t) *hw.in[2];
}

static void portOut(unsigned which, uint8_t data, uint8_t driven) {
	(void) driven;
	if (which == 0) {
		arcCoinLocks(3, data & 1 ? 3 : 0);
	}
}

// --- The picture ---

static uint16_t dots[WIDTH * HEIGHT], fronts[WIDTH * HEIGHT];
static uint8_t layers[WIDTH * HEIGHT];                  // which map each dot is of, by how far to the front it is
static struct ArcCanvas canvas = { dots, WIDTH, HEIGHT, 0, 0, 0, 0 }, front = { fronts, WIDTH, HEIGHT, 0, 0, 0, 0 };

static uint32_t tileOfA(unsigned map, uint32_t tile) {
	return (tile & 0xFF) | (hw.upper[map << 4 | (tile >> 8 & 3) << 2] >> 1 & 7u) << 8 | (uint32_t) board.tileBank << 11;
}

static uint32_t tileOfB(unsigned map, uint32_t tile) {
	return (tile & 0xFF) | (hw.upper[map << 4 | (tile >> 8 & 3)] >> 5 & 7u) << 8;
}

static uint32_t shapeOf(uint32_t tile, unsigned bank) {
	uint32_t const each = hw.sprites.tiles.count / 8;
	return (tile & (each - 1)) + bank * each;
}

static void show(void) {
	bool const turned = namcoSpritesTurned(&board.sprites);
	arcCanvasStart(&canvas, (uint16_t) (8 * board.back + 7));
	memset(layers, 0, sizeof(layers));
	for (unsigned layer = 0; layer < 8; layer++) {
		for (unsigned i = 4; i-- > 0;) {
			const struct Cus4x* const c = &board.maps[i >> 1];
			if ((c->x[i & 1] >> 9 & 7) != layer) {
				continue;
			}
			arcCanvasStart(&front, ARC_CLEAR);
			cus4xDraw(&front, c, &hw.maps[i >> 1], i & 1, false, turned);
			for (unsigned at = 0; at < WIDTH * HEIGHT; at++) {
				bool const clear = fronts[at] == ARC_CLEAR;
				dots[at] = clear ? dots[at] : fronts[at], layers[at] = clear ? layers[at] : (uint8_t) layer;
			}
		}
	}
	namcoSpritesDraw(&canvas, layers, &board.sprites, &hw.sprites);
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Turns ---

static const uint8_t scenes[3] = { 24, 40, 0 };         // MAME: its screen's line 0, and the blank's end
static unsigned scene;

static int64_t sceneAt(void) {
	return scenes[scene] ? scenes[scene] * (int64_t) LINE * UNITS - hw.hair : INT64_MAX;
}

static int64_t next(void) {
	int64_t const first = laterNext(&board.later), second = sceneAt() < board.mixes ? sceneAt() : board.mixes;
	return first < second ? first : second;
}

static void happen(int64_t until) {
	struct LaterOne one;
	for (int64_t at = next(); at <= until; at = next()) {
		if (laterTake(&board.later, at, &one)) {
			board.cpus[one.what & 1].irq = 0;
		} else if (sceneAt() <= at) {
			scene++;
		} else {
			board.mixes += turnsMixed(DOTS * (int64_t) UNITS, &board.mixedPart);
		}
	}
}

static void run6809(unsigned which, int64_t until) {
	running = which;
	struct Arc6809* const cpu = &board.cpus[which];
	arc6809Run(cpu, &buses[which], (until * arcCpuPercent + 99) / 100);
	board.at[which] = arcCpuPercent == 100 ? cpu->clock : (cpu->clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}

static void runMain(int64_t until) {
	run6809(MAIN, until);
}

static void runSecond(int64_t until) {
	run6809(SECOND, until);
}

static void runOther(int64_t until) {                   // (it plays the music by its own clock)
	running = OTHER;
	arc6801Run(&board.other, &otherBus, until);
	board.at[OTHER] = board.other.clock;
}

// --- The board ---

static void fmClockSet(void) {
	board.fmClock.hertz = FM_HERTZ, board.fmClock.base = DOTS;
}

static void loadedState(void) {
	for (unsigned i = 0; i < 2; i++) {
		arc6809Loaded(&board.cpus[i]);
		board.at[i] = board.cpus[i].clock;
	}
	arc6801Loaded(&board.other);
	board.at[OTHER] = board.other.clock;
	laterLoaded(&board.later);
	wsg8Loaded(&board.wsg);
	ym2151Loaded(&board.fm);
	fmClockSet();
	board.fmClock.rest %= board.fmClock.base;
	arcStreamLoaded(&voices);
	arcStreamLoaded(&tones);
	arcStreamLoaded(&recordings);
	board.mixes = board.mixes < 0 || board.mixes > MIXED ? MIXED : board.mixes;
	board.mixedPart &= UINT32_MAX;
	board.said = 0;
	for (unsigned i = 0; i < SPEAKERS; i++) {
		board.speakers[i].loud &= 3, board.speakers[i].base &= 7, board.speakers[i].playing &= 1;
	}
	board.bank &= 0x1F, board.secondBank &= 3, board.tileBank &= 1, board.kicks &= 3, board.kicked &= 1, board.late &= 1;
	banksSet();
}

static void unload(void) {
	arcTilesFree(&hw.maps[0].tiles[0]);
	arcTilesFree(&hw.maps[1].tiles[0]);
	arcTilesFree(&hw.sprites.tiles);
}

// The first two thirds of a map's ROMs have two planes in one, half a byte each; the third plane is the other way round
static bool mapLoad(struct ArcTiles* to, struct ArcMemory* from) {
	uint32_t const third = from->size / 3;
	static uint8_t packed[0x10000];
	if (2 * third > sizeof(packed)) {
		return false;
	}
	memcpy(packed, from->data, 2 * third);
	for (uint32_t i = 0; i < third; i++) {
		uint8_t const a = packed[2 * i], b = packed[2 * i + 1];
		from->data[i] = (uint8_t) (a << 4 | (b & 15)), from->data[third + i] = (uint8_t) ((a & 0xF0) | b >> 4);
		from->data[2 * third + i] ^= 0xFF;
	}
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 3, .count = third / 8, .step = 64, .plane = { 2 * third * 8, third * 8, 0 } };
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = i, l.y[i] = 8 * i;
	}
	return arcTilesLoad(to, from, &l);
}

static bool tilesLoad(void) {
	struct ArcMemory *const a = arcMemory("tiles_0"), *const b = arcMemory("tiles_1"), *const sprites = arcMemory("sprites");
	if (!a || !b || !sprites || !mapLoad(&hw.maps[0].tiles[0], a) || !mapLoad(&hw.maps[1].tiles[0], b)) {
		return false;
	}
	for (unsigned i = 0; i < MAPS; i++) {
		hw.maps[i].tiles[1] = hw.maps[i].tiles[0];       // (both maps of a chip have the same ones)
	}
	struct ArcLayout s = { .width = 32, .height = 32, .planes = 4, .count = sprites->size / 512, .step = 4096, .plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < 32; i++) {
		s.x[i] = (i & 15) * 4 + (i >> 4) * 1024, s.y[i] = (i & 15) * 64 + (i >> 4) * 2048;
	}
	return arcTilesLoad(&hw.sprites.tiles, sprites, &s);
}

static void colorsLoad(const uint8_t* p) {
	uint8_t levels[1][256];
	struct ArcWire const wire = { 4, { 2200, 1000, 470, 220 }, 0, 0 };
	arcWires(&wire, 1, levels);
	for (unsigned i = 0; i < PENS; i++) {
		unsigned const color = p[0x400 + i] + (i < PENS / 2 ? 0 : 0x100);
		hw.colors[i] = (uint32_t) levels[0][p[color] & 15] << 16 | (uint32_t) levels[0][p[color] >> 4] << 8 | levels[0][p[0x200 + color] & 15];
	}
}

static void secondMap(void) {                           // the second one's memory
	struct Arc6809Bus* const bus = &buses[SECOND];
	for (unsigned i = 0; i < 4; i++) {
		uint16_t const at = (uint16_t) (i * 0x2000);
		switch (hw.m->second[i]) {
		case MAP_A: case MAP_B: {
			uint8_t* const map = board.maps[hw.m->second[i] - MAP_A].ram;
			arc6809Map(bus, at, at + 0x1FFF, map, map);
			break;
		}
		case SHARING:
			arc6809Map(bus, at, at + 0x17FF, board.shared, board.shared);
			arc6809Map(bus, at + 0x1800, at + 0x1FFF, board.sprites.ram, board.sprites.ram);
			arc6809Map(bus, at + 0x1F00, at + 0x1FFF, board.sprites.ram + 0x700, NULL);
			break;
		default: break;
		}
	}
	arc6809Map(bus, 0x8000, 0xFFFF, hw.roms[SECOND] + 0x8000, NULL);
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	memset(&hw, 0, sizeof(hw));
	memset(buses, 0, sizeof(buses));
	memset(&otherBus, 0, sizeof(otherBus));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.m = strcmp(set->machine, machines[i].name) ? hw.m : &machines[i];
	}
	const struct ArcMemory *const main = arcMemory("cpu1"), *const second = arcMemory("cpu2"), *const inside = arcMemory("mcu"), *const outside = arcMemory("mcusub");
	const struct ArcMemory *const p = arcMemory("proms"), *const banks = arcMemory("bankeddata"), *const said = arcMemory("namco2");
	bool fine = hw.m && main && main->size >= 0x10000 && second && second->size >= 0x10000 && inside && outside && outside->size >= 0x4000 && p && p->size >= TILES_FROM + 0x20;
	fine = fine && (!hw.m->expanded || (banks && banks->size >= BANK && said && said->size >= 0x10000 && outside->size >= 0x8000));
	fine = fine && (hw.m->rom[0].from + hw.m->rom[0].size <= outside->size);
	if (!fine || !tilesLoad()) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		unload();
		return false;
	}
	colorsLoad(p->data);
	hw.upper = p->data + TILES_FROM;
	hw.roms[MAIN] = main->data, hw.roms[SECOND] = second->data;
	hw.banks = hw.m->expanded ? banks->data : main->data, hw.bankCount = hw.m->expanded ? banks->size / BANK : 4;
	hw.said = hw.m->expanded ? said->data : NULL, hw.saidSize = hw.m->expanded ? said->size & ~0xFFFFu : 0;
	hw.in[0] = arcPort("IN0"), hw.in[1] = arcPort("IN1"), hw.in[2] = arcPort("IN2");
	hw.switches[0] = arcPort("DSWA"), hw.switches[1] = arcPort("DSWB");

	struct Arc6809Bus* const bus = &buses[MAIN];
	bus->readOther = mainRead, bus->writeOther = mainWrite;
	arc6809Map(bus, 0x0000, 0x1FFF, board.maps[0].ram, board.maps[0].ram);
	arc6809Map(bus, 0x2000, 0x3FFF, board.maps[1].ram, board.maps[1].ram);
	arc6809Map(bus, 0x4400, 0x57FF, board.shared + 0x400, board.shared + 0x400);
	arc6809Map(bus, 0x5800, 0x5BFF, board.sprites.ram, board.sprites.ram);
	arc6809Map(bus, 0x5C00, 0x5FFF, board.sprites.ram + 0x400, NULL);
	arc6809Map(bus, 0x8000, 0xFFFF, hw.roms[MAIN] + 0x8000, NULL);
	buses[SECOND].readOther = secondRead, buses[SECOND].writeOther = secondWrite;
	secondMap();
	otherBus.kind = ARC_63701, otherBus.program = inside->data, otherBus.size = inside->size;
	otherBus.read = otherRead, otherBus.write = otherWrite, otherBus.in = portIn, otherBus.out = portOut;
	for (unsigned part = 0; part < 2; part++) {
		for (unsigned i = 0; i < hw.m->rom[part].size >> 8; i++) {
			otherBus.pages[(hw.m->rom[part].start >> 8) + i] = outside->data + hw.m->rom[part].from + (i << 8);
		}
	}
	for (unsigned i = 0; i < MAPS; i++) {
		struct Cus4xView* const v = &hw.maps[i];
		v->tile = i ? tileOfB : tileOfA;
		v->left = i ? 46 : 47, v->turnedLeft = 422, v->top = -9, v->turnedTop = 9, v->column = COLUMN, v->line = SEEN;
	}
	hw.sprites.tile = shapeOf, hw.sprites.base = PENS / 2, hw.sprites.column = COLUMN, hw.sprites.line = SEEN;
	hw.hair = arcMameLike;
	hw.turns.cpus[MAIN] = (struct TurnsCpu) { runMain, &board.at[MAIN], CYCLE, NULL, 0 };
	hw.turns.cpus[SECOND] = (struct TurnsCpu) { runSecond, &board.at[SECOND], CYCLE, NULL, 0 };
	hw.turns.cpus[OTHER] = (struct TurnsCpu) { runOther, &board.at[OTHER], CYCLE, NULL, 0 };
	hw.turns.count = CPUS, hw.turns.longest = SLICE, hw.turns.next = next, hw.turns.happen = happen;

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) DOTS / FRAME, arcOutput.soundRate = WSG8_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.shared, SHARED, 0x4000 };
	arcWatched[0] = (struct ArcWork) { board.maps[0].ram, CUS4X_RAM, 0x0000 };
	arcWatched[1] = (struct ArcWork) { board.maps[1].ram, CUS4X_RAM, 0x2000 };
	arcWatched[2] = (struct ArcWork) { board.shared + 0x400, SHARED - 0x400, 0x4400 };
	arcWatched[3] = (struct ArcWork) { board.sprites.ram, NAMCO_SPRITES_RAM, 0x5800 };
	arcWatched[4] = (struct ArcWork) { board.wsg.ram, WSG8_RAM, 0x4000 };
	arcStatePart(&board, sizeof(board), loadedState);
	arcStreamPart(&voices);
	arcStreamPart(&tones);
	arcStreamPart(&recordings);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	fmClockSet();
	banksSet();
	for (unsigned i = 0; i < 2; i++) {
		running = i;
		arc6809Power(&board.cpus[i], &buses[i]);
	}
	running = OTHER;
	arc6801Power(&board.other, &otherBus);
	wsg8Power(&board.wsg);
	ym2151Power(&board.fm);
	arcStreamSet(&voices, WSG8_RATE, arcOutput.soundRate, 0.5);
	arcStreamSet(&tones, (double) FM_HERTZ / YM2151_SAMPLE, arcOutput.soundRate, 0.6);
	arcStreamSet(&recordings, SAID_RATE, arcOutput.soundRate, 1.0);
	board.mixes = MIXED;
	board.late = arcMameLike;                            // (MAME's screens start at a blank that nobody is told of)
}

static void blank(void) {
	if (board.kicked && ++board.quiet >= PATIENCE) {
		for (unsigned i = 0; i < 2; i++) {
			running = i;
			arc6809Reset(&board.cpus[i], &buses[i]);
		}
		running = OTHER;
		arc6801Reset(&board.other, &otherBus);
		ym2151Reset(&board.fm);
		board.quiet = board.kicked = 0;
		return;
	}
	namcoSpritesBlank(&board.sprites);
	board.cpus[MAIN].irq = board.cpus[SECOND].irq = 1;
	arc6801Once(&board.other);
}

static void frame(void) {
	if (!board.late) {
		blank();
	}
	int64_t const from = board.late ? 0 : -hw.hair;
	board.late = 0, scene = 0;
	turnsRun(&hw.turns, from, FRAME_UNITS - hw.hair);
	voicesTo(FRAME);
	ym2151To(&board.fm, arcCycles(&board.fmClock, FRAME), &tones);
	if (hw.said) {
		sayTo(FRAME);
	}
	show();

	static int32_t sums[2 * SAMPLES], both[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	memset(both, 0, sizeof(both));
	arcStreamMix(&voices, sums, SAMPLES);
	if (hw.said) {
		arcStreamMix(&recordings, sums, SAMPLES);
	}
	arcStreamMix(&tones, both, SAMPLES);
	for (unsigned i = 0; i < SAMPLES; i++) {             // (of the YM2151 only the right side is wired)
		sums[2 * i] += both[2 * i + 1], sums[2 * i + 1] += both[2 * i + 1];
	}
	arcSoundFinish(sums, SAMPLES);

	wsg8Frame(&board.wsg, SAMPLES);
	ym2151Frame(&board.fm, arcClockFrame(&board.fmClock, FRAME));
	board.said = 0;
	for (unsigned i = 0; i < 2; i++) {
		board.cpus[i].clock -= (int64_t) CYCLES * arcCpuPercent / 100;
	}
	arc6801Frame(&board.other, CYCLES);
	for (unsigned i = 0; i < CPUS; i++) {
		board.at[i] -= CYCLES;
	}
	laterFrame(&board.later, FRAME_UNITS);
	board.mixes -= FRAME_UNITS;
}

static void mode(void) {
}

const struct ArcBoard namcos86Board = { "Namco's System 86", load, unload, power, frame, mode };
