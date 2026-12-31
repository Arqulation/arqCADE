/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segaxbd.cpp (BSD-3-Clause). */

// Sega's X Board: two 68000s with chips to multiply, divide and compare for them, System 16B's layers, Out Run's road and sprites
// with more colors, and its sound side. One game has a second sound side for the speakers behind the seat.
// Time is counted in dots. The two 68000s take turns of a quarter of a line.

#include "xboard.h"
#include "maths.h"
#include "s16cipher.h"
#include "s16road.h"
#include "s16video.h"
#include "scaler.h"
#include "segasound.h"

#include "../adc0804.h"
#include "../cxd1095.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	DOT_HERTZ = 50000000 / 8, TICKS_LINE = 400, LINES = 262, TICKS_FRAME = TICKS_LINE * LINES, LINE_BLANK = S16_HEIGHT, LINE_LATCH = 261,
	MAIN_HERTZ = 50000000 / 4, SOUND_HERTZ = 4000000, COLORS = 0x2000, SPRITE_WORDS = 0x800, ADC_TICKS = 5, TURNS = 8,
};
enum Kind { NOTHING, PROGRAM, WORK, TILES, TEXT, SPRITES, SWAP, COLOR_RAM, ADC, CHIP, SWITCHES, SUB_PROGRAM, SUB_WORK, ROAD, ROAD_CONTROL, SUMS, LINK };

struct Parts {
	const uint8_t* program;
	uint32_t programSize;
	const uint8_t* subProgram;
	uint32_t subSize;
	struct S16Rom graphics;
	struct ScalerRom scaler;
	struct S16RoadRom road;
	bool roadBehind;            // all of the road is behind the layers
	bool noSix;                 // the two interrupts together are no higher than the blank's
	bool second;                // a second sound side
	bool still;                 // the lines from the cabinet's motors are low, as MAME has them, and not high
	uint8_t reversed;           // which of the converter's inputs are the other way round
	const uint32_t* chip[2][4]; // the ports of the two I/O chips
	const uint32_t* mux[4];     // what the second's port B reads, by two lines of the first's port D; NULL where it reads its own
	const uint32_t* lever[8];   // NULL for an input with nothing on it
	bool subReset;              // the 68000's RESET line has gone low
	unsigned drawn;             // lines of this picture made so far
	bool sprites;               // and its sprites, as their RAM is now
	uint16_t picture[S16_WIDTH * S16_HEIGHT];
	ScalerDots dots;
};
struct Board {
	uint16_t ram[2][0x2000], subRam[2][0x2000], color[COLORS];
	uint16_t sprite[SPRITE_WORDS];  // the half that is drawn
	struct S16Key key;
	struct S16Video video;
	struct S16Road road;
	struct S5248 times[2];      // the first 68000's and the second's
	struct S5249 over[2];
	struct S5250 compare[2];
	struct Cxd1095 chip[2];
	struct Adc0804 adc;
	uint8_t control;            // the first I/O chip's port C
	uint8_t lamps;              // and its port D
	uint8_t blank;
	uint8_t late;               // power came on at the blank's start, and nobody is told of that blank, as MAME has it
	uint8_t spare[4];
};

// Two of these boards may be beside each other, each with a seat and a screen, and share a little RAM
static struct Side {
	struct Parts parts;
	struct Board state;
	struct Arc68k first, second;
	struct Arc68kBus firstBus, secondBus;
	struct ArcClock clock;      // both 68000s'
} sides[2], *sideNow = sides;   // the one that has its turn
static unsigned sideCount;
#define hw (sideNow->parts)
#define board (sideNow->state)
#define cpu (sideNow->first)
#define sub (sideNow->second)
#define mainBus (sideNow->firstBus)
#define subBus (sideNow->secondBus)
#define clock_ (sideNow->clock)

static struct {
	uint16_t ram[0x800];
	uint8_t page[2], spare[6];  // the 16 words of it that each side reaches
} between;
static uint8_t kept[2][0x8000];     // both sides' work RAM as their batteries hold it

static void sideTake(unsigned n) {
	sideNow = &sides[n];
	s16CipherSide(n);
}

static unsigned soundOf(unsigned which) {  // (a side has one of the two sound sides, and a board alone both)
	return (unsigned) (sideNow - sides) + which;
}

