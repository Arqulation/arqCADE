/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/20pacgal.cpp (BSD-3-Clause). */

// Namco's and Cosmodog's board of 2000 with games of 1981 (20pacgal, 25pacmano): a Z8S180, and two logic chips that make the picture and the sound of the
// old boards: a map, 64 sprites whose shapes and colors the program copies out of its ROM, the stars of one of the games, and three voices, whose waves it
// copies as well, with a DAC beside them.

#include "pacgal.h"
#include "../dac.h"
#include "../eeprom.h"
#include "../slices.h"
#include "../wsg.h"
#include "../z180.h"

#include <stdio.h>
#include <string.h>

enum {
	DOTS = 6144000, LINE = 396, LINES = 256, FRAME = LINE * LINES, WIDTH = 288, HEIGHT = 224,
	CLOCKS = 3, FRAME_CLOCKS = FRAME * CLOCKS,                       // the processor's to a dot
	STEP = DOTS * CLOCKS / WSG_HERTZ, SAMPLE = STEP * WSG_STEPS, SAMPLES = FRAME_CLOCKS / SAMPLE,
	ROM = 0x40000, SPRITES = 0x80, SHAPES = 0x2000, STARS = 0x1000, COLORS = STARS + 64,
};

static struct {
	struct ArcZ180 cpu;
	struct Wsg wsg;
	struct ArcDac dac;
	uint8_t ram[0x1F00];           // from 44000 on: the characters, their colors, and what is the program's
	uint8_t copy[0x2000];          // what lies over the ROM from 48000 on for the second game
	uint8_t chars[0x1000], shapes[SHAPES], sprites[3 * SPRITES], pens[0x100], waves[0x100];
	uint8_t second, asks, turned, late;
	uint8_t seed[2], stars, left;  // left: a byte that the older game's program writes and reads
} board;
static struct Eeprom eeprom;
static struct {
	const uint8_t* rom;
	const uint32_t* in[3];
	uint8_t base;                  // of the sprites' pens
	uint32_t colors[2][COLORS];
} hw;
static struct ArcZ180Bus bus;
static struct ArcClock const clocks = { DOTS * CLOCKS, DOTS, 0 };
static struct ArcStream voices, spoken;

// --- Picture ---

static uint16_t dots[HEIGHT][WIDTH];

static void starsDraw(void) {      // a shift register that makes one step a dot; where most of its bits are as they have to be, the others are a star's color
	unsigned lfsr = board.seed[0] | (unsigned) board.seed[1] << 8, back = board.stars >> 6 & 1;
	unsigned const one = 0x3FC0 | (board.stars >> 3 & 1u) << 14, two = 0x3FC0 | (board.stars >> 3 & 2u) << 14;
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		unsigned const next = (lfsr >> 4 ^ back ^ 1) & 1;
		back = lfsr >> 15;
		lfsr = (lfsr << 1 | next) & 0xFFFF;
		if ((lfsr & 0xFFC0) == one || (lfsr & 0xFFC0) == two) {
			dots[i / WIDTH][i % WIDTH] = (uint16_t) (STARS | (lfsr & 63));
		}
	}
}

static void charsDraw(void) {      // 36 by 28, of which the outer columns are the memory's first and last lines
	bool const turned = board.turned & 1;
	for (unsigned at = 0; at < 0x400; at++) {
		bool const outer = !(at & 0x3C0) || (at & 0x3C0) == 0x3C0;
		int const column = outer ? (int) (at >> 5) + (at < 0x200 ? 34 : -30) : (int) (at & 31) + 2;
		int const row = (int) (outer ? at & 31 : at >> 5) - 2;
		if (row < 0 || row > 27) {
			continue;
		}
		const uint8_t* const shape = &board.chars[board.ram[at] << 4];
		unsigned const color = (board.ram[at | 0x400] & 63u) << 2;
		for (int v = 0; v < 8; v++) {
			unsigned const left = shape[v], right = shape[v + 8];
			for (int u = 0; u < 8; u++) {
				unsigned const from = u < 4 ? right : left, bit = 3 - (u & 3u);
				unsigned const pen = (from >> (bit + 4) & 1) << 1 | (from >> bit & 1);
				if (pen) {
					int const x = 8 * column + u, y = 8 * row + v;
					dots[turned ? HEIGHT - 1 - y : y][turned ? WIDTH - 1 - x : x] = (uint16_t) ((color | pen) << 4);
				}
			}
		}
	}
}

static void spriteDraw(unsigned tile, unsigned color, bool flipX, bool flipY, int left, int up) {
	const uint8_t* const pens = &board.pens[(color & 31) << 2 | hw.base];
	for (int v = 0; v < 16; v++) {
		int const y = up + (flipY ? 15 - v : v);
		unsigned const at = (tile & 0x7F) << 6 | (unsigned) v << 2;
		const uint8_t* const from = &board.shapes[(at & 0x1F83) | (at & 0x3C) << 1 | (at & 0x40) >> 4];
		for (int u = 0; u < 16 && y >= 0 && y < HEIGHT; u++) {
			int const x = left + (flipX ? 15 - u : u);
			unsigned const dot = pens[from[u >> 2] >> (6 - 2 * (u & 3)) & 3] & 15u;
			if (dot && x >= 0 && x < WIDTH) {
				dots[y][x] = (uint16_t) ((dots[y][x] & 0xFF0) | dot);  // (what is behind it has a say in its color)
			}
		}
	}
}

