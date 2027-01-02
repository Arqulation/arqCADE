/* Copyright (c) Nicola Salmoria, Lee Taylor
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's universal/cosmic.cpp and cosmic_v.cpp (BSD-3-Clause). */

// Universal's boards of 1979 and 1980: a Z80, a picture of single dots whose colors stand in a ROM by their place, eight sprites, and a background
// that logic chips make: stars, a grid, or trees and a river. The sounds are circuits, which are played from recordings here where MAME has them too.

#include "cosmic.h"
#include "../dac.h"
#include "../samples.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	TICKS = 10816000, LINE = 704, LINES = 262, FRAME = LINE * LINES, WIDTH = 256, HEIGHT = 192, FIRST = 32, BLANK = FIRST + HEIGHT,
	VIDEO = 0x2000, SPRITES = 0x20, SOUNDS = 818, SOUND_RATE = 48000, DAC_TICKS = 128,
	NO_ENTRY = 0xFF, SECOND_BLANK = 0xCF, FIRST_BLANK = 0xD7,  // what panic's two interrupts have on the bus
	BACKGROUND = 1, FLIP = 0x80,
};
enum Kind { PANIC, COSMICA, MAGSPOT, DEVZONE, NOMNLND };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	struct ArcSamples recorded;
	struct ArcDac dac;
	uint32_t frames;
	uint8_t video[VIDEO], sprites[SPRITES];
	uint8_t colors[3], flip, background;
	uint8_t sounds, dive;                                  // whether there are any; which of cosmica's dives comes next
	uint8_t coins;                                         // the switches as they were
	uint8_t late;
	uint8_t spare[7];
} board;
static struct {
	enum Kind kind;
	const uint8_t *rom, *shades, *back, *back2;
	size_t shadesSize;
	const uint32_t *in[4], *coins, *switches;
	struct ArcTiles small, large;
	uint32_t colors[16];
	uint8_t pens[64];                                      // the sprites' colors
	uint8_t dots[HEIGHT][WIDTH];
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream recordings, tone;

static uint64_t ticksNow(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static unsigned beam(void) {
	return (BLANK + (unsigned) (ticksNow() / LINE)) % LINES;
}

// --- The picture: as it is at the blank ---

static void stars(void) {
	uint8_t const moved = (uint8_t) (board.flip ? 0 - board.frames : board.frames);
	uint8_t bits = 0;
	for (unsigned y = FIRST - 1; y < BLANK; y++) {         // (a line starts with what the one before it read last)
		for (unsigned x = 0; x < WIDTH; x++) {
			uint8_t const at = (uint8_t) (x + moved), slow = at >> 2 & 1;
			if (!(at & 31)) {
				bits = hw.back[at >> 5 | y >> 1 << 3];
			}
			bool const here = !(slow & y & 1) && ((y >> 1 ^ x >> 5) & 1) && ((at ^ bits) & (slow | 0x1E)) == 0x1E;
			if (here && y >= FIRST) {
				hw.dots[y - FIRST][x] = (uint8_t) (bits >> 7 | (bits >> 5 & 2) | (bits >> 3 & 4));
			}
		}
	}
}

static void grid(void) {                                   // its lines down are a bit a dot, and those across are written as lengths
	unsigned at = 0;
	uint8_t count = 0, across = 0;
	for (unsigned y = 0; y < HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x += 8) {
			uint8_t down = hw.back2[x >> 3];
			count = count ? count : hw.back[at++ & 0x7FF];
			if (!++count) {
				across = hw.back[at++ & 0x7FF];
			}
			for (unsigned i = 0; i < 8; i++) {
				if (!(down & across & 0x80)) {
					hw.dots[board.flip ? HEIGHT - 1 - y : y][board.flip ? WIDTH - 1 - x - i : x + i] = 4;
				}
				across = (uint8_t) (across << 1 | 1), down = (uint8_t) (down << 1 | 1);
			}
		}
	}
}

static void river(void) {                                  // and trees: both lie over everything
	for (unsigned y = FIRST; y < BLANK; y++) {
		unsigned const part = y >> 5;
		bool const trees = part == 2 || part == 5;
		uint8_t const water = (uint8_t) (board.frames + y);
		unsigned const from = trees ? 64 : 160, to = trees ? 96 : 176;
		for (unsigned x = from; x < to; x++) {
			unsigned const at = trees ? (x >> 3 & 3) | (y & 31) << 2 | (board.flip ? 0x80 : 0) : (x >> 3 & 1) | (unsigned) water << 1 | 0x200;
			unsigned const one = hw.back[at] >> (7 - (x & 7)) & 1, two = hw.back[at | 0x400] >> (7 - (x & 7)) & 1;
			unsigned const color = trees ? (one & two) | two << 1 | (one & ~two) << 2 : (one & two) | (one | two) << 1 | ((one ^ 1) & x >> 3) << 2;
			if (color) {
				unsigned const row = y - FIRST;
				hw.dots[board.flip ? HEIGHT - 1 - row : row][board.flip ? WIDTH - 1 - x : x] = (uint8_t) color;
			}
		}
	}
}

static uint8_t shadeAt(unsigned column, unsigned y) {
	unsigned const high = hw.kind >= MAGSPOT ? column << 4 | y >> 4 : column >> 1 << 5 | y >> 3;
	unsigned const at = high | board.colors[0] << 9 | (hw.kind == PANIC ? board.colors[2] << 10 : 0);
	return hw.shades[at % hw.shadesSize] >> (board.colors[1] ? 4 : 0) & (hw.kind == COSMICA || hw.kind == NOMNLND ? 7 : 15);
}

static void bitmap(void) {
	for (unsigned y = 0; y < HEIGHT; y++) {
		for (unsigned column = 0; column < WIDTH / 8; column++) {
			uint8_t const bits = board.video[(y + FIRST) << 5 | column];
			if (bits) {
				uint8_t const color = shadeAt(column, y + FIRST);
				for (unsigned i = 0; i < 8; i++) {
					if (bits >> (7 - i) & 1) {
						unsigned const x = 8 * column + i;
						hw.dots[board.flip ? HEIGHT - 1 - y : y][board.flip ? WIDTH - 1 - x : x] = color;
					}
				}
			}
		}
	}
}

static void sprites(void) {
	for (unsigned at = SPRITES; at; at -= 4) {
		const uint8_t* const s = board.sprites + at - 4;
		if (!s[0]) {
			continue;
		}
		bool const small = s[0] & 0x80;
		const struct ArcTiles* const tiles = small ? &hw.small : &hw.large;
		unsigned const size = small ? 16 : 32, code = (~s[0] & 0x3Fu) | (hw.kind == PANIC ? (s[3] & 8u) << 3 : 0);
		unsigned const color = (hw.kind == COSMICA ? ~s[3] & 15u : ~s[3] & 7u) * 4;
		const uint8_t* const dots = tiles->dots + (small ? code : code >> 2) % tiles->count * size * size;
		for (unsigned row = 0; row < size; row++) {
			unsigned const y = s[1] + row - FIRST;         // (from above the picture: far below it)
			if (y >= HEIGHT) {
				continue;
			}
			const uint8_t* const from = dots + (s[0] & 0x40 ? row : size - 1 - row) * size;
			for (unsigned i = 0, x = WIDTH - s[2]; i < size && x < WIDTH; i++, x++) {
				if (from[i]) {
					hw.dots[y][x] = hw.pens[color | from[i]];
				}
			}
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	memset(hw.dots, 0, sizeof(hw.dots));
	if (hw.kind == COSMICA) {
		stars();
	} else if (hw.kind == DEVZONE && board.background) {
		grid();
	}
	bitmap();
	sprites();
	if (hw.kind == NOMNLND && board.background) {
		river();
	}
	for (unsigned y = 0; y < HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			arcPicture[y * WIDTH + x] = hw.colors[hw.dots[y][x]];
		}
	}
}

// --- The sounds ---

static void dacWrite(uint8_t data) {
	int16_t const level = data & 0x80 ? INT16_MAX : 0;
	arcDacTo(&board.dac, DAC_TICKS, (int64_t) ticksNow(), &tone);
	arcDacLevels(&board.dac, level, level);
}

static bool soundsSet(uint8_t data) {
	board.sounds = data;
	for (unsigned i = 0; i < ARC_SAMPLE_CHANNELS && !data; i++) {
		arcSampleStop(&board.recorded, i);
	}
	return data;
}

static void panicSound(unsigned which, uint8_t data) {
	struct ArcSamples* const s = &board.recorded;
	if (which == 11) {
		soundsSet(data);
	}
	if (!board.sounds) {
		return;
	}
	switch (which) {
	case 2:                                                // somebody is caught
		if (!data) {
			arcSampleStop(s, 1);
		} else if (!arcSamplePlaying(s, 1)) {
			arcSampleStop(s, 2);
			arcSampleStart(s, 1, 3, false);
		}
		break;
	case 7:                                                // and gets away
		if (data) {
			arcSampleStop(s, 2);
			arcSampleStart(s, 3, 4, false);
		} else {
			arcSampleStop(s, 3);
		}
		break;
	case 9:
		if (data) {
			arcSampleStart(s, 4, 8, false);
		} else {
			arcSampleStop(s, 4);
		}
		break;
	case 10: dacWrite(data); break;
	}
	if (!data) {
		return;
	}
	switch (which) {
	case 0: arcSampleStart(s, 0, 0, false); break;
	case 1: case 5: arcSampleStart(s, 0, 5, false); break;
	case 3:
		if (!arcSamplePlaying(s, 6)) {
			arcSampleStart(s, 6, 9, true);
		}
		break;
	case 6:
		if (!arcSamplePlaying(s, 1) && !arcSamplePlaying(s, 3)) {
			arcSampleStart(s, 2, 2, false);
		}
		break;
	case 8: arcSampleStart(s, 0, 1, false); break;
	}
}

static void cosmicaSound(unsigned which, uint8_t data) {
	struct ArcSamples* const s = &board.recorded;
	if (which == 11 && soundsSet(data)) {
		arcSampleStart(s, 0, 0, true);
	}
	if (!board.sounds) {
		return;
	}
	switch (which) {
	case 3: case 4: case 5: {
		uint8_t const bit = (uint8_t) (4 >> (which - 3));
		board.dive = (uint8_t) (data ? board.dive | bit : board.dive & ~bit);
		break;
	}
	case 9:
		if (data) {
			arcSampleStart(s, 11, 1, true);
		} else {
			arcSampleStop(s, 11);
		}
		break;
	}
	if (!data) {
		return;
	}
	switch (which) {
	case 0: arcSampleStart(s, 1, 2, false); break;
	case 2:
		if (board.dive >= 2) {
			arcSampleStart(s, board.dive, board.dive + 1u, false);
		}
		break;
	case 6: case 7: case 8: arcSampleStart(s, which + 2, which + 3, false); break;
	}
}

// --- The Z80's memory ---

static uint8_t tank(unsigned which) {                      // (its slanted ways are switches of their own)
	static const uint8_t both[4][2] = { { 0x82, 0xFE }, { 0x0A, 0xFB }, { 0x28, 0xEF }, { 0xA0, 0xBF } };
	uint8_t const lever = (uint8_t) *hw.in[which];
	if (!(*hw.in[3] & 0xC0)) {
		return 0xFF;
	}
	for (unsigned i = 0; i < 4; i++) {
		if (!(lever & both[i][0])) {
			return both[i][1];
		}
	}
	return lever;
}

static uint8_t input(unsigned which) {
	if (hw.kind == NOMNLND && which < 2) {
		return tank(which);
	}
	uint8_t const data = (uint8_t) *hw.in[which];
	if (which == 3 && hw.kind >= MAGSPOT) {
		unsigned const line = beam();
		bool const blank = line >= BLANK || line < FIRST;
		return (uint8_t) ((data & ~1) | (blank != (hw.kind == DEVZONE)));
	}
	return which == 3 && hw.kind == COSMICA ? beam() >> 2 & 0x3F : data;
}

static uint8_t readOther(uint16_t at) {
	if (hw.kind >= MAGSPOT) {
		return at >= 0x5000 && at < 0x5004 ? input(at & 3) : at >= 0x3800 && at < 0x3808 ? !(*hw.switches >> (7 - (at & 7)) & 1) : 0;
	}
	return at >= 0x6800 && at < 0x6804 ? input(at & 3) : 0;
}

static void colorsWrite(unsigned which, uint8_t data) {
	board.colors[which] = data != 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (hw.kind >= MAGSPOT) {
		if (at >= 0x4000 && at < 0x4000 + SPRITES) {
			board.sprites[at & (SPRITES - 1)] = data;
		} else if (at == (hw.kind == NOMNLND ? 0x480A : 0x4800)) {
			dacWrite(data);
		} else if (at == 0x4807) {
			board.background = data != 0;
		} else if (at == 0x480C || at == 0x480D) {
			colorsWrite(at & 1, data);
		} else if (at == 0x480F) {
			board.flip = data >> 7;
		}
	} else if (at >= 0x6000 && at < 0x6000 + SPRITES) {
		board.sprites[at & (SPRITES - 1)] = data;
	} else if (at >= 0x7000 && at < 0x700C) {
		if (hw.kind == PANIC) {
			panicSound(at & 15, data);
		} else {
			cosmicaSound(at & 15, data);
		}
	} else if (at == 0x700C || at == 0x700D || (at == 0x700E && hw.kind == PANIC)) {
		colorsWrite(at & 3, data);
	} else if (at == 0x700F) {
		board.flip = data >> 7;
	} else if ((at == 0x7800 || at == 0x7801) && hw.kind == PANIC && board.sounds && data) {
		arcSampleStart(&board.recorded, at & 1 ? 5 : 0, at & 1 ? 7 : 6, false);
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- The board ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) TICKS * arcCpuPercent, (uint64_t) TICKS * (hw.kind >= MAGSPOT ? 4 : 6) * 100);
}

static void stateLoaded(void) {
	clocksSet();
	arcZ80Loaded(&board.cpu);
	arcDacLoaded(&board.dac, DAC_TICKS);
	arcStreamLoaded(&recordings);
	arcStreamLoaded(&tone);
	board.flip &= 1, board.dive &= 7;
	for (unsigned i = 0; i < 3; i++) {
		board.colors[i] &= 1;
	}
}

static void unload(void) {
	arcTilesFree(&hw.small);
	arcTilesFree(&hw.large);
	arcSamplesFree();
	memset(&hw, 0, sizeof(hw));
}

static void colorsLoad(const uint8_t* prom) {
	for (unsigned i = 0; i < 16; i++) {
		unsigned const red = hw.kind != PANIC && hw.kind >= MAGSPOT && hw.kind != NOMNLND && (i & 9) == 8 ? 0xAA : i & 1 ? 0xFF : 0;
		unsigned const blue = hw.kind == PANIC && (i & 12) == 8 ? 0xAA : i & 4 ? 0xFF : 0;
		hw.colors[i] = red << 16 | (i & 2 ? 0xFF00u : 0) | blue;
	}
	for (unsigned i = 0; i < 32; i++) {
		hw.pens[i] = prom[i] & (hw.kind == MAGSPOT || hw.kind == DEVZONE ? 15 : 7);
		hw.pens[32 + i] = prom[i] >> 4 & 7;
	}
}

static bool load(char* problem, size_t size) {
	static const char* const kinds[] = { "panic", "cosmica", "magspot", "devzone", "nomnlnd" };
	static const char* const old[4] = { "P1", "P2", "DSW", "SYSTEM" }, *const later[4] = { "IN0", "IN1", "IN2", "IN3" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const gfx = arcMemory("gfx1"), *const prom = arcMemory("proms");
	const struct ArcMemory *const shades = arcMemory("user1"), *const back = arcMemory("user2"), *const back2 = arcMemory("user3");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
		hw.kind = !strcmp(arcGame.set->machine, kinds[i]) ? (enum Kind) i : hw.kind;
	}
	struct ArcLayout small = { .width = 16, .height = 16, .planes = 2, .step = 256 }, large = { .width = 32, .height = 32, .planes = 2, .step = 1024 };
	if (gfx) {
		small.count = gfx->size / 64, large.count = gfx->size / 256;
		small.plane[1] = large.plane[1] = gfx->size * 4;
	}
	for (unsigned i = 0; i < 32; i++) {
		large.x[i] = i / 8 * 256 + i % 8, large.y[i] = 8 * i;
		if (i < 16) {
			small.x[i] = i / 8 * 128 + i % 8, small.y[i] = 8 * i;
		}
	}
	size_t const backSize = hw.kind == COSMICA ? 0x400 : hw.kind >= DEVZONE ? 0x800 : 0;
	if (!program || program->size < 0x4000 || !prom || prom->size < 32 || !shades || !shades->size || !gfx || (backSize && (!back || back->size < backSize))
			|| (hw.kind == DEVZONE && (!back2 || back2->size < 32)) || !arcTilesLoad(&hw.small, gfx, &small) || !arcTilesLoad(&hw.large, gfx, &large)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.rom = program->data, hw.shades = shades->data, hw.shadesSize = shades->size;
	hw.back = back ? back->data : NULL, hw.back2 = back2 ? back2->data : NULL;
	colorsLoad(prom->data);
	for (unsigned i = 0; i < 4; i++) {
		hw.in[i] = arcPort(hw.kind >= MAGSPOT ? later[i] : old[i]);
	}
	hw.coins = arcPort(hw.kind == PANIC ? "SYSTEM" : hw.kind == COSMICA ? "FAKE" : hw.kind == NOMNLND ? "COIN" : "COINS");
	hw.switches = arcPort("DSW");
	if (hw.kind == PANIC) {
		static const char* const names[] = { "walk", "upordown", "trapped", "falling", "escaping", "ekilled", "death", "elaugh", "extral", "oxygen", "coin", NULL };
		arcSamplesLoad("panic", names, problem, size);
	} else if (hw.kind == COSMICA) {
		static const char* const names[] = { "backgr", "extend", "divea", "diveb1", "diveb2", "diveb3", "diveb4", "diveb5", "diveb6", "fire", "loudexp", "smallexp", "coin", NULL };
		arcSamplesLoad("cosmica", names, problem, size);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	uint16_t const video = hw.kind >= MAGSPOT ? 0x6000 : 0x4000;
	arcZ80Map(&bus, 0x0000, hw.kind >= MAGSPOT ? 0x2FFF : 0x3FFF, hw.rom, NULL);
	arcZ80Map(&bus, video, video + VIDEO - 1, board.video, board.video);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) TICKS / FRAME, arcOutput.soundRate = SOUNDS * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.video, VIDEO, video };
	arcWatched[1] = (struct ArcWork) { board.sprites, SPRITES, 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&recordings);
	arcStreamPart(&tone);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcClockSet(&board.clock, (uint64_t) TICKS * arcCpuPercent, (uint64_t) TICKS * (hw.kind >= MAGSPOT ? 4 : 6) * 100);
	arcZ80Power(&board.cpu);
	arcSamplesPower(&board.recorded);
	arcDacPower(&board.dac);
	arcStreamSet(&recordings, SOUND_RATE, arcOutput.soundRate, 0.25);
	arcStreamSet(&tone, (double) TICKS / DAC_TICKS, arcOutput.soundRate, 0.5);
	board.cpu.vector = NO_ENTRY, board.sounds = 1, board.late = arcMameLike;
	board.coins = (uint8_t) *hw.coins;
}

static void coins(void) {
	uint8_t const at = (uint8_t) *hw.coins, changed = at ^ board.coins;
	board.coins = at;
	if (hw.kind == PANIC) {
		if (changed & ~at & 0xC0 && board.sounds) {
			arcSampleStart(&board.recorded, 0, 10, false);
		}
	} else if (hw.kind == COSMICA || hw.kind == NOMNLND) {
		board.cpu.nmi |= changed & at & 1;
	} else {
		board.cpu.irq = changed & 1 ? at & 1 : board.cpu.irq;
		board.cpu.nmi |= changed & at & 2 ? 1 : 0;
	}
}

static void ask(uint8_t entry) {
	if (hw.kind == PANIC) {
		board.cpu.irq = 1, board.cpu.vector = entry;
	}
}

static void frame(void) {
	clocksSet();
	coins();
	if (!board.late) {
		ask(FIRST_BLANK);
	}
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, (LINES - BLANK) * LINE));
	ask(SECOND_BLANK);
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, FRAME));
	show();
	board.frames++;

	static int32_t sums[2 * SOUNDS];
	memset(sums, 0, sizeof(sums));
	arcSamplesTo(&board.recorded, SOUNDS, SOUND_RATE, &recordings);
	arcStreamMix(&recordings, sums, SOUNDS);
	arcDacTo(&board.dac, DAC_TICKS, FRAME, &tone);
	arcStreamMix(&tone, sums, SOUNDS);
	arcDacFrame(&board.dac, FRAME);
	arcSoundFinish(sums, SOUNDS);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, FRAME));
}

static void mode(void) {
}

const struct ArcBoard cosmicBoard = { "Universal's boards of 1979", load, unload, power, frame, mode };
