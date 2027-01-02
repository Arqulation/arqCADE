/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * The maps are after MAME's irem/m72_v.cpp (BSD-3-Clause). The rest was worked out from the programs. */

// Copies of an M72's and an M84's game with circuits of their own: lohtb and hharryb2 on a pair of boards marked TON/A and TON/B, loht_ms on
// the cards of a modular system. Their V30 has the originals' two maps, but other sprites, and colors of four bits each. The first lines of
// the front map can stand still, so nothing but the blank interrupts. An 8751 is gone, and what asked for it with it. A Z80 has two YM2203s,
// or hharryb2's still the YM2151, and an MSM5205 for the samples.

#include "m72copy.h"
#include "../cpunec.h"
#include "../dac.h"
#include "../msm5205.h"
#include "../ym2151.h"
#include "../ym2203.h"
#include "m72.h"
#include "planes.h"

#include <stdio.h>
#include <string.h>

enum Kind { TON_M72, MODULAR, TON_M84, KINDS };  // on what, and whose game
enum Layer { FRONT, REAR, LAYERS };
enum Port { IN0, IN1, SWITCHES, PORTS };
enum {
	HEIGHT = 256, WIDTH_MAX = 384,
	WORK = 0x10000, LIST = 0x800, COLORS = 0x800, MAP = 0x4000, SOUND_RAM = 0x1000,
	SAMPLE = 64,                       // the Z80's cycles to a sample
	NIBBLES = 4000,                    // that the MSM5205 takes in a second, with 384 kHz
};
static const struct Copy {
	const char* set;
	uint32_t hertz;                    // a tick: the dot's clock
	uint16_t line, lines;              // dots to a line, and lines
	uint16_t left, width;              // what is shown, by the original's count of dots
	uint8_t fixed;                     // lines that can stand still
	uint32_t cpu, sound, chips;        // the clocks of the V30, the Z80, and its sound chips
	uint32_t colors, work, workSize, rear, list;
	double voice;                      // how loud the samples are; that makes them as loud as the originals', beside the music
} copies[KINDS] = {
	// (The modular system's PROMs have 225 by 139 steps of two dots and two lines, 178 by 128 of them shown. What is known of the other
	// boards is that lohtb's program drops sprites at the same places, which that hides, and otherwise it's the originals' here.)
	[TON_M72] = { "lohtb", 8000000, 512, 284, 80, 356, 32, 8000000, 4000000, 4000000, 0x80000, 0xA0000, WORK, 0xD8000, 0, 0.53 },
	[MODULAR] = { "loht_ms", 7000000, 450, 278, 80, 356, 32, 10000000, 4000000, 1750000, 0x80000, 0xA0000, WORK, 0xD8000, 0xAA000, 0.53 },
	[TON_M84] = { "hharryb2", 8000000, 512, 284, 64, 384, 16, 8000000, 3579545, 3579545, 0xA0000, 0xE0000, 0x4000, 0xD4000, 0xC0000, 0.97 },
};

static struct {
	struct ArcNec cpu;
	struct ArcZ80 sub;
	struct ArcClock clock, soundClock, chipClock;
	struct Ym2151 fm;
	struct Ym2203 opn[2];
	struct Msm5205 voice;
	uint8_t sample, control;           // two nibbles, and what the Z80 says about them
	uint8_t second;                    // whether the higher of them is the next
	uint8_t latch;
	struct ArcDac dac;
	int64_t beat;                      // when the next nibble is due (a little before this frame, if that was in the last one's last cycle)
	uint8_t work[WORK], list[LIST], colors[COLORS];  // (the list: of the sprites that are shown)
	uint16_t scroll[8];
	uint8_t letters[16];               // that the two processors of loht_ms share
	uint8_t asks;                      // whether the latch, or loht_ms's MSM5205, holds the Z80's INT down
	uint8_t spare[7];
} board;
static uint8_t maps[LAYERS][MAP], soundRam[SOUND_RAM];
static struct {
	enum Kind kind;
	const struct Copy* copy;
	uint32_t ticks;                    // to a frame
	const uint32_t* port[PORTS];
	const struct ArcMemory* sound;
	struct ArcTiles tiles[LAYERS], bodies;
	uint16_t pens[LAYERS][4][16][16], bodyPens[16][16];
} hw;
static struct ArcNecBus bus;
static struct ArcZ80Bus subBus;
static struct ArcStream fm[2], tones[2], spoken;