static uint64_t nowTicks(void) {  // while one of them runs
	return arcTicks(&clock_, arc68kNow());
}

// --- The picture ---

static void drawLine(unsigned y, uint16_t* o) {
	uint8_t over[S16_WIDTH] = { 0 };
	memset(o, 0, S16_WIDTH * sizeof(*o));
	s16RoadLine(&board.road, &hw.road, y, false, o);
	if (hw.roadBehind) {
		s16RoadLine(&board.road, &hw.road, y, true, o);
	}
	s16Layer(&board.video, &hw.graphics, 1, y, false, o, over);
	s16Layer(&board.video, &hw.graphics, 0, y, false, o, over);
	if (!hw.roadBehind) {
		s16RoadLine(&board.road, &hw.road, y, true, o);
	}
	s16Text(&board.video, &hw.graphics, y, 4, o, over);
	s16Over(hw.dots[y], over, 12, 0x400F, 0x400A, COLORS, 0, 0xFFF, o);
}

static void drawTo(unsigned line) {
	line = line > S16_HEIGHT ? S16_HEIGHT : line;
	if (line > hw.drawn && board.video.shown && !hw.sprites) {
		scalerChip(board.sprite, SPRITE_WORDS, &hw.scaler, 1, hw.dots);
		hw.sprites = true;
	}
	for (; hw.drawn < line; hw.drawn++) {
		uint16_t* const o = hw.picture + hw.drawn * S16_WIDTH;
		if (board.video.shown) {
			drawLine(hw.drawn, o);
		} else {
			memset(o, 0xFF, S16_WIDTH * sizeof(*o));
		}
	}
}

// Something the picture depends on is about to change: what the beam has passed is as it was.
static void drawNow(void) {
	uint64_t const line = nowTicks() / TICKS_LINE;  // from the blank's start
	if (line >= LINES - LINE_BLANK) {
		drawTo((unsigned) line - (LINES - LINE_BLANK) + 1);
	}
}

// --- Controls ---

static uint8_t leverPlace(void) {
	unsigned const n = board.control >> 2 & 7;
	uint8_t const at = hw.lever[n] ? (uint8_t) *hw.lever[n] : 0x10;
	return hw.reversed >> n & 1 ? (uint8_t) ~at : at;
}

static void leverSync(void) {
	adc0804To(&board.adc, (int64_t) nowTicks(), leverPlace());
}

static void soundSync(void) {
	uint64_t const now = nowTicks();
	segaSoundTo(soundOf(0), now);
	if (hw.second) {
		segaSoundTo(soundOf(1), now);
	}
}

// The first chip's port A: bit 6 is the converter's /INTR, the lowest six from the motors of a cabinet that moves. Port C: bit 5
// lights the screen, 4 to 2 choose the converter's input, 0 low holds the sound side in reset. Port D: bit 7 low is silence, the
// others are lamps, and the coin counter, and on one game choose what the second chip's port B reads.
static uint16_t chipRead(unsigned which, unsigned n) {
	if (n >= CXD1095_PORTS) {
		return 0xFF00;
	}
	uint8_t outside = n < 4 ? (uint8_t) *hw.chip[which][n] : 0;
	if (which == 0 && n == 0) {
		leverSync();
		outside = (uint8_t) ((outside & 0x80) | (board.adc.ready ? 0 : 0x40) | (hw.still ? 0 : 0x3F));
	} else if (which == 1 && n == 1 && hw.mux[0]) {
		outside = (uint8_t) *hw.mux[board.lamps >> 5 & 3];
	}
	return 0xFF00 | cxd1095Read(&board.chip[which], n, outside);
}

static void chipWrite(unsigned which, unsigned n, uint8_t data) {
	if (which == 0 && n == 2) {
		leverSync();
		soundSync();
	}
	cxd1095Write(&board.chip[which], n, data);
	if (which == 0 && n == 2) {
		uint8_t const pins = cxd1095Pins(&board.chip[0], 2);
		if ((pins ^ board.control) & 0x20) {
			drawNow();
			board.video.shown = pins >> 5 & 1;
		}
		board.control = pins;
		segaSoundHold(soundOf(0), !(pins & 1));
		if (hw.second) {
			segaSoundHold(soundOf(1), !(pins & 1));
		}
	} else if (which == 0 && n == 3) {
		board.lamps = cxd1095Pins(&board.chip[0], 3);
	}
}

