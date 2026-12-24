/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/klax.cpp (BSD-3-Clause). */

// The small board of 1990: a 68000, whose only sound chip is an MSM6295 of its own. The bootleggers' board has a Z80 instead, which feeds two
// MSM5205s with samples and gets its orders through memory that both processors see.

#include "atarigen.h"
#include "../msm5205.h"

#include <string.h>

enum { WIDTH = 336, HEIGHT = 240, PROGRAM = 0x40000, COLUMNS = 60, ROWS = 32, BLINK = 32 };
enum { MAP = 0, BANDS = 0x7C0, KINDS = 0x800, OBJECTS = 0x1000, WORK = 0x1400, VIDEO = 0x2000, TALK = 0x780 };  // words of the memory at 3F0000
enum { OKI_CLOCK = 8, OKI_SAMPLE = 132 };      // the MSM6295's, in the main processor's cycles, and its sample's
enum { VOICES = 2, BEATS = 12000, STEPS = 4, Z80_ROM = 0x8000, Z80_RAM = 0x80 };  // the bootleg's sample chips turn their clock line over 12,000 times a second

static struct {
	struct Oki6295 oki;
	int64_t okiEarly;                          // the part of a sample that the frame before left
	// The bootleg's
	struct ArcZ80 z80;
	int64_t at, early;
	struct ArcClock beats;
	int64_t beat;                              // the next one
	struct Msm5205 voice[VOICES];
	uint8_t sample[VOICES], loud[VOICES];      // the bytes that they have, and how loud they are
	uint8_t bank, stands, isSecond, isHigh;    // the ROM's part; the chips held in reset; which half of the bytes; and the clock line
	uint8_t ram[Z80_RAM];                      // of the Z80 alone
} board;
static struct {
	bool isBootleg;
	uint16_t rom[PROGRAM / 2];
	const uint8_t* z80;
	struct ArcTiles tiles, sprites;
	struct AtariMo objects;
	const uint32_t* in[2];
	struct Oki6295Rom samples;
} hw;
static struct ArcZ80Bus z80Bus;
static struct ArcStream sounds[VOICES];
static bool running;                           // the Z80 does

// --- Sound ---

static void okiTo(int64_t units) {
	oki6295To(&board.oki, &hw.samples, (units + board.okiEarly) / ((int64_t) atariPace()->main * OKI_CLOCK * OKI_SAMPLE), &sounds[0]);
}

// --- Memory ---

static uint16_t read(uint32_t at, uint16_t mask) {
	at &= ~1u;
	if (at >= 0x0E0000 && at < 0x0E1000) {
		return atariKeptRead(at);
	}
	if (at >= 0x3E0000 && at < 0x3E0800) {
		return atari.palette[(at & 0x7FF) >> 1];
	}
	switch (at) {
	case 0x260000: return (uint16_t) ((*hw.in[0] & ~0x800u) | (atariBlank() ? 0x800 : 0));
	case 0x260002: return (uint16_t) *hw.in[1];
	case 0x270000:
		if (mask & 0xFF && !hw.isBootleg) {
			okiTo(atariNow());
			return oki6295Read(&board.oki);
		}
		return 0;
	default: return 0;
	}
}

static void write(uint32_t at, uint16_t data, uint16_t mask) {
	at &= ~1u;
	if (at >= 0x0E0000 && at < 0x0E1000) {
		atariKeptWrite(at, data, mask);
	} else if (at >= 0x3E0000 && at < 0x3E0800) {
		if (mask & 0xFF00) {
			atari.palette[(at & 0x7FF) >> 1] = data & 0xFF00;
		}
	} else if (hw.isBootleg) {
		if (at == 0x260004) {
			atariKeptUnlock();
		} else if (at == 0x260006) {
			atariAsk(0, 4, false);
		}
	} else if (at >= 0x1F0000 && at < 0x200000) {
		atariKeptUnlock();
	} else if (at == 0x270000 && mask & 0xFF) {
		okiTo(atariNow());
		oki6295Write(&board.oki, &hw.samples, (uint8_t) data);
	} else if (at == 0x2E0000) {
		atariKick();
	} else if (at == 0x360000) {
		atariAsk(0, 4, false);
	}
}

// --- The bootleg's Z80 ---

static void z80BankSet(void) {
	arcZ80Map(&z80Bus, 0x8000, 0xFFFF, hw.z80 + board.bank * Z80_ROM, NULL);
}

static uint8_t z80Read(uint16_t at) {
	if (at >= 0x4F00 && at < 0x4F80) {
		return (uint8_t) (atari.video[TALK + (at >> 1 & 0x3F)] >> (at & 1 ? 0 : 8));
	}
	return at >= 0x4F80 && at < 0x5000 ? board.ram[at & 0x7F] : 0;
}