static inline unsigned word(const uint8_t* at) {
	return at[0] | (unsigned) at[1] << 8;
}

static void wordSet(uint8_t* at, uint16_t data, uint16_t mask) {
	at[0] = mask & 0x00FF ? (uint8_t) data : at[0];
	at[1] = mask & 0xFF00 ? (uint8_t) (data >> 8) : at[1];
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcNecNow());
}

// --- The picture ---

static uint16_t bodies[HEIGHT][WIDTH_MAX];
static int drawn;                          // the lines that are, since the last blank

static bool standsStill(int y) {
	return y < hw.copy->fixed && (hw.kind != TON_M84 || board.scroll[4] & 1);
}

// One of the sprites: w by h tiles, one above the other first. Its place wraps after 256 lines.
static void body(struct ArcCanvas* c, unsigned code, unsigned color, unsigned flips, unsigned w, unsigned h, int left, int top) {
	bool const flipX = flips & 2, flipY = flips & 1;
	top &= 255;
	for (unsigned x = 0; x < w; x++) {
		for (unsigned y = 0; y < h; y++) {
			unsigned const tile = code + 8 * (flipX ? w - 1 - x : x) + (flipY ? h - 1 - y : y);
			int const across = left + 16 * (int) x - hw.copy->left, down = top + 16 * (int) y;
			arcDraw(c, &hw.bodies, tile, hw.bodyPens[color & 15], flipX, flipY, across, down);
			arcDraw(c, &hw.bodies, tile, hw.bodyPens[color & 15], flipX, flipY, across, down - 256);
		}
	}
}

// Those of lohtb: a place down (or none), a code and flips, a color, and a place across. The first lies above the others.
static void bodiesTon(struct ArcCanvas* c) {
	for (int n = 174; n >= 0; n--) {
		const uint8_t* const s = board.list + 6 + 8 * n;
		if (!(s[1] & 1)) {
			body(c, word(s + 2) & 0xFFF, s[4], s[3] >> 6, 1, 1, (int) (word(s + 6) & 0x3FF) - 256, 241 - s[0]);
		}
	}
}

// loht_ms's: the same in four bytes, and the color with the place's highest bit in another list. The last lies above the others.
static void bodiesModular(struct ArcCanvas* c) {
	for (unsigned n = 0; n < 127; n++) {
		const uint8_t* const s = board.list + 4 + 4 * n;
		uint8_t const more = board.list[0x205 + 4 * n];
		body(c, word(s + 1) & 0xFFF, more, s[2] >> 6, 1, 1, ((s[3] | (more & 0x80) << 1) + 256) & 0x1FF, 241 - s[0]);
	}
}

// hharryb2's: up to 2 by 8 tiles
static void bodiesHharry(struct ArcCanvas* c) {
	for (unsigned n = 0; n < 64; n++) {
		const uint8_t* const s = board.list + 16 * n;
		if (s[1] & 1) {
			unsigned const w = 1u << (s[4] >> 6 & 1), h = 1u << (s[4] >> 4 & 3);
			body(c, word(s + 2) & 0xFFF, s[4], s[3] >> 6, w, h, (int) (word(s + 6) & 0x3FF) - 8, 256 - 16 * (int) h - s[0]);
		}
	}
}

// Where a map's line 0 and dot 0 are
static void place(enum Layer layer, unsigned* across, unsigned* down) {
	if (hw.kind == MODULAR) {
		const uint16_t* const s = board.scroll + (layer == FRONT ? 2 : 0);
		*across = 0u - s[0], *down = ~(unsigned) s[1];
	} else {
		// (The numbers are what the programs take from the originals' and, for the M84's, where that has its maps.)
		static const uint8_t moved[2][LAYERS] = { { 0x38, 0x3C }, { 0x40 - 4, 0x3C - 6 } };
		const uint16_t* const s = board.scroll + 2 * layer;
		*across = s[1] + (unsigned) moved[hw.kind == TON_M84][layer], *down = (s[0] & 0xFF) | (s[1] >> 15) << 8;
	}
}