// --- The 68000s ---

static void interrupts(void) {
	int level = (board.compare[0].irq ? 2 : 0) | (board.blank ? 4 : 0);
	level = hw.noSix && level > 4 ? 4 : level;
	arc68kIrq(&cpu, level);
	arc68kIrq(&sub, board.blank ? 4 : 0);
}

static inline void put(uint16_t* at, uint16_t data, uint16_t mask) {
	*at = (uint16_t) ((*at & ~mask) | (data & mask));
}

// The chips beside each 68000: its own, and through the first's window the second's
static uint16_t sumsRead(unsigned side, uint32_t address) {
	unsigned const n = address >> 1 & 15;
	switch (address >> 14 & 3) {
	case 0:
		return s5248Read(&board.times[side], n);
	case 1:
		return s5249Read(&board.over[side], n);
	case 2: {
		uint16_t const data = s5250Read(&board.compare[side], n);
		interrupts();
		return data;
	}
	default:
		return 0xFFFF;
	}
}

static void sumsWrite(unsigned side, uint32_t address, uint16_t data, uint16_t mask) {
	unsigned const n = address >> 1 & 15;
	switch (address >> 14 & 3) {
	case 0:
		s5248Write(&board.times[side], n, data, mask);
		break;
	case 1:
		s5249Write(&board.over[side], n, data, mask);
		break;
	case 2:
		if (side == 0 && (n & 11) == 11) {
			soundSync();
		}
		if (s5250Write(&board.compare[side], n, data, mask) && side == 0) {
			segaSoundByte(soundOf(0), (uint8_t) data);
			if (hw.second) {
				segaSoundByte(soundOf(1), (uint8_t) data);
			}
		}
		interrupts();
		break;
	default:
		break;
	}
}

// What is at an address of the first 68000's 4 MiB, and how far into it
static enum Kind kindAt(uint32_t address, uint32_t* at) {
	address &= 0x3FFFFF;
	*at = address & 0x3FFF;
	if (address >= 0x3F8000) {
		*at = address & 0x7FFF;
		return WORK;
	}
	switch (address >> 16) {
	case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x07:
		*at = address;
		return PROGRAM;
	case 0x08: case 0x09:
		return WORK;
	case 0x0A: case 0x0B:
		*at += 0x4000;
		return WORK;
	case 0x0C: *at = address & 0xFFFF; return TILES;
	case 0x0D: *at = address & 0xFFF; return TEXT;
	case 0x0E: return SUMS;
	case 0x10: *at = address & 0xFFF; return SPRITES;
	case 0x11: return SWAP;
	case 0x12: return COLOR_RAM;
	case 0x13: return ADC;
	case 0x14: case 0x15: return CHIP;
	case 0x16: return SWITCHES;
	case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27:
		*at = address & 0x7FFFF;
		return SUB_PROGRAM;
	case 0x28: case 0x29:
		return SUB_WORK;
	case 0x2A: case 0x2B:
		*at += 0x4000;
		return SUB_WORK;
	case 0x2E:
		if ((address & 0xC000) == 0xC000) {
			*at = address & 0xFFF;
			return address & 0x2000 ? ROAD_CONTROL : ROAD;
		}
		return SUMS;
	case 0x2F:
		*at = address & 0x3F;
		return sideCount > 1 && (address & 0xFFFF) < 0x40 ? LINK : NOTHING;
	default:
		return NOTHING;
	}
}

static uint16_t otherRead(uint32_t address) {
	uint32_t at = 0;
	switch (kindAt(address, &at)) {
	case SUMS:
		return sumsRead(address >> 21 & 1, address);
	case ROAD_CONTROL:
		s16RoadSwap(&board.road);
		return 0xFFFF;
	case ADC:
		leverSync();
		return 0xFF00 | adc0804Read(&board.adc);
	case LINK:
		return at < 0x20 ? between.ram[between.page[sideNow - sides] << 4 | at >> 1] : 0xFFFF;
	case CHIP:
		return chipRead(address >> 16 & 1, address >> 1 & 7);
	default:
		return 0xFFFF;
	}
}

