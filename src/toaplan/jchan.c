/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's kaneko/jchan.cpp (BSD-3-Clause). */

// Kaneko's board of 1995 with two 68000s. The first has the game, the players' sprites, the colors and a TOYBOX that guards it; the second
// draws what is behind on two maps (VIEW2) and with sprites of its own, and plays a YMZ280B. They share 16 KiB of RAM: a word written to its
// end interrupts the second, one to its beginning the first.

#include "jchan.h"
#include "../ymz280b.h"
#include "dog.h"
#include "dots.h"
#include "kanguard.h"
#include "rlespr.h"
#include "view2.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = RLE_WIDTH, HEIGHT = RLE_HEIGHT, LINES = 261,
	HERTZ = 33333333, LINE = 2143,                         // (59.601 frames and 15556 lines a second were measured: this crystal's by whole numbers)
	HERTZ_MAME = 28636363, LINE_MAME = 460 * 4,
	CPU = 16000000, SOUND = 16000000,
	RAM = 0x8000, SHARED = 0x2000, LIST = 0x2000, REGISTERS = 0x20, COLORS = 0x8000,
	LAST_WORD = 0x403FFE, FIRST_WORD = 0x400000,           // of the shared RAM
	BACK = 0x7F00, SPRITE_COLORS = 0x4000,
	SPRITES = LIST / RLE_SPRITE_WORDS,
};

static struct {
	uint32_t ticks, line;
	const uint32_t* ports[4];
	struct View2Wiring maps;
	struct RleWiring sprites[2];
	struct KanGuardWiring guard;
	struct Ymz280bRom samples;
} hw;
static struct Processor {
	struct Arc68k m68;
	uint8_t asks[5];                                       // each level of interrupt
	uint8_t told;                                          // the other one wrote its word
	uint8_t spare[2];
} processors[2];
static struct {
	struct ArcClock clock, sound;
	struct Dog dog;                                        // (it sleeps until the program first shows a sign of life; its times are the 68000s')
	uint16_t ram[2][RAM], guarded[RAM], shared[SHARED], color[COLORS];
	uint16_t list[2][LIST], taken[2][LIST], registers[2][REGISTERS];
	uint8_t secondAsks;                                    // the screen interrupts the second 68000 too
	uint8_t late;
	uint8_t spare[6];
} board;
static struct RleSprites sprites[2];
static struct View2 maps;
static struct KanGuard guard;
static struct Eeprom settings;
static struct Ymz280b sound;
static struct ArcStream notes;
static struct Arc68kBus buses[2];

// --- Interrupts ---

static void askSet(struct Processor* p) {
	int level = 4;
	while (level && !p->asks[level]) {
		level--;
	}
	arc68kIrq(&p->m68, level);
}

static void ask(unsigned n, unsigned level) {
	processors[n].asks[level] = 1;
	askSet(&processors[n]);
}

static void acknowledged(unsigned n, int level) {
	processors[n].asks[level < 5 ? level : 0] = 0;
	askSet(&processors[n]);
}

static void acknowledgeFirst(int level) {
	acknowledged(0, level);
}

static void acknowledgeSecond(int level) {
	acknowledged(1, level);
}

// --- The processors' buses ---

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static void dogHeard(void) {
	dogHears(&board.dog, (uint64_t) arc68kNow(), (uint32_t) board.clock.hertz);
}

static uint16_t readFirst(uint32_t address, uint16_t mask) {
	(void) mask;
	if (address - 0x600000 < 2 * REGISTERS) {
		return board.registers[0][(address - 0x600000) / 2];
	} else if (address - 0xF00000 < 8) {
		return (uint16_t) *hw.ports[(address - 0xF00000) / 2];
	} else if (address == 0xF80000) {
		dogHeard();
	}
	return 0;
}

