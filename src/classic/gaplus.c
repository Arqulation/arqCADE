/* Copyright (c) Manuel Abadia, Ernesto Corvi, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/gaplus.cpp, gaplus_m.cpp and gaplus_v.cpp (BSD-3-Clause). */

// Namco's board of 1984 with three 6809s: the first two share the memories of the picture, the third plays the eight voices. Two controllers read coins,
// sticks and switches; a third one, whose program hasn't been read out, also sets off an explosion, for which MAME plays a recording (samples/gaplus).

#include "gaplus.h"
#include "namcoio.h"
#include "turns.h"
#include "../cpu6809.h"
#include "../samples.h"
#include "../tiles.h"
#include "../wsg8.h"

#include <stdio.h>
#include <string.h>

enum { MAIN, SUB, THIRD, CPUS };
enum {
	DOTS = 6144000, LINE = 384, LINES = 264, FRAME = LINE * LINES, WIDTH = 288, HEIGHT = 224,
	UNITS = 5, FRAME_UNITS = FRAME * UNITS, CYCLE = 4 * UNITS, CYCLES = FRAME / 4,  // units (turns.h) to a dot
	SAMPLE = DOTS / WSG8_RATE, SAMPLES = FRAME / SAMPLE,             // dots to a sample
	SLICE = DOTS / 6000 * UNITS, MIXED = DOTS / 50 * UNITS,          // MAME: the longest turn, and when it mixes its sound
	WORKS = 1536, PATIENCE = 182,                                    // units from the blank to the controllers' work (50 us); the dog's blanks
	RAM = 0x2000, COLORS = 256, SETS = 64, STARS = 250, MARGIN = 16,
};
enum { LATE_CLEAR, LATE_HOLD };                                     // what happens later: an interrupt's line, and two resets

static struct {
	struct Arc6809 cpu[CPUS];
	int64_t at[CPUS];              // the same clocks, as if they ran at their own pace
	struct Later later;
	struct Wsg8 wsg;
	struct NamcoIo io[2];
	struct ArcSamples recorded;
	int64_t mixes, works;          // when MAME's sound comes next, and when the controllers do their work
	uint64_t mixedPart;            // (what is left of the time to it below a unit)
	int64_t recordedAt;            // how far the recording has played in this frame
	uint32_t blinks;               // frames, for the stars that blink
	int16_t starX[STARS], starY[STARS];
	uint8_t ram[RAM], other[16];   // other: the third controller's
	uint8_t stars[4];              // whether there are any, and how each third of them moves
	uint8_t masks, due, still, flipped, quiet, kicked, late, spare;  // masks: the interrupts that come through; still: the controllers are in reset
} board;
static struct {
	uint8_t io[2];
	const uint32_t* in[9];         // COINS, P1, P2, BUTTONS, DSWA's upper half, DSWB's halves, DSWA's lower half, IN2
	struct ArcTiles tiles, sprites;
	uint16_t chars[SETS][4], shapes[SETS][8], starColors[STARS];
	uint8_t starSets[STARS];
	unsigned starCount;
	uint32_t colors[COLORS];
	struct Turns turns;
	struct Wsg8Wiring waves;
} hw;
static struct Arc6809Bus bus[CPUS];
static struct ArcStream voices, recordings;
static unsigned running;           // which 6809

static int64_t units(void) {       // when the instruction began
	return board.cpu[running].clock * CYCLE * 100 / arcCpuPercent;
}

static void late(unsigned what, uint8_t data) {  // the others have to come as far first
	laterAdd(&board.later, units(), what, data);
	arc6809Stop();
}

static void soundNow(void) {
	int64_t const at = units() / UNITS / SAMPLE;
	wsg8To(&board.wsg, &hw.waves, at > SAMPLES ? SAMPLES : at, &voices);
}

// --- The controllers ---

static uint8_t controllerIn(unsigned port) {
	return (uint8_t) *hw.in[port];
}

