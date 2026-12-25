/* Copyright (c) Roberto Ventura, Leandro Dardini, Yochizo, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's upl/ninjakd2.cpp (BSD-3-Clause). */

// UPL's 87003, 87007, 88013 and 89016: a Z80, a second one with two YM2203s, a map of 8x8 tiles that doesn't move above one or three of 16x16 that do,
// and 96 sprites. These are drawn into a memory of their own, which the program can keep from being emptied, so that sprites leave trails: those with
// some of the colors. The others are wiped away. (Which ones, MAME has by looking; nobody knows how the board tells.)

#include "ninjakd2.h"
#include "../samples.h"
#include "../sega/mc8123.h"
#include "../tiles.h"
#include "../ym2203.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	HERTZ = 60000000, MAIN_TICKS = 10, SOUND_TICKS = 12, CHIP_TICKS = 40,  // the board's ticks: a whole number of them for either crystal's
	TICKS_FRAME = 1006543,           // (59.61 Hz, which was measured)
	WIDTH = 256, HEIGHT = 192, TOP = 32,
	WORK = 0x1A00, SPRITES = 0x600, SPRITE_MOST = 96, VIDEO = 0x800, MAP = 0x2000, PALETTE = 0x800, SOUND_RAM = 0x800,
	CODE = 0x8000, BANK = 0x4000, SOUND_CODE = 0xC000, PENS = 0x400,
	VOICE_HERTZ = 16300,             // (measured too: a 555's)
	SAMPLE = SSG_SAMPLE / 2,
};
#define SOUND_RATE ((double) HERTZ / CHIP_TICKS / SAMPLE)
enum Kind { NINJA, NIGHT, ROBOT, OMEGA };
enum Port { SYSTEM, PLAYER1, PLAYER2, SWITCHES1, SWITCHES2, PORTS };

static const struct Machine {
	char name[10];
	uint8_t kind;
	uint16_t wiped;                  // the sprites' colors that go when they aren't all emptied
	uint16_t parts[6];               // where the Z80 has: its RAM, the sprites, the map that doesn't move, the first (or only) one that does, the colors, the ports
} machines[] = {
	{ "ninjakd2", NINJA, 0x8000, { 0xE000, 0xFA00, 0xD000, 0xD800, 0xC800, 0xC200 } }, { "ninjakd2b", NINJA, 0x8000, { 0xE000, 0xFA00, 0xD000, 0xD800, 0xC800, 0xC200 } },
	{ "mnight", NIGHT, 0x8000, { 0xC000, 0xDA00, 0xE800, 0xE000, 0xF000, 0xFA00 } }, { "arkarea", NIGHT, 0x8000, { 0xC000, 0xDA00, 0xE800, 0xE000, 0xF000, 0xFA00 } },
	{ "robokid", ROBOT, 0x3FFF, { 0xE000, 0xFA00, 0xC800, 0, 0xC000, 0xDC00 } }, { "omegaf", OMEGA, 0xFFFF, { 0xE000, 0xFA00, 0xD000, 0, 0xD800, 0xC000 } },
};

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock;
	struct Ym2203 opn[2];
	struct ArcSamples samples;
	struct Layer {
		uint16_t x, y;
		uint8_t on, bank;
		uint8_t spare[2];
	} layer[3];
	uint32_t tick;                   // of the answers of omegaf's guard
	uint8_t guard[3], asked;
	uint8_t bank, sent, flip, trails, late;
	uint8_t spare[7];
	uint8_t work[WORK], sprites[SPRITES], front[VIDEO], maps[3][MAP], palette[PALETTE], soundRam[SOUND_RAM];
	uint8_t bodies[256][256];        // a color and a pen each
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t* banks;
	unsigned bankMost, mapBanks;
	uint8_t opcodes[CODE];
	struct ArcTiles tiles, backs[3], bodies;
	uint32_t colors[PENS];
	uint16_t pens[PENS / 16][16], clear[PENS / 16][16];
	uint32_t voice;                  // the samples' length
	const uint8_t* voices;
} hw;
static struct ArcZ80Bus bus, soundBus;
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcStream fm[2], tones[2], spoken;

static bool banked(void) {
	return hw.machine->kind >= ROBOT;
}