static void writeFirst(uint32_t address, uint16_t data, uint16_t mask) {
	if (address - 0x400000 < 2 * SHARED) {
		put(&board.shared[(address - 0x400000) / 2], data, mask);
		if (address == LAST_WORD) {
			processors[1].told = 1;
			arc68kStop();
		}
	} else if (address - 0x600000 < 2 * REGISTERS) {
		put(&board.registers[0][(address - 0x600000) / 2], data, mask);
	} else if (address >= 0x330000 && address < 0x370000 && !(address & 0xFFFE)) {
		kanGuardWrite(&guard, &hw.guard, (address >> 16) - 0x33, data, mask, board.guarded, &settings);
	} else if (address - 0xF00000 < 8) {
		board.secondAsks = data >> 15;
	} else if (address == 0xF80000) {
		dogHeard();
	}
}

static uint16_t readSecond(uint32_t address, uint16_t mask) {
	(void) mask;
	if (address - 0x600000 < 2 * VIEW2_REGISTERS) {
		return maps.registers[(address - 0x600000) / 2];
	} else if (address - 0x780000 < 2 * REGISTERS) {
		return board.registers[1][(address - 0x780000) / 2];
	} else if (address == 0xA00000) {
		dogHeard();
	}
	return 0;
}

static void soundTo(int64_t ticks) {
	ymz280bTo(&sound, &hw.samples, arcCycles(&board.sound, (uint64_t) ticks), &notes);
}

static void writeSecond(uint32_t address, uint16_t data, uint16_t mask) {
	if (address - 0x400000 < 2 * SHARED) {
		put(&board.shared[(address - 0x400000) / 2], data, mask);
		if (address == FIRST_WORD) {
			processors[0].told = 1;
			arc68kStop();
		}
	} else if (address - 0x600000 < 2 * VIEW2_REGISTERS) {
		put(&maps.registers[(address - 0x600000) / 2], data, mask);
	} else if (address - 0x780000 < 2 * REGISTERS) {
		put(&board.registers[1][(address - 0x780000) / 2], data, mask);
	} else if (address == 0xA00000) {
		dogHeard();
	} else if (address - 0x800000 < 4 && mask & 0xFF) {
		soundTo((int64_t) arcTicks(&board.clock, arc68kNow()));
		ymz280bWrite(&sound, &hw.samples, (address >> 1) & 1, (uint8_t) data);
	}
}

// --- The picture ---

