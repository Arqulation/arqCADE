/* Copyright (c) Dan Boris, Mirko Buffoni
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/cloak.cpp (BSD-3-Clause). */

// Atari's board of 1983 with two 6502s: the first has a map of letters, 64 sprites and two POKEYs, the second draws a bitmap that lies between them,
// into the one of two that isn't seen, dot by dot through an address that moves by itself.

#include "cloak.h"
#include "turns.h"
#include "../cpu6502.h"
#include "../pokey.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

// Units: a fifteenth of a microsecond, of which both processors' cycles are a whole number
enum { UNITS = 15000000, FRAME = UNITS / 60, FIRST_ASKS = UNITS / 240, SECOND_ASKS = UNITS / 120, BLANK = UNITS / 400, VOICE_HERTZ = 1250000, VOICE_CLOCK = 12 };
enum { MAIN, OTHER, CPUS };
enum { WIDTH = 256, LINES = 256, TOP = 24, HEIGHT = LINES - TOP, SAMPLES = 800, SPRITES = 64, WATCHDOG = 180 };
enum { MAP_COLORS = 0, BITMAP_COLORS = 16, SPRITE_COLORS = 32 };
#define NEVER INT64_MAX

static int64_t const unit[CPUS] = { 15, 12 };  // 1 and 1.25 MHz

static struct {
	struct Arc6502 cpu[CPUS];
	struct Pokey pokey[2];
	struct PokeySound pokeySound[2];
	int64_t at[CPUS], early[CPUS];   // the processors' clocks at their usual pace, and the part of a cycle that the frame before left
	int64_t asks[CPUS];              // when each is interrupted next
	int64_t voiceEarly;
	uint8_t ram[0x400], map[0x400], shared[0x800], sprites[0x100], kept[0x200], otherRam[0x800];
	uint8_t screen[2][0x10000];
	uint8_t shown, x, y;             // which bitmap is written, and where
	uint8_t latch[8];
	uint8_t dog, late;
	uint8_t spare[3];
	uint16_t row, palette[64];
	uint8_t spare2[6];
} board;

static struct {
	struct ArcTiles tiles, sprites;
	const uint32_t *in[3], *start, *switches;
	struct ArcPortLine blank;
	struct PokeyWiring pokey[2];
	uint8_t levels[1][256];
	struct Turns turns;
} hw;
static struct Arc6502Bus bus[CPUS];
static struct ArcStream voices[2];
static int running = -1;                     // the processor that does

// --- Time ---