static uint8_t switchesIn(unsigned port) {
	return (uint8_t) *hw.in[4 + port];
}

static void work(void) {
	struct NamcoIoWiring const wires[2] = {
		{ (enum NamcoIoKind) hw.io[0], controllerIn, NULL }, { (enum NamcoIoKind) hw.io[1], switchesIn, NULL },
	};
	for (unsigned i = 0; i < 2 && board.due; i++) {
		namcoIoRun(&board.io[i], &wires[i]);
	}
	board.due = 0;
	board.works = INT64_MAX;
}

static uint8_t otherRead(unsigned at) {
	bool const second = board.other[8] == 2;
	switch (at) {
	case 0: return (uint8_t) *hw.in[8];
	case 1: return second ? board.other[1] : 0x0F;
	case 2: return second ? 0x0F : 0x0E;
	case 3: return second ? board.other[3] : 0x01;
	default: return board.other[at];
	}
}

static void recordedTo(int64_t sample) {
	if (sample > board.recordedAt) {
		arcSamplesTo(&board.recorded, (unsigned) (sample - board.recordedAt), WSG8_RATE, &recordings);
		board.recordedAt = sample;
	}
}

static void otherWrite(unsigned at, uint8_t data) {
	if (at == 9 && data >= 0x0F) {
		soundNow();
		recordedTo(board.wsg.at);
		arcSampleStart(&board.recorded, 0, 0, false);
	}
	board.other[at] = data;
}

// --- The bus ---

static void mask(unsigned cpu, bool on) {
	board.masks = (uint8_t) ((board.masks & ~(1u << cpu)) | (unsigned) on << cpu);
	if (!on) {
		late(LATE_CLEAR, (uint8_t) cpu);
	}
}

static uint8_t readOther(uint16_t at) {
	if ((at & 0xFC00) == (running == MAIN ? 0x6000 : 0x0000)) {          // (the second has its own memory there)
		return wsg8Read(&board.wsg, &hw.waves, at);
	}
	if (running == MAIN && (at & 0xFFE0) == 0x6800) {
		return namcoIoRead(&board.io[at >> 4 & 1], at & 15);
	}
	if (running == MAIN && (at & 0xFFF0) == 0x6820) {
		return otherRead(at & 15);
	}
	if ((running == MAIN && at >> 11 == 0x7800 >> 11) || (running == THIRD && at >> 13 == 1)) {
		board.quiet = 0, board.kicked = 1;
	}
	return 0;
}

