/* Copyright (c) Stefan Jokisch
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/liberatr.cpp (BSD-3-Clause). */

// The board of liberatr: a 6502, two POKEYs, a picture of dots that the program draws itself, and behind it a planet that turns: circuits make it out of two
// ROMs, which have for each of its lines 32 lengths with a color, and two tables that bend those around the globe.

#include "../cpu6502.h"
#include "../er2055.h"
#include "../pokey.h"

#include <stdio.h>
#include <string.h>

// Time is in thirds of a cycle: MAME's picture has 60 frames a second, 2.5 ms of each dark. A frame begins with the blank.
enum { LEFT = 8, TOP = 13, WIDTH = 240, HEIGHT = 232, HERTZ = 1250000, UNITS = 3, TICKS = HERTZ * UNITS, FRAME = TICKS / 60, BLANK = TICKS / 400, QUARTER = FRAME / 4 };
enum { DOG = 180, SAMPLES = 800, LINES = 128, COLORS = 24 };
enum { IN0, IN1, DSW1, DSW2, TRACK, PORTS };
#define NEVER INT64_MAX

static struct {
	struct Arc6502 cpu;
	struct ArcClock clock, voiceClock;
	struct Pokey pokey[2];
	struct PokeySound pokeySound[2];
	struct Er2055 kept;
	uint8_t ram[0x4000];
	uint8_t dots[0x10000];                   // a color of three bits each, in a byte's highest
	uint8_t bases[16], colors[32];
	uint8_t across, down;                    // the dot that address 2 is
	uint8_t longitude, planet;
	uint8_t earomData, earomControl;
	uint8_t from, counts;                    // the trackball's counters: where they began, and that they count
	uint8_t dog, late, quarter, spare;
} board;

static struct {
	bool isEarly;                            // liberatrp: another map
	uint8_t rom[0x10000];
	const uint8_t *planets, *latitudes, *longitudes;
	const uint32_t* in[PORTS];
	struct PokeyWiring pokey[2];
} hw;
static struct Arc6502Bus bus;
static struct ArcStream voices[2];

static int64_t now(void) {                   // of the access under way
	return arcTicks(&board.clock, board.cpu.clock - 1);
}
static uint8_t port(unsigned n) {
	return (uint8_t) *hw.in[n];
}

// --- Sound ---

static void voicesTo(int64_t ticks) {
	for (unsigned n = 0; n < 2; n++) {
		pokeyTo(&board.pokey[n], &board.pokeySound[n], &hw.pokey[n], arcCycles(&board.voiceClock, (uint64_t) ticks), &voices[n]);
	}
}
static uint8_t firstSwitches(void) {
	return port(DSW2);
}
static uint8_t secondSwitches(void) {
	return port(DSW1);
}

// --- The map of the memory ---

static uint8_t lessNibbles(uint8_t a, uint8_t b) {  // two counters of four bits
	return (uint8_t) (((a & 0xF0) - (b & 0xF0)) | ((a - b) & 0x0F));
}

enum Place { NOWHERE, BASES, COLOR_RAM, CONTROL, LONGITUDE, DOG_RESET, LATCH, EAROM, POKEY_2, POKEY_1, INPUTS };
static enum Place placeOf(uint16_t at, bool isWrite) {
	static const uint8_t late[32] = { [0x1000 >> 9] = BASES, [0x1200 >> 9] = COLOR_RAM, [0x1600 >> 9] = CONTROL, [0x1800 >> 9] = LONGITUDE, [0x1A00 >> 9] = DOG_RESET,
		[0x1C00 >> 9] = LATCH, [0x1E00 >> 9] = EAROM };
	static const uint8_t sizes[] = { [BASES] = 0x10, [COLOR_RAM] = 0x20, [CONTROL] = 1, [LONGITUDE] = 1, [DOG_RESET] = 1, [LATCH] = 8, [EAROM] = 0x40 };
	unsigned const low = at & 0x1FF;
	if (hw.isEarly) {
		if (at >= 0x5000 && at < 0x6000) {
			return (at & 0x7FF) < 0x20 ? at & 0x0800 ? POKEY_1 : POKEY_2 : NOWHERE;
		} else if (at < 0x4000 || at >= 0x5000) {
			return NOWHERE;
		} else if (!isWrite) {
			return at < 0x4002 ? INPUTS : at >= 0x4800 && at < 0x4840 ? EAROM : NOWHERE;
		}
		at = (uint16_t) (at - 0x4000 + 0x6000);
	} else if (at >= 0x7000 && at < 0x8000) {
		return (at & 0x7FF) < 0x20 ? at & 0x0800 ? POKEY_1 : POKEY_2 : NOWHERE;
	} else if (!isWrite) {
		return at >= 0x4000 && at < 0x4040 ? EAROM : at == 0x5000 || at == 0x5001 ? INPUTS : NOWHERE;
	}
	if (at < 0x6000 || at >= 0x7000) {
		return NOWHERE;
	}
	enum Place const place = (enum Place) late[(at - 0x5000) >> 9];
	return place != NOWHERE && low < sizes[place] ? place : NOWHERE;
}