// --- Drawing ---

static void colorWrite(unsigned at, uint8_t data) {
	board.palette[at] = data;
	const uint8_t* const c = board.palette + (at & ~1u);
	unsigned r = c[0] >> 4, g = c[0] & 15, b = c[1] >> 4;
	if (banked()) {                      // (five bits, the lowest of each at the end)
		r = r << 1 | (c[1] >> 3 & 1), g = g << 1 | (c[1] >> 2 & 1), b = b << 1 | (c[1] >> 1 & 1);
		r = r << 3 | r >> 2, g = g << 3 | g >> 2, b = b << 3 | b >> 2;
	} else {
		r *= 17, g *= 17, b *= 17;
	}
	hw.colors[at >> 1] = (uint32_t) r << 16 | g << 8 | b;
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	const uint8_t* const t = board.front + (row * 32 + column) * 2;
	return (struct ArcCell) { t[0] | (t[1] & 0xC0u) << 2, hw.clear[(banked() ? 0x30 : 0x20) + (t[1] & 15)], t[1] & 0x10, t[1] & 0x20 };
}

static unsigned which;                   // the map being drawn

static struct ArcCell backCell(unsigned column, unsigned row) {
	if (!banked()) {
		const uint8_t* const t = board.maps[0] + (row * 32 + column) * 2;
		bool const night = hw.machine->kind == NIGHT;
		return (struct ArcCell) { t[0] | (t[1] & 0xC0u) << 2 | (night ? (t[1] & 0x10u) << 6 : 0), hw.pens[t[1] & 15], !night && t[1] & 0x10, t[1] & 0x20 };
	}
	const uint8_t* const t = board.maps[which] + ((column & 15) | row << 4 | (column & 0x70) << 5) * 2;
	const uint16_t* const pens = which || hw.machine->kind == OMEGA ? hw.clear[t[1] & 15] : hw.pens[t[1] & 15];
	return (struct ArcCell) { t[0] | (t[1] & 0xC0u) << 2 | (t[1] & 0x20u) << 5 | (t[1] & 0x10u) << 7, pens, false, false };
}

static void backDraw(struct ArcCanvas* c, unsigned n) {
	const struct Layer* const l = &board.layer[n];
	if (l->on) {
		which = n;
		arcMap(c, &hw.backs[n], hw.machine->kind == OMEGA ? 128 : 32, 32, l->x, l->y + TOP, board.flip, board.flip, backCell);
	}
}

static void bodyDraw(unsigned tile, unsigned color, bool flipX, bool flipY, int x, int y) {
	const uint8_t* const from = hw.bodies.dots + (size_t) (tile % hw.bodies.count) * 256;
	for (int j = 0; j < 16; j++) {
		for (int i = 0; i < 16 && y + j >= 0 && y + j < 256; i++) {
			unsigned const pen = from[(flipY ? 15 - j : j) * 16 + (flipX ? 15 - i : i)];
			if (pen != 15 && x + i >= 0 && x + i < 256) {
				board.bodies[y + j][x + i] = (uint8_t) (color << 4 | pen);
			}
		}
	}
}

// The board draws 96 pieces of 16x16 a frame. A large sprite is four of them, one that is off counts as well, and what comes after isn't seen.
static void bodiesDraw(void) {
	unsigned const across = banked() ? 2 : 1, down = 3 - across;
	bool const turned = board.flip;
	for (size_t i = 0; i < sizeof(board.bodies); i++) {
		uint8_t* const dot = &board.bodies[0][0] + i;
		*dot = board.trails && !(hw.machine->wiped >> (*dot >> 4) & 1) ? *dot : 0x0F;
	}
	const uint8_t* s = board.sprites + 11;
	for (unsigned left = SPRITE_MOST; left; s += 16) {
		if (!(s[2] & 2)) {
			left--;
			continue;
		}
		unsigned const large = s[2] >> 2 & 1;
		bool const flipX = !(s[2] & 0x10) == turned, flipY = !(s[2] & 0x20) == turned;
		int const side = 240 - 16 * (int) large, x = s[1] - ((s[2] & 1) << 8), y = s[0];
		unsigned code = s[3] | (s[2] & 0xC0u) << 2 | (s[2] & 8u) << 7;
		code = large ? (code & ~3u) ^ (flipX ? across : 0) ^ (flipY ? down : 0) : code;
		for (unsigned i = 0; i <= large * 3 && left; i++, left--) {
			bodyDraw(code ^ (i & 1 ? across : 0) ^ (i & 2 ? down : 0), s[4] & 15, flipX, flipY, (turned ? side - x : x) + (int) (i & 1) * 16,
				(turned ? side - y : y) + (int) (i >> 1) * 16);
		}
	}
}

