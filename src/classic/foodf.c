/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/foodf.cpp (BSD-3-Clause). */

// The board of 1982 that General Computer made for Atari: a 68000 with one map of tiles, 48 sprites and three POKEYs. Its lever is read by a
// converter, and its scores are kept by an X2212.

#include "foodf.h"
#include "x2212.h"
#include "../adc0808.h"
#include "../pokey.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

// Time is in cycles of the 68000's 6.048 MHz, which are also dots of the picture. A frame begins with the blank.
enum { HERTZ = 6048000, LINE = 384, LINES = 259, FRAME = LINE * LINES, WIDTH = 256, HEIGHT = 224, BLANK = LINES - HEIGHT, SAMPLES = 789, WATCHDOG = 8 };
enum { VOICES = 3, VOICE_CLOCK = 10, CONVERSION = ADC0808_CLOCKS * 8 };
enum { ASKING = 64, ASKINGS = 4 };           // an interrupt every so many lines, from the first one that is seen
#define NEVER INT64_MAX

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	struct X2212 kept;
	struct Adc0808 converter;
	struct Pokey pokey[VOICES];
	struct PokeySound pokeySound[VOICES];
	int64_t voiceEarly;                      // the part of a POKEY's cycle that the frame before left
	uint8_t byLine, byBlank;                 // the two interrupts that wait
	uint8_t askings;                         // of the lines', how many this frame has had
	uint8_t isTurned;
	uint8_t dog, late, spare[2];
	uint16_t ram[2][0x800], map[0x400], sprites[0x80], palette[0x100];
} board;

static struct {
	uint16_t rom[0x8000];
	struct ArcTiles tiles, sprites;
	const uint32_t *stick[4], *system, *switches;
	struct PokeyWiring pokey[VOICES];
	uint8_t levels[3][256];
} hw;
static struct Arc68kBus bus;
static struct ArcStream voices[VOICES];
static bool running;

// --- Time ---

static int64_t now(void) {                   // of the access under way
	return running ? arcTicks(&board.clock, arc68kNow()) : 0;
}

static void soundTo(int64_t at) {
	for (unsigned n = 0; n < VOICES; n++) {
		pokeyTo(&board.pokey[n], &board.pokeySound[n], &hw.pokey[n], (at + board.voiceEarly) / VOICE_CLOCK, &voices[n]);
	}
}

static void asksSet(void) {
	arc68kIrq(&board.cpu, board.byLine | board.byBlank << 1);
}

static int64_t nextEvent(void) {
	int64_t const line = board.askings < ASKINGS ? (int64_t) (BLANK + board.askings * ASKING) * LINE : NEVER;
	return board.converter.busy && board.converter.done < line ? board.converter.done : line;
}

static void event(int64_t at) {
	if (board.converter.busy && board.converter.done <= at) {
		adc0808Done(&board.converter, board.converter.input < 4 ? (uint8_t) *hw.stick[board.converter.input] : 0);
	} else {
		board.askings++;
		board.byLine = 1;
		asksSet();
	}
}

// --- Memory ---

static uint8_t option(unsigned n) {
	return *hw.switches >> n & 1 ? 0x80 : 0;
}

static uint8_t voiceRead(unsigned n, uint32_t at) {
	soundTo(now());
	return pokeyBoardRead(&board.pokey[n], &hw.pokey[n], at >> 1 & 15);
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	bool const isLow = mask & 0xFF;
	at &= 0xFFFFFE;
	if (at < 0x400000) {
		return (at & 0x1C000) == 0x1C000 ? board.sprites[at >> 1 & 0x7F] : 0xFFFF;
	}
	switch (at >> 18) {
	case 0x800000 >> 18: return board.map[at >> 1 & 0x3FF];
	case 0x900000 >> 18: return 0xFFF0 | (board.kept.ram[at >> 1 & 0xFF] & 0x0F);
	case 0x940000 >> 18:
		switch (at >> 14 & 7) {
		case 0: return isLow ? 0xFF00 | adc0808Read(&board.converter) : 0xFFFF;
		case 2: return (uint16_t) *hw.system;
		case 6: board.dog = WATCHDOG; return 0xFFFF;
		default: return 0xFFFF;
		}
	case 0xA40000 >> 18: return isLow ? 0xFF00 | voiceRead(1, at) : 0xFFFF;
	case 0xA80000 >> 18: return isLow ? 0xFF00 | voiceRead(0, at) : 0xFFFF;
	case 0xAC0000 >> 18: return isLow ? 0xFF00 | voiceRead(2, at) : 0xFFFF;
	default: return 0xFFFF;
	}
}

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	bool const isLow = mask & 0xFF;
	at &= 0xFFFFFE;
	if (at < 0x400000) {
		if ((at & 0x1C000) == 0x1C000) {
			put(&board.sprites[at >> 1 & 0x7F], data, mask);
		}
		return;
	}
	switch (at >> 18) {
	case 0x800000 >> 18: put(&board.map[at >> 1 & 0x3FF], data, mask); return;
	case 0x900000 >> 18:
		if (isLow) {
			board.kept.ram[at >> 1 & 0xFF] = data & 0x0F;
		}
		return;
	case 0x940000 >> 18:
		switch (at >> 14 & 7) {
		case 1:
			if (isLow) {
				adc0808Start(&board.converter, at >> 1 & 3, now(), CONVERSION);
				arc68kStop();                // (its end may come before the next thing that was in sight)
			}
			break;
		case 2:
			if (isLow) {
				board.isTurned = data & 1;
				x2212Store(&board.kept, data >> 1 & 1);
				board.byLine = data & 4 ? board.byLine : 0, board.byBlank = data & 8 ? board.byBlank : 0;
				asksSet();
			}
			break;
		case 4: put(&board.palette[at >> 1 & 0xFF], data, mask); break;
		case 5: x2212Recall(&board.kept, true), x2212Recall(&board.kept, false); break;
		case 6: board.dog = WATCHDOG; break;
		default: break;
		}
		return;
	default: break;
	}
	unsigned const page = at >> 18;
	if (isLow && page >= 0xA40000 >> 18 && page <= 0xAC0000 >> 18) {
		static const uint8_t which[] = { 1, 0, 2 };
		unsigned const n = which[page - (0xA40000 >> 18)];
		soundTo(now());
		pokeyBoardWrite(&board.pokey[n], &hw.pokey[n], at >> 1 & 15, (uint8_t) data);
	}
}