static uint8_t read(uint16_t at) {
	if (at < 0x0100) {
		return at == 0 ? board.across : at == 1 ? board.down : at == 2 ? board.dots[board.down << 8 | board.across] : board.ram[at];
	}
	switch (placeOf(at, false)) {
	case INPUTS:
		if (at & 1) {
			return (uint8_t) ((port(IN1) & 0x7F) | (now() < BLANK ? 0x80 : 0));
		}
		return board.counts ? lessNibbles(port(TRACK), board.from) : port(IN0);
	case EAROM: return er2055Read(&board.kept);
	case POKEY_1: case POKEY_2: {
		unsigned const n = placeOf(at, false) == POKEY_2;
		voicesTo(now());
		return pokeyBoardRead(&board.pokey[n], &hw.pokey[n], at & 15);
	}
	default: return 0;
	}
}

static void write(uint16_t at, uint8_t data) {
	if (at < 0x4000) {
		if (at < 3) {
			*(at == 0 ? &board.across : at == 1 ? &board.down : &board.dots[board.down << 8 | board.across]) = at == 2 ? data & 0xE0 : data;
			return;
		}
		board.ram[at] = data;
		memset(board.dots + ((at >> 6) << 8 | (at & 0x3F) << 2), data & 0xE0, 4);
		return;
	}
	enum Place const place = placeOf(at, true);
	switch (place) {
	case BASES: board.bases[at & 15] = data; break;
	case COLOR_RAM: board.colors[at & 31] = data; break;
	case LONGITUDE: board.longitude = data; break;
	case DOG_RESET: board.dog = DOG; break;
	case LATCH: {
		unsigned const line = at & 7, on = data >> 4 & 1;
		if (line == 4) {
			board.from = on && !board.counts ? lessNibbles(port(TRACK), port(IN0)) : board.from;
			board.counts = (uint8_t) on;
		} else if (line == 7) {
			board.planet = (uint8_t) on;
		}
		break;
	}
	case EAROM:
		board.earomData = data;
		if (board.earomControl & 4) {
			er2055Data(&board.kept, data);
		}
		er2055Address(&board.kept, at & 0x3F);
		break;
	case CONTROL:
		board.earomControl = data;
		if (data & 4) {
			er2055Data(&board.kept, board.earomData);
		}
		er2055Control(&board.kept, data & 8, true, !(data & 4), data & 2);
		er2055Clock(&board.kept, data & 1);
		break;
	case POKEY_1: case POKEY_2:
		voicesTo(now());
		pokeyBoardWrite(&board.pokey[place == POKEY_2], &hw.pokey[place == POKEY_2], at & 15, data);
		break;
	default: break;
	}
}

// --- The picture ---