static void bodiesShow(void) {
	unsigned const first = banked() ? 0x200 : 0x100;
	for (unsigned y = 0; y < HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			unsigned const pen = board.bodies[y + TOP][x];
			dots[y * WIDTH + x] = pen == 0x0F ? dots[y * WIDTH + x] : (uint16_t) (first + pen);
		}
	}
}

static void draw(void) {
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&c, 0);
	bodiesDraw();
	backDraw(&c, 0);
	if (banked()) {
		backDraw(&c, 1);
	}
	if (hw.machine->kind == OMEGA) {
		backDraw(&c, 2);
	}
	bodiesShow();
	if (hw.machine->kind == ROBOT) {
		backDraw(&c, 2);
	}
	arcMap(&c, &hw.tiles, 32, 32, 0, TOP, board.flip, board.flip, frontCell);
	arcCanvasShow(&c, 0, 0, hw.colors);
}

// --- Sound ---

static int64_t chipNow(void) {
	return (int64_t) (arcTicks(&board.soundClock, arcZ80Now()) / CHIP_TICKS);
}

static void chipsTo(int64_t clock) {
	for (unsigned i = 0; i < 2; i++) {
		ym2203To(&board.opn[i], clock, &fm[i], &tones[i]);
	}
}

static void chipPins(void) {
	int64_t const timer = ym2203Next(&board.opn[0]);
	board.sound.irq = ym2203Irq(&board.opn[0]);
	board.sound.event = timer == INT64_MAX ? timer : arcCycles(&board.soundClock, (uint64_t) (timer > 0 ? timer : 0) * CHIP_TICKS) + 1;
}

static void soundEvent(int64_t now) {
	chipsTo((int64_t) (arcTicks(&board.soundClock, now) / CHIP_TICKS));
	chipPins();
}

static uint8_t soundRead(uint16_t address) {
	return address == 0xE000 ? board.sent : 0;
}

static void soundWrite(uint16_t address, uint8_t data) {
	if (address != 0xF000 || !hw.voice) {
		return;
	}
	uint32_t const from = data * 256u;
	uint32_t to = from;
	while (to < hw.voice && hw.voices[to]) {
		to++;
	}
	uint64_t const ticks = arcTicks(&board.soundClock, arcZ80Now());
	unsigned const have = spoken.count, due = (unsigned) (ticks * SOUND_RATE / HERTZ) + 1;
	arcSamplesTo(&board.samples, due > have ? due - have : 0, (unsigned) SOUND_RATE, &spoken);
	if (to > from) {
		arcSamplePart(&board.samples, 0, 0, from, to - from, false);
	} else {
		arcSampleStop(&board.samples, 0);
	}
}