static void z80Write(uint16_t at, uint8_t data) {
	if (at >> 8 == 0x28) {
		board.sample[0] = at & 2 ? data : board.sample[0], board.sample[1] = at & 1 ? data : board.sample[1];
	} else if (at == 0x3000) {
		static const uint8_t loud[4] = { 4, 2, 3, 1 };
		board.bank = data & 3, board.stands = data >> 2 & 3;
		board.loud[0] = loud[data >> 4 & 3], board.loud[1] = loud[data >> 6];
		z80BankSet();
	} else if (at >= 0x4F00 && at < 0x4F80) {
		uint16_t* const to = &atari.video[TALK + (at >> 1 & 0x3F)];
		*to = (uint16_t) (at & 1 ? (*to & 0xFF00) | data : (*to & 0xFF) | data << 8);
	} else if (at >= 0x4F80 && at < 0x5000) {
		board.ram[at & 0x7F] = data;
	}
}

static void z80Run(int64_t until) {
	running = true;
	arcZ80Run(&board.z80, &z80Bus, until);
	board.at = board.z80.clock;
	running = false;
}

static int64_t next(void) {
	return hw.isBootleg ? (int64_t) arcTicks(&board.beats, board.beat) : ATARI_NEVER;
}

// The first chip's clock line is turned over: the Z80 is asked for more, and with its low end both chips take what they have
static void happen(int64_t now) {
	(void) now;
	for (unsigned n = 0; n < VOICES; n++) {
		for (unsigned i = 0; i < STEPS; i++) {
			int32_t const level = (board.voice[n].level & ~3) * 2 * board.loud[n];  // (its converter has ten bits)
			arcStreamAdd(&sounds[n], level, level);
		}
	}
	board.beat++;
	board.isHigh ^= 1;
	board.z80.nmi |= board.isHigh && !board.isSecond;
	if (!board.isHigh) {
		for (unsigned n = 0; n < VOICES; n++) {
			if (board.stands >> n & 1) {
				msm5205Reset(&board.voice[n]);
			} else {
				msm5205Next(&board.voice[n], board.sample[n] >> (board.isSecond ? 4 : 0) & 15);
			}
		}
	}
	board.isSecond ^= 1;
}

static void others(struct Turns* t) {
	if (hw.isBootleg) {
		t->cpus[t->count++] = (struct TurnsCpu) { z80Run, &board.at, atariPace()->main, NULL, (int32_t) board.early };
	}
}

// --- Picture ---

static void blank(void) {
	atariAsk(0, 4, true);
}
static void line(int now) {
	if (!(now & BLINK) && now < HEIGHT && !hw.isBootleg) {
		atariAsk(0, 4, true);
	}
}

static struct ArcCell tile(unsigned column, unsigned row) {
	unsigned const at = column * ROWS + row;
	uint16_t const data = atari.video[MAP + at];
	return (struct ArcCell) { data & 0x1FFF, &atariPens[0x100 + (atari.video[KINDS + at] >> 8 & 0x0F) * 16], data >> 15, false };
}

static const struct AtariMoWiring objectsWiring = {
	.linked = true, .band = 8,
	.link = { 0xFF }, .tile = { 0, 0xFFF }, .color = { 0, 0, 0x0F }, .x = { 0, 0, 0xFF80 }, .y = { 0, 0, 0, 0xFF80 },
	.width = { 0, 0, 0, 0x70 }, .height = { 0, 0, 0, 7 }, .flipX = { 0, 0, 0, 8 },
};

static void draw(struct ArcCanvas* c, struct ArcCanvas* o) {
	struct AtariMoView const view = { .list = atari.video + OBJECTS, .bands = atari.video + BANDS, .left = hw.isBootleg ? 8 : 0, .top = hw.isBootleg ? 7 : 0 };
	atariMoDraw(&hw.objects, &view, o);
	arcMap(c, &hw.tiles, COLUMNS, ROWS, 0, 0, false, false, tile);
	for (int i = c->top * WIDTH; i < c->bottom * WIDTH; i++) {
		if (o->dots[i] != ATARI_NO_OBJECT && (c->dots[i] & 0xF0) != 0xF0) {
			c->dots[i] = o->dots[i];
		}
	}
}

static void color(unsigned at, uint32_t* colors) {
	colors[at >> 1] = atariColor(atari.palette[at & ~1u] | atari.palette[at | 1] >> 8);
}

// --- The board ---

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.sprites);
}

static void loaded(void) {
	oki6295Loaded(&board.oki);
	int64_t const sample = (int64_t) atariPace()->main * OKI_CLOCK * OKI_SAMPLE;
	board.okiEarly = board.okiEarly < 0 || board.okiEarly >= sample ? 0 : board.okiEarly;
	board.bank &= 3, board.stands &= 3, board.isSecond &= 1, board.isHigh &= 1;
	if (hw.isBootleg) {
		arcZ80Loaded(&board.z80);
		board.z80.event = INT64_MAX;
		board.at = board.z80.clock;
		board.early = board.early < 0 || board.early >= atariPace()->main ? 0 : board.early;
		board.beats.hertz = BEATS, board.beats.base = (uint64_t) atariPace()->second;
		board.beats.rest %= board.beats.base;
		for (unsigned n = 0; n < VOICES; n++) {
			msm5205Loaded(&board.voice[n]);
			board.loud[n] = board.loud[n] > 4 ? 4 : board.loud[n];
		}
		z80BankSet();
	}
}

