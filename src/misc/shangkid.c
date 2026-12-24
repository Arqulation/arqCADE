/* Copyright (c) Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/shangkid.cpp and shangkid_v.cpp (BSD-3-Clause). */

// Taiyo's boards of 1984 and 1985. The first has one Z80 and a PSG; the others have three Z80s: the game's, one that shares its memories, makes the list of
// objects and plays the PSG, and one that plays recordings on a DAC when the PSG's ports tell it to. Their objects can be made smaller.

#include "shangkid.h"
#include "../dac.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 60, WIDTH = 288, HEIGHT = 224, SLICE = 64,       // cycles that the two Z80s with the same memory are apart at most
	RAM = 0x2000, OBJECTS = 0x1E00, MAP = 0x1000, SOUND_RAM = 0x800, COLORS = 0x100, FIRST_COLORS = 0x20, DAC_STEPS = 64, BANK = 0x10000,
};
enum Kind { SKI, HERO, KID };
enum Port { DSW, SYSTEM, P2, P1, PORTS };
enum Latch { HELPER_ON = 1, SOUND_ON = 2, IRQS = 4, HELPER_IRQS = 8, NMIS = 0x10, HELPER_NMIS = 0x20, PROGRAM_BANK = 0x80 };

static struct {
	struct ArcZ80 cpu, helper, sound;
	struct ArcClock stepClock;
	struct Psg psg;
	struct ArcDac dac;
	uint8_t ram[RAM], map[MAP], objects[MAP], soundRam[SOUND_RAM];
	uint8_t latch;                                 // enum Latch; the first board's bit 0 is its interrupt's
	uint8_t nmi[2];                                // the lines of the first two Z80s, which stay on until the latch takes them off
	uint8_t view[3];                               // across, turned, down
	uint8_t command, soundBank, late;
	uint8_t spare[7];
} board;
static struct {
	enum Kind kind;
	int32_t frame;                                 // a Z80's cycles
	const uint32_t* port[PORTS];
	const uint8_t *program, *sound, *behind;       // the last: which of the map's colors are in front of the objects
	struct ArcTiles tiles, objects[4];
	uint32_t colors[COLORS];
	uint8_t pens[2][64];                           // the first board's: the color of each pen, of the map's and of the objects'
} hw;
static struct ArcZ80Bus bus, helperBus, soundBus;
static struct ArcStream notes, voice;

// --- The sound ---

static void psgOut(unsigned port, uint8_t data);
static struct PsgWiring wiring;

static void soundTo(int64_t now) {
	if (hw.kind != SKI) {
		arcZ80Run(&board.sound, &soundBus, now);
	}
}

static void soundBankSet(void) {
	arcZ80Map(&soundBus, 0x0000, 0xDFFF, hw.sound + (hw.kind == KID ? board.soundBank * BANK : 0), NULL);
}

static void notesTo(int64_t now) {
	psgTo(&board.psg, &wiring, arcCycles(&board.stepClock, (uint64_t) now), &notes);
}

static void psgOut(unsigned port, uint8_t data) {
	soundTo(arcZ80Now());
	if (port) {
		board.command = data;
		return;
	}
	board.sound.irq |= data & 1;
	if (hw.kind == KID) {
		board.soundBank = !(data & 0xFE);
		soundBankSet();
	}
}

static void psgSend(unsigned what, uint8_t data) {
	notesTo(arcZ80Now());
	if (what) {
		psgWrite(&board.psg, &wiring, data);
	} else {
		psgAddress(&board.psg, data);
	}
}

