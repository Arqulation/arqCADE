/* Copyright (c) Carlos A. Lozano, Rob Rosenbrock, Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's technos/xain.cpp and technos/xain_v.cpp (BSD-3-Clause). */

// Technos' board of 1986 with two 6809s that share their RAM, a third one with two YM2203s for the sound, and a 68705 as its guard. Letters, two
// maps of tiles of 16 by 16 dots and sprites, whose order a register chooses out of eight, and which may move in the middle of a picture.

#include "xain.h"

#include <stdio.h>
#include <string.h>

#include "../cpu6809.h"
#include "../taitoguard.h"
#include "../tiles.h"
#include "../ym2203.h"

enum {
	CRYSTAL = 12000000, LINES = 272, TICKS_LINE = 768, TICKS_FRAME = LINES * TICKS_LINE, TOP = 8, HEIGHT = 240, BOTTOM = TOP + HEIGHT, WIDTH = 256,
	CYCLE = 8, GUARD_CYCLE = 4 * 4, OPN_CLOCK = 4, TICKS_SAMPLE = 256,  // in ticks of the crystal: a 6809's, the 68705's and the YM2203s'; and a sample
	SLICE = 8,                     // cycles that the two processors go on by, one after the other
	SHARED = 0x2000, LETTERS = 0x2000, MAP = 0x2800, SPRITES = 0x3800, SPRITES_SIZE = 0x180, COLORS = 0x3C00, RAM = 0x4000, HALF = 0x400,
	HUES = 512, PENS = 16, PALETTES = 8,
};
enum Port { P1, P2, DSW1, DSW2, IN_BLANK, PORTS };
enum Tiles { MAP_0, MAP_1, FRONT, OBJECTS, TILE_SETS };         // as the picture's parts are called too

static struct {
	struct Arc6809 main, sub, player;
	struct ArcClock clock, subClock;
	struct Ym2203 opn[2];
	struct TaitoGuard guard;
	uint8_t ram[RAM];              // the main processor's, at its addresses
	uint8_t playerRam[0x800];
	uint8_t scroll[8];             // of each map across and down, the lower byte first
	uint8_t bank, subBank, order, turned, latch;
	uint8_t nmi;                   // that line of the main processor's is held
	uint8_t late;
	uint8_t spare;
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *program, *sub;
	struct ArcTiles tiles[TILE_SETS];
	unsigned drawn;                // up to this line of the picture
	bool guarded;
} hw;
static struct Arc6809Bus bus, subBus, playerBus;
static struct TaitoGuardWiring guardWiring;
static struct ArcStream fm[2], psg[2];
static uint16_t dots[WIDTH * WIDTH];
static uint16_t pens[2][TILE_SETS][PALETTES][PENS];  // in the second half nothing shows through
static struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = WIDTH };

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, board.main.clock);
}

// --- The picture ---

static enum Tiles part;                              // what is drawn, and whether it is behind all the others
static bool whole;

static struct ArcCell mapCell(unsigned column, unsigned row) {
	const uint8_t* const at = board.ram + MAP + part * 2 * HALF + ((column & 15) | (row & 15) << 4 | (column & 16) << 4 | (row & 16) << 5);
	uint8_t const how = at[HALF];
	return (struct ArcCell) { .tile = *at | (how & 7u) << 8, .pens = pens[whole][part][how >> 4 & 7], .flipX = how & 0x80 };
}

static struct ArcCell letterCell(unsigned column, unsigned row) {
	const uint8_t* const at = board.ram + LETTERS + row * 32 + column;
	return (struct ArcCell) { .tile = *at | (at[HALF] & 3u) << 8, .pens = pens[whole][FRONT][at[HALF] >> 5] };
}

static void spritesDraw(void) {
	enum { TALL = 0x80, BACKWARDS = 0x40, RIGHT = 238, LOW = 240, LEAST = -7, TURNED = 2 };
	const uint8_t* const s = board.ram + SPRITES;
	for (unsigned i = 0; i < SPRITES_SIZE; i += 4) {
		uint8_t const how = s[i + 1];
		uint32_t const tile = s[i + 2] | (how & 7u) << 8;
		const uint16_t* const colors = pens[0][OBJECTS][how >> 3 & 7];
		int x = RIGHT - s[i + 3], y = LOW - s[i];
		x += (x <= LEAST ? 256 : 0) + (board.turned ? TURNED : 0), y += y <= LEAST ? 256 : 0;
		if (how & TALL) {
			arcDraw(&canvas, &hw.tiles[OBJECTS], tile, colors, how & BACKWARDS, false, x, y - 16);
		}
		arcDraw(&canvas, &hw.tiles[OBJECTS], how & TALL ? tile + 1 : tile, colors, how & BACKWARDS, false, x, y);
	}
}