static uint32_t colorOf(uint16_t x) {
	unsigned const green = x >> 10 & 31, red = x >> 5 & 31, blue = x & 31;
	return (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
}

static void draw(void) {
	for (unsigned i = 0; i < 2; i++) {
		rleDraw(&sprites[i], &hw.sprites[i], board.taken[i], SPRITES, board.registers[i]);
	}
	if (arcPictureSkipped) {  // (what the sprites' chip has drawn stays for the next picture)
		return;
	}
	for (int y = 0; y < HEIGHT; y++) {
		const uint16_t *const first = rleLine(&sprites[0], y), *const second = rleLine(&sprites[1], y);
		uint32_t* const out = arcPicture + y * WIDTH;
		uint16_t dots[WIDTH];
		uint8_t front[WIDTH] = { 0 };
		for (int x = 0; x < WIDTH; x++) {
			dots[x] = BACK;
		}
		view2Line(&maps, &hw.maps, y, WIDTH, dots, front);
		for (int x = 0; x < WIDTH; x += 8) {
			// A sprite is before the tiles of its level, and one of the second chip's before one of the first's. (A map's eight are the sprites' four.)
			Dots const tile = dotsWide(front + x) >> 2, one = dotsLoad(first + x), two = dotsLoad(second + x);
			Dots const hasOne = (Dots) ((one & 0xFF) != 0) & (Dots) (one >> 14 >= tile), hasTwo = (Dots) ((two & 0xFF) != 0) & (Dots) (two >> 14 >= tile);
			Dots const isTwo = hasTwo & (~hasOne | (Dots) (two >> 14 >= one >> 14)), sprite = SPRITE_COLORS + (dotsPick(isTwo, two, one) & 0x3FFF);
			dotsStore(dots + x, dotsPick(hasOne | hasTwo, sprite, dotsLoad(dots + x) & (COLORS - 1)));
		}
		for (int x = 0; x < WIDTH; x++) {
			dots[x] = board.color[dots[x]];
		}
		for (int x = 0; x < WIDTH; x++) {
			out[x] = colorOf(dots[x]);
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU * arcCpuPercent / 100, board.clock.base = hw.ticks;
	board.sound.hertz = SOUND, board.sound.base = hw.ticks;
}

static void stateLoaded(void) {
	for (unsigned i = 0; i < 2; i++) {
		arc68kLoaded(&processors[i].m68);
	}
	board.clock.rest %= hw.ticks, board.sound.rest %= hw.ticks;
	clocksSet();
	dogLoaded(&board.dog, (uint32_t) board.clock.hertz);
	kanGuardLoaded(&guard);
	eepromLoaded(&settings);
	ymz280bLoaded(&sound);
	arcStreamLoaded(&notes);
}

static void unload(void) {
	arcTilesFree(&hw.maps.tiles);
	memset(&hw, 0, sizeof(hw));
}

static bool partsLoad(void) {
	static const char *const programs[2] = { "maincpu", "sub" }, *const packed[2] = { "spritegen1", "spritegen2" }, *const ports[4] = { "P1", "P2", "SYSTEM", "EXTRA" };
	const struct ArcMemory* const samples = arcMemory("ymz");
	struct ArcMemory* const program[2] = { arcMemory(programs[0]), arcMemory(programs[1]) };
	hw.maps = (struct View2Wiring) { .right = 33, .down = 11, .chips = 1 };
	hw.guard.kind = TOYBOX_FIRST;
	if (!program[0] || program[0]->size < 0x200000 || !program[1] || program[1]->size < 0x100000 || !samples || !view2Load(&hw.maps, "view2") || !kanGuardLoad(&hw.guard)) {
		return false;
	}
	memset(buses, 0, sizeof(buses));
	for (unsigned i = 0; i < 2; i++) {
		const struct ArcMemory* const from = arcMemory(packed[i]);
		if (!from) {
			return false;
		}
		hw.sprites[i] = (struct RleWiring) { .rom = from->data, .size = (uint32_t) from->size };
		arcWordsToHost(program[i]->data, program[i]->size);
		arc68kMap(&buses[i], 0x000000, i ? 0x0FFFFF : 0x1FFFFF, program[i]->data, NULL);
	}
	hw.samples = (struct Ymz280bRom) { samples->data, (uint32_t) samples->size, NULL };
	for (unsigned i = 0; i < 4; i++) {
		hw.ports[i] = arcPort(ports[i]);
	}
	struct Arc68kBus *const first = &buses[0], *const second = &buses[1];
	first->readOther = readFirst, first->writeOther = writeFirst, first->acknowledge = acknowledgeFirst;
	second->readOther = readSecond, second->writeOther = writeSecond, second->acknowledge = acknowledgeSecond;
	arc68kMap(first, 0x200000, 0x20FFFF, board.ram[0], board.ram[0]);
	arc68kMap(first, 0x300000, 0x30FFFF, board.guarded, board.guarded);
	arc68kMap(first, 0x400000, 0x403FFF, board.shared, NULL);
	arc68kMap(first, 0x400000, 0x402FFF, board.shared, board.shared);
	arc68kMap(first, 0x500000, 0x503FFF, board.list[0], board.list[0]);
	arc68kMap(first, 0x700000, 0x70FFFF, board.color, board.color);
	arc68kMap(second, 0x100000, 0x10FFFF, board.ram[1], board.ram[1]);
	arc68kMap(second, 0x400000, 0x400FFF, board.shared, NULL);
	arc68kMap(second, 0x401000, 0x403FFF, board.shared + 0x800, board.shared + 0x800);
	arc68kMap(second, 0x500000, 0x503FFF, maps.memory, maps.memory);
	arc68kMap(second, 0x700000, 0x703FFF, board.list[1], board.list[1]);
	return true;
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	hw.ticks = arcMameLike ? HERTZ_MAME : HERTZ, hw.line = arcMameLike ? LINE_MAME : LINE;
	if (strcmp(arcGame.set->machine, "jchan") || !partsLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	memset(settings.data, 0xFF, sizeof(settings.data));
	arcKept = (struct ArcKept) { settings.data, sizeof(settings.data) };
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) hw.ticks / hw.line / LINES;
	arcOutput.soundRate = (double) SOUND / YMZ280B_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { ARC_BIG(board.ram[0]), sizeof(board.ram[0]), 0x200000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.guarded, sizeof(board.guarded), 0x300000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.shared, sizeof(board.shared), 0x400000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) maps.memory, sizeof(maps.memory), 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.list[0], sizeof(board.list[0]), 0x500000 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.list[1], sizeof(board.list[1]), 0 };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0x700000 };
	arcStatePart(processors, sizeof(processors), NULL);
	arcStatePart(sprites, sizeof(sprites), NULL);
	arcStatePart(&maps, sizeof(maps), NULL);
	arcStatePart(&guard, sizeof(guard), NULL);
	arcStatePart(&settings, sizeof(settings), NULL);
	arcStatePart(&sound, sizeof(sound), NULL);
	arcStreamPart(&notes);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(processors, 0, sizeof(processors));
	memset(sprites, 0, sizeof(sprites));
	memset(&maps, 0, sizeof(maps));
	clocksSet();
	kanGuardPower(&guard);
	eepromPower(&settings, EEPROM_WORDS);
	ymz280bPower(&sound);
	arcStreamSet(&notes, arcOutput.soundRate, arcOutput.soundRate, YMZ280B_GAIN);
	for (unsigned i = 0; i < 2; i++) {
		arc68kPower(&processors[i].m68, &buses[i]);
	}
	dogPower(&board.dog, false, 0);
	board.late = arcMameLike;  // (its screens start at a blank that nobody is told of)
}

// The one whose word was written has its interrupt as soon as the other has come that far.
static void tellNow(void) {
	for (unsigned i = 0; i < 2; i++) {
		if (processors[i].told) {
			processors[i].told = 0;
			ask(i, i ? 4 : 3);
		}
	}
}

static void bothTo(int64_t until) {
	struct Arc68k *const first = &processors[0].m68, *const second = &processors[1].m68;
	do {
		if (first->clock < until) {
			arc68kRun(first, &buses[0], until);
		}
		int64_t const now = first->clock < until ? first->clock : until;
		while (second->clock < now) {
			arc68kRun(second, &buses[1], now);
		}
		tellNow();
	} while (first->clock < until);
}

static void runTo(int64_t until) {
	for (int64_t at = board.dog.bites; at <= until; at = board.dog.bites) {
		bothTo(at);
		if (board.dog.bites == at) {
			soundTo((int64_t) arcTicks(&board.clock, at));
			int64_t const played = sound.at;
			ymz280bPower(&sound);
			sound.at = played;
			kanGuardPower(&guard);
			for (unsigned i = 0; i < 2; i++) {
				arc68kReset(&processors[i].m68, &buses[i]);
			}
			dogPower(&board.dog, false, 0);
		}
	}
	bothTo(until);
}

static void lineReached(int line) {
	if (line == HEIGHT) {
		memcpy(board.taken, board.list, sizeof(board.taken));  // (what is drawn at the next blank)
	}
	if (line == HEIGHT || line == 11) {
		ask(0, line == HEIGHT ? 1 : 2);
	}
	if (board.secondAsks && (line == HEIGHT || line == 249 || line == 11)) {
		ask(1, line == HEIGHT ? 1 : line == 249 ? 2 : 3);
	}
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	for (int i = 0; i < LINES; i++) {
		runTo(arcCycles(&board.clock, (uint64_t) i * hw.line));
		if (i || !board.late) {
			lineReached((HEIGHT + i) % LINES);
		}
	}
	board.late = 0;
	uint64_t const end = (uint64_t) LINES * hw.line;
	runTo(arcCycles(&board.clock, end));
	soundTo((int64_t) end);
	draw();
	unsigned const n = notes.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcSoundFinish(sums, n);
	ymz280bFrame(&sound, arcClockFrame(&board.sound, end));
	int64_t const cycles = arcClockFrame(&board.clock, end);
	dogFrame(&board.dog, (uint32_t) cycles);
	for (unsigned i = 0; i < 2; i++) {
		arc68kFrame(&processors[i].m68, cycles);
	}
}

static void mode(void) {
}

const struct ArcBoard jchanBoard = { "Kaneko's board with two 68000s", load, unload, power, frame, mode };