static int64_t paced(int64_t clock) {
	return arcCpuPercent == 100 ? clock : (clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}
static int64_t unitsNow(void) {              // of the access under way
	if (running < 0) {
		return 0;
	}
	int64_t const cycle = paced(board.cpu[running].clock - 1);
	return (cycle > 0 ? cycle : 0) * unit[running] - board.early[running];
}

static void soundTo(int64_t units) {
	int64_t const cycles = (units + board.voiceEarly) / VOICE_CLOCK;
	for (unsigned n = 0; n < 2; n++) {
		pokeyTo(&board.pokey[n], &board.pokeySound[n], &hw.pokey[n], cycles > 0 ? cycles : 0, &voices[n]);
	}
}

// --- Picture ---

static uint16_t dots[WIDTH * LINES];
static struct ArcCanvas canvas = { dots, WIDTH, LINES, 0, 0, 0, 0 };
static uint16_t mapPens[16], spritePens[16];

static struct ArcCell cell(unsigned column, unsigned row) {
	return (struct ArcCell) { board.map[row << 5 | column], mapPens, false, false };
}

static void drawTo(int last) {               // the lines up to that one
	if (last < board.row || last < TOP) {
		return;
	}
	int const from = board.row < TOP ? TOP : board.row;
	bool const isTurned = board.latch[3];
	canvas.left = 0, canvas.right = WIDTH, canvas.top = from, canvas.bottom = last + 1;
	arcMap(&canvas, &hw.tiles, 32, 32, 0, 0, isTurned, isTurned, cell);
	for (int y = from; y <= last; y++) {
		const uint8_t* const line = &board.screen[!board.shown][y * WIDTH];
		for (unsigned x = 0; x < WIDTH; x++) {
			if (line[x] & 7) {
				dots[y * WIDTH + ((x - 6) & 0xFF)] = (uint16_t) (BITMAP_COLORS | (x & 0x80) >> 4 | (line[x] & 7));
			}
		}
	}
	for (unsigned n = SPRITES; n--;) {
		uint8_t const what = board.sprites[n + 64];
		int const x = board.sprites[n + 192] - (isTurned ? 9 : 0), y = 240 - board.sprites[n];
		arcDraw(&canvas, &hw.sprites, what & 0x7F, spritePens, (what >> 7) != isTurned, isTurned, x, isTurned ? 240 - y : y);
	}
	board.row = (uint16_t) (last + 1);
}

static void show(void) {
	uint32_t colors[64];
	for (unsigned i = 0; i < 64; i++) {
		unsigned const c = ~board.palette[i] & 0x1FFu;
		colors[i] = (uint32_t) hw.levels[0][c >> 6] << 16 | (uint32_t) hw.levels[0][c >> 3 & 7] << 8 | hw.levels[0][c & 7];
	}
	arcCanvasShow(&canvas, 0, TOP, colors);
}

// --- The first processor's memory ---

static uint8_t mainRead(uint16_t at) {
	switch (at) {
	case 0x2000: return (uint8_t) *hw.in[0];
	case 0x2200: return (uint8_t) *hw.in[1];
	case 0x2400: return (uint8_t) ((*hw.in[2] & ~hw.blank.mask) | ((unitsNow() < BLANK) != hw.blank.low ? hw.blank.mask : 0));
	default:
		if ((at & 0xF7F0) == 0x1000) {
			soundTo(unitsNow());
			return pokeyBoardRead(&board.pokey[at >> 11 & 1], &hw.pokey[at >> 11 & 1], at & 15);
		}
		return at >= 0x2800 && at < 0x2A00 ? board.kept[at & 0x1FF] : 0;
	}
}

static void mainWrite(uint16_t at, uint8_t data) {
	if ((at & 0xF7F0) == 0x1000) {
		soundTo(unitsNow());
		pokeyBoardWrite(&board.pokey[at >> 11 & 1], &hw.pokey[at >> 11 & 1], at & 15, data);
	} else if (at >= 0x3200 && at < 0x3280) {
		board.palette[at & 0x3F] = (uint16_t) ((at & 0x40) << 2 | data);
	} else if (at >= 0x3800 && at < 0x3808) {
		board.latch[at & 7] = data >> 7;
	} else if (at == 0x3A00) {
		board.dog = WATCHDOG;
	} else if (at == 0x3C00) {
		board.cpu[MAIN].cpu.irq = 0;
		arc6502Stop();
	}
}

// --- The second one's, which draws ---

static uint8_t* dotAt(unsigned which) {
	return &board.screen[which][board.y << 8 | board.x];
}
static void dotMove(unsigned way) {
	static const int8_t moves[8][2] = { { -1, 1 }, { 0, -1 }, { -1, 0 }, { 0, 0 }, { 1, 1 }, { 0, 1 }, { 1, 0 }, { 0, 0 } };
	board.x = (uint8_t) (board.x + moves[way][0]), board.y = (uint8_t) (board.y + moves[way][1]);
}

static uint8_t otherRead(uint16_t at) {
	if (at < 0x0100) {
		if ((at & 0xF8) != 0x08) {
			return board.otherRam[at];
		}
		uint8_t const data = *dotAt(!board.shown);
		dotMove(at & 7);
		return data;
	}
	return 0;
}

static void otherWrite(uint16_t at, uint8_t data) {
	if (at < 0x0100) {
		if ((at & 0xF8) != 0x08) {
			board.otherRam[at] = data;
		} else if ((at & 3) == 3) {
			*(at & 4 ? &board.y : &board.x) = data;
		} else {
			*dotAt(board.shown) = data & 0x0F;
			dotMove(at & 7);
		}
	} else if (at == 0x1000) {
		board.cpu[OTHER].cpu.irq = 0;
		arc6502Stop();
	} else if (at == 0x1200) {
		int64_t const half = FRAME;          // (half a dot, in parts of a unit: MAME rounds so)
		drawTo((int) ((unitsNow() * (2 * WIDTH * LINES) + half) / ((int64_t) FRAME * 2 * WIDTH)));
		board.shown = data & 1;
		if (data & 2) {
			memset(board.screen[board.shown], 0, sizeof(board.screen[0]));
		}
	}
}

// --- The board ---

static void mainTaken(void) {
	board.cpu[MAIN].cpu.irq = 0;
}
static void otherTaken(void) {
	board.cpu[OTHER].cpu.irq = 0;
}

static void run(unsigned n, int64_t until) {
	running = (int) n;
	arc6502Run(&board.cpu[n], &bus[n], (until * arcCpuPercent + 99) / 100);
	running = -1;
	board.at[n] = paced(board.cpu[n].clock);
}
static void runMain(int64_t until) {
	run(MAIN, until);
}
static void runOther(int64_t until) {
	run(OTHER, until);
}

static int64_t next(void) {
	return board.asks[MAIN] < board.asks[OTHER] ? board.asks[MAIN] : board.asks[OTHER];
}
static void happen(int64_t now) {
	for (unsigned n = 0; n < CPUS; n++) {
		if (board.asks[n] <= now) {
			board.cpu[n].cpu.irq = 1;
			arc6502Seen(&board.cpu[n]);
			pokeySlice((board.asks[n] + board.voiceEarly) / VOICE_CLOCK);
			board.asks[n] += n == MAIN ? FIRST_ASKS : SECOND_ASKS;
		}
	}
}

static void reset(void) {
	for (unsigned n = 0; n < CPUS; n++) {
		arc6502Reset(&board.cpu[n], &bus[n]);
		board.cpu[n].cpu.irq = 0;
	}
	board.asks[MAIN] = FIRST_ASKS, board.asks[OTHER] = SECOND_ASKS;
	memset(board.latch, 0, sizeof(board.latch));
	board.dog = 0;                           // (it begins to count when it is fed for the first time)
}

static void stateLoaded(void) {
	for (unsigned n = 0; n < CPUS; n++) {
		arc6502Loaded(&board.cpu[n]);
		board.cpu[n].event = NEVER;
		pokeyBoardLoaded(&board.pokey[n], &board.pokeySound[n]);
		board.early[n] = board.early[n] < 0 || board.early[n] >= unit[n] ? 0 : board.early[n];
		board.asks[n] = board.asks[n] < 0 || board.asks[n] > FRAME ? 0 : board.asks[n];
		board.at[n] = paced(board.cpu[n].clock);
	}
	board.voiceEarly = board.voiceEarly < 0 || board.voiceEarly >= VOICE_CLOCK ? 0 : board.voiceEarly;
	for (unsigned i = 0; i < 64; i++) {
		board.palette[i] &= 0x1FF;
	}
	for (unsigned i = 0; i < 8; i++) {
		board.latch[i] &= 1;
	}
	board.shown &= 1, board.late &= 1, board.row = 0;
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static uint8_t startPins(void) {
	return (uint8_t) *hw.start;
}
static uint8_t switches(void) {
	return (uint8_t) *hw.switches;
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory *const rom = arcMemory("maincpu"), *const other = arcMemory("slave");
	const struct ArcMemory *const chars = arcMemory("chars"), *const sprites = arcMemory("sprites");
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 4, .count = 256, .step = 128, .plane = { 0, 1, 2, 3 },
		.x = { 0x8000, 0x8004, 0, 4, 0x8008, 0x800C, 8, 12 } };
	for (unsigned i = 0; i < 16; i++) {
		l.y[i] = i * 16;
	}
	bool isGood = rom && rom->size >= 0x10000 && other && other->size >= 0x10000 && chars && chars->size >= 0x2000 && sprites && sprites->size >= 0x2000
		&& arcTilesLoad(&hw.tiles, chars, &l);
	l.height = 16, l.count = 128, l.step = 256;
	isGood = isGood && arcTilesLoad(&hw.sprites, sprites, &l);
	if (!isGood) {
		unload();
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	}
	arcWires(&(struct ArcWire) { .count = 3, .ohms = { 10000, 4700, 2200 }, .up = 1000 }, 1, hw.levels);
	for (unsigned i = 0; i < 16; i++) {
		mapPens[i] = (uint16_t) (MAP_COLORS + i), spritePens[i] = i ? (uint16_t) (SPRITE_COLORS + i) : ARC_CLEAR;
	}
	hw.in[0] = arcPort("P1"), hw.in[1] = arcPort("P2"), hw.in[2] = arcPort("SYSTEM"), hw.start = arcPort("START"), hw.switches = arcPort("DSW");
	arcPortLines("SYSTEM", &hw.blank, 1);
	for (unsigned n = 0; n < 2; n++) {
		pokeyWire(&hw.pokey[n], POKEY_AMPLIFIED, 1e3, n ? 0.022e-6 : 0.047e-6, 5.0, VOICE_HERTZ);
		hw.pokey[n].all = n ? switches : startPins;
		hw.pokey[n].coupled = true;
		arcStreamPart(&voices[n]);
	}

	memset(bus, 0, sizeof(bus));
	bus[MAIN].kind = bus[OTHER].kind = ARC_6502;
	bus[MAIN].readOther = mainRead, bus[MAIN].writeOther = mainWrite, bus[MAIN].acknowledge = mainTaken;
	arc6502Map(&bus[MAIN], 0x0000, 0x03FF, board.ram, board.ram);
	arc6502Map(&bus[MAIN], 0x0400, 0x07FF, board.map, board.map);
	arc6502Map(&bus[MAIN], 0x0800, 0x0FFF, board.shared, board.shared);
	arc6502Map(&bus[MAIN], 0x2800, 0x29FF, board.kept, board.kept);
	arc6502Map(&bus[MAIN], 0x3000, 0x30FF, board.sprites, board.sprites);
	arc6502Map(&bus[MAIN], 0x4000, 0xFFFF, rom->data + 0x4000, NULL);
	bus[OTHER].readOther = otherRead, bus[OTHER].writeOther = otherWrite, bus[OTHER].acknowledge = otherTaken;
	arc6502Map(&bus[OTHER], 0x0100, 0x07FF, board.otherRam + 0x100, board.otherRam + 0x100);
	arc6502Map(&bus[OTHER], 0x0800, 0x0FFF, board.shared, board.shared);
	arc6502Map(&bus[OTHER], 0x2000, 0xFFFF, other->data + 0x2000, NULL);

	arcOutput.aspect = 4.0 / 3.0;
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.frameRate = 60.0, arcOutput.soundRate = 60.0 * SAMPLES;
	arcWork = (struct ArcWork) { board.ram, sizeof(board.ram), 0 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.map, sizeof(board.map), 0x400 };
	arcWatched[2] = (struct ArcWork) { board.shared, sizeof(board.shared), 0x800 };
	arcWatched[3] = (struct ArcWork) { board.sprites, sizeof(board.sprites), 0x3000 };
	arcWatched[4] = (struct ArcWork) { board.otherRam + 0x10, 0x7F0, 0x10 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcKept.data = board.kept, arcKept.size = sizeof(board.kept);
	memset(board.kept, 0, sizeof(board.kept));
	return true;
}

static void power(void) {
	uint8_t kept[sizeof(board.kept)];
	memcpy(kept, board.kept, sizeof(kept));
	memset(&board, 0, sizeof(board));
	memcpy(board.kept, kept, sizeof(kept));
	for (unsigned i = 0; i < 64; i++) {
		board.palette[i] = 0x1FF;            // black
	}
	for (unsigned n = 0; n < CPUS; n++) {
		arc6502Power(&board.cpu[n], &bus[n]);
		board.cpu[n].event = NEVER;
		pokeyPower(&board.pokey[n], &board.pokeySound[n]);
		arcStreamSet(&voices[n], (double) VOICE_HERTZ / POKEY_SAMPLE, arcOutput.soundRate, 0.5 * 32768.0 / POKEY_FULL);
	}
	reset();
	board.late = arcMameLike;
}

static void frame(void) {
	if (!board.late && board.dog && !--board.dog) {
		reset();
	}
	hw.turns = (struct Turns) { .cpus = { { runMain, &board.at[MAIN], (int32_t) unit[MAIN], NULL, (int32_t) board.early[MAIN] },
		{ runOther, &board.at[OTHER], (int32_t) unit[OTHER], NULL, (int32_t) board.early[OTHER] } },
		.count = CPUS, .longest = UNITS / 1000, .next = next, .happen = happen };
	turnsRun(&hw.turns, 0, FRAME);
	drawTo(LINES - 1);
	board.row = 0;
	show();

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	soundTo(FRAME);
	int64_t const cycles = (FRAME + board.voiceEarly) / VOICE_CLOCK;
	board.voiceEarly = (FRAME + board.voiceEarly) % VOICE_CLOCK;
	for (unsigned n = 0; n < 2; n++) {
		arcStreamMix(&voices[n], sums, SAMPLES);
		pokeyBoardFrame(&board.pokeySound[n], cycles);
	}
	arcSoundFinish(sums, SAMPLES);

	for (unsigned n = 0; n < CPUS; n++) {
		arc6502Frame(&board.cpu[n], (FRAME + board.early[n]) / unit[n] * arcCpuPercent / 100);
		board.at[n] = paced(board.cpu[n].clock);
		board.early[n] = (FRAME + board.early[n]) % unit[n];
		board.asks[n] -= FRAME;
	}
	board.late = 0;
}

static void mode(void) {
}

const struct ArcBoard cloakBoard = { "Atari's board of two 6502s and a bitmap", load, unload, power, frame, mode };