// The picture up to this line (without it), as the registers and the RAM are now
static void drawTo(unsigned line) {
	static const uint8_t orders[8][4] = {            // from behind
		{ MAP_1, MAP_0, OBJECTS, FRONT }, { MAP_0, MAP_1, OBJECTS, FRONT }, { FRONT, MAP_1, OBJECTS, MAP_0 }, { FRONT, MAP_0, OBJECTS, MAP_1 },
		{ MAP_1, FRONT, OBJECTS, MAP_0 }, { MAP_0, FRONT, OBJECTS, MAP_1 }, { MAP_1, OBJECTS, MAP_0, FRONT }, { MAP_0, OBJECTS, MAP_1, FRONT },
	};
	unsigned const from = hw.drawn, to = line > BOTTOM ? BOTTOM : line;
	if (from >= to) {
		return;
	}
	hw.drawn = to;
	uint32_t hues[HUES];
	for (unsigned i = 0; i < HUES; i++) {
		uint8_t const low = board.ram[COLORS + i], high = board.ram[COLORS + HUES + i];
		hues[i] = ((low & 15u) << 16 | (low >> 4) << 8 | (high & 15u)) * 17;
	}
	// (Turned round, the lines come from the canvas's other end.)
	canvas.left = 0, canvas.right = WIDTH, canvas.top = (int) (board.turned ? WIDTH - to : from), canvas.bottom = (int) (board.turned ? WIDTH - from : to);
	for (unsigned i = 0; i < 4; i++) {
		part = (enum Tiles) orders[board.order][i], whole = !i;
		if (part == FRONT) {
			arcMap(&canvas, &hw.tiles[FRONT], 32, 32, 0, 0, false, false, letterCell);
		} else if (part == OBJECTS) {
			spritesDraw();
		} else {
			const uint8_t* const s = board.scroll + 4 * part;
			arcMap(&canvas, &hw.tiles[part], 32, 32, s[0] | (unsigned) s[1] << 8, s[2] | (unsigned) s[3] << 8, false, false, mapCell);
		}
	}
	for (unsigned y = from; y < to; y++) {
		const uint16_t* const at = dots + (board.turned ? WIDTH - 1 - y : y) * WIDTH;
		uint32_t* const out = arcPicture + (y - TOP) * WIDTH;
		for (unsigned x = 0; x < WIDTH; x++) {
			out[x] = hues[at[board.turned ? WIDTH - 1 - x : x]];
		}
	}
}

static void drawToNow(void) {                        // before something is changed that is seen from the line on that is shown now
	unsigned const line = (unsigned) (nowTicks() / TICKS_LINE);
	if (line > LINES - HEIGHT) {
		drawTo(line - (LINES - BOTTOM));
	}
}

// --- The sound ---

static void opnTo(unsigned n, int64_t ticks) {
	ym2203To(&board.opn[n], ticks / OPN_CLOCK, &fm[n], &psg[n]);
}

static uint8_t playerRead(uint16_t a) {
	if (a == 0x1000) {
		board.player.irq = 0;
		return board.latch;
	}
	return 0;
}

static void playerWrite(uint16_t a, uint8_t data) {
	unsigned const n = a >= 0x3000;
	if ((a & ~0x801u) == (n ? 0x3000 : 0x2000) && (n || a >= 0x2800)) {
		opnTo(n, board.player.clock * CYCLE);
		ym2203Write(&board.opn[n], a & 1, data, board.player.clock * CYCLE / OPN_CLOCK);
	}
}