static void otherWrite(uint32_t address, uint16_t data, uint16_t mask) {
	uint32_t at = 0;
	switch (kindAt(address, &at)) {
	case SUMS:
		sumsWrite(address >> 21 & 1, address, data, mask);
		break;
	case ROAD_CONTROL:
		if (mask & 0xFF) {
			board.road.control = data & 7;
		}
		break;
	case TEXT:
		if (at >= 0xE80) {  // the layers' places and pages
			drawNow();
		}
		put(&board.video.text[at >> 1], data, mask);
		break;
	case SWAP:  // the sprites' two halves change places
		for (unsigned i = 0; i < SPRITE_WORDS; i++) {
			uint16_t const t = board.video.sprite[i];
			board.video.sprite[i] = board.sprite[i], board.sprite[i] = t;
		}
		board.video.sprite[0] = 0xFFFF;  // (MAME's, for a game that never ends its list)
		hw.sprites = false;
		break;
	case ADC:
		if (mask & 0xFF) {
			leverSync();
			adc0804Start(&board.adc, (int64_t) nowTicks(), ADC0804_CLOCKS * ADC_TICKS);
		}
		break;
	case LINK:
		if (at < 0x20) {
			put(&between.ram[between.page[sideNow - sides] << 4 | at >> 1], data, mask);
		} else if (at == 0x20) {
			between.page[sideNow - sides] = data & 0x7F;
		}
		break;
	case CHIP:
		if (mask & 0xFF) {
			chipWrite(address >> 16 & 1, address >> 1 & 7, (uint8_t) data);
		}
		break;
	default:
		break;
	}
}

static uint16_t mainRead(uint32_t address, uint16_t mask) {
	(void) mask;
	return otherRead(address);
}

// The second 68000's megabyte is the first's window.
static uint16_t subRead(uint32_t address, uint16_t mask) {
	(void) mask;
	return otherRead((address & 0xFFFFF) | 0x200000);
}

static void subWrite(uint32_t address, uint16_t data, uint16_t mask) {
	otherWrite((address & 0xFFFFF) | 0x200000, data, mask);
}

static void mapPage(struct Arc68kBus* bus, uint32_t page, uint32_t address) {
	uint32_t at = 0;
	uint8_t* write = NULL;
	const uint8_t* read = NULL;
	switch (kindAt(address, &at)) {
	case PROGRAM: read = at < hw.programSize ? hw.program + at : NULL; break;
	case SUB_PROGRAM: read = at < hw.subSize ? hw.subProgram + at : NULL; break;
	case WORK: read = write = (uint8_t*) board.ram + at; break;
	case SUB_WORK: read = write = (uint8_t*) board.subRam + at; break;
	case TILES: read = write = (uint8_t*) board.video.tile + at; break;
	case TEXT: read = (const uint8_t*) board.video.text + at; break;
	case SPRITES: read = write = (uint8_t*) board.video.sprite + at; break;
	case COLOR_RAM: read = write = (uint8_t*) board.color + at; break;
	case ROAD: read = write = (uint8_t*) board.road.ram + at; break;
	default: break;
	}
	bus->read[page] = read, bus->write[page] = write;
}

static void mapAll(void) {
	for (uint32_t page = 0; page < ARC_68K_PAGES; page++) {
		uint32_t const address = page << ARC_68K_PAGE;
		mapPage(&mainBus, page, address);
		mapPage(&subBus, page, (address & 0xFFFFF) | 0x200000);
	}
	s16CipherMap();
}

static void resetLine(void) {
	hw.subReset = true;
	arc68kStop();
}

static void runTo(uint64_t ticks) {
	int64_t const until = arcCycles(&clock_, ticks);
	while (cpu.clock < until) {
		arc68kRun(&cpu, &mainBus, until);
		if (hw.subReset) {
			hw.subReset = false;
			sub.clock = sub.clock > cpu.clock ? sub.clock : cpu.clock;
			arc68kReset(&sub, &subBus);
		}
	}
	arc68kRun(&sub, &subBus, until);
}

// --- Loading ---

static void clockSet(void) {
	clock_.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, clock_.base = DOT_HERTZ;
	clock_.rest %= DOT_HERTZ;
}