static void mainWrite(uint16_t at, uint8_t data) {
	bool const low = !(at & 0x800);
	switch (at >> 12) {
	case 6:
		if (at >= 0x6830) {
			return;
		}
		if (at >= 0x6820) {
			otherWrite(at & 15, data);
		} else if (at >= 0x6800) {
			namcoIoWrite(&board.io[at >> 4 & 1], at & 15, data);
		}
		break;
	case 7: mask(MAIN, low); break;
	case 8:
		late(LATE_HOLD, !low);
		soundNow();
		wsg8On(&board.wsg, low);
		break;
	case 9:
		board.still = !low;
		if (!low) {
			namcoIoReset(&board.io[0]);
			namcoIoReset(&board.io[1]);
		}
		break;
	case 10:
		if (low) {
			board.stars[at & 3] = data;
		}
		break;
	default: break;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (running == SUB) {
		if (at >> 12 == 6) {
			mask(SUB, at & 1);
		}
	} else if ((at & 0xFC00) == (running == MAIN ? 0x6000 : 0x0000)) {
		if (wsg8Heard(&hw.waves, at & 0x3FF)) {
			soundNow();
		}
		wsg8Write(&board.wsg, &hw.waves, at, data);
	} else if (running == MAIN) {
		mainWrite(at, data);
	} else if (at >> 13 == 1) {
		board.quiet = 0, board.kicked = 1;
	} else if (at >> 14 == 1) {
		mask(THIRD, !(at & 0x2000));
	}
}

// --- The picture ---

static uint16_t dots[WIDTH * HEIGHT];
static struct ArcCanvas canvas = { dots, WIDTH, HEIGHT, 0, 0, 0, 0 };

static void starsMove(void) {
	board.blinks++;
	if (!(board.stars[0] & 1)) {
		return;
	}
	for (unsigned i = 0; i < hw.starCount; i++) {
		int x = board.starX[i], y = board.starY[i];
		switch (board.stars[hw.starSets[i] + 1]) {
		case 0x85: case 0x86: x += 1; break;
		case 0x06: x += 2; break;
		case 0x80: x -= 1; break;
		case 0x82: x -= 2; break;
		case 0x81: x -= 3; break;
		case 0x9F: y += 3; break;
		case 0xAF: y -= 3; break;
		default: break;
		}
		int const round = WIDTH - 2 * MARGIN;
		x += x < MARGIN ? round : x >= WIDTH - MARGIN ? -round : 0;
		y += y < 0 ? HEIGHT : y >= HEIGHT ? -HEIGHT : 0;
		board.starX[i] = (int16_t) x, board.starY[i] = (int16_t) y;
	}
}

static void starsShow(void) {
	for (unsigned i = 0; i < hw.starCount && board.stars[0] & 1; i++) {
		uint32_t const beat = board.blinks + i;
		if (hw.starSets[i] == 1 && board.stars[2] != 0x85 && !(i & 1) && beat >> (beat >> 3 & 1 ? 1 : 2) & 1) {
			continue;
		}
		unsigned const x = (unsigned) board.starX[i], y = (unsigned) board.starY[i];
		if (x < WIDTH && y < HEIGHT) {
			dots[y * WIDTH + x] = hw.starColors[i];
		}
	}
}

static void mapShow(uint8_t before) {    // the characters that are before the sprites, or those behind them
	for (int column = 0; column < 36; column++) {
		int const inner = column - 2;
		for (int row = 0; row < 28; row++) {
			unsigned const at = (unsigned) (inner & 0x20 ? row + 2 + ((inner & 31) << 5) : inner + ((row + 2) << 5));
			uint8_t const how = board.ram[at + 0x400];
			if ((how & 0x40) == before) {
				int const x = column * 8, y = row * 8;
				arcDraw(&canvas, &hw.tiles, board.ram[at] | (how & 0x80u) << 1, hw.chars[how & 63], board.flipped, board.flipped,
					board.flipped ? WIDTH - 8 - x : x, board.flipped ? HEIGHT - 8 - y : y);
			}
		}
	}
}

static void spritesShow(void) {
	const uint8_t *const a = &board.ram[0x0F80], *const b = a + 0x800, *const d = b + 0x800;  // number and color, place, and the rest of both
	for (unsigned i = 0; i < 0x80; i += 2) {
		if (d[i + 1] & 2) {
			continue;
		}
		unsigned const tile = a[i] | (d[i] & 0x40u) << 2;
		int const wide = d[i] >> 3 & 1, high = d[i] >> 5 & 1;
		bool const flipX = (d[i] & 1) ^ board.flipped, flipY = (d[i] >> 1 & 1) ^ board.flipped, again = d[i] & 0x80;  // again: the same shape at each place
		int const left = b[i + 1] + 0x100 * (d[i + 1] & 1) - 71, top = ((256 - b[i] - 8 - 16 * high) & 0xFF) - 32;
		for (int y = 0; y <= high; y++) {
			for (int x = 0; x <= wide; x++) {
				unsigned const part = again ? 0 : (unsigned) ((flipX ? wide - x : x) | (flipY ? high - y : y) << 1);
				arcDraw(&canvas, &hw.sprites, tile + part, hw.shapes[a[i + 1] & 63], flipX, flipY, left + 16 * x, top + 16 * y);
			}
		}
	}
}

static void show(void) {
	board.flipped = board.ram[0x1F7F] & 1;
	arcCanvasStart(&canvas, hw.chars[0][0] == ARC_CLEAR ? COLORS - 1 : hw.chars[0][0]);
	starsShow();
	mapShow(0);
	spritesShow();
	mapShow(0x40);
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Turns ---

static int64_t next(void) {
	int64_t const first = laterNext(&board.later), second = board.works < board.mixes ? board.works : board.mixes;
	return first < second ? first : second;
}

static void hold(bool held) {
	for (unsigned i = SUB; i <= THIRD; i++) {
		if (board.cpu[i].held && !held) {
			arc6809Reset(&board.cpu[i], &bus[i]);
		}
		board.cpu[i].held = held;
	}
}

static void happen(int64_t until) {
	struct LaterOne one;
	for (int64_t at = next(); at <= until; at = next()) {
		if (laterTake(&board.later, at, &one)) {
			if (one.what == LATE_CLEAR) {
				board.cpu[one.data % CPUS].irq = 0;
			} else {
				hold(one.data & 1);
			}
		} else if (board.works <= at) {
			work();
		} else {
			board.mixes += turnsMixed(DOTS * (int64_t) UNITS, &board.mixedPart);
		}
	}
}

static void run(unsigned n, int64_t until) {
	running = n;
	arc6809Run(&board.cpu[n], &bus[n], (until * arcCpuPercent + 99) / 100);
	board.at[n] = arcCpuPercent == 100 ? board.cpu[n].clock : (board.cpu[n].clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}

static void run0(int64_t until) { run(MAIN, until); }
static void run1(int64_t until) { run(SUB, until); }
static void run2(int64_t until) { run(THIRD, until); }

// --- The board ---

static void loadedState(void) {
	for (unsigned i = 0; i < CPUS; i++) {
		arc6809Loaded(&board.cpu[i]);
		board.at[i] = board.cpu[i].clock;
	}
	laterLoaded(&board.later);
	wsg8Loaded(&board.wsg);
	namcoIoLoaded(&board.io[0]);
	namcoIoLoaded(&board.io[1]);
	arcStreamLoaded(&voices);
	arcStreamLoaded(&recordings);
	board.due &= 1, board.still &= 1, board.flipped &= 1, board.kicked &= 1, board.late &= 1;
	board.mixes = board.mixes < 0 || board.mixes > MIXED ? MIXED : board.mixes;
	board.mixedPart &= UINT32_MAX;
	board.works = board.works < 0 ? 0 : board.works;
	board.recordedAt = 0;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	arcSamplesFree();
}

static bool tilesLoad(void) {
	struct ArcMemory *const tiles = arcMemory("gfx1"), *const sprites = arcMemory("gfx2");
	if (!tiles || tiles->size < 0x4000 || !sprites || sprites->size < 0xC000) {
		return false;
	}
	for (unsigned i = 0; i < 0x2000; i++) {  // both ROMs have two halves in their bytes
		tiles->data[0x2000 + i] = tiles->data[i] >> 4;
		sprites->data[0x8000 + i] = (uint8_t) (sprites->data[0x6000 + i] << 4);
	}
	uint32_t const half = sprites->size / 2 * 8;
	struct ArcLayout t = { .width = 8, .height = 8, .planes = 2, .count = tiles->size / 32, .step = 256, .plane = { 4, 6 },
		.x = { 128, 129, 192, 193, 0, 1, 64, 65 } };
	struct ArcLayout s = { .width = 16, .height = 16, .planes = 3, .count = sprites->size / 128, .step = 512, .plane = { half, 0, 4 } };
	for (unsigned i = 0; i < 16; i++) {
		t.y[i & 7] = 8 * (i & 7);
		s.x[i] = (i & 3) + (i >> 2) * 64, s.y[i] = 8 * (i & 7) + (i >> 3) * 256;
	}
	return arcTilesLoad(&hw.tiles, tiles, &t) && arcTilesLoad(&hw.sprites, sprites, &s);
}

static uint16_t penOf(const uint8_t* table, unsigned pen) {              // pens 0 to 255 are the characters', the next 512 the sprites'
	return pen < 256 ? 0xF0 | (table[pen] & 15) : (uint16_t) ((table[pen] & 15) | (table[pen + 0x200] & 15) << 4);
}

static void colorsLoad(const uint8_t* proms) {
	static const uint8_t parts[4] = { 0x0E, 0x1F, 0x43, 0x8F };
	for (unsigned i = 0; i < COLORS; i++) {
		uint32_t color = 0;
		for (unsigned c = 0; c < 3; c++) {
			unsigned level = 0;
			for (unsigned bit = 0; bit < 4; bit++) {
				level += proms[c << 8 | i] >> bit & 1 ? parts[bit] : 0;
			}
			color = color << 8 | level;
		}
		hw.colors[i] = color;
	}
	const uint8_t* const table = proms + 0x300;
	for (unsigned i = 0; i < 4 * SETS; i++) {
		uint16_t const color = penOf(table, i);
		hw.chars[i >> 2][i & 3] = color == 0xFF ? ARC_CLEAR : color;
	}
	for (unsigned i = 0; i < 8 * SETS; i++) {
		uint16_t const color = penOf(table, 4 * SETS + i);
		hw.shapes[i >> 3][i & 7] = color == 0xFF ? ARC_CLEAR : color;
	}
	static const uint16_t bases[3] = { 0x250, 0x230, 0x210 };
	uint32_t bits = 0;
	hw.starCount = 0;
	for (int y = 0; y < HEIGHT; y++) {
		for (int x = WIDTH - 2 * MARGIN - 1; x >= 0; x--) {              // a shift register that counts with the dots
			bits <<= 1;
			bits |= (~bits >> 17 ^ bits >> 5) & 1;
			if (!(bits >> 16 & 1) && (bits & 0xFF) == 0xFF && hw.starCount < STARS) {
				unsigned const set = hw.starCount % 3;
				int const part = ((int32_t) ~bits >> 8) % 7 + 1;
				if (!part) {
					continue;
				}
				hw.starColors[hw.starCount] = penOf(table, (unsigned) (bases[set] + part));
				hw.starSets[hw.starCount] = (uint8_t) set;
				board.starX[hw.starCount] = (int16_t) (x + MARGIN), board.starY[hw.starCount] = (int16_t) y;
				hw.starCount++;
			}
		}
	}
}

static bool load(char* problem, size_t size) {
	static const char* const programs[CPUS] = { "maincpu", "sub", "sub2" };
	static const char* const ports[9] = { "COINS", "P1", "P2", "BUTTONS", "DSWA_HIGH", "DSWB_LOW", "DSWB_HIGH", "DSWA_LOW", "IN2" };
	static const char* const names[] = { "bang", NULL };
	const struct ArcSet* const set = arcGame.set;
	const struct ArcMemory *const proms = arcMemory("proms"), *const waves = arcMemory("namco");
	memset(&hw, 0, sizeof(hw));
	memset(bus, 0, sizeof(bus));
	bool fine = proms && proms->size >= 0x800 && waves && waves->size >= 0x100;
	for (unsigned i = 0; i < CPUS && fine; i++) {
		const struct ArcMemory* const m = arcMemory(programs[i]);
		fine = m && m->size >= 0x10000;
		if (fine) {
			uint16_t const from = i == THIRD ? 0xE000 : 0xA000;
			arc6809Map(&bus[i], from, 0xFFFF, m->data + from, NULL);
		}
		bus[i].readOther = readOther, bus[i].writeOther = writeOther;
	}
	if (!fine || !tilesLoad()) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		unload();
		return false;
	}
	bool const turned = !strcmp(set->machine, "gaplusd");                // its controllers have changed places
	hw.io[0] = turned ? NAMCOIO_58XX : NAMCOIO_56XX, hw.io[1] = turned ? NAMCOIO_56XX : NAMCOIO_58XX;
	hw.waves = (struct Wsg8Wiring) { .waves = waves->data };
	for (unsigned i = 0; i < 9; i++) {
		hw.in[i] = arcPort(ports[i]);
	}
	arc6809Map(&bus[MAIN], 0x0000, 0x1FFF, board.ram, board.ram);
	arc6809Map(&bus[SUB], 0x0000, 0x1FFF, board.ram, board.ram);
	static void (*const runs[CPUS])(int64_t) = { run0, run1, run2 };
	for (unsigned i = 0; i < CPUS; i++) {
		hw.turns.cpus[hw.turns.count++] = (struct TurnsCpu) { runs[i], &board.at[i], CYCLE, &board.cpu[i].held, 0 };
	}
	hw.turns.longest = SLICE, hw.turns.next = next, hw.turns.happen = happen;

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) DOTS / FRAME, arcOutput.soundRate = WSG8_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcSamplesLoad("gaplus", names, problem, size);
	arcWork = (struct ArcWork) { board.ram, RAM, 0 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.wsg.ram, WSG8_RAM, 0x6000 };
	arcStatePart(&board, sizeof(board), loadedState);
	arcStreamPart(&voices);
	arcStreamPart(&recordings);
	return true;
}

static void reset(void) {                  // the masks stay as they are, but the second's
	memset(&board.later, 0, sizeof(board.later));
	for (unsigned i = 0; i < CPUS; i++) {
		arc6809Reset(&board.cpu[i], &bus[i]);
		board.cpu[i].held = 0;
	}
	board.cpu[SUB].irq = 0, board.masks &= (uint8_t) ~(1u << SUB);
	for (unsigned i = 0; i < 2; i++) {
		memset(board.io[i].ram, 0, sizeof(board.io[i].ram));
		namcoIoReset(&board.io[i]);
	}
	board.due = board.quiet = board.kicked = 0;
	board.works = INT64_MAX;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	colorsLoad(arcMemory("proms")->data);  // (and where the stars are)
	for (unsigned i = 0; i < CPUS; i++) {
		arc6809Power(&board.cpu[i], &bus[i]);
	}
	namcoIoPower(&board.io[0]);
	namcoIoPower(&board.io[1]);
	wsg8Power(&board.wsg);
	arcSamplesPower(&board.recorded);
	arcStreamSet(&voices, WSG8_RATE, arcOutput.soundRate, 1.0);
	arcStreamSet(&recordings, WSG8_RATE, arcOutput.soundRate, 0.80);
	board.mixes = MIXED;
	reset();
	board.late = arcMameLike;              // (MAME's screens start at a blank that nobody is told of)
}

static void blank(void) {
	if (board.kicked && ++board.quiet >= PATIENCE) {
		reset();
		return;
	}
	for (unsigned i = 0; i < CPUS; i++) {
		board.cpu[i].irq |= board.masks >> i & 1;
	}
	if (!board.still) {
		board.due = 1, board.works = WORKS;
	}
	starsMove();
}

static void frame(void) {
	if (!board.late) {
		blank();
	}
	board.late = 0;
	turnsRun(&hw.turns, 0, FRAME_UNITS);
	wsg8To(&board.wsg, &hw.waves, SAMPLES, &voices);
	recordedTo(SAMPLES);
	board.recordedAt = 0;
	show();

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&voices, sums, SAMPLES);
	arcStreamMix(&recordings, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);

	wsg8Frame(&board.wsg, SAMPLES);
	for (unsigned i = 0; i < CPUS; i++) {
		board.cpu[i].clock -= (int64_t) CYCLES * arcCpuPercent / 100;
		board.at[i] -= CYCLES;
	}
	laterFrame(&board.later, FRAME_UNITS);
	board.mixes -= FRAME_UNITS;
	board.works -= board.works == INT64_MAX ? 0 : FRAME_UNITS;
}

static void mode(void) {
}

const struct ArcBoard gaplusBoard = { "Namco's board of three 6809s, of 1984", load, unload, power, frame, mode };