static void spritesDraw(void) {
	for (int n = SPRITES - 2; n >= 0; n -= 2) {
		const uint8_t *const what = &board.sprites[n], *const where = what + SPRITES, *const how = where + SPRITES;
		int const wide = how[0] >> 2 & 1, high = how[0] >> 3 & 1;
		bool const turned = board.second && board.turned & 1;
		bool const flipX = (how[0] & 1) != turned, flipY = (how[0] >> 1 & 1) != turned;
		int const x = where[1] - 41 + 0x100 * (how[1] & 3), y = ((256 - where[0] + 1 - 16 * high) & 0xFF) - 32;
		for (int v = 0; v <= high; v++) {
			for (int u = 0; u <= wide; u++) {
				unsigned const part = (unsigned) ((flipY ? high - v : v) << 1 | (flipX ? wide - u : u));
				spriteDraw(what[0] + part, what[1], flipX, flipY, x + 16 * u, y + 16 * v);
			}
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	memset(dots, 0, sizeof(dots));
	if (board.stars & 0x20) {
		starsDraw();
	}
	charsDraw();
	spritesDraw();
	const uint32_t* const colors = hw.colors[board.second];
	uint32_t* to = arcPicture;
	for (unsigned y = 0; y < HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			*to++ = colors[dots[y][x]];
		}
	}
}

// --- Memory ---

static void lay(void) {            // which of the two lies at 48000
	arcZ180Map(&bus, 0x48000, 0x49FFF, board.second ? board.copy : hw.rom + 0x8000, NULL);
}

static uint8_t otherRead(uint32_t at) {
	return at >= 0x44000 && at < 0x45F00 ? board.ram[at - 0x44000] : at == 0x47100 ? board.left : 0;
}

static void otherWrite(uint32_t at, uint8_t data) {
	if (at >= 0x45040 && at < 0x45060) {
		wsgTo(&board.wsg, board.waves, arcZ180Now() / STEP, &voices);
		wsgWrite(&board.wsg, at & 31, data);
	} else if (at >= 0x44000 && at < 0x45F00) {
		board.ram[at - 0x44000] = data;
	} else if (at >= 0x45F00 && at < 0x46000) {
		wsgTo(&board.wsg, board.waves, arcZ180Now() / STEP, &voices);
		board.waves[at & 0xFF] = data & 15;
	} else if (at >= 0x46000 && at < 0x47000) {
		board.chars[at & 0xFFF] = data;
	} else if (at == 0x47100) {
		board.left = data;
	} else if (at >= 0x48000 && at < 0x4A000) {
		if (board.second) {
			board.copy[at & 0x1FFF] = data;
			if (!(at & 0x1800)) {
				board.ram[at & 0x7FF] = data;
			}
		}
	} else if (at >= 0x4C000 && at < 0x4E000) {
		board.shapes[at & 0x1FFF] = data;
	} else if (at >= 0x4E000 && at < 0x4E000 + sizeof(board.sprites)) {
		board.sprites[at - 0x4E000] = data;
	} else if (at >= 0x4FF00 && at < 0x50000) {
		board.pens[at & 0xFF] = data;
	}
}

static int32_t microseconds(void) {
	return (int32_t) (arcZ180Now() * 1000000 / (DOTS * CLOCKS));
}

static uint8_t in(uint16_t port) {
	switch (port & 0xFF) {
	case 0x80: case 0x81: case 0x82: return (uint8_t) *hw.in[port & 3];
	case 0x87: return (uint8_t) (eepromOut(&eeprom, microseconds()) << 7);
	default: return 0;
	}
}

static void out(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 0x82:
		board.asks = data & 1;
		board.cpu.irq[0] = board.asks ? board.cpu.irq[0] : 0;
		break;
	case 0x85: case 0x86: board.seed[(port & 0xFF) - 0x85] = data; break;
	case 0x87: eepromSet(&eeprom, data & 0x20, data & 0x40, data & 0x80, microseconds()); break;
	case 0x88: board.second = data & 1, lay(); break;
	case 0x89:
		arcDacTo(&board.dac, SAMPLE, arcZ180Now(), &spoken);
		arcDacWrite(&board.dac, data);
		break;
	case 0x8A: board.stars = data; break;
	case 0x8B: board.turned = data; break;
	default: break;                    // (80: the watchdog, 81: a pulse at every tick of its timer, 8F: the coin counter)
	}
}

static void taken(void) {
	board.cpu.irq[0] = 0;
}

// --- The board ---