static void sideLoaded(void) {
	arc68kLoaded(&cpu);
	arc68kLoaded(&sub);
	segaSoundLoaded(soundOf(0));
	if (hw.second) {
		segaSoundLoaded(soundOf(1));
	}
	s16VideoLoaded(&board.video);
	board.blank = board.blank != 0;
	clockSet();
	mapAll();
	interrupts();
}

static void stateLoaded(void) {
	for (unsigned n = 0; n < sideCount; n++) {
		sideTake(n);
		sideLoaded();
	}
	between.page[0] &= 0x7F, between.page[1] &= 0x7F;
	sideTake(0);
}

static uint32_t sizeOf(const struct ArcMemory* m, uint32_t most) {
	return m->size < most ? (uint32_t) m->size : most;
}

static struct ArcMemory* memoryOf(const char* tag) {  // this side's
	char name[32];
	snprintf(name, sizeof(name), "%s%s", sideNow == sides ? "" : "subpcb:", tag);
	return arcMemory(name);
}

static bool sound(unsigned which, const char* program, const char* samples) {
	const struct ArcMemory* const rom = memoryOf(program);
	const struct ArcMemory* const pcm = memoryOf(samples);
	if (!rom || !pcm || rom->size < 0xF000 || !pcm->size || (pcm->size & (pcm->size - 1))) {
		return false;
	}
	segaSoundLoad(soundOf(which), &(struct SegaSoundRom) { .program = rom->data, .samples = pcm->data, .samplesMask = (uint32_t) pcm->size - 1, .bankShift = 12, .bankMask = 0x70, .hertz8 = 8 * SOUND_HERTZ, .fm = !which,
		.crossed = !strncmp(arcGame.set->machine, "sega_lastsurv", 13), .fmGain = 0.15, .samplesGain = 0.35 }, DOT_HERTZ);
	return true;
}

static bool sideLoad(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const program = memoryOf("maincpu");
	struct ArcMemory* const second = memoryOf("subcpu");
	struct ArcMemory* const tiles = memoryOf("gfx1");
	struct ArcMemory* const sprites = memoryOf("sprites");
	struct ArcMemory* const road = memoryOf("segaic16road");
	memset(&hw, 0, sizeof(hw));
	static const struct {
		const char* machine;
		uint8_t cipher;
	} machines[] = {
		{ "sega_xboard", S16_PLAIN }, { "sega_xboard_fd1094", S16_FD1094 }, { "sega_xboard_fd1094_double", S16_FD1094 }, { "sega_aburner2", S16_PLAIN }, { "sega_lastsurv_fd1094", S16_FD1094 },
		{ "sega_lastsurv", S16_PLAIN }, { "sega_smgp_fd1094", S16_FD1094 }, { "sega_smgp", S16_PLAIN },
	};
	int cipher = -1;
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		cipher = !strcmp(set->machine, machines[i].machine) ? machines[i].cipher : cipher;
	}
	if (cipher < 0) {
		snprintf(problem, size, "arqCADE can't run this set yet (%s, %s)", set->machine, set->init);
		return false;
	}
	hw.second = !strncmp(set->machine, "sega_smgp", 9);
	if (!program || !second || !tiles || !sprites || !road || second->size < 0x1000) {
		snprintf(problem, size, "arqCADE has no board for this set");
		return false;
	}
	hw.roadBehind = !strcmp(set->init, "aburner2");
	hw.noSix = strstr(set->init, "gprider") != NULL;
	hw.reversed = strstr(set->init, "loffire") ? 1 << 1 | 1 << 3 : 0;
	hw.still = hw.second;
	arcWordsToHost(program->data, program->size);
	arcWordsToHost(second->data, second->size);
	if (!s16Tiles(&hw.graphics, tiles->data, (uint32_t) tiles->size) || !s16RoadLoad(&hw.road, S16_ROAD_CHIP, road->data, (uint32_t) road->size)) {
		snprintf(problem, size, "There isn't enough memory");
		return false;
	}
	hw.program = program->data, hw.programSize = sizeOf(program, 0x80000);
	hw.subProgram = second->data, hw.subSize = sizeOf(second, 0x80000);
	hw.graphics.bankShift = 12, hw.graphics.colors = 0x1C00;
	hw.scaler = (struct ScalerRom) { sprites->data, (uint32_t) (sprites->size / 0x40000), NULL };
	hw.road.colors = 0x1700, hw.road.ground = 0x1720, hw.road.sky = 0x1780, hw.road.left = -166;
	memset(&mainBus, 0, sizeof(mainBus));
	mainBus.readOther = mainRead, mainBus.writeOther = otherWrite, mainBus.resets = resetLine;
	memset(&subBus, 0, sizeof(subBus));
	subBus.readOther = subRead, subBus.writeOther = subWrite;
	if (!s16CipherLoad((enum S16Cipher) cipher, program, &mainBus, &board.key, problem, size)) {
		return false;
	}
	for (unsigned i = 0; i < 8; i++) {
		char tag[24];
		const char* const of = sideNow == sides ? "" : "subpcb:";
		snprintf(tag, sizeof(tag), "%sIO%uPORT%c", of, i / 4, 'A' + (int) (i % 4));
		hw.chip[i / 4][i % 4] = arcPort(tag);
		snprintf(tag, sizeof(tag), "%sADC%u", of, i);
		hw.lever[i] = arcPort(tag) != arcPort("") ? arcPort(tag) : NULL;
	}
	for (unsigned i = 0; i < 4 && !strncmp(set->machine, "sega_lastsurv", 13); i++) {
		char tag[8];
		snprintf(tag, sizeof(tag), "MUX%u", i);
		hw.mux[i] = arcPort(tag);
	}

	arcStatePart(&board, sizeof(board), NULL);
	arcStatePart(&cpu, sizeof(cpu), NULL);
	arcStatePart(&sub, sizeof(sub), NULL);
	arcStatePart(&clock_, sizeof(clock_), NULL);
	if (!sound(0, "soundcpu", "pcm") || (hw.second && !sound(1, "soundcpu2", "pcm2"))) {
		snprintf(problem, size, "arqCADE has no sound board for this set");
		return false;
	}
	return true;
}