static void playerTo(int64_t ticks) {
	enum { STEP = 64 };
	int64_t const until = ticks / CYCLE;
	while (board.player.clock < until) {
		int64_t const clock = board.player.clock, next = ym2203Next(&board.opn[0]);
		int64_t const asks = next == INT64_MAX ? next : (next * OPN_CLOCK + CYCLE - 1) / CYCLE;
		int64_t const stop = asks > clock && asks < clock + STEP ? asks : clock + STEP;
		arc6809Run(&board.player, &playerBus, stop < until ? stop : until);
		opnTo(0, board.player.clock * CYCLE);
		board.player.firq = ym2203Irq(&board.opn[0]);
	}
}

// --- The two processors' buses ---

static void guardTo(void) {
	taitoGuardRun((int64_t) nowTicks() / GUARD_CYCLE);
}

static uint8_t blankPort(void) {                     // with the guard's two flags
	enum { DEVICES = 0x38, SAID = 0x08, HEARD = 0x10, BLANK = 0x20, EARLIER = 9 };
	uint64_t const line = nowTicks() / TICKS_LINE;
	uint8_t data = (uint8_t) (*hw.port[IN_BLANK] & ~DEVICES) | SAID | HEARD;
	if (hw.guarded) {
		guardTo();
		data &= (uint8_t) ~((board.guard.fromFull ? SAID : 0) | (board.guard.toFull ? HEARD : 0));
	}
	return data | (line < LINES - BOTTOM || line >= LINES - EARLIER ? BLANK : 0);  // (it says so 9 lines before it is one)
}

static uint8_t readOther(uint16_t a) {
	switch (a) {
	case 0x3A00: return (uint8_t) *hw.port[P1];
	case 0x3A01: return (uint8_t) *hw.port[P2];
	case 0x3A02: return (uint8_t) *hw.port[DSW1];
	case 0x3A03: return (uint8_t) *hw.port[DSW2];
	case 0x3A04:
		if (hw.guarded) {
			guardTo();
			return taitoGuardRead();
		}
		return 0;
	case 0x3A05: return blankPort();
	case 0x3A06:
		if (hw.guarded) {
			guardTo();
			taitoGuardHold(true);
			taitoGuardHold(false);
			return 0xFF;
		}
		return 0;
	default: return 0;
	}
}

static void banksSet(void) {
	arc6809Map(&bus, 0x4000, 0x7FFF, hw.program + (board.bank ? 0x10000 : 0x4000), NULL);
	arc6809Map(&subBus, 0x4000, 0x7FFF, hw.sub + (board.subBank ? 0x10000 : 0x4000), NULL);
}

static void writeOther(uint16_t a, uint8_t data) {
	if (a >= SPRITES + SPRITES_SIZE && a < COLORS) {
		switch (a) {
		case 0x3A00: case 0x3A01: case 0x3A02: case 0x3A03: case 0x3A04: case 0x3A05: case 0x3A06: case 0x3A07:
			drawToNow();
			board.scroll[a & 7] = data;
			break;
		case 0x3A08:
			playerTo((int64_t) nowTicks());
			board.latch = data, board.player.irq = 1;
			break;
		case 0x3A09: board.nmi = 0; break;
		case 0x3A0A: board.main.firq = 0; break;
		case 0x3A0B: board.main.irq = 0; break;
		case 0x3A0C: board.sub.irq = 1; break;
		case 0x3A0D: drawToNow(); board.turned = data & 1; break;
		case 0x3A0E:
			if (hw.guarded) {
				guardTo();
				taitoGuardWrite(data);
			}
			break;
		case 0x3A0F:
			drawToNow();
			board.order = data & 7, board.bank = data >> 3 & 1;
			banksSet();
			break;
		default: break;
		}
	} else if (a < RAM && board.ram[a] != data) {
		drawToNow();
		board.ram[a] = data;
	}
}

static uint8_t subRead(uint16_t a) {
	(void) a;
	return 0;
}

static void subWrite(uint16_t a, uint8_t data) {
	switch (a) {
	case 0x2000: board.main.irq = 1; break;
	case 0x2800: board.sub.irq = 0; break;
	case 0x3000: board.subBank = data & 1; banksSet(); break;
	default: break;
	}
}

// --- Loading ---

static bool lettersLoad(void) {
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 4, .step = 32 * 8, .plane = { 0, 2, 4, 6 } };
	const struct ArcMemory* const from = arcMemory("gfx1");
	l.count = from ? (uint32_t) (from->size / 32) : 0;
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = i / 2 * 64 + 1 - i % 2, l.y[i] = i * 8;
	}
	return from && arcTilesLoad(&hw.tiles[FRONT], from, &l);
}