static bool loadEither(bool isBootleg) {
	memset(&hw, 0, sizeof(hw));
	hw.isBootleg = isBootleg;
	struct ArcMemory const *const tiles = arcMemory("tiles"), *const samples = arcMemory("oki"), *const z80 = arcMemory("audiocpu");
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 4, .step = 256, .plane = { 0, 8, 16, 24 } };
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = i, l.y[i] = i * 32;
	}
	l.count = tiles ? (uint32_t) (tiles->size / 32) : 0;
	if (!atariWords(hw.rom, "maincpu", PROGRAM) || !l.count || !(isBootleg ? arcTilesLoad(&hw.tiles, tiles, &l) : atariPackedLoad(&hw.tiles, "tiles")) ||
		!atariPackedLoad(&hw.sprites, "sprites") || (isBootleg ? !z80 || z80->size < 4 * Z80_ROM : !samples || samples->size & (samples->size - 1))) {
		return false;
	}
	atariMoLoad(&hw.objects, &objectsWiring, &hw.sprites);
	hw.in[0] = arcPort("P1"), hw.in[1] = arcPort("P2");
	arc68kMap(&atariBus[0], 0, PROGRAM - 1, hw.rom, NULL);
	arc68kMap(&atariBus[0], 0x3F0000, 0x3F3FFF, atari.video, atari.video);
	if (isBootleg) {
		hw.z80 = z80->data;
		memset(&z80Bus, 0, sizeof(z80Bus));
		z80Bus.readOther = z80Read, z80Bus.writeOther = z80Write;
		arcZ80Map(&z80Bus, 0x0000, 0x0FFF, hw.z80, NULL);
	} else {
		hw.samples = (struct Oki6295Rom) { samples->data, samples->size, samples->size };
	}
	arcStatePart(&board, sizeof(board), loaded);
	arcStreamPart(&sounds[0]);
	arcStreamPart(&sounds[1]);
	arcWork = (struct ArcWork) { (uint8_t*) atari.video, VIDEO * 2, 0x3F0000 };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) (atari.video + WORK), (VIDEO - WORK) * 2, 0x3F2800 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) (atari.video + MAP), KINDS * 2, 0x3F0000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) (atari.video + KINDS), (OBJECTS - KINDS) * 2, 0x3F1000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) (atari.video + OBJECTS), (WORK - OBJECTS) * 2, 0x3F2000 };
	return true;
}
static bool load(void) {
	return loadEither(false);
}
static bool loadBootleg(void) {
	return loadEither(true);
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	oki6295Power(&board.oki, true);
	double const clock = 14318181 / 2.0 / OKI_CLOCK / OKI_SAMPLE;
	for (unsigned n = 0; n < VOICES; n++) {
		arcStreamSet(&sounds[n], hw.isBootleg ? BEATS * STEPS : clock, arcOutput.soundRate, hw.isBootleg ? 1.0 : 16.0);
		msm5205Reset(&board.voice[n]);
		board.loud[n] = 4;
	}
	arcClockSet(&board.beats, BEATS, (uint64_t) atariPace()->second);
	board.beat = 1;
	arcZ80Power(&board.z80);
	board.z80.event = INT64_MAX;
	if (hw.isBootleg) {
		z80BankSet();
	}
}

static void reset(void) {
	if (hw.isBootleg) {
		arcZ80Reset(&board.z80);
	} else {
		int64_t const at = board.oki.at;
		oki6295Power(&board.oki, true);
		board.oki.at = at;
	}
}

static void mix(int32_t* sums, unsigned n, int64_t frame) {
	if (hw.isBootleg) {
		arcStreamMix(&sounds[0], sums, n);
		arcStreamMix(&sounds[1], sums, n);
		int64_t const all = frame + board.early;
		arcZ80Frame(&board.z80, all / atariPace()->main);
		board.at = board.z80.clock;
		board.early = all % atariPace()->main;
		board.beat -= arcClockFrame(&board.beats, (uint64_t) frame);
		return;
	}
	okiTo(frame);
	arcStreamMix(&sounds[0], sums, n);
	int64_t const sample = (int64_t) atariPace()->main * OKI_CLOCK * OKI_SAMPLE;
	oki6295Frame(&board.oki, (frame + board.okiEarly) / sample);
	board.okiEarly = (frame + board.okiEarly) % sample;
}

#define EITHER \
	.pace = ATARI_PACE, .mame = ATARI_PACE_MAME, .dots = 14318181 / 2.0, .width = WIDTH, .height = HEIGHT, .lineDots = 456, .lines = 262, .mains = 1, \
	.kept = 0x800, .palette = 0x400, .color = color, .draw = draw, .read = read, .write = write, .unload = unload, .power = power, .reset = reset, \
	.blank = blank, .every = BLINK, .line = line, .next = next, .happen = happen, .others = others, .mix = mix
const struct AtariMachine klaxMachine = { .name = "klax", .load = load, EITHER };
const struct AtariMachine klaxBootleg = { .name = "klax5bl", .load = loadBootleg, EITHER };
