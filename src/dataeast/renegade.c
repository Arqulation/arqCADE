/* Copyright (c) Phil Stroffolino, Carlos A. Lozano, Rob Rosenbrock
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's technos/renegade.cpp (BSD-3-Clause). */

// Technos' board of 1986 with a 6502, a 6809 for the sound (a YM3526, and an MSM5205 whose voices come straight out of ROMs) and a 68705 as its
// guard. Letters in front, tiles of 16 by 16 dots that go from side to side behind them, and sprites that are one or two tiles high.

#include "renegade.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../cpu6502.h"
#include "../cpu6809.h"
#include "../dac.h"
#include "../msm5205.h"
#include "../taitoguard.h"
#include "../tiles.h"
#include "../ym3526.h"

enum {
	CRYSTAL = 12000000, LINES = 272, TICKS_LINE = 768, TICKS_FRAME = LINES * TICKS_LINE, TOP = 19, BOTTOM = 257, WIDTH = 256, HEIGHT = BOTTOM - TOP,
	SECOND_CYCLE = CRYSTAL / (CRYSTAL / 8), GUARD_CYCLE = 4 * 4, OPL_CLOCK = 4, TICKS_SAMPLE = 256,  // in ticks of the crystal: of the 6809, the
	                               // 68705 and the YM3526; and a sample of the sound's
	VOICE_CLOCK = 32, VOICE_TAKES = 6,  // the MSM5205's, and how long after its period's middle it takes the half byte
	LETTERS = 0x1800, SPRITES = 0x2000, SPRITES_SIZE = 0x200, BACK = 0x2800, HALF = 0x400, COLORS = 0x3000, RAM = 0x3200,
	HUES = 256, PENS = 8, BACK_BANKS = 8, SPRITE_BANKS = 16, BANK_TILES = 256,
	NMI_LINE = 265,
};
enum Port { P1, P2, DSW2, DSW1, PORTS };
enum Tiles { FRONT, BEHIND, OBJECTS, TILE_SETS };

static struct {
	struct Arc6502 main;
	struct Arc6809 player;
	struct ArcClock clock;
	struct Ym3526 opl;
	struct Msm5205 msm;
	struct ArcDac dac;
	struct TaitoGuard guard;
	int64_t voiceAt;               // when the MSM5205 does something next, in ticks
	uint32_t from, to;             // the half byte it plays next, and the last one's end
	uint8_t voice;                 // that half byte
	uint8_t playing, slow, taking; // voices are heard; at half the rate; it is about to take one
	uint8_t latch;
	uint8_t scroll[2], turned, bank;
	uint8_t nmi;                   // that line of the 6502's is held
	uint8_t late;
	uint8_t ram[RAM];              // the main processor's, at its addresses
	uint8_t playerRam[0x1000];
	uint8_t spare[2];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *program, *player, *voices;
	size_t voicesSize;
	struct ArcTiles tiles[TILE_SETS];
	bool guarded;
} hw;
static struct Arc6502Bus bus;
static struct Arc6809Bus playerBus;
static struct TaitoGuardWiring guardWiring;
static struct ArcStream notes, spoken;
static uint16_t dots[WIDTH * LINES], pens[TILE_SETS][BACK_BANKS][PENS];
static struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = LINES };

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, board.main.clock);
}

// --- The sound ---

static void oplTo(int64_t ticks) {
	ym3526To(&board.opl, ticks / OPL_CLOCK, &notes);
}

static void silence(void) {                          // the 6809 waits for the end of a voice by its NMI, whose line is held then
	board.playing = 0;
	arc6809Nmi(&board.player);
}

// Each period of the MSM5205's own clock, whether it plays or not, the next half byte is put before it, which it takes a little after the middle
static void voiceNext(void) {
	int64_t const half = (board.slow ? 48 : 24) * VOICE_CLOCK, takes = half + VOICE_TAKES * VOICE_CLOCK;
	if (board.taking) {
		arcDacTo(&board.dac, TICKS_SAMPLE, board.voiceAt, &spoken);
		int level = 0;
		if (board.playing) {
			level = msm5205Next(&board.msm, board.voice);
		} else {
			msm5205Reset(&board.msm);
		}
		arcDacLevels(&board.dac, (int16_t) (level * 16), (int16_t) (level * 16));
		board.voiceAt += 2 * half - takes;
	} else {
		if (board.playing && board.from >= board.to) {
			silence();
		} else if (board.playing) {
			uint8_t const data = hw.voices[board.from / 2 % hw.voicesSize];
			board.voice = board.from & 1 ? data & 15 : data >> 4;
			board.from++;
		}
		board.voiceAt += takes;
	}
	board.taking ^= 1;
}