static bool tilesLoad(enum Tiles set, const char* tag) {
	const struct ArcMemory* const from = arcMemory(tag);
	if (!from) {
		return false;
	}
	uint32_t const half = (uint32_t) (from->size / 2) * 8;
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 4, .step = 64 * 8, .count = half / (64 * 8), .plane = { half, half + 4, 0, 4 } };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i / 4 * 16 * 8 + 3 - i % 4, l.y[i] = i * 8;
	}
	return arcTilesLoad(&hw.tiles[set], from, &l);
}

static void pensMake(void) {
	static const uint16_t from[TILE_SETS] = { [FRONT] = 0, [OBJECTS] = 128, [MAP_0] = 256, [MAP_1] = 384 };
	for (unsigned i = 0; i < 2 * TILE_SETS * PALETTES * PENS; i++) {
		unsigned const dot = i % PENS, palette = i / PENS % PALETTES, set = i / (PALETTES * PENS) % TILE_SETS, k = i / (TILE_SETS * PALETTES * PENS);
		pens[k][set][palette][dot] = dot || k ? (uint16_t) (from[set] + palette * PENS + dot) : ARC_CLEAR;
	}
}

static void clocksSet(void) {
	board.clock.hertz = board.subClock.hertz = (uint64_t) CRYSTAL / CYCLE * arcCpuPercent / 100;
	board.clock.base = board.subClock.base = CRYSTAL;
}

static void stateLoaded(void) {
	arc6809Loaded(&board.main);
	arc6809Loaded(&board.sub);
	arc6809Loaded(&board.player);
	clocksSet();
	board.clock.rest %= CRYSTAL, board.subClock.rest %= CRYSTAL;
	for (unsigned n = 0; n < 2; n++) {
		ym2203Loaded(&board.opn[n]);
		arcStreamLoaded(&fm[n]);
		arcStreamLoaded(&psg[n]);
	}
	if (hw.guarded) {
		taitoGuardLoaded();
	}
	board.bank &= 1, board.subBank &= 1, board.order &= 7, board.turned &= 1;
	banksSet();
}

static void unload(void) {
	for (unsigned i = 0; i < TILE_SETS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	enum { PROGRAM = 0x14000, PLAYER = 0x10000, GUARD = 0x800 };
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sub = arcMemory("sub"), *const player = arcMemory("audiocpu");
	const struct ArcMemory* const guard = arcMemory("mcu:mcu");
	hw.guarded = !strcmp(arcGame.set->machine, "xsleena");
	if (!program || program->size < PROGRAM || !sub || sub->size < PROGRAM || !player || player->size < PLAYER
		|| (hw.guarded && (!guard || guard->size < GUARD)) || !lettersLoad() || !tilesLoad(MAP_0, "gfx2") || !tilesLoad(MAP_1, "gfx3")
		|| !tilesLoad(OBJECTS, "gfx4")) {
		unload();
		snprintf(problem, size, "Some of this set's ROMs are missing");
		return false;
	}
	pensMake();
	hw.program = program->data, hw.sub = sub->data;
	static const char* const names[PORTS] = { "P1", "P2", "DSW0", "DSW1", "VBLANK" };
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(names[i]);
	}

	bus = (struct Arc6809Bus) { .readOther = readOther, .writeOther = writeOther };
	arc6809Map(&bus, 0x0000, SHARED - 1, board.ram, board.ram);
	arc6809Map(&bus, LETTERS, 0x39FF, board.ram + LETTERS, NULL);
	arc6809Map(&bus, 0x8000, 0xFFFF, hw.program + 0x8000, NULL);
	subBus = (struct Arc6809Bus) { .readOther = subRead, .writeOther = subWrite };
	arc6809Map(&subBus, 0x0000, SHARED - 1, board.ram, board.ram);
	arc6809Map(&subBus, 0x8000, 0xFFFF, hw.sub + 0x8000, NULL);
	banksSet();
	playerBus = (struct Arc6809Bus) { .readOther = playerRead, .writeOther = playerWrite };
	arc6809Map(&playerBus, 0x0000, 0x07FF, board.playerRam, board.playerRam);
	arc6809Map(&playerBus, 0x4000, 0xFFFF, player->data + 0x4000, NULL);
	if (hw.guarded) {
		guardWiring = (struct TaitoGuardWiring) { .program = guard->data };
		taitoGuardWire(&board.guard, &guardWiring);
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) CRYSTAL / TICKS_FRAME, arcOutput.soundRate = (double) CRYSTAL / TICKS_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, SHARED, 0 };
	arcWatched[1] = (struct ArcWork) { board.ram + LETTERS, 2 * HALF, 0 };
	arcWatched[2] = (struct ArcWork) { board.ram + MAP, 2 * HALF, 0 };
	arcWatched[3] = (struct ArcWork) { board.ram + MAP + 2 * HALF, 2 * HALF, 0 };
	arcWatched[4] = (struct ArcWork) { board.ram + SPRITES, SPRITES_SIZE, 0 };
	arcWatched[5] = (struct ArcWork) { board.ram + COLORS, 2 * HUES, 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned n = 0; n < 2; n++) {
		arcStreamPart(&fm[n]);
		arcStreamPart(&psg[n]);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	banksSet();
	arc6809Power(&board.main, &bus);
	arc6809Power(&board.sub, &subBus);
	arc6809Power(&board.player, &playerBus);
	if (hw.guarded) {
		taitoGuardPower();
	}
	for (unsigned n = 0; n < 2; n++) {
		ym2203Power(&board.opn[n]);
		arcStreamSet(&fm[n], (double) CRYSTAL / OPN_CLOCK / YM2203_FM, arcOutput.soundRate, 0.40);
		arcStreamSet(&psg[n], (double) CRYSTAL / OPN_CLOCK / YM2203_PSG, arcOutput.soundRate, 0.50);
	}
	board.late = arcMameLike;  // (MAME's counter of lines starts with the first picture, after the blank that it begins in)
}