static void mapLine(uint16_t* to, enum Layer layer, unsigned across, unsigned line) {
	const struct ArcTiles* const tiles = &hw.tiles[hw.tiles[layer].count ? layer : FRONT];
	const uint8_t* const row = maps[layer] + (line >> 3 & 63) * 256;
	int const width = hw.copy->width;
	for (int x = 0; x < width;) {
		const uint8_t* const cell = row + (across >> 3 & 63) * 4;
		unsigned const code = word(cell), look = word(cell + 2);
		const uint16_t* const pens = hw.pens[layer][look >> (hw.kind == TON_M84 ? 7 : 6) & 3][look & 15];
		const uint8_t* const from = tiles->dots + (size_t) ((code & 0x3FFF) % tiles->count) * 64 + (code & 0x8000 ? ~line & 7 : line & 7) * 8;
		unsigned const turned = code & 0x4000 ? 7 : 0;
		do {
			to[x++] = pens[from[(across++ & 7) ^ turned]];
		} while (across & 7 && x < width);
	}
}

// Its color: 0 to 255 for the sprites', and from there on the maps'
static uint32_t color(unsigned n) {
	unsigned rgb;
	if (hw.kind == MODULAR) {      // (The maps' come first there, the numbers are inverted, and a bus of bytes begins with the higher one.)
		unsigned const at = n ^ 0x10E;
		rgb = board.colors[at] | (unsigned) board.colors[0x400 + at] << 8;
	} else {
		rgb = word(board.colors + 2 * (hw.kind == TON_M84 && n >= 256 ? n : n ^ 15));
	}
	return ((rgb & 15) << 16 | (rgb >> 4 & 15) << 8 | (rgb >> 8 & 15)) * 17;
}

static void drawTo(int end) {
	if (arcPictureSkipped) {
		return;
	}
	static void (*const draw[KINDS])(struct ArcCanvas* c) = { bodiesTon, bodiesModular, bodiesHharry };
	int const from = drawn, width = hw.copy->width;
	end = end < HEIGHT ? end : HEIGHT;
	if (end <= from) {
		return;
	}
	drawn = end;
	struct ArcCanvas canvas = { .dots = bodies[0], .width = WIDTH_MAX, .height = HEIGHT, .left = 0, .top = from, .right = width, .bottom = end };
	memset(bodies[from], 0, sizeof(bodies[0]) * (size_t) (end - from));
	draw[hw.kind](&canvas);
	uint32_t colors[M72_NUMBER + 1];
	for (unsigned i = 0; i <= M72_NUMBER; i++) {
		colors[i] = color(i);
	}
	for (int y = from; y < end; y++) {
		uint16_t line[LAYERS][WIDTH_MAX];
		bool const still = standsStill(y);
		for (unsigned l = FRONT; l < LAYERS; l++) {
			unsigned across = 0, down = 0;
			if (l != FRONT || !still) {
				place((enum Layer) l, &across, &down);
			}
			mapLine(line[l], (enum Layer) l, across + hw.copy->left, down + (unsigned) y);
		}
		for (int x = 0; x < width; x++) {
			uint16_t const front = line[FRONT][x], rear = line[REAR][x];
			// (loht_ms puts the sprites that it doesn't need behind the still lines, so there are none in them.)
			uint16_t const b = still && hw.kind != TON_M84 ? 0 : bodies[y][x];
			uint16_t const dot = (front & M72_CLEAR) || (front & M72_ABOVE) < (rear & M72_ABOVE) ? rear : front;
			arcPicture[y * width + x] = colors[b && !((front | rear) & M72_HIDES) ? b : dot & M72_NUMBER];
		}
	}
}

// Before something changes that the picture is made of: what the screen has shown is drawn.
static void changes(void) {
	uint64_t const now = nowTicks();
	drawTo((int) (now / hw.copy->line) - (hw.copy->lines - HEIGHT));
}

// --- The Z80 ---

static int64_t beatDue(void) {
	return board.beat > 0 ? arcCycles(&board.soundClock, board.beat) : 0;
}

static void pins(void) {
	bool const chip = hw.kind == TON_M84 && ym2151Irq(&board.fm, board.fm.at);
	int64_t const timer = hw.kind == TON_M84 ? ym2151Next(&board.fm) : INT64_MAX, beat = beatDue();
	board.sub.irq = board.asks || chip;
	board.sub.vector = (uint8_t) (0xFF & (board.asks ? 0xDF : 0xFF) & (chip ? 0xEF : 0xFF));  // (hharryb2's: RST 18, RST 28, or RST 8 for both)
	board.sub.event = timer < beat ? timer : beat;
}

static int64_t chipTime(int64_t cycle) {
	return arcCycles(&board.chipClock, arcTicks(&board.soundClock, cycle));
}