// --- Picture ---

static uint16_t dots[WIDTH * HEIGHT];
static struct ArcCanvas canvas = { dots, WIDTH, HEIGHT, 0, 0, 0, 0 };
static uint16_t pens[64][4];

static struct ArcCell cell(unsigned column, unsigned row) {
	uint16_t const data = board.map[column << 5 | row];
	return (struct ArcCell) { (data & 0xFF) | (data >> 7 & 0x100), pens[data >> 8 & 0x3F], board.isTurned, board.isTurned };
}

// The first sprite that has a dot at a place keeps the others from it, also where the map hides it
static void spriteDraw(uint8_t taken[HEIGHT][WIDTH], uint16_t what, int x, int y) {
	const uint8_t* const from = hw.sprites.dots + (what & 0xFF) * 256u;
	const uint16_t* const colors = pens[what >> 8 & 0x1F];
	for (int row = 0; row < 16 && y + row < HEIGHT; row++) {
		const uint8_t* const line = from + (what & 0x4000 ? 15 - row : row) * 16;
		for (int column = 0; column < 16; column++) {
			uint8_t const dot = line[what & 0x8000 ? 15 - column : column];
			int const at = (x + column) & 0xFF;
			if (dot && !taken[y + row][at]) {
				uint16_t* const to = &dots[(y + row) * WIDTH + at];
				taken[y + row][at] = 1;
				*to = what & 0x2000 && *to & 3 ? *to : colors[dot];
			}
		}
	}
}