static void lineReached(unsigned line) {
	enum { NMI_LINE = 240, LAST = 264 };
	if ((line && line <= NMI_LINE && line % 16 == 0) || line == LAST) {
		board.main.firq = 1;
	}
	if (line == NMI_LINE && !board.nmi) {
		arc6809Nmi(&board.main);
		board.nmi = 1;
	}
}

static void frame(void) {
	clocksSet();
	hw.drawn = TOP;
	for (unsigned i = 0; i < LINES; i++) {           // from one blank's start to the next
		unsigned const line = (i + BOTTOM) % LINES;
		board.late = board.late && line;
		if (!board.late) {
			lineReached(line);
		}
		int64_t const until = arcCycles(&board.clock, (i + 1) * TICKS_LINE);
		for (int64_t at = board.main.clock + SLICE; ; at += SLICE) {
			int64_t const to = at < until ? at : until;
			arc6809Run(&board.main, &bus, to);
			arc6809Run(&board.sub, &subBus, to);
			if (to == until) {
				break;
			}
		}
		playerTo((i + 1) * TICKS_LINE);
		if (hw.guarded) {
			taitoGuardRun((i + 1) * TICKS_LINE / GUARD_CYCLE);
		}
	}
	drawTo(BOTTOM);

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned n = ARC_SOUND_MAX;
	for (unsigned k = 0; k < 2; k++) {
		opnTo(k, TICKS_FRAME);
	}
	n = TICKS_FRAME / TICKS_SAMPLE;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	for (unsigned k = 0; k < 2; k++) {
		arcStreamMix(&fm[k], sums, n);
		arcStreamMix(&psg[k], sums, n);
		ym2203Frame(&board.opn[k], TICKS_FRAME / OPN_CLOCK);
	}
	arcSoundFinish(sums, n);

	int64_t const cycles = arcClockFrame(&board.clock, TICKS_FRAME);
	board.main.clock -= cycles, board.sub.clock -= arcClockFrame(&board.subClock, TICKS_FRAME);
	board.player.clock -= TICKS_FRAME / CYCLE;
	board.guard.cpu.clock -= hw.guarded ? TICKS_FRAME / GUARD_CYCLE : 0;
}

static void mode(void) {
}

const struct ArcBoard xainBoard = { "Technos' board of 1986 with two 6809s", load, unload, power, frame, mode };