static bool load(char* problem, size_t size) {
	sideCount = strstr(arcGame.set->machine, "_double") ? 2 : 1;
	for (unsigned n = 0; n < sideCount; n++) {
		sideTake(n);
		if (!sideLoad(problem, size)) {
			return false;
		}
	}
	sideTake(0);
	if (sideCount > 1) {
		arcStatePart(&between, sizeof(between), NULL);
	}
	arcStatePart(NULL, 0, stateLoaded);
	arcOutput.width = S16_WIDTH, arcOutput.height = S16_HEIGHT;
	arcOutput.frameRate = (double) DOT_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = SOUND_HERTZ / 64;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { ARC_BIG(board.ram), sizeof(board.ram), 0x080000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.video.tile, sizeof(board.video.tile), 0x0C0000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.video.text, sizeof(board.video.text), 0x0D0000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0x120000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.video.sprite, sizeof(board.video.sprite), 0x100000 };
	arcKept = (struct ArcKept) { (uint8_t*) board.ram, sizeof(board.ram) };  // (its battery holds the work RAM)
	arcOutput.width *= (int) sideCount, arcOutput.aspect *= sideCount;
	if (sideCount > 1) {
		arcKept = (struct ArcKept) { kept[0], sizeof(kept) };
	}
	return true;
}

static void unload(void) {
	for (unsigned n = 0; n < 2; n++) {
		sideTake(n);
		free(hw.graphics.tiles);
		free(hw.road.dots);
		s16CipherFree();
		memset(&hw, 0, sizeof(hw));
	}
	sideTake(0);
}