// A line of the planet, into a line of 256 dots
static void planetLine(unsigned latitude, const uint32_t* pens, uint32_t* line) {
	const uint8_t* const rom = hw.planets + (board.planet ? 0 : 0x2000) + latitude * 32;
	unsigned const scale = hw.latitudes[latitude];
	uint8_t ends[32], colors[32], first = 31;
	for (unsigned i = 32; i--; ) {
		unsigned const data = (unsigned) rom[i] << 8 | rom[i + 0x1000], length = (data << 1 & 0x1FE) | data >> 15;
		unsigned const at = board.longitude + (length >> 1) + (length & 1), isSeen = at >> 8 & 1;
		unsigned const bend = at & 0x80 ? 0xFF : hw.longitudes[(at & 0x7F) << 1 | !((length & 1) || isSeen)];
		ends[i] = (uint8_t) ((scale * bend + 0x80) >> 8);
		colors[i] = data >> 8 & 15;
		first = isSeen ? (uint8_t) i : first;      // the one at the western edge
	}
	unsigned most = scale * 0xC0 >> 8;
	most += most & 1;
	uint8_t const base = board.bases[latitude >> 3] ^ 0x0F;
	uint8_t x = (uint8_t) (128 - (most + 2) / 4), last = 0, end = 0;
	unsigned i = first;
	for (unsigned n = 0; n < 32 && end <= most; n++) {
		uint8_t const color = colors[i];
		do {                                         // (neighbors of one color count as one)
			end = ends[i];
			i = (i + 1) & 31;
		} while (i != first && colors[i] == color);
		uint8_t const to = (uint8_t) (((end > most ? most : end) + 1) / 2);
		for (uint8_t count = (uint8_t) (to - last); count; count--) {
			line[x++] = pens[(color & 0x0C) == 0x0C ? base & 31 : color];
		}
		last = to;
	}
}

static void show(void) {
	uint32_t pens[32] = { 0 };
	for (unsigned i = 0; i < COLORS; i++) {
		static const uint8_t places[8] = { 0x10, 0x12, 0x14, 0x16, 0x11, 0x13, 0x15, 0x17 };
		unsigned const data = (uint8_t) ~board.colors[i], parts[3] = { data >> 3 & 7, data & 7, data >> 5 & 6 };
		uint32_t color = 0;
		for (unsigned n = 0; n < 3; n++) {
			color = color << 8 | (parts[n] ? parts[n] * 0x24 + 3 : 0);
		}
		pens[i < 16 ? 15 - i : places[i - 16]] = color;
	}
	for (unsigned y = 0; y < HEIGHT; y++) {
		uint32_t line[256] = { 0 };
		unsigned const latitude = y + TOP - 64;
		if (latitude < LINES) {
			planetLine(latitude, pens, line);
		}
		const uint8_t* const dots = board.dots + (y + TOP) * 256 + LEFT;
		uint32_t* const to = arcPicture + y * WIDTH;
		for (unsigned x = 0; x < WIDTH; x++) {
			to[x] = dots[x] ? pens[16 | dots[x] >> 5] : line[x + LEFT];
		}
	}
}

// --- The board ---

static void event(int64_t cycles) {          // four interrupts a frame, the first when the blank begins
	(void) cycles;
	board.cpu.cpu.irq = 1;
	arc6502Seen(&board.cpu);
	board.quarter++;
	board.cpu.event = board.quarter < 4 ? arcCycles(&board.clock, (uint64_t) (board.quarter * QUARTER)) : NEVER;
}
static void taken(void) {
	board.cpu.cpu.irq = 0;
}

static void reset(void) {
	arc6502Reset(&board.cpu, &bus);
	board.cpu.cpu.irq = 0;
	er2055Control(&board.kept, false, true, true, false);
	er2055Clock(&board.kept, false);
	board.counts = 0, board.planet = 0;
	board.dog = 0;                               // (it only starts when the program first resets it)
}