static void voiceWrite(uint8_t data) {               // which ROM, and which quarter of it: a counter goes through that
	enum { ROM_HALVES = 0x10000, QUARTER = 0x4000 };
	board.from = board.to = 0;
	switch (data & 0x1C) {
	case 0x18: break;
	case 0x14: board.from = ROM_HALVES; break;
	case 0x0C: board.from = 2 * ROM_HALVES; break;
	default: return;
	}
	board.from += (data & 3u) * QUARTER, board.to = board.from + QUARTER;
	board.slow = !(data & 0x20);
}

static uint8_t playerRead(uint16_t a) {
	switch (a >> 11) {
	case 0x1000 >> 11: board.player.irq = 0; return board.latch;
	case 0x2800 >> 11: oplTo(board.player.clock * SECOND_CYCLE); return ym3526Read(&board.opl, a & 1);
	default: return 0;
	}
}

static void playerWrite(uint16_t a, uint8_t data) {
	switch (a >> 11) {
	case 0x1800 >> 11: board.playing = 1; break;
	case 0x2000 >> 11: voiceWrite(data); break;
	case 0x2800 >> 11: oplTo(board.player.clock * SECOND_CYCLE); ym3526Write(&board.opl, a & 1, data); break;
	case 0x3000 >> 11: silence(); break;
	default: break;
	}
}

static void playerTo(int64_t ticks) {
	enum { STEP = 64 };
	int64_t const until = ticks / SECOND_CYCLE;
	while (board.player.clock < until) {
		int64_t const clock = board.player.clock, asks = (ym3526Next(&board.opl) * OPL_CLOCK + SECOND_CYCLE - 1) / SECOND_CYCLE;
		int64_t const voice = (board.voiceAt + SECOND_CYCLE - 1) / SECOND_CYCLE;
		int64_t stop = asks > clock && asks < clock + STEP ? asks : clock + STEP;
		stop = voice > clock && voice < stop ? voice : stop;
		arc6809Run(&board.player, &playerBus, stop < until ? stop : until);
		oplTo(board.player.clock * SECOND_CYCLE);
		board.player.firq = ym3526Irq(&board.opl);
		while (board.voiceAt <= board.player.clock * SECOND_CYCLE) {
			voiceNext();
		}
	}
}

// --- The main processor's bus ---

static uint8_t status(void) {                        // the second DIP switches' port: also the guard's flags, and the blank
	enum { DEVICES = 0x70, HEARD = 0x10, SAID = 0x20, IN_BLANK = 0x40 };
	uint8_t data = (uint8_t) (*hw.port[DSW2] & ~DEVICES) | (nowTicks() < (LINES - HEIGHT) * TICKS_LINE ? IN_BLANK : 0);
	if (hw.guarded) {
		taitoGuardRun((int64_t) nowTicks() / GUARD_CYCLE);
		data |= (board.guard.toFull ? 0 : HEARD) | (board.guard.fromFull ? 0 : SAID);
	}
	return data;
}

static uint8_t readOther(uint16_t a) {
	switch (a) {
	case 0x3800: return (uint8_t) *hw.port[P1];
	case 0x3801: return (uint8_t) *hw.port[P2];
	case 0x3802: return status();
	case 0x3803: return (uint8_t) *hw.port[DSW1];
	case 0x3804: case 0x3805:
		if (hw.guarded) {
			taitoGuardRun((int64_t) nowTicks() / GUARD_CYCLE);
			if (a == 0x3804) {
				return taitoGuardRead();
			}
			taitoGuardHold(true);
			taitoGuardHold(false);
		}
		return 0;
	default: return 0;
	}
}

static void bankSet(void) {
	arc6502Map(&bus, 0x4000, 0x7FFF, hw.program + 0x4000 * board.bank, NULL);
}