static uint8_t soundRead(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t soundIn(uint16_t port) {
	return port & 0xFF ? 0 : board.command;
}

static void soundOut(uint16_t port, uint8_t data) {
	if (!(port & 0xFF)) {
		arcDacTo(&board.dac, DAC_STEPS, arcZ80Now(), &voice);
		arcDacWrite(&board.dac, data);
	}
}

static void soundAcknowledge(void) {
	board.sound.irq = 0;
}

// --- The first two Z80s' bus ---

static void bankSet(void) {
	arcZ80Map(&bus, 0x8000, 0x9FFF, hw.program + (hw.kind == KID && board.latch & PROGRAM_BANK ? 0x10000 : 0x8000), NULL);
}

static void latchWrite(unsigned bit, bool on) {
	uint8_t const was = board.latch;
	board.latch = (uint8_t) ((was & ~(1u << bit)) | (unsigned) on << bit);
	uint8_t const changed = was ^ board.latch;
	if (hw.kind == SKI) {
		board.cpu.irq &= board.latch & 1;
		return;
	}
	if (changed & HELPER_ON) {
		arcZ80Run(&board.helper, &helperBus, arcZ80Now());
		board.helper.held = !on;
		if (on) {
			arcZ80Reset(&board.helper);
		}
	}
	if (changed & SOUND_ON) {
		soundTo(arcZ80Now());
		board.sound.held = !on;
		if (on) {
			arcZ80Reset(&board.sound);
		}
	}
	if (bit == 1 && !on && hw.kind == HERO) {
		for (unsigned i = 0; i < 14; i++) {
			psgSend(0, (uint8_t) i);
			psgSend(1, 0);
		}
		psgSend(0, 0);
	}
	board.cpu.irq &= board.latch / IRQS & 1;
	board.helper.irq &= board.latch / HELPER_IRQS & 1;
	board.nmi[0] &= board.latch / NMIS & 1;
	board.nmi[1] &= board.latch / HELPER_NMIS & 1;
	if (changed & PROGRAM_BANK) {
		bankSet();
	}
}

static void nmiAsk(struct ArcZ80* to, unsigned which) {
	if (board.latch >> (4 + which) & 1) {
		to->nmi |= !board.nmi[which], board.nmi[which] = 1;
	}
}

static uint8_t readOther(uint16_t at) {
	unsigned const first = hw.kind == SKI ? 0xE800 : 0xB800;
	return at >= first && at < first + PORTS ? (uint8_t) *hw.port[at - first] : 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (hw.kind == SKI) {
		if (at >= 0xE000 && at < 0xE008) {
			latchWrite(at & 7, data & 1);
		}
	} else if (at >= 0xB000 && at < 0xB008) {
		latchWrite(at & 7, data & 1);
	} else if (at == 0xA000) {
		nmiAsk(&board.cpu, 0);
	} else if (at == 0xA800) {
		nmiAsk(&board.helper, 1);
	}
}

static void mainWrite(uint16_t at, uint8_t data) {
	if (at >= 0xC000 && at < 0xC003) {
		board.view[at - 0xC000] = data;
	} else {
		writeOther(at, data);
	}
}

static uint8_t nothing(uint16_t port) {
	(void) port;
	return 0;
}

static void skiOut(uint16_t port, uint8_t data) {
	if ((port & 0xFF) < 2) {
		psgSend(!(port & 1), data);
	}
}

static void helperOut(uint16_t port, uint8_t data) {
	if ((port & 0xFF) < 2) {
		psgSend(port & 1, data);
	}
}

// --- The picture ---

static bool only;                                      // only what is in front of the objects

static struct ArcCell cell(unsigned column, unsigned row) {
	static uint16_t pens[4];
	unsigned const at = row * 64 + column, code = board.map[at], more = board.map[at + 0x800];
	unsigned const color = hw.kind == KID ? (more >> 3 & 3) | (more >> 3 & 0x1C) << 1 : more >> 2 & 0x1F;
	bool const front = hw.behind[color * 4] == 2;
	for (unsigned i = 0; i < 4; i++) {
		pens[i] = only && !front ? ARC_CLEAR : (uint16_t) (color * 4 + i);
	}
	return (struct ArcCell) { code | (more & 3) << 8, pens, more & (hw.kind == KID ? 4 : 0x80), false };
}

static void smaller(struct ArcCanvas* c, const struct ArcTiles* t, unsigned tile, unsigned color, bool flipX, bool flipY, int x, int y, int width, int height) {
	const uint8_t* const from = t->dots + ((tile % t->count) << 8);
	unsigned const clear = hw.kind == KID ? 3 : 7;
	for (int row = y < 0 ? -y : 0; row < height && y + row < c->height; row++) {
		uint16_t* const to = c->dots + (y + row) * c->width;
		const uint8_t* const line = from + (((flipY ? height - 1 - row : row) * (0x100000 / height)) >> 16) * 16;
		for (int i = x < 0 ? -x : 0; i < width && x + i < c->width; i++) {
			unsigned const dot = line[((flipX ? width - 1 - i : i) * (0x100000 / width)) >> 16];
			if (dot != clear) {
				to[x + i] = (uint16_t) (color + dot);
			}
		}
	}
}

static void object(struct ArcCanvas* c, const uint8_t* o) {
	static uint8_t const kids[4] = { 0x00, 0x00, 0x10, 0x14 };
	bool const flipX = o[1] & 0x40, flipY = o[1] & 0x80;
	unsigned const wide = o[2] >> 6 & 1, high = o[2] >> 7, bank = o[2] & 0x3F;
	unsigned tile = o[1] & 0x3F, color = o[6] & 0x3F, which = 0;
	int const width = ((o[7] & 7) + 1) * 2, height = ((o[3] & 7) + 1) * 2;
	int x = ((o[4] + o[5] * 255) & 0x1FF) - 23 - (!wide && flipX ? 16 : 0), y = 209 - o[0] + (!high && !flipY ? 16 : 0);
	if (hw.kind == KID) {
		tile += 0x40 * (bank < 0x20 ? bank & 15 : (bank & 3) | kids[bank >> 4]), color *= 4;
	} else {
		if (color < 2) {
			return;
		}
		which = bank >> 2 == 9 ? 1 : bank >> 2 == 6 ? 2 : bank >> 2 == 15 ? 3 : 0;
		tile += bank & 1 ? 0x40 : 0, color = (color >> 1) * 8;
	}
	x += (16 - width) * ((int) wide + 1) / 2 - 16, y += (16 - height) * ((int) high + 1) / 2;
	for (unsigned row = 0; row <= high; row++) {
		for (unsigned column = 0; column <= wide; column++) {
			int const left = x + (int) (column ^ flipX) * width, top = y + (int) (row ^ flipY) * height;
			smaller(c, &hw.objects[which], tile + column * 8 + row, color, flipX, flipY, left, top, width, height);
			smaller(c, &hw.objects[which], tile + column * 8 + row, color, flipX, flipY, left, top + 256, width, height);
		}
	}
}

static void skiMap(struct ArcCanvas* c, bool front) {
	for (unsigned i = 0; i < 0x400; i++) {
		unsigned const more = board.map[i + 0x400], line = i >> 5;
		int const across = (int) (i & 31) * 8;
		// (the first and last two rows are the columns at the sides)
		int const x = line < 2 ? (int) line * 8 + 272 : line >= 30 ? (int) line * 8 - 240 : across + 16, y = line < 2 || line >= 30 ? across : (int) line * 8;
		uint16_t pens[4];
		for (unsigned n = 0; n < 4; n++) {
			pens[n] = front && n == 3 ? ARC_CLEAR : hw.pens[0][(more & 15) * 4 + n];
		}
		if (!front || more & 0x80) {
			arcDraw(c, &hw.tiles, board.map[i] | (more & 0x60) << 3, pens, false, false, x, y - 16);
		}
	}
}

static void skiShow(struct ArcCanvas* c) {
	skiMap(c, false);
	for (unsigned i = 0x80; i; i -= 2) {
		const uint8_t *const place = board.objects + 0x37E + i, *const bank = board.objects + 0xB7E + i, *const what = board.map + 0xB7E + i;
		uint16_t pens[4] = { [3] = ARC_CLEAR };
		for (unsigned n = 0; n < 3; n++) {
			pens[n] = hw.pens[1][(what[1] & 15) * 4 + n];
		}
		arcDraw(c, &hw.objects[0], (bank[0] * 0x40u + (what[0] & 0x3F)) % hw.objects[0].count, pens, what[0] & 0x80, what[0] & 0x40,
			place[1] - 40 + (bank[1] & 1 ? 0x100 : 0), 240 - place[0] - 16);
	}
	skiMap(c, true);
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	if (hw.kind == SKI) {
		skiShow(&canvas);
	} else {
		bool const turned = board.view[1] & 0x80;
		unsigned const x = (board.view[0] - 24u) & 0x1FF, y = (board.view[2] + 16u) & 0xFF;
		only = false;
		arcMap(&canvas, &hw.tiles, 64, 32, x, y, turned, turned, cell);
		for (unsigned i = RAM; i > OBJECTS; i -= 8) {
			object(&canvas, board.ram + i - 8);
		}
		only = true;
		arcMap(&canvas, &hw.tiles, 64, 32, x, y, turned, turned, cell);
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.helper);
	arcZ80Loaded(&board.sound);
	uint64_t const rest = board.stepClock.rest;
	arcClockSet(&board.stepClock, 1, hw.kind == SKI ? 12 : 16);
	board.stepClock.rest = rest % board.stepClock.base;
	psgLoaded(&board.psg);
	arcDacLoaded(&board.dac, DAC_STEPS);
	arcStreamLoaded(&notes);
	arcStreamLoaded(&voice);
	board.nmi[0] &= 1, board.nmi[1] &= 1, board.soundBank &= 1, board.late &= 1;
	board.helper.held &= 1, board.sound.held &= 1;
	if (hw.kind != SKI) {
		bankSet();
		soundBankSet();
	}
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	for (unsigned i = 0; i < 4; i++) {
		arcTilesFree(&hw.objects[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	const struct ArcMemory *const tiles = arcMemory("tiles"), *const objects = arcMemory("sprites"), *const more = arcMemory("sprites_2");
	struct ArcLayout small = { 8, 8, 2, 0x400, 128, { 0, 4 }, { 0, 1, 2, 3, 8, 9, 10, 11 }, { 0 } };
	struct ArcLayout large = { 16, 16, 2, 0, 512, { 0, 4 }, { 0 }, { 0 } };
	if (!tiles || !objects || objects->size < 0x6000 || (hw.kind == HERO && (!more || more->size < 0x6000))) {
		return false;
	}
	for (unsigned i = 0; i < 16; i++) {
		small.y[i & 7] = (i & 7) * 16;
		large.x[i] = (i & 8) * 16 + (i & 4) * 2 + (i & 3), large.y[i] = (i & 8) * 32 + (i & 7) * 16;
	}
	if (!arcTilesLoad(&hw.tiles, tiles, &small)) {
		return false;
	}
	large.count = hw.kind == HERO ? 0x80 : objects->size / 0x40;
	for (unsigned i = 0; i < (hw.kind == HERO ? 4 : 1); i++) {
		if (hw.kind == HERO) {
			static uint32_t const planes[2][3] = { { 0x20004, 0, 4 }, { 0x20000, 0x10000, 0x10004 } };
			large.planes = 3;
			memcpy(large.plane, planes[i & 1], sizeof(planes[0]));
		}
		if (!arcTilesLoad(&hw.objects[i], i & 2 ? more : objects, &large)) {
			return false;
		}
	}
	return true;
}

static void colorsLoad(const uint8_t* proms) {
	if (hw.kind != SKI) {
		static const uint8_t weights[4] = { 0x0E, 0x1F, 0x43, 0x8F };
		for (unsigned i = 0; i < 3 * COLORS; i++) {
			unsigned level = 0;
			for (unsigned bit = 0; bit < 4; bit++) {
				level += proms[i] >> bit & 1 ? weights[bit] : 0;
			}
			hw.colors[i % COLORS] = hw.colors[i % COLORS] << 8 | level;
		}
		return;
	}
	for (unsigned i = 0; i < FIRST_COLORS; i++) {
		unsigned const data = proms[i] | (unsigned) proms[i + FIRST_COLORS] << 8;
		for (unsigned c = 0; c < 3; c++) {
			unsigned const five = data >> (1 + c * 5) & 31;
			hw.colors[i] = hw.colors[i] << 8 | five << 3 | five >> 2;
		}
	}
	for (unsigned i = 0; i < 64; i++) {
		hw.pens[0][i] = proms[0x40 + i] & 15, hw.pens[1][i] = (proms[0x140 + i] & 15) | 16;
	}
}

static void busesSet(const struct ArcMemory* program, const struct ArcMemory* helper) {
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = hw.kind == SKI ? writeOther : mainWrite, bus.in = nothing, bus.out = hw.kind == SKI ? skiOut : nowhere;
	if (hw.kind == SKI) {
		arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
		arcZ80Map(&bus, 0xC000, 0xCBFF, board.map, board.map);
		arcZ80Map(&bus, 0xD000, 0xDBFF, board.objects, board.objects);
		arcZ80Map(&bus, 0xF000, 0xF7FF, board.ram, board.ram);
		return;
	}
	arcZ80Map(&bus, 0x0000, 0x9FFF, program->data, NULL);
	arcZ80Map(&bus, 0xD000, 0xDFFF, board.map, board.map);
	arcZ80Map(&bus, 0xE000, 0xFFFF, board.ram, board.ram);
	memset(&helperBus, 0, sizeof(helperBus));
	helperBus.readOther = readOther, helperBus.writeOther = writeOther, helperBus.in = nothing, helperBus.out = helperOut;
	arcZ80Map(&helperBus, 0x0000, 0x9FFF, helper->data, NULL);
	arcZ80Map(&helperBus, 0xD000, 0xDFFF, board.map, board.map);
	arcZ80Map(&helperBus, 0xE000, 0xFFFF, board.ram, board.ram);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = nowhere, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.acknowledge = soundAcknowledge;
	arcZ80Map(&soundBus, 0xE000, 0xE7FF, board.soundRam, board.soundRam);
	arcZ80Map(&soundBus, 0xE800, 0xEFFF, board.soundRam, board.soundRam);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSW", "SYSTEM", "P2", "P1" };
	static const char* const names[3] = { "dynamski", "chinhero", "shangkid" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const helper = arcMemory("bbx"), *const sound = arcMemory("audiocpu"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	unsigned kind = 0;
	while (kind < 3 && strcmp(names[kind], arcGame.set->machine)) {
		kind++;
	}
	hw.kind = kind;
	bool good = kind < 3 && program && program->size >= (kind == HERO ? 0xA000 : 0x12000) && proms && proms->size >= (kind == SKI ? 0x240 : 0xA80);
	good = good && (kind == SKI || (helper && helper->size >= 0xA000 && sound && sound->size >= (kind == KID ? 0x1E000 : 0xE000)));
	if (!good || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	if (hw.kind == SKI) {
		const uint32_t* const order[PORTS] = { hw.port[SYSTEM], hw.port[P1], hw.port[P2], hw.port[DSW] };
		memcpy(hw.port, order, sizeof(order));
	}
	hw.program = program->data, hw.sound = sound ? sound->data : NULL, hw.behind = proms->data + (hw.kind == SKI ? 0 : 0x800);
	hw.frame = (hw.kind == SKI ? 3000000 : 3072000) / FRAMES;
	wiring = (struct PsgWiring) { .steps = hw.kind == SKI ? 5 : 4, .out = hw.kind == SKI ? NULL : psgOut };
	colorsLoad(proms->data);
	busesSet(program, helper);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = hw.kind == SKI ? 50000 : 48000;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, hw.kind == SKI ? 0xF000 : 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.map, MAP, hw.kind == SKI ? 0xC000 : 0xD000 };
	arcWatched[2] = (struct ArcWork) { board.objects, MAP, 0xD000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	arcStreamPart(&voice);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.helper);
	arcZ80Power(&board.sound);
	arcClockSet(&board.stepClock, 1, hw.kind == SKI ? 12 : 16);
	psgPower(&board.psg);
	arcDacPower(&board.dac);
	arcStreamSet(&notes, arcOutput.soundRate, arcOutput.soundRate, 0.1 * 0.5);
	arcStreamSet(&voice, arcOutput.soundRate, arcOutput.soundRate, 0.25);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
	if (hw.kind != SKI) {
		board.helper.held = board.sound.held = 1;
		board.command = 0xFF, board.sound.irq = 1;  // the PSG's ports aren't outputs yet, and float high
		bankSet();
		soundBankSet();
	}
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	if (!board.late) {
		board.cpu.irq |= board.latch & (hw.kind == SKI ? 1 : IRQS) ? 1 : 0;
		board.helper.irq |= board.latch & HELPER_IRQS && hw.kind != SKI ? 1 : 0;
	}
	board.late = 0;
	for (int32_t at = 0; at < hw.frame && hw.kind != SKI;) {
		at = at + SLICE < hw.frame ? at + SLICE : hw.frame;
		arcZ80Run(&board.cpu, &bus, at);
		arcZ80Run(&board.helper, &helperBus, at);
	}
	if (hw.kind == SKI) {
		arcZ80Run(&board.cpu, &bus, hw.frame);
	}
	soundTo(hw.frame);
	show();
	notesTo(hw.frame);
	unsigned const n = notes.count ? notes.count - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	if (hw.kind != SKI) {
		arcDacTo(&board.dac, DAC_STEPS, hw.frame, &voice);
		arcStreamMix(&voice, sums, n);
		arcDacFrame(&board.dac, hw.frame);
		arcZ80Frame(&board.helper, hw.frame);
		arcZ80Frame(&board.sound, hw.frame);
	}
	arcSoundFinish(sums, n);
	psgFrame(&board.psg, arcClockFrame(&board.stepClock, (uint64_t) hw.frame));
	arcZ80Frame(&board.cpu, hw.frame);
}

static void mode(void) {
}

const struct ArcBoard shangkidBoard = { "Taiyo's boards", load, unload, power, frame, mode };