static void stateLoaded(void) {
	arcClockRate(&board.clock, (uint64_t) HERTZ * arcCpuPercent / 100, TICKS);
	arcClockRate(&board.voiceClock, HERTZ, TICKS);
	arc6502Loaded(&board.cpu);
	for (unsigned n = 0; n < 2; n++) {
		pokeyBoardLoaded(&board.pokey[n], &board.pokeySound[n]);
	}
	er2055Loaded(&board.kept);
	board.counts &= 1, board.planet &= 1, board.late &= 1, board.quarter = 0;
	board.cpu.event = NEVER;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory* const rom = arcMemory("maincpu");
	const struct ArcMemory* const planets = arcMemory("planet");
	const struct ArcMemory* const latitudes = arcMemory("latitude_scaler");
	const struct ArcMemory* const longitudes = arcMemory("longitude_scaler");
	if (!rom || rom->size < sizeof(hw.rom) || !planets || planets->size < 0x4000 || !latitudes || latitudes->size < 0x100 || !longitudes || longitudes->size < 0x100) {
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	}
	memcpy(hw.rom, rom->data, sizeof(hw.rom));
	hw.planets = planets->data, hw.latitudes = latitudes->data, hw.longitudes = longitudes->data;
	hw.isEarly = !strcmp(arcGame.set->machine, "liberatp");
	static const char* const tags[PORTS] = { "IN0", "IN1", "DSW1", "DSW2", "FAKE" };
	for (unsigned i = 0; i < PORTS; i++) {
		hw.in[i] = arcPort(tags[i]);
	}
	for (unsigned n = 0; n < 2; n++) {
		pokeyWire(&hw.pokey[n], POKEY_AMPLIFIED, 4.7e3, 0.01e-6, 5.0, HERTZ);
		hw.pokey[n].all = n ? secondSwitches : firstSwitches;
		hw.pokey[n].coupled = true;
		arcStreamPart(&voices[n]);
	}

	arcOutput.aspect = 4.0 / 3.0;
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.frameRate = 60.0, arcOutput.soundRate = 60.0 * SAMPLES;
	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_6502;
	arc6502Map(&bus, 0x0100, 0x3FFF, board.ram + 0x0100, NULL);
	if (hw.isEarly) {
		arc6502Map(&bus, 0x6000, 0xBFFF, hw.rom + 0x6000, NULL);
	} else {
		arc6502Map(&bus, 0x8000, 0xEFFF, hw.rom + 0x8000, NULL);
	}
	arc6502Map(&bus, 0xFF00, 0xFFFF, hw.rom + 0xFF00, NULL);
	bus.readOther = read, bus.writeOther = write, bus.event = event, bus.acknowledge = taken;
	arcWork = (struct ArcWork) { board.ram, sizeof(board.ram), 0 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.dots, sizeof(board.dots), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	er2055Blank(&board.kept);
	arcKept.data = board.kept.bytes, arcKept.size = ER2055_SIZE;
	return true;
}

static void power(void) {
	struct Er2055 const kept = board.kept;
	memset(&board, 0, sizeof(board));
	board.kept = kept;
	er2055Power(&board.kept);
	arcClockSet(&board.clock, (uint64_t) HERTZ * arcCpuPercent / 100, TICKS);
	arcClockSet(&board.voiceClock, HERTZ, TICKS);
	for (unsigned n = 0; n < 2; n++) {
		pokeyPower(&board.pokey[n], &board.pokeySound[n]);
		arcStreamSet(&voices[n], (double) HERTZ / POKEY_SAMPLE, arcOutput.soundRate, 0.5 * 32768.0 / POKEY_FULL);
	}
	arc6502Power(&board.cpu, &bus);
	reset();
	board.late = arcMameLike;
}

static void frame(void) {
	if (!board.late && board.dog && !--board.dog) {
		reset();
	}
	int64_t const cycles = arcCycles(&board.clock, FRAME);
	board.quarter = board.late;                  // (MAME has none at the very start)
	board.cpu.event = arcCycles(&board.clock, (uint64_t) (board.quarter * QUARTER));
	arc6502Run(&board.cpu, &bus, cycles);
	board.quarter = 0;
	if (!arcPictureSkipped) {
		show();
	}

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	voicesTo(FRAME);
	int64_t const voiced = arcClockFrame(&board.voiceClock, FRAME);
	for (unsigned n = 0; n < 2; n++) {
		arcStreamMix(&voices[n], sums, SAMPLES);
		pokeyBoardFrame(&board.pokeySound[n], voiced);
	}
	arcSoundFinish(sums, SAMPLES);

	arc6502Frame(&board.cpu, cycles);
	arcClockFrame(&board.clock, FRAME);
	board.late = 0;
	board.cpu.event = NEVER;
}

static void mode(void) {
}

const struct ArcBoard liberatrBoard = { "Atari's board with a planet that turns", load, unload, power, frame, mode };