static void writeOther(uint16_t a, uint8_t data) {
	switch (a) {
	case 0x3800: case 0x3801: board.scroll[a & 1] = data; break;
	case 0x3802:
		playerTo((int64_t) nowTicks());
		board.latch = data, board.player.irq = 1;
		break;
	case 0x3803: board.turned = ~data & 1; break;
	case 0x3804:
		if (hw.guarded) {
			taitoGuardRun((int64_t) nowTicks() / GUARD_CYCLE);
			taitoGuardWrite(data);
		}
		break;
	case 0x3805: board.bank = data & 1; bankSet(); break;
	case 0x3806: board.nmi = 0; break;
	case 0x3807: board.main.cpu.irq = 0; break;
	default: break;
	}
}

// --- The picture ---

static struct ArcCell behindCell(unsigned column, unsigned row) {
	const uint8_t* const at = board.ram + BACK + row * 64 + column;
	return (struct ArcCell) { .tile = (at[HALF] & 7u) * BANK_TILES + *at, .pens = pens[BEHIND][at[HALF] >> 5] };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	const uint8_t* const at = board.ram + LETTERS + row * 32 + column;
	return (struct ArcCell) { .tile = (at[HALF] & 3u) * BANK_TILES + *at, .pens = pens[FRONT][at[HALF] >> 6] };
}

static void spritesDraw(void) {
	enum { LARGE = 0x80, BACKWARDS = 0x40, TILE = 16, BASE = 234, LAST = 248 };
	const uint8_t* const s = board.ram + SPRITES;
	for (unsigned i = 0; i < SPRITES_SIZE; i += 4) {
		uint8_t const how = s[i + 1];
		uint32_t const tile = (how & 15u) * BANK_TILES + s[i + 2];
		const uint16_t* const colors = pens[OBJECTS][how >> 4 & 3];
		int const x = s[i + 3] > LAST ? s[i + 3] - 256 : s[i + 3], y = (BASE - s[i]) & 0xFF;
		if (how & LARGE) {
			arcDraw(&canvas, &hw.tiles[OBJECTS], tile | 1, colors, how & BACKWARDS, false, x, y + TILE);
		}
		arcDraw(&canvas, &hw.tiles[OBJECTS], tile, colors, how & BACKWARDS, false, x, how & LARGE ? y : y + TILE);
	}
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	enum { MORE = 0x100, LINES_UP = 10 };
	uint32_t hues[HUES];
	for (unsigned i = 0; i < HUES; i++) {
		uint8_t const low = board.ram[COLORS + i], high = board.ram[COLORS + MORE + i];
		hues[i] = ((low & 15u) << 16 | (low >> 4) << 8 | (high & 15u)) * 17;
	}
	int const across = board.scroll[0] | board.scroll[1] << 8;
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles[BEHIND], 64, 16, across - (board.turned ? 0 : WIDTH), -LINES_UP, false, false, behindCell);
	spritesDraw();
	arcMap(&canvas, &hw.tiles[FRONT], 32, 32, 0, -LINES_UP, false, false, frontCell);
	uint32_t* to = arcPicture;
	for (unsigned y = 0; y < HEIGHT; y++) {          // turned round, it stays within the same lines
		const uint16_t* const from = dots + (TOP + (board.turned ? HEIGHT - 1 - y : y)) * WIDTH;
		for (unsigned x = 0; x < WIDTH; x++) {
			*to++ = hues[from[board.turned ? WIDTH - 1 - x : x]];
		}
	}
}

// --- Loading ---

// Two dots' three planes lie in a byte each; the tiles come in banks of 256, four to 0x18000 bytes, and each of the four has its lowest plane, or
// its place, in other bits of the ROMs than the others
static bool banksLoad(enum Tiles set, const char* tag, unsigned banks) {
	enum { GROUP = 0x18000, SIDE = 16 };
	static const struct { uint32_t low, others; uint8_t bit; } places[4] = {
		{ 0, 0x8000, 4 }, { 0, 0xC000, 0 }, { 0x4000, 0x10000, 4 }, { 0x4000, 0x14000, 0 },
	};
	const struct ArcMemory* const from = arcMemory(tag);
	if (!from || from->size < banks / 4 * GROUP) {
		return false;
	}
	struct ArcTiles* const all = &hw.tiles[set];
	for (unsigned k = 0; k < banks; k++) {
		uint32_t const base = k / 4 * GROUP;
		struct ArcLayout l = { .width = SIDE, .height = SIDE, .planes = 3, .count = BANK_TILES, .step = 64 * 8 };
		l.plane[0] = (base + places[k % 4].low) * 8 + places[k % 4].bit;
		l.plane[1] = (base + places[k % 4].others) * 8, l.plane[2] = l.plane[1] + 4;
		for (unsigned i = 0; i < SIDE; i++) {
			l.x[i] = i / 4 * 16 * 8 + 3 - i % 4, l.y[i] = i * 8;
		}
		struct ArcTiles part = { 0 };
		if (!arcTilesLoad(&part, from, &l)) {
			return false;
		}
		size_t const bytes = BANK_TILES * SIDE * SIDE;
		if (!k) {
			*all = part, all->count = banks * BANK_TILES;
			all->dots = realloc(part.dots, banks * bytes);
		} else {
			memcpy(all->dots + k * bytes, part.dots, bytes);
			arcTilesFree(&part);
		}
		if (!all->dots) {
			return false;
		}
	}
	return true;
}