static void chipsTo(int64_t now) {
	if (hw.kind == TON_M84) {
		ym2151ToOne(&board.fm, now, &fm[0]);
		return;
	}
	for (unsigned i = 0; i < 2; i++) {
		ym2203To(&board.opn[i], chipTime(now), &fm[i], &tones[i]);
	}
}

// The joysticks, buttons and switches of loht_ms are wired to the YM2203s' ports.
static uint8_t wired(unsigned chip, unsigned port) {
	static const uint8_t from[2][8] = { { 6, 14, 1, 0, 2, 3, 17, 16 }, { 9, 8, 10, 11, 19, 18, 7, 15 } };
	if (chip) {
		return (uint8_t) (*hw.port[SWITCHES] >> (port ? 0 : 8));
	}
	uint32_t const all = (*hw.port[IN0] & 0xFFFF) | *hw.port[IN1] << 16;
	uint8_t data = 0;
	for (unsigned i = 0; i < 8; i++) {
		data |= (uint8_t) ((all >> from[port][i] & 1) << i);
	}
	return data;
}

static uint8_t chipRead(unsigned n, unsigned port) {
	struct Ym2203* const y = &board.opn[n];
	if (port && hw.kind == MODULAR && (y->address == 14 || y->address == 15)) {
		return wired(n, y->address & 1u);
	}
	chipsTo(arcZ80Now());
	return ym2203Read(y, port, chipTime(arcZ80Now()));
}

static void chipWrite(unsigned n, unsigned port, uint8_t data) {
	chipsTo(arcZ80Now());
	ym2203Write(&board.opn[n], port, data, chipTime(arcZ80Now()));
}

// 16 KB of the ROM can be changed for others: the samples are in them.
static void windowSet(void) {
	uint32_t at = 0x8000;
	if (hw.kind == TON_M72) {
		at += (board.control & 7u) * 0x4000;
	} else if (hw.kind == MODULAR) {
		at += board.control & 0x80 ? 0x4000 : 0;
	} else if (board.control & 4) {
		at = 0x10000 + (board.control & 3u) * 0x4000;
	}
	arcZ80Map(&subBus, 0x8000, 0xBFFF, hw.sound->data + (at & (uint32_t) (hw.sound->size - 1)), NULL);
}

static void controlSet(uint8_t data) {
	board.control = data;
	windowSet();
}

static void askEnds(void) {
	board.asks = 0;
	pins();
}

static uint8_t readTon(uint16_t at) {
	switch (at >> 10) {
	case 0xE000 >> 10: case 0xE400 >> 10: return chipRead(at >> 10 & 1, at & 1);
	case 0xE800 >> 10: askEnds(); return board.latch;
	default: return 0;
	}
}

static void writeTon(uint16_t at, uint8_t data) {
	switch (at >> 10) {
	case 0xE000 >> 10: case 0xE400 >> 10: chipWrite(at >> 10 & 1, at & 1, data); break;
	case 0xEC00 >> 10: board.sample = data; break;
	case 0xF000 >> 10: controlSet(data); break;
	default: break;
	}
}

static uint8_t readModular(uint16_t at) {
	if (at >= 0xFF00) {
		return at >= 0xFFF0 ? board.letters[at & 15] : soundRam[at & (SOUND_RAM - 1)];
	}
	return (at & 0xFFFC) == 0xC008 ? chipRead(at >> 1 & 1, at & 1) : 0;
}

static void writeModular(uint16_t at, uint8_t data) {
	if (at >= 0xFF00) {
		*(at >= 0xFFF0 ? &board.letters[at & 15] : &soundRam[at & (SOUND_RAM - 1)]) = data;
	} else if (at >= 0x8000 && at < 0xC000) {
		controlSet(data);
	} else if ((at & 0xFFFC) == 0xC000 && !(board.control & 0x80)) {
		chipWrite(at >> 1 & 1, at & 1, data);
	} else if (at == 0xC000) {
		askEnds();
	}
}

static uint8_t readHharry(uint16_t at) {
	(void) at;
	return 0;
}

static void writeHharry(uint16_t at, uint8_t data) {
	if (at == 0xE000) {
		controlSet(data);
	} else if (at == 0xE001) {
		board.sample = data;
	}
}