static uint8_t nothing(uint16_t port) {
	(void) port;
	return 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	if (!(port & 0x7E)) {
		int64_t const now = chipNow();
		chipsTo(now);
		ym2203Write(&board.opn[port >> 7 & 1], port & 1, data, now);
		chipPins();
	}
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The first Z80's bus ---

// omegaf's switches and sticks come through something that answers questions as well. Only what the program asks as it starts is known.
static uint8_t guardRead(unsigned at) {
	unsigned const mode = board.guard[1] & 3, low = board.asked & 0x1F;
	if (mode == 1 || mode == 2) {
		return at < 2 ? (uint8_t) *hw.port[(mode == 1 ? SWITCHES1 : PLAYER1) + at] : mode == 1 ? 2 : 1;
	}
	if (mode || at != 1) {
		return 0xFF;
	}
	switch (board.guard[0] & 0xE0) {
	case 0x00:
		board.tick++;
		return board.tick & 1 ? 0x00 : !board.asked ? 0x82 : board.asked == 0x8C ? 0x9F : board.asked == 0x89 ? 0x8B : 0xFF;
	case 0x20: return 0xC7;
	case 0x60: return 0x00;
	case 0x80: return (uint8_t) (0x20 | low);
	case 0xC0: return (uint8_t) (0x60 | low);
	default: return 0xFF;
	}
}

static uint8_t readOther(uint16_t a) {
	bool const omega = hw.machine->kind == OMEGA;
	unsigned const from = hw.machine->kind == NINJA || omega ? 0xC000 : hw.machine->kind == NIGHT ? 0xF800 : 0xDC00, at = a - from;
	return omega && a > 0xC000 && a < 0xC004 ? guardRead(a - 0xC001) : a >= from && at < (omega ? 1 : PORTS) ? (uint8_t) *hw.port[at] : omega && a == 0xC1E7 ? 0xFF : 0;
}

static void bankSet(void) {
	arcZ80Map(&bus, 0x8000, 0xBFFF, hw.banks + board.bank * BANK, NULL);
}

// The three maps' windows of 1 KiB: robokid has the third one's first
static void mapsSet(void) {
	for (unsigned i = 0; i < 3 && banked(); i++) {
		uint8_t* const part = board.maps[i] + board.layer[i].bank * 0x400;
		unsigned const at = hw.machine->kind == OMEGA ? 0xC400 + i * 0x400 : 0xD800 - i * 0x400;
		arcZ80Map(&bus, (uint16_t) at, (uint16_t) (at + 0x3FF), part, part);
	}
}

static void layerWrite(unsigned n, unsigned at, uint8_t data) {
	struct Layer* const l = &board.layer[n];
	switch (at) {
	case 0: l->x = (uint16_t) ((l->x & 0xFF00) | data); break;
	case 1: l->x = (uint16_t) ((l->x & 0x00FF) | data << 8); break;
	case 2: l->y = (uint16_t) ((l->y & 0xFF00) | data); break;
	case 3: l->y = (uint16_t) ((l->y & 0x00FF) | data << 8); break;
	case 4: l->on = data & 1; break;
	case 5:
		l->bank = (uint8_t) (data & (hw.mapBanks - 1));
		mapsSet();
		break;
	default: break;
	}
}

static void portWrite(unsigned at, uint8_t data) {
	uint64_t const now = arcTicks(&board.clock, arcZ80Now());
	switch (at) {
	case 0:
		soundTo(now);
		board.sent = data;
		break;
	case 1:
		soundTo(now);
		if (data & 0x10 && !board.sound.held) {
			arcZ80Reset(&board.sound);
		}
		board.sound.held = data >> 4 & 1, board.flip = data >> 7;
		break;
	case 2:
		board.bank = (uint8_t) (data & hw.bankMost);
		bankSet();
		break;
	case 3: board.trails = data & 1; break;
	default: break;
	}
}

static void writeOther(uint16_t a, uint8_t data) {
	const struct Machine* const m = hw.machine;
	unsigned const color = a - m->parts[4], port = a - m->parts[5];
	if (a >= m->parts[4] && color < (banked() ? PALETTE : 0x600)) {
		colorWrite(color, data);
	} else if (a >= m->parts[5] && port < 4) {
		portWrite(port, data);
	} else if (!banked()) {
		if (port >= 8 && port < 13) {
			layerWrite(0, port - 8, data);
		}
	} else if (port >= 0x100 && port < 0x400 && (port & 0xFF) < 6) {
		layerWrite((port >> 8) - 1, port & 0xFF, data);
	} else if (m->kind == OMEGA && port >= 4 && port < 7) {
		if (port == 6 && data & ~board.guard[2] & 1) {
			board.asked = board.guard[0];
		}
		board.guard[port - 4] = data;
	}
}

static void nowhere(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- Loading ---

// Tiles of 8x8 and of four such each: their second quarter is below the first or beside it. Older boards have an address line of the ROMs elsewhere.
static bool tilesFrom(struct ArcTiles* t, const char* tag, bool large, bool below, unsigned line) {
	struct ArcMemory all = arcMemory(tag) ? *arcMemory(tag) : (struct ArcMemory) { 0 };
	unsigned const bits = large ? 1024 : 256;
	if (!all.size) {
		return false;
	}
	struct ArcLayout l = { .width = large ? 16 : 8, .height = large ? 16 : 8, .planes = 4, .count = (uint32_t) all.size * 8 / bits, .step = bits, .plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i / 8 * (below ? 512 : 256) + i % 8 * 4, l.y[i] = i / 8 * (below ? 256 : 512) + i % 8 * 32;
	}
	if (!line) {
		return arcTilesLoad(t, &all, &l);
	}
	uint8_t* const straight = malloc(all.size);
	if (!straight) {
		return false;
	}
	uint32_t const mask = (2u << line) - 1;
	for (uint32_t i = 0; i < all.size; i++) {
		straight[(i & ~mask) | (i << 1 & mask) | (i >> line & 1)] = all.data[i];
	}
	all.data = straight;
	bool const good = arcTilesLoad(t, &all, &l);
	free(straight);
	return good;
}

static bool tilesLoad(void) {
	static const char* const tags[] = { "tiles1", "tiles2", "tiles3" };
	bool const more = banked();
	bool good = tilesFrom(&hw.tiles, "chars", false, false, more ? 0 : 13) && tilesFrom(&hw.bodies, "sprites", true, more, more ? 0 : 14);
	for (unsigned i = 0; i < (more ? 3u : 1u); i++) {
		good = good && tilesFrom(&hw.backs[i], tags[i], true, more, more ? 0 : 14);
	}
	return good;
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) (HERTZ / MAIN_TICKS) * arcCpuPercent / 100, board.soundClock.hertz = HERTZ / SOUND_TICKS;
	board.clock.base = board.soundClock.base = HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= HERTZ, board.soundClock.rest %= HERTZ;
	arcZ80Loaded(&board.cpu), arcZ80Loaded(&board.sound);
	for (unsigned i = 0; i < 2; i++) {
		ym2203Loaded(&board.opn[i]);
		arcStreamLoaded(&fm[i]), arcStreamLoaded(&tones[i]);
	}
	arcStreamLoaded(&spoken);
	for (unsigned i = 0; i < PALETTE; i += 2) {
		colorWrite(i, board.palette[i]);
	}
	for (unsigned i = 0; i < 3; i++) {
		board.layer[i].bank &= (uint8_t) (hw.mapBanks - 1), board.layer[i].on &= 1;
	}
	board.bank &= (uint8_t) hw.bankMost;
	board.flip &= 1, board.trails &= 1, board.late &= 1;
	bankSet(), mapsSet();
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	for (unsigned i = 0; i < 3; i++) {
		arcTilesFree(&hw.backs[i]);
	}
	arcSamplesFree();
	memset(&hw, 0, sizeof(hw));
}

static void voicesLoad(const struct ArcMemory* all) {  // (from 0 up to 255, as MAME has them)
	int16_t* const data = all && all->size ? malloc(all->size * sizeof(*data)) : NULL;
	for (size_t i = 0; data && i < all->size; i++) {
		data[i] = (int16_t) (all->data[i] << 7);
	}
	if (data) {
		hw.voices = all->data, hw.voice = (uint32_t) all->size;
		arcSamplesOwn(0, data, hw.voice, VOICE_HERTZ);
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "KEYCOIN", "PAD1", "PAD2", "DIPSW1", "DIPSW2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("soundcpu"), *const key = arcMemory("soundcpu:key");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(arcGame.set->machine, machines[i].name) ? hw.machine : &machines[i];
	}
	const struct Machine* const m = hw.machine;
	bool const copy = m && !strcmp(m->name, "ninjakd2b"), locked = m && m->kind == NINJA && !copy;
	if (!m || !program || program->size < 0x10000 + 2 * BANK || !sound || sound->size < (copy ? 0x18000u : SOUND_CODE) || (locked && (!key || key->size < 0x2000))
			|| !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.banks = program->data + 0x10000, hw.bankMost = (unsigned) (program->size - 0x10000) / BANK - 1;
	hw.mapBanks = m->kind == OMEGA ? 8 : m->kind == ROBOT ? 2 : 1;
	for (unsigned i = 0; i < PENS; i++) {
		hw.pens[i / 16][i % 16] = (uint16_t) i, hw.clear[i / 16][i % 16] = i % 16 == 15 ? ARC_CLEAR : (uint16_t) i;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothing, bus.out = nowhere, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, CODE - 1, program->data, NULL);
	arcZ80Map(&bus, m->parts[0], (uint16_t) (m->parts[0] + WORK - 1), board.work, board.work);
	arcZ80Map(&bus, m->parts[1], (uint16_t) (m->parts[1] + SPRITES - 1), board.sprites, board.sprites);
	arcZ80Map(&bus, m->parts[2], (uint16_t) (m->parts[2] + VIDEO - 1), board.front, board.front);
	if (m->parts[3]) {
		arcZ80Map(&bus, m->parts[3], (uint16_t) (m->parts[3] + VIDEO - 1), board.maps[0], board.maps[0]);
	}
	arcZ80Map(&bus, m->parts[4], (uint16_t) (m->parts[4] + (banked() ? PALETTE : 0x600) - 1), board.palette, NULL);
	bankSet(), mapsSet();

	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = nothing, soundBus.out = soundOut, soundBus.event = soundEvent;
	arcZ80Map(&soundBus, 0x0000, SOUND_CODE - 1, sound->data, NULL);
	arcZ80Map(&soundBus, 0xC000, 0xC7FF, board.soundRam, board.soundRam);
	if (locked) {
		mc8123Decrypt(key->data, sound->data, hw.opcodes, CODE);
	} else if (copy) {
		memcpy(hw.opcodes, sound->data + 0x10000, CODE);
	}
	for (unsigned page = 0; page < CODE >> 8 && m->kind == NINJA; page++) {
		soundBus.fetch[page] = hw.opcodes + (page << 8);
	}
	voicesLoad(m->kind == NINJA ? arcMemory("pcm") : NULL);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0, arcOutput.soundRate = SOUND_RATE;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, m->parts[0] };
	arcWatched[1] = (struct ArcWork) { board.sprites, SPRITES, m->parts[1] };
	arcWatched[2] = (struct ArcWork) { board.front, VIDEO, m->parts[2] };
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned i = 0; i < 2; i++) {
		arcStreamPart(&fm[i]), arcStreamPart(&tones[i]);
	}
	arcStreamPart(&spoken);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu), arcZ80Power(&board.sound);
	board.cpu.event = INT64_MAX, board.cpu.vector = 0xD7;  // (an RST 10)
	board.sound.vector = 0xFF;
	for (unsigned i = 0; i < 2; i++) {
		ym2203Power(&board.opn[i]);
		board.opn[i].ssg.sample = SAMPLE;
		arcStreamSet(&fm[i], (double) HERTZ / CHIP_TICKS / YM2203_FM, SOUND_RATE, 0.5);
		arcStreamSet(&tones[i], SOUND_RATE, SOUND_RATE, 0.1);
	}
	arcSamplesPower(&board.samples);
	arcStreamSet(&spoken, SOUND_RATE, SOUND_RATE, 0.8);
	memset(board.bodies, 0x0F, sizeof(board.bodies));
	for (unsigned i = 0; i < 3; i++) {
		board.layer[i].on = 1;           // (MAME has them so before the program says anything)
	}
	for (unsigned i = 0; i < PALETTE; i += 2) {
		colorWrite(i, 0);
	}
	bankSet(), mapsSet(), chipPins();
	board.late = arcMameLike;            // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	soundTo(TICKS_FRAME);
	chipsTo(TICKS_FRAME / CHIP_TICKS);

	unsigned const n = tones[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	if (hw.voice) {
		unsigned const have = spoken.count;
		arcSamplesTo(&board.samples, tones[0].count > have ? tones[0].count - have : 0, (unsigned) SOUND_RATE, &spoken);
		arcStreamMix(&spoken, sums, n);
	}
	for (unsigned i = 0; i < 2; i++) {
		arcStreamMix(&fm[i], sums, n), arcStreamMix(&tones[i], sums, n);
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	for (unsigned i = 0; i < 2; i++) {
		ym2203Frame(&board.opn[i], TICKS_FRAME / CHIP_TICKS);
	}
	chipPins();
}

static void mode(void) {
}

const struct ArcBoard ninjakd2Board = { "UPL's 87003, 87007, 88013 and 89016", load, unload, power, frame, mode };