static void sidePower(void) {
	static uint8_t held[0x8000];
	memcpy(held, sideCount > 1 ? (const void*) kept[sideNow - sides] : board.ram, sizeof(held));  // (what the battery held, put there before)
	memset(&board, 0, sizeof(board));
	memcpy(board.ram, held, sizeof(held));
	s16VideoPower(&board.video);
	board.video.shown = 0;
	memset(&clock_, 0, sizeof(clock_));
	clockSet();
	segaSoundPower(soundOf(0));
	if (hw.second) {
		segaSoundPower(soundOf(1));
	}
	mapAll();
	s16CipherReset();
	arc68kPower(&sub, &subBus);
	arc68kPower(&cpu, &mainBus);
	hw.subReset = false;
	interrupts();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void power(void) {
	memset(&between, 0, sizeof(between));
	for (unsigned n = 0; n < sideCount; n++) {
		sideTake(n);
		sidePower();
	}
	sideTake(0);
}

static void lineStart(unsigned i) {
	unsigned const line = (LINE_BLANK + i) % LINES;
	if (line == LINE_LATCH) {
		s16VideoLatch(&board.video);
	}
	if (i >= LINES - LINE_BLANK || !board.late) {
		s5250Clock(&board.compare[0], line & 1);
	}
	board.blank = line == LINE_BLANK - 1;
	interrupts();
}

static void show(void) {
	if (sideCount == 1) {
		s16Show(hw.picture, board.color, COLORS);
		return;
	}
	static uint32_t one[S16_WIDTH * S16_HEIGHT];
	for (unsigned n = 0; n < 2 && !arcPictureSkipped; n++) {
		sideTake(n);
		s16Show(hw.picture, board.color, COLORS);
		if (n == 0) {
			memcpy(one, arcPicture, sizeof(one));
		}
	}
	for (unsigned y = S16_HEIGHT; y-- && !arcPictureSkipped;) {  // (from the last line on, so that the second's isn't overwritten before it is moved)
		memmove(arcPicture + (2 * y + 1) * S16_WIDTH, arcPicture + y * S16_WIDTH, S16_WIDTH * sizeof(uint32_t));
		memcpy(arcPicture + 2 * y * S16_WIDTH, one + y * S16_WIDTH, S16_WIDTH * sizeof(uint32_t));
	}
}

// From one blank's start to the next
static void frame(void) {
	for (unsigned n = 0; n < sideCount; n++) {
		sideTake(n);
		clock_.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100;
		hw.drawn = 0, hw.sprites = false;
		board.blank = 0;
	}
	// (One program's two halves lose each other when a turn is longer than about 150 cycles.)
	unsigned const turns = (TURNS * arcCpuPercent + 99) / 100;
	for (unsigned i = 0; i < LINES; i++) {
		uint64_t const start = (uint64_t) i * TICKS_LINE;
		for (unsigned n = 0; n < sideCount; n++) {
			sideTake(n);
			lineStart(i);
		}
		for (unsigned k = 1; k <= turns; k++) {
			for (unsigned n = 0; n < sideCount; n++) {
				sideTake(n);
				runTo(start + TICKS_LINE * k / turns);
			}
		}
		for (unsigned n = 0; n < sideCount; n++) {
			sideTake(n);
			segaSoundTo(soundOf(0), start + TICKS_LINE);
			if (hw.second) {
				segaSoundTo(soundOf(1), start + TICKS_LINE);
			}
		}
	}
	static int32_t sums[2 * ARC_SOUND_MAX], own[2 * ARC_SOUND_MAX];
	unsigned made = 0;
	for (unsigned s = 0; s < sideCount; s++) {
		sideTake(s);
		board.late = 0;
		adc0804To(&board.adc, TICKS_FRAME, leverPlace());
		board.adc.done -= board.adc.busy ? TICKS_FRAME : board.adc.done;
		drawTo(S16_HEIGHT);
		memset(own, 0, sizeof(own));
		unsigned const n = segaSoundFrame(soundOf(0), TICKS_FRAME, own, s ? made : 0);
		if (hw.second) {
			segaSoundFrame(soundOf(1), TICKS_FRAME, own, n);
		}
		made = s ? made : n;
		for (unsigned i = 0; i < 2 * made; i++) {
			sums[i] = (s ? sums[i] : 0) + (board.lamps & 0x80 ? own[i] : 0);
		}
		int64_t const cycles = arcClockFrame(&clock_, TICKS_FRAME);
		arc68kFrame(&cpu, cycles);
		arc68kFrame(&sub, cycles);
		if (sideCount > 1) {
			memcpy(kept[s], board.ram, sizeof(kept[s]));
		}
	}
	arcSoundFinish(sums, made);
	show();
	sideTake(0);
}

static void mode(void) {
}

const struct ArcBoard xBoard = { "Sega X Board", load, unload, power, frame, mode };