static uint8_t portInSound(uint16_t port) {
	port &= 0xFF;
	if (hw.kind != TON_M84 || (port > 1 && port != 0x80)) {
		return 0;
	}
	if (port == 0x80) {
		return board.latch;
	}
	chipsTo(arcZ80Now());
	uint8_t const data = ym2151Read(&board.fm, port, arcZ80Now());
	pins();
	return data;
}

static void portOutSound(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (hw.kind == TON_M84 && port < 2) {
		chipsTo(arcZ80Now());
		ym2151Write(&board.fm, port, data);
		pins();
	} else if (hw.kind == TON_M84 && port == 0x83) {
		askEnds();
	}
}

// The MSM5205 takes a nibble: of a byte the lower one first, and with the higher one comes an NMI for the next byte. On loht_ms the Z80 is
// interrupted for each and splits the bytes itself.
static void nibble(int64_t now) {
	bool const modular = hw.kind == MODULAR;
	int level = 0;
	if (board.control & (modular ? 0x10 : 8)) {
		msm5205Reset(&board.voice);
	} else {
		level = msm5205Next(&board.voice, (modular ? board.control : board.second ? board.sample >> 4 : board.sample) & 15u);
	}
	arcDacTo(&board.dac, SAMPLE, now, &spoken);
	arcDacLevels(&board.dac, (int16_t) level, (int16_t) level);
	if (modular) {
		board.asks = 1;
	} else {
		board.sub.nmi |= board.second;
		board.second ^= 1;
	}
}

static void event(int64_t now) {
	if (now >= beatDue()) {
		board.beat += hw.copy->hertz / NIBBLES;
		nibble(now);
	}
	if (hw.kind == TON_M84) {
		chipsTo(now);
	}
	pins();
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sub, &subBus, arcCycles(&board.soundClock, ticks));
}

static void soundSend(uint8_t data) {
	soundTo(nowTicks());
	board.latch = data;
	board.asks = 1;
	pins();
}

// --- The V30's bus ---

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	uint32_t const own = address - hw.copy->list;
	if (address - hw.copy->colors < COLORS) {
		return (uint16_t) word(board.colors + (address - hw.copy->colors));
	}
	if (hw.copy->list) {
		return own < LIST ? (uint16_t) word(board.list + own) : 0;
	}
	if (address - (hw.copy->work + 0xA000) < 0x400) {  // (lohtb: reading here hands the new list over)
		changes();
		memcpy(board.list, board.work + 0xA800, LIST);
		return (uint16_t) word(board.work + (address - hw.copy->work));
	}
	return 0;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	uint32_t const own = address - hw.copy->list;
	if (address - hw.copy->colors < COLORS) {
		changes();
		wordSet(board.colors + (address - hw.copy->colors), data, mask);
	} else if (hw.copy->list && own < LIST) {
		changes();
		wordSet(board.list + own, data, mask);
	}
}

static uint8_t vector(void) {  // (nothing puts a number on the bus)
	board.cpu.irq &= hw.kind != TON_M84;  // (hharryb2's program has nothing to end it with)
	return 0xFF;
}

static uint16_t portIn(uint16_t port, uint16_t mask) {
	(void) mask;
	unsigned const at = port - (hw.kind == TON_M72 ? 0x20u : 0);
	if (hw.kind != MODULAR) {
		return at < 2 * PORTS ? (uint16_t) *hw.port[at >> 1] : 0;
	}
	if (port & ~0x2Fu) {
		return 0;
	}
	soundTo(nowTicks());
	return (uint16_t) (board.letters[(port & 15) + 1] | board.letters[port & 15] << 8);
}

static void portOut(uint16_t port, uint16_t data, uint16_t mask) {
	static const uint16_t ends[KINDS] = { 0x800, 0x2000, 0 };
	if (port >= 0x1000 && port < 0x1010) {
		uint16_t* const s = &board.scroll[port >> 1 & 7];
		changes();
		*s = (uint16_t) ((*s & ~mask) | (data & mask));
	} else if (port && port == ends[hw.kind]) {
		board.cpu.irq = 0;
	} else if (hw.kind == MODULAR && !(port & ~0x2Fu)) {
		soundTo(nowTicks());
		board.letters[(port & 15) + 1] = mask & 0x00FF ? (uint8_t) data : board.letters[(port & 15) + 1];
		board.letters[port & 15] = mask & 0xFF00 ? (uint8_t) (data >> 8) : board.letters[port & 15];
	} else if (mask & 0x00FF && port == (hw.kind == TON_M72 ? 0x2E : hw.kind == TON_M84 ? 0x0E : 0xFFFF)) {
		soundSend((uint8_t) data);
	}
}