static void show(void) {
	static uint8_t taken[HEIGHT][WIDTH];
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 32, 32, WIDTH - 8, 0, false, false, cell);
	memset(taken, 0, sizeof(taken));
	for (unsigned n = 0x80; n > 0x20; n -= 2) {
		uint16_t const place = board.sprites[n - 1];
		spriteDraw(taken, board.sprites[n - 2], place >> 8, (0xFF - place - 16) & 0xFF);
	}
	uint32_t colors[256];
	for (unsigned i = 0; i < 256; i++) {
		unsigned const c = board.palette[i];
		colors[i] = (uint32_t) hw.levels[0][c & 7] << 16 | (uint32_t) hw.levels[1][c >> 3 & 7] << 8 | hw.levels[2][c >> 6 & 3];
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- The board ---

static void reset(void) {
	arc68kReset(&board.cpu, &bus);
	board.dog = WATCHDOG;
}

static void stateLoaded(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	arc68kLoaded(&board.cpu);
	for (unsigned n = 0; n < VOICES; n++) {
		pokeyBoardLoaded(&board.pokey[n], &board.pokeySound[n]);
	}
	board.voiceEarly = board.voiceEarly < 0 || board.voiceEarly >= VOICE_CLOCK ? 0 : board.voiceEarly;
	board.byLine &= 1, board.byBlank &= 1, board.isTurned &= 1, board.late &= 1, board.converter.busy &= 1, board.converter.input &= 7, board.askings = 0;
	asksSet();
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory *const rom = arcMemory("maincpu"), *const tiles = arcMemory("tiles"), *const sprites = arcMemory("sprites"), *const kept = arcMemory("nvram");
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 2, .count = 512, .step = 128, .plane = { 0, 4 }, .x = { 64, 65, 66, 67, 0, 1, 2, 3 } };
	for (unsigned i = 0; i < 16; i++) {
		l.y[i] = i * 8;
	}
	bool isGood = rom && rom->size >= sizeof(hw.rom) && tiles && tiles->size >= 0x2000 && sprites && sprites->size >= 0x4000 && arcTilesLoad(&hw.tiles, tiles, &l);
	l.width = l.height = 16, l.count = 256, l.step = 256, l.plane[0] = 0x2000 * 8, l.plane[1] = 0;
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i < 8 ? 128 + i : i - 8;
	}
	if (!isGood || !arcTilesLoad(&hw.sprites, sprites, &l)) {
		unload();
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	}
	memcpy(hw.rom, rom->data, sizeof(hw.rom));
	arcWordsToHost((uint8_t*) hw.rom, sizeof(hw.rom));
	arcWires((const struct ArcWire[]) { { .count = 3, .ohms = { 1000, 470, 220 } }, { .count = 3, .ohms = { 1000, 470, 220 } }, { .count = 2, .ohms = { 470, 220 } } },
		3, hw.levels);
	for (unsigned c = 0; c < 64; c++) {
		for (unsigned i = 0; i < 4; i++) {
			pens[c][i] = (uint16_t) (c * 4 + i);
		}
	}
	static const char* const sticks[4] = { "STICK1_Y", "STICK0_Y", "STICK1_X", "STICK0_X" };
	for (unsigned i = 0; i < 4; i++) {
		hw.stick[i] = arcPort(sticks[i]);
	}
	hw.system = arcPort("SYSTEM"), hw.switches = arcPort("DSW");
	for (unsigned n = 0; n < VOICES; n++) {
		pokeyWire(&hw.pokey[n], POKEY_LINEAR, 0, 0, 0, HERTZ / VOICE_CLOCK);
		hw.pokey[n].coupled = true;
		hw.pokey[n].pot = n ? NULL : option;
		arcStreamPart(&voices[n]);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	for (uint32_t at = 0; at < 0x400000; at += 0x20000) {
		arc68kMap(&bus, at, at + 0x0FFFF, hw.rom, NULL);
		for (uint32_t i = 0; i < 0x4000; i += 0x1000) {
			arc68kMap(&bus, at + 0x14000 + i, at + 0x14FFF + i, board.ram[0], board.ram[0]);
			arc68kMap(&bus, at + 0x18000 + i, at + 0x18FFF + i, board.ram[1], board.ram[1]);
		}
	}

	arcOutput.aspect = 4.0 / 3.0;
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / FRAME, arcOutput.soundRate = SAMPLES * arcOutput.frameRate;
	arcWork = (struct ArcWork) { (uint8_t*) board.ram[1], sizeof(board.ram[1]), 0x18000 };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram[0], sizeof(board.ram[0]), 0x14000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.ram[1], sizeof(board.ram[1]), 0x18000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.sprites, sizeof(board.sprites), 0x1C000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.map, sizeof(board.map), 0x800000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	x2212Blank(&board.kept);
	if (kept && kept->size >= X2212_SIZE) {
		memcpy(board.kept.kept, kept->data, X2212_SIZE);
	}
	arcKept.data = board.kept.kept, arcKept.size = X2212_SIZE;
	return true;
}

static void power(void) {
	uint8_t kept[X2212_SIZE];
	memcpy(kept, board.kept.kept, sizeof(kept));
	memset(&board, 0, sizeof(board));
	memcpy(board.kept.kept, kept, sizeof(kept));
	x2212Power(&board.kept);
	arcClockSet(&board.clock, (uint64_t) HERTZ * arcCpuPercent / 100, HERTZ);
	for (unsigned n = 0; n < VOICES; n++) {
		pokeyPower(&board.pokey[n], &board.pokeySound[n]);
		arcStreamSet(&voices[n], (double) HERTZ / VOICE_CLOCK / POKEY_SAMPLE, arcOutput.soundRate, 0.33 * 32768.0 / POKEY_FULL);
	}
	arc68kPower(&board.cpu, &bus);
	reset();
	board.late = arcMameLike;
}

static void frame(void) {
	if (!board.late) {
		if (board.dog && !--board.dog) {
			reset();
		}
		board.byBlank = 1;
		asksSet();
	}
	int64_t const cycles = arcCycles(&board.clock, FRAME);
	board.askings = 0;
	running = true;
	while (board.cpu.clock < cycles || nextEvent() < FRAME) {
		int64_t const next = nextEvent(), until = next < FRAME ? arcCycles(&board.clock, next) : cycles;
		arc68kRun(&board.cpu, &bus, until);
		if (next < FRAME && next == nextEvent() && board.cpu.clock >= until) {
			event(next);
		}
	}
	running = false;
	show();

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	soundTo(FRAME);
	int64_t const heard = (FRAME + board.voiceEarly) / VOICE_CLOCK;
	board.voiceEarly = (FRAME + board.voiceEarly) % VOICE_CLOCK;
	for (unsigned n = 0; n < VOICES; n++) {
		arcStreamMix(&voices[n], sums, SAMPLES);
		pokeyBoardFrame(&board.pokeySound[n], heard);
	}
	arcSoundFinish(sums, SAMPLES);

	arc68kFrame(&board.cpu, cycles);
	arcClockFrame(&board.clock, FRAME);
	board.converter.done -= board.converter.busy ? FRAME : 0;
	board.late = 0;
}

static void mode(void) {
}

const struct ArcBoard foodfBoard = { "General Computer's board for Atari", load, unload, power, frame, mode };