static void colorsLoad(const uint8_t* proms) {
	static const uint8_t stars[4] = { 0x00, 0x47, 0x97, 0xDE };
	for (unsigned game = 0; game < 2; game++) {
		uint32_t* const to = hw.colors[game];
		for (unsigned i = 0; i < STARS; i++) {
			unsigned const c = proms[game * STARS + i];
			uint32_t const r = 0x21 * (c & 1) + 0x47 * (c >> 1 & 1) + 0x97 * (c >> 2 & 1), g = 0x21 * (c >> 3 & 1) + 0x47 * (c >> 4 & 1) + 0x97 * (c >> 5 & 1);
			to[i] = r << 16 | g << 8 | (0x47 * (c >> 6 & 1) + 0x97 * (c >> 7));
		}
		for (unsigned i = 0; i < 64; i++) {
			to[STARS + i] = (uint32_t) stars[i & 3] << 16 | (uint32_t) stars[i >> 2 & 3] << 8 | stars[i >> 4];
		}
	}
}

static void stateLoaded(void) {
	arcZ180Loaded(&board.cpu);
	wsgLoaded(&board.wsg);
	arcDacLoaded(&board.dac, SAMPLE);
	eepromLoaded(&eeprom);
	board.second &= 1;
	for (unsigned i = 0; i < sizeof(board.waves); i++) {
		board.waves[i] &= 15;
	}
	lay();
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const program = arcMemory("maincpu"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (!strcmp(arcGame.set->machine, "_25pacman")) {
		snprintf(problem, size, "arqCADE can't run this set yet (%s): nobody knows where it has its sprites' colors from", arcGame.set->name);
		return false;
	}
	if (!program || program->size < ROM || !proms || proms->size < 2 * STARS) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.rom = program->data;
	hw.base = strcmp(arcGame.set->init, "25pacman") ? 0 : 0x80;
	colorsLoad(proms->data);
	hw.in[0] = arcPort("P1"), hw.in[1] = arcPort("P2"), hw.in[2] = arcPort("SERVICE");

	memset(&bus, 0, sizeof(bus));
	bus.readOther = otherRead, bus.writeOther = otherWrite, bus.in = in, bus.out = out, bus.acknowledge = taken;
	bus.fast = bus.alone = true;
	arcZ180Map(&bus, 0x00000, 0x3FFFF, hw.rom, NULL);
	arcZ180Map(&bus, 0x4A000, 0x4FFFF, hw.rom + 0xA000, NULL);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) DOTS / FRAME;
	arcOutput.soundRate = (double) WSG_HERTZ / WSG_STEPS;
	arcOutput.aspect = 4.0 / 3.0;
	memset(eeprom.data, 0xFF, sizeof(eeprom.data));
	arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
	arcWork = (struct ArcWork) { board.ram + 0x800, sizeof(board.ram) - 0x800, 0x44800 };
	arcWatched[0] = (struct ArcWork) { board.ram, 0x800, 0x44000 };
	arcWatched[1] = (struct ArcWork) { board.ram + 0x800, sizeof(board.ram) - 0x800, 0x44800 };
	arcWatched[2] = (struct ArcWork) { board.chars, sizeof(board.chars), 0x46000 };
	arcWatched[3] = (struct ArcWork) { board.waves, sizeof(board.waves), 0x45F00 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(&eeprom, sizeof(eeprom), NULL);
	arcStreamPart(&voices);
	arcStreamPart(&spoken);
	return true;
}

static void unload(void) {
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcZ180Power(&board.cpu);
	wsgPower(&board.wsg);
	arcDacPower(&board.dac);
	eepromPower(&eeprom, EEPROM_BYTES);
	arcStreamSet(&voices, arcOutput.soundRate, arcOutput.soundRate, 0.5);
	arcStreamSet(&spoken, arcOutput.soundRate, arcOutput.soundRate, 0.5);
	lay();
	board.late = arcMameLike;              // (MAME's screens start at a blank that nobody is told of)
}

static void frame(void) {
	static int32_t sums[2 * SAMPLES];
	board.cpu.irq[0] |= board.asks && !board.late;
	board.late = 0;
	arcZ180Run(&board.cpu, &bus, cyclesBefore(&clocks, FRAME, DOTS));
	wsgTo(&board.wsg, board.waves, FRAME_CLOCKS / STEP, &voices);
	arcDacTo(&board.dac, SAMPLE, FRAME_CLOCKS, &spoken);
	show();
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&voices, sums, SAMPLES);
	arcStreamMix(&spoken, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);
	arcZ180Frame(&board.cpu, FRAME_CLOCKS);
	wsgFrame(&board.wsg, FRAME_CLOCKS / STEP);
	arcDacFrame(&board.dac, FRAME_CLOCKS);
	eepromFrame(&eeprom, (int32_t) ((int64_t) FRAME * 1000000 / DOTS));
}

static void mode(void) {
}

const struct ArcBoard pacgalBoard = { "Namco's and Cosmodog's reunion of 1981's games", load, unload, power, frame, mode };