// --- Loading ---

static struct ArcStream* const streams[] = { &spoken, &fm[0], &fm[1], &tones[0], &tones[1] };

static unsigned streamCount(void) {
	return hw.kind == TON_M84 ? 2 : 5;
}

static void clocksSet(void) {
	const struct Copy* const c = hw.copy;
	board.clock.hertz = (uint64_t) c->cpu * arcCpuPercent / 100, board.soundClock.hertz = c->sound, board.chipClock.hertz = c->chips;
	board.clock.base = board.soundClock.base = board.chipClock.base = c->hertz;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base, board.soundClock.rest %= board.soundClock.base, board.chipClock.rest %= board.chipClock.base;
	arcNecLoaded(&board.cpu, &bus);
	arcZ80Loaded(&board.sub);
	ym2151Loaded(&board.fm), ym2203Loaded(&board.opn[0]), ym2203Loaded(&board.opn[1]);
	msm5205Loaded(&board.voice);
	arcDacLoaded(&board.dac, SAMPLE);
	for (unsigned i = 0; i < streamCount(); i++) {
		arcStreamLoaded(streams[i]);
	}
	board.beat = board.beat < -(int64_t) hw.ticks || board.beat > (int64_t) hw.ticks ? 0 : board.beat;
	board.asks &= 1, board.second &= 1;
	windowSet();
}

static void unload(void) {
	arcTilesFree(&hw.tiles[FRONT]), arcTilesFree(&hw.tiles[REAR]), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static const struct Copy* wanted(void) {
	for (unsigned i = 0; i < KINDS; i++) {
		if (!strcmp(copies[i].set, arcGame.wiredAs->name)) {
			return &copies[i];
		}
	}
	return NULL;
}

bool m72CopyIs(void) {
	return wanted();
}

static void busSet(uint8_t* program) {
	const struct Copy* const c = hw.copy;
	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_V30, bus.vector = vector;
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut;
	arcNecMap(&bus, 0x00000, hw.kind == TON_M84 ? 0x3FFFF : 0x7FFFF, program, NULL);
	if (hw.kind == TON_M84) {
		arcNecMap(&bus, 0x60000, 0x7FFFF, program + 0x60000, NULL);
	}
	arcNecMap(&bus, 0xF0000, 0xFFFFF, program + 0xF0000, NULL);
	arcNecMap(&bus, 0xD0000, 0xD0000 + MAP - 1, maps[FRONT], maps[FRONT]);
	arcNecMap(&bus, c->rear, c->rear + MAP - 1, maps[REAR], maps[REAR]);
	arcNecMap(&bus, c->work, c->work + c->workSize - 1, board.work, board.work);
	uint32_t const functions[] = { c->colors, c->colors + 0x400, c->list ? c->list : c->work + 0xA000, c->list ? c->list + 0x400 : c->work + 0xA000 };
	for (unsigned i = 0; i < 4; i++) {
		arcNecMap(&bus, functions[i], functions[i] + 0x3FF, NULL, i < 2 || c->list ? NULL : board.work + (functions[i] - c->work));
	}
}

static void subBusSet(void) {
	memset(&subBus, 0, sizeof(subBus));
	arcZ80Map(&subBus, 0x0000, 0x7FFF, hw.sound->data, NULL);
	subBus.in = portInSound, subBus.out = portOutSound, subBus.event = event;
	if (hw.kind == TON_M72) {
		subBus.readOther = readTon, subBus.writeOther = writeTon;
		arcZ80Map(&subBus, 0xF800, 0xFFFF, soundRam, soundRam);
	} else if (hw.kind == MODULAR) {
		subBus.readOther = readModular, subBus.writeOther = writeModular;
		arcZ80Map(&subBus, 0xF000, 0xFEFF, soundRam, soundRam);
	} else {
		subBus.readOther = readHharry, subBus.writeOther = writeHharry;
		arcZ80Map(&subBus, 0xC000, 0xDFFF, hw.sound->data + 0xC000, NULL);
		arcZ80Map(&subBus, 0xF000, 0xFFFF, soundRam, soundRam);
	}
	windowSet();
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "DSW" };
	struct ArcMemory* const program = arcMemory("maincpu");
	memset(&hw, 0, sizeof(hw));
	hw.copy = wanted(), hw.sound = arcMemory("soundcpu");
	bool good = hw.copy && program && program->size >= 0x100000 && hw.sound && hw.sound->size >= 0x10000 && !(hw.sound->size & (hw.sound->size - 1));
	hw.kind = good ? (enum Kind) (hw.copy - copies) : TON_M72;
	good = good && iremPlanes(&hw.bodies, "sprites", IREM_BODIES) && iremPlanes(&hw.tiles[FRONT], "tiles0", IREM_TILES);
	good = good && (hw.kind == TON_M84 || iremPlanes(&hw.tiles[REAR], "tiles1", IREM_TILES));
	if (!good) {
		unload();
		snprintf(problem, size, "%s's ROMs aren't what its board needs", arcGame.set->name);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.ticks = (uint32_t) hw.copy->line * hw.copy->lines;
	m72Pens(hw.pens, hw.bodyPens, false);
	busSet(program->data);
	subBusSet();

	arcOutput.width = hw.copy->width, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) hw.copy->hertz / hw.ticks;
	arcOutput.aspect = 4.0 / 3.0;
	arcOutput.soundRate = (double) hw.copy->sound / SAMPLE;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, hw.copy->workSize, hw.copy->work };
	arcWatched[1] = (struct ArcWork) { maps[FRONT], MAP, 0xD0000 };
	arcWatched[2] = (struct ArcWork) { maps[REAR], MAP, hw.copy->rear };
	arcWatched[3] = (struct ArcWork) { board.list, LIST, hw.copy->list };
	arcWatched[4] = (struct ArcWork) { board.colors, COLORS, hw.copy->colors };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.scroll, sizeof(board.scroll), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(maps, sizeof(maps), NULL);
	arcStatePart(soundRam, sizeof(soundRam), NULL);
	for (unsigned i = 0; i < streamCount(); i++) {
		arcStreamPart(streams[i]);
	}
	return true;
}