static bool lettersLoad(void) {
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 3, .count = 4 * BANK_TILES, .step = 32 * 8, .plane = { 2, 4, 6 } };
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = i / 2 * 64 + 1 - i % 2, l.y[i] = i * 8;
	}
	return arcTilesLoad(&hw.tiles[FRONT], arcMemory("chars"), &l);
}

static void pensMake(enum Tiles set, unsigned from, unsigned colors) {
	for (unsigned c = 0; c < colors; c++) {
		for (unsigned i = 0; i < PENS; i++) {
			pens[set][c][i] = i || set == BEHIND ? (uint16_t) (from + c * PENS + i) : ARC_CLEAR;
		}
	}
}

static void stateLoaded(void) {
	arc6502Loaded(&board.main);
	arc6809Loaded(&board.player);
	board.clock.hertz = (uint64_t) CRYSTAL / 8 * arcCpuPercent / 100, board.clock.base = CRYSTAL, board.clock.rest %= CRYSTAL;
	board.main.event = INT64_MAX;
	ym3526Loaded(&board.opl);
	msm5205Loaded(&board.msm);
	arcDacLoaded(&board.dac, TICKS_SAMPLE);
	if (hw.guarded) {
		taitoGuardLoaded();
	}
	board.bank &= 1, board.turned &= 1, board.taking &= 1;
	board.voiceAt = board.voiceAt < 0 || board.voiceAt > TICKS_FRAME ? 0 : board.voiceAt;
	arcStreamLoaded(&notes);
	arcStreamLoaded(&spoken);
	bankSet();
}

