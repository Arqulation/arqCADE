/* Copyright (c) Nicola Salmoria, Ernesto Corvi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's igs/iqblock.cpp (BSD-3-Clause). */

// IGS's board of 1993 around a Z80 at 6 MHz whose program is ciphered: a layer of tiles 8 wide and 32 tall whose columns scroll up and down, a layer of
// small tiles with 64 colors before it, and a YM2413. The Z80 has everything but its program and 4 KB of RAM at ports.

#include "iqblock.h"
#include "../ppi.h"
#include "../tiles.h"

#include "opll.h"

#include <stdio.h>
#include <string.h>

#define OPLL_NAME(x) iqOpll##x
#include "opll.inc"

enum {
	CRYSTAL = 12000000, TICKS_SECOND = CRYSTAL, FRAMES = 60, TICKS_FRAME = TICKS_SECOND / FRAMES, Z80_HERTZ = CRYSTAL / 2,
	OPLL_HERTZ = 3579545, OPLL_STEP = 72, SOUND_RATE = 48000, SAMPLES = SOUND_RATE / FRAMES,
	WIDE = 512, HIGH = 240, LINES = 256, CALL_LINES = 16, CALLS = LINES / CALL_LINES,  // every 16 lines an interrupt, of the two kinds in turn
	PROGRAM = 0xF000, COLORS = 0x400, COLUMNS = 64, ROWS = 32, TALL = 32, BIG_COLOR = 64,
};
static struct {
	struct ArcZ80 z80;
	struct ArcClock clock, soundClock;
	struct Opll opll;
	struct ArcPpi ppi;
	int64_t opllAt;
	uint8_t ram[0x1000], small[0x1000], tall[0x200], colors[2][COLORS], scroll[COLUMNS];
	uint8_t late;
	uint8_t spare[7];
} board;
static struct {
	struct ArcTiles small, tall;
	const uint8_t* maps;
	const uint32_t *ports[3], *dips[2];
	uint8_t smallBits;     // of a small tile's number, below its color's
	uint16_t guard;        // a place in the RAM: what is written there is in two others too
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream fm;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static void opllTo(uint64_t ticks) {
	int64_t const clock = arcCycles(&board.soundClock, ticks);
	for (; clock - board.opllAt >= OPLL_STEP; board.opllAt += OPLL_STEP) {
		int32_t const sum = iqOpllClock(&board.opll);
		arcStreamAdd(&fm, sum, sum);
	}
}

static void acknowledge(void) {
	board.z80.irq = 0;
}

static uint8_t read(uint16_t address) {
	(void) address;
	return 0;
}

// The RAM's page with the place that the program tests its board by
static void write(uint16_t address, uint8_t data) {
	if (address >= PROGRAM) {
		board.ram[address & 0xFFF] = data;
		if ((address & 0xFFF) == hw.guard) {
			board.ram[hw.guard + 1] = board.ram[hw.guard - 10] = data;
		}
	}
}

static uint8_t in(uint16_t port) {
	if (port >= 0x8000) {
		return hw.maps[port & 0x7FFF];
	} else if (port >= 0x7000) {
		return board.small[port & 0xFFF];
	} else if (port >= 0x5080 && port < 0x5084) {
		return arcPpiRead(&board.ppi, port & 3, (uint8_t) ((port & 3) < 3 ? *hw.ports[port & 3] : 0xFF));
	}
	return port == 0x5090 ? (uint8_t) *hw.dips[0] : port == 0x50A0 ? (uint8_t) *hw.dips[1] : 0;
}

static void out(uint16_t port, uint8_t data) {
	if (port >= 0x7000 && port < 0x8000) {
		board.small[port & 0xFFF] = data;
	} else if (port >= 0x6800 && port < 0x6A00) {
		board.tall[port & 0x1FF] = data;
	} else if (port >= 0x6000 && port < 0x6040) {
		board.scroll[port & 0x3F] = data;
	} else if (port >= 0x2000 && port < 0x2C00 && !(port & 0x0400)) {
		board.colors[port >> 11 & 1][port & 0x3FF] = data;
	} else if (port >= 0x5080 && port < 0x5084) {
		arcPpiWrite(&board.ppi, port & 3, data);
	} else if (port == 0x50B0 || port == 0x50B1) {
		opllTo(nowTicks());
		if (port & 1) {
			iqOpllWrite(&board.opll, data);
		} else {
			iqOpllAddress(&board.opll, data);
		}
	} else if (port == 0x50C0) {
		board.z80.irq = 0;
	}
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	uint32_t colors[COLORS];
	if (!(arcPpiPins(&board.ppi, 2, 0xFF) & 0x20)) {  // (while the program makes a new screen)
		memset(arcPicture, 0, WIDE * HIGH * sizeof(arcPicture[0]));
		return;
	}
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.colors[0][i] | board.colors[1][i] << 8, r = c & 31, g = c >> 5 & 31, b = c >> 10 & 31;
		colors[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	for (unsigned y = 0; y < HIGH; y++) {
		uint32_t* const to = arcPicture + y * WIDE;
		for (unsigned column = 0; column < COLUMNS; column++) {
			unsigned const at = (y + board.scroll[column]) & 0xFF, code = board.tall[at / TALL * COLUMNS + column];
			const uint8_t* const back = hw.tall.dots + ((code & 0x7F) * TALL + at % TALL) * 8;
			unsigned const place = y / 8 * COLUMNS + column, cell = board.small[place] | board.small[place + 0x800] << 8;
			const uint8_t* const front = hw.small.dots + ((size_t) ((cell & ((1u << hw.smallBits) - 1)) % hw.small.count) * 8 + y % 8) * 8;
			unsigned const backPens = code & 0x80 ? 3 * 16 : 0, low = 16 - hw.smallBits;  // (the bits that a color has: the lower ones are ones)
			unsigned const frontPens = ((cell >> hw.smallBits) << (4 - low) | ((1u << (4 - low)) - 1)) * BIG_COLOR;
			for (unsigned x = 0; x < 8; x++) {
				to[column * 8 + x] = colors[front[x] ? frontPens | front[x] : backPens | back[x]];
			}
		}
	}
}

// --- Loading ---

static const struct ArcLayout smallLayout = {
	8, 8, 6, 0, 128, { 0, 0, 0, 0, 0, 0 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 16, 32, 48, 64, 80, 96, 112 },
};

static bool tilesLoad(void) {
	const struct ArcMemory *const small = arcMemory("bgtiles"), *const tall = arcMemory("fgtiles");
	struct ArcLayout l = smallLayout;
	if (!small || !tall) {
		return false;
	}
	uint32_t const third = (uint32_t) small->size / 3 * 8, half = (uint32_t) tall->size / 2 * 8;
	for (unsigned i = 0; i < 6; i++) {
		l.plane[i] = i / 2 * third + (i & 1 ? 0 : 8);
	}
	l.count = third / l.step;
	if (!arcTilesLoad(&hw.small, small, &l)) {
		return false;
	}
	l.planes = 4, l.height = TALL, l.step = TALL * 16, l.count = half / l.step;
	for (unsigned i = 0; i < 4; i++) {
		l.plane[i] = i / 2 * half + (i & 1 ? 0 : 8);
	}
	for (unsigned y = 0; y < TALL; y++) {
		l.y[y] = 16 * y;
	}
	return arcTilesLoad(&hw.tall, tall, &l);
}

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) Z80_HERTZ * arcCpuPercent / 100, TICKS_SECOND);
	arcClockRate(&board.soundClock, OPLL_HERTZ, TICKS_SECOND);
}