// --- Running ---

static void power(void) {
	double const rate = arcOutput.soundRate, chips = hw.copy->chips;
	memset(&board, 0, sizeof(board));
	memset(maps, 0, sizeof(maps)), memset(soundRam, 0, sizeof(soundRam));
	clocksSet();
	ym2151Power(&board.fm);
	for (unsigned i = 0; i < 2; i++) {
		ym2203Power(&board.opn[i]);
		// (The YM2203s twice as loud as the originals' YM2151, whose two outputs come together: the same notes are as loud then. Their
		// other half isn't used by either program.)
		arcStreamSet(&fm[i], hw.kind == TON_M84 ? rate : chips / YM2203_FM, rate, hw.kind == TON_M84 ? 0.33 : 0.66);
		arcStreamSet(&tones[i], chips / YM2203_PSG, rate, 0.33);
	}
	arcDacPower(&board.dac);
	arcStreamSet(&spoken, rate, rate, 16 * hw.copy->voice);
	board.beat = hw.copy->hertz / NIBBLES;
	windowSet();
	arcZ80Power(&board.sub);
	pins();
	arcNecPower(&board.cpu, &bus);
}

static void soundFrame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	int64_t const end = arcCycles(&board.soundClock, hw.ticks);
	chipsTo(end);
	arcDacTo(&board.dac, SAMPLE, end, &spoken);
	unsigned const n = spoken.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	for (unsigned i = 0; i < streamCount(); i++) {
		arcStreamMix(streams[i], sums, n);
	}
	arcSoundFinish(sums, n);

	int64_t const passed = arcClockFrame(&board.soundClock, hw.ticks), chips = arcClockFrame(&board.chipClock, hw.ticks);
	arcZ80Frame(&board.sub, passed);
	arcDacFrame(&board.dac, passed);
	if (hw.kind == TON_M84) {
		ym2151Frame(&board.fm, passed);
	} else {
		ym2203Frame(&board.opn[0], chips), ym2203Frame(&board.opn[1], chips);
	}
	board.beat -= hw.ticks;
	pins();
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	drawn = 0;
	board.cpu.irq = 1;
	arcNecRun(&board.cpu, &bus, arcCycles(&board.clock, hw.ticks));
	soundTo(hw.ticks);
	drawTo(HEIGHT);
	soundFrame();
	arcNecFrame(&board.cpu, &bus, arcClockFrame(&board.clock, hw.ticks));
}

static void mode(void) {
}

const struct ArcBoard m72CopyBoard = { "Copies of the M72's and the M84's games", load, unload, power, frame, mode };