static void unload(void) {
	for (unsigned i = 0; i < TILE_SETS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	enum { PROGRAM = 0x10000, PLAYER = 0x8000, GUARD = 0x800 };
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory *const program = arcMemory("maincpu"), *const player = arcMemory("audiocpu"), *const voices = arcMemory("adpcm");
	const struct ArcMemory* const guard = arcMemory("mcu:mcu");
	hw.guarded = !strcmp(arcGame.set->machine, "renegade");
	if (!program || program->size < PROGRAM || !player || player->size < PLAYER || !voices || !voices->size || !arcMemory("chars")
		|| (hw.guarded && (!guard || guard->size < GUARD)) || !lettersLoad() || !banksLoad(BEHIND, "tiles", BACK_BANKS)
		|| !banksLoad(OBJECTS, "sprites", SPRITE_BANKS)) {
		unload();
		snprintf(problem, size, "Some of this set's ROMs are missing");
		return false;
	}
	pensMake(FRONT, 0, 4);
	pensMake(BEHIND, 192, 8);
	pensMake(OBJECTS, 128, 4);
	hw.program = program->data, hw.player = player->data, hw.voices = voices->data, hw.voicesSize = voices->size;
	static const char* const names[PORTS] = { "IN0", "IN1", "DSW2", "DSW1" };
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(names[i]);
	}

	bus = (struct Arc6502Bus) { .readOther = readOther, .writeOther = writeOther, .kind = ARC_6502 };
	arc6502Map(&bus, 0x0000, SPRITES - 1, board.ram, board.ram);
	for (unsigned a = SPRITES; a < BACK; a += SPRITES_SIZE) {
		arc6502Map(&bus, a, a + SPRITES_SIZE - 1, board.ram + SPRITES, board.ram + SPRITES);
	}
	arc6502Map(&bus, BACK, RAM - 1, board.ram + BACK, board.ram + BACK);
	arc6502Map(&bus, 0x8000, 0xFFFF, hw.program + 0x8000, NULL);
	bankSet();
	playerBus = (struct Arc6809Bus) { .readOther = playerRead, .writeOther = playerWrite };
	arc6809Map(&playerBus, 0x0000, 0x0FFF, board.playerRam, board.playerRam);
	arc6809Map(&playerBus, 0x8000, 0xFFFF, hw.player, NULL);
	if (hw.guarded) {
		guardWiring = (struct TaitoGuardWiring) { .program = guard->data };
		taitoGuardWire(&board.guard, &guardWiring);
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) CRYSTAL / TICKS_FRAME, arcOutput.soundRate = (double) CRYSTAL / TICKS_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, LETTERS, 0 };
	arcWatched[1] = (struct ArcWork) { board.ram + LETTERS, 2 * HALF, 0 };
	arcWatched[2] = (struct ArcWork) { board.ram + SPRITES, SPRITES_SIZE, 0 };
	arcWatched[3] = (struct ArcWork) { board.ram + BACK, 2 * HALF, 0 };
	arcWatched[4] = (struct ArcWork) { board.ram + COLORS, RAM - COLORS, 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	arcStreamPart(&spoken);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.clock.hertz = (uint64_t) CRYSTAL / 8 * arcCpuPercent / 100, board.clock.base = CRYSTAL;
	bankSet();
	arc6502Power(&board.main, &bus);
	arc6809Power(&board.player, &playerBus);
	board.main.event = INT64_MAX;
	if (hw.guarded) {
		taitoGuardPower();
	}
	ym3526Power(&board.opl);
	msm5205Reset(&board.msm);
	arcDacPower(&board.dac);
	arcStreamSet(&notes, (double) CRYSTAL / OPL_CLOCK / YM3526_SAMPLE, arcOutput.soundRate, 1.0);
	arcStreamSet(&spoken, arcOutput.soundRate, arcOutput.soundRate, 0.5);
	silence();
	board.late = arcMameLike;  // (MAME's counter of lines starts with the first picture, after the blank that it begins in)
}

static void lineReached(unsigned line) {             // interrupts come every 16 lines, but for the blank, which has only one
	if (line == 16 || (line > 32 && line % 16 == 8)) {
		board.main.cpu.irq = 1;
	}
	if (line == NMI_LINE && !board.nmi) {
		board.main.cpu.nmi = true, board.nmi = 1;
	}
}

static void frame(void) {
	board.clock.hertz = (uint64_t) CRYSTAL / 8 * arcCpuPercent / 100;
	for (unsigned i = 0; i < LINES; i++) {           // from one blank's start to the next
		unsigned const line = (i + BOTTOM) % LINES;
		arc6502Run(&board.main, &bus, arcCycles(&board.clock, i * TICKS_LINE));
		playerTo(i * TICKS_LINE);
		if (hw.guarded) {
			taitoGuardRun(i * TICKS_LINE / GUARD_CYCLE);
		}
		board.late = board.late && line;
		if (!board.late) {
			lineReached(line);
		}
	}
	arc6502Run(&board.main, &bus, arcCycles(&board.clock, TICKS_FRAME));
	playerTo(TICKS_FRAME);
	if (hw.guarded) {
		taitoGuardRun(TICKS_FRAME / GUARD_CYCLE);
		board.guard.cpu.clock -= TICKS_FRAME / GUARD_CYCLE;
	}
	draw();

	static int32_t sums[2 * ARC_SOUND_MAX];
	oplTo(TICKS_FRAME);
	arcDacTo(&board.dac, TICKS_SAMPLE, TICKS_FRAME, &spoken);
	unsigned const n = spoken.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcStreamMix(&spoken, sums, n);
	arcSoundFinish(sums, n);

	arc6502Frame(&board.main, arcClockFrame(&board.clock, TICKS_FRAME));
	board.player.clock -= TICKS_FRAME / SECOND_CYCLE;
	board.voiceAt -= TICKS_FRAME;
	ym3526Frame(&board.opl, TICKS_FRAME / OPL_CLOCK);
	arcDacFrame(&board.dac, TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard renegadeBoard = { "Technos' board of 1986 with a 6502 and a 6809", load, unload, power, frame, mode };