static void stateLoaded(void) {
	clocksSet();
	arcZ80Loaded(&board.z80);
	iqOpllLoaded(&board.opll);
	arcStreamLoaded(&fm);
	board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.small);
	arcTilesFree(&hw.tall);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	bool const first = !strcmp(arcGame.set->init, "iqblock");
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory* const maps = arcMemory("bgmaps");
	memset(&hw, 0, sizeof(hw));
	if (strcmp(arcGame.set->machine, "iqblock") || (!first && strcmp(arcGame.set->init, "grndtour"))) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	if (!program || program->size < 0x10000 || !maps || maps->size < 0x8000 || !tilesLoad()) {
		snprintf(problem, size, "A memory of this set is missing");
		unload();
		return false;
	}
	for (unsigned i = 0; i < PROGRAM; i++) {
		program->data[i] ^= (i & 0x0282) != 0x0282 ? 0x01 : 0;
		program->data[i] ^= (i & 0x0940) == 0x0940 ? 0x02 : 0;
		program->data[i] ^= (first ? (i & 0x0090) == 0x0010 : (i & 0x0060) == 0x0040) ? 0x20 : 0;
	}
	hw.maps = maps->data;
	hw.guard = first ? 0xE26 : 0xE39;
	hw.smallBits = first ? 13 : 14;
	hw.ports[0] = arcPort("P1"), hw.ports[1] = arcPort("P2"), hw.ports[2] = arcPort("EXTRA");
	hw.dips[0] = arcPort("SW0"), hw.dips[1] = arcPort("SW1");

	memset(&bus, 0, sizeof(bus));
	bus.readOther = read, bus.writeOther = write, bus.in = in, bus.out = out, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, PROGRAM - 1, program->data, NULL);
	arcZ80Map(&bus, 0xF000, 0xFFFF, board.ram, board.ram);
	arcZ80Map(&bus, 0xFE00, 0xFEFF, board.ram + 0xE00, NULL);

	arcOutput.width = WIDE, arcOutput.height = HIGH;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xF000 };
	arcWatched[1] = (struct ArcWork) { board.small, sizeof(board.small), 0 };
	arcWatched[2] = (struct ArcWork) { board.tall, sizeof(board.tall), 0 };
	arcWatched[3] = (struct ArcWork) { board.colors[0], COLORS, 0 };
	arcWatched[4] = (struct ArcWork) { board.colors[1], COLORS, 0 };
	arcKept = (struct ArcKept) { NULL, 0 };
	arcStreamPart(&fm);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcPpiReset(&board.ppi);
	iqOpllPower(&board.opll);
	arcStreamSet(&fm, (double) OPLL_HERTZ / OPLL_STEP, SOUND_RATE, 128.0 / 9 / 8);  // (its nine bits stand three up here)
	arcZ80Power(&board.z80);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * SAMPLES];
	clocksSet();
	for (unsigned i = 0; i < CALLS; i++) {
		if (i & 1) {
			board.z80.nmi = 1;
		} else if (!board.late) {
			board.z80.irq = 1;
		}
		board.late = 0;
		arcZ80Run(&board.z80, &bus, arcCycles(&board.clock, (uint64_t) (i + 1) * TICKS_FRAME / CALLS));
	}
	draw();
	opllTo(TICKS_FRAME);
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&fm, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);
	board.opllAt -= arcClockFrame(&board.soundClock, TICKS_FRAME);
	arcZ80Frame(&board.z80, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard iqblockBoard = { "IGS's 0036", load, unload, power, frame, mode };
