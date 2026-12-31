/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atlus/cave.cpp and cave_v.cpp (BSD-3-Clause). */

// The cabinet of 1996 with three screens: one 68000 with three times NEC's 013 and 038 (sprite013.c, tile038.c), one pair for each screen, an
// MSM6295, and a touch panel on each of the two lower screens. The picture here has the screens as they stand in the
// cabinet: one above, in the middle, and below it the two with the panels.
//
// A touch panel is a matrix of 15 by 11 fields. The program chooses columns and lines, and reads which of them are touched. It does so in an
// interrupt that comes 60 times a second, apart from the one for the picture.

#include "ppsatan.h"
#include "../eeprom.h"
#include "../oki6295.h"
#include "sprite013.h"
#include "tile038.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	BASE_HERTZ = 16000000, TICKS_US = BASE_HERTZ / 1000000, FRAME_US = 17376, TICKS_FRAME = FRAME_US * TICKS_US,  // 271.5 lines of 64 us
	AHEAD_US = 2000, BLANK_US = 2000, TOUCH_TICKS = BASE_HERTZ / 60, TOUCH_STEPS = 13, DOG_TICKS = BASE_HERTZ,
	OKI_HERTZ = 1056000, SOUND_RATE = 48000, SAMPLES = (int) ((int64_t) SOUND_RATE * FRAME_US / 1000000),
	WIDTH = 320, HEIGHT = 224, HIGH = 240, CHIPS = 3, COLORS = 0x4800, BACKGROUND = 0x3F0, SPRITE_COLOR = 0x3C00,
};
#define NEVER INT64_MAX
enum { TOP, LEFT, RIGHT };         // the screens, by their chips
enum { ASKS_BLANK = 1, ASKS_TOUCH = 2 };

static struct {
	struct Arc68k cpu;
	struct ArcClock clock, okiClock;
	struct Oki6295 oki;
	struct Tile038 layer[CHIPS];
	uint16_t sprites[CHIPS][2 * SPRITE013_LIST];
	uint16_t colors[CHIPS][COLORS];
	uint16_t video[CHIPS][SPRITE013_REGS];
	uint16_t work[0x8000];
	int64_t blankEnd, touchNext, dogBites;  // when, in ticks
	uint16_t chosen;                        // the columns and lines of the touch panels
	uint8_t asks, inBlank, late;
	uint8_t spare;
} board;
static struct Eeprom eeprom;                // apart: its data is kept
static struct {
	struct Tile038Of layer[CHIPS];
	struct Sprite013Of sprites[CHIPS];
	uint8_t *spriteDots[CHIPS], *tileDots[CHIPS];
	const uint32_t *system, *touch[2][2];
	struct Oki6295Rom samples;
} hw;
static uint16_t spritePicture[CHIPS][SPRITE013_HIGH][SPRITE013_WIDE];
static struct Arc68kBus bus;
static struct ArcStream oki;
static int64_t runsTo;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static int32_t microseconds(void) {
	return (int32_t) (nowTicks() / TICKS_US);
}

static void interrupts(void) {
	arc68kIrq(&board.cpu, board.asks & ASKS_TOUCH ? 2 : board.asks & ASKS_BLANK ? 1 : 0);
}

static void acknowledge(int level) {
	if (level == 2) {
		board.asks &= (uint8_t) ~ASKS_TOUCH;
		interrupts();
	}
}

// --- What isn't memory ---

static void okiTo(uint64_t ticks) {
	oki6295To(&board.oki, &hw.samples, arcCycles(&board.okiClock, ticks), &oki);
}

// How often the program is asked to look at the next columns and lines of the panels: it takes this many steps to see them whole. (MAME's authors
// guess 60 a second. Then a tap has to last a quarter of a second to be seen, in a game that is played with a hammer; here a look is a frame.)
static int64_t touchTicks(void) {
	return arcMameLike ? TOUCH_TICKS : TOUCH_TICKS / TOUCH_STEPS;
}

static int within(int value, int most) {
	return value < 0 ? 0 : value > most ? most : value;
}

// The fields of a panel, the right one or the left one, that are touched and chosen. In a game for one, enemies come on both, so whoever points at
// a panel touches it. (In MAME each player has one.)
static uint16_t touchRead(bool left) {
	enum { SEEN_WIDTH = 284, SEEN_HEIGHT = 188 };  // of the screen: a panel's 320 and 224 steps go over that much of it, by MAME's crosshairs
	uint32_t const chosen = board.chosen;
	unsigned fields = 0;
	for (unsigned player = 0; player < 2; player++) {
		uint32_t const across = *hw.touch[player][0];
		int x = (int) (across & 0x7FFF), y = (int) (*hw.touch[player][1] & 0xFFFF);
		int wide = WIDTH, high = HEIGHT;
		if (!arcMameLike) {        // (the ports go over the whole picture, that is twice as wide and high)
			wide = WIDTH * WIDTH / SEEN_WIDTH, high = HEIGHT * HEIGHT / SEEN_HEIGHT;
			x = x * 2 - (left ? 0 : wide), y = y * 2 - high;
		} else if (left != (player == 1)) {
			continue;
		}
		if (across & 0x8000 && x >= 0 && x < wide && y >= 0 && y < high) {
			unsigned const column = (unsigned) within((WIDTH - 1 - x - 12) / 20, 14), line = (unsigned) within((HEIGHT - 1 - y - 14) / 18, 10);
			fields |= ((chosen | chosen << 13) >> column & 1) << column % 8 | ((chosen >> 2 | chosen << 6) >> line & 1) << line % 6 << 8;
		}
	}
	return (uint16_t) fields;
}

static unsigned chipOf(uint32_t address) {  // (the three have the same places in 4 MB each)
	return address >= 0x800000 ? TOP : address >= 0x400000 ? RIGHT : LEFT;
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	unsigned const chip = chipOf(address);
	uint32_t const at = address & 0x3FFFFF;
	uint16_t value;
	if (at >= 0x080000 && at < 0x080006) {
		return board.layer[chip].regs[(at & 7) / 2];
	}
	switch (address & 0xFFFFFE) {
	case 0x200000:
		return (uint16_t) ((*hw.system & 0xFF7F) | (eepromOut(&eeprom, microseconds()) ? 0x80 : 0));
	case 0x200002: return touchRead(true);
	case 0x200004: return touchRead(false);
	case 0x2C0000: case 0x2C0002: case 0x2C0004: case 0x2C0006:
		value = (uint16_t) (2 | (board.asks & ASKS_BLANK ? 0 : 1) | (at == 0x2C0000 && !board.inBlank ? 4 : 0));
		if (at == 0x2C0004) {
			board.asks &= (uint8_t) ~ASKS_BLANK;
			interrupts();
		}
		return value;
	case 0x300000:
		if (!(mask & 0xFF)) {
			return 0;
		}
		okiTo(nowTicks());
		return oki6295Read(&board.oki);
	default: return 0;
	}
}

static void put(uint16_t* word, uint16_t data, uint16_t mask) {
	*word = (uint16_t) ((*word & ~mask) | (data & mask));
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	unsigned const chip = chipOf(address);
	uint32_t const at = address & 0x3FFFFF;
	if (at >= 0x080000 && at < 0x080006) {
		put(&board.layer[chip].regs[(at & 7) / 2], data, mask);
		return;
	}
	if (address >> 1 == 0x2C0068 >> 1) {
		board.dogBites = (int64_t) nowTicks() + DOG_TICKS;
		return;
	}
	if (at >= 0x2C0000 && at < 0x2C0080) {
		put(&board.video[chip][(at & 0x7F) / 2], data, mask);
		return;
	}
	switch (address & 0xFFFFFE) {
	case 0x200000:                 // the counters, the lamps, and which half of the samples
		if (mask & 0xFF00) {
			okiTo(nowTicks());
			board.oki.bank = data & 0x8000 ? 0x40000 : 0;
		}
		break;
	case 0x200002:
		if (mask & 0xFF) {         // (its bits are on the upper half)
			eepromSet(&eeprom, data & 0x100, data & 0x200, data & 0x400, microseconds());
		}
		break;
	case 0x200004:
		put(&board.chosen, data, mask);
		break;
	case 0x300000:
		if (mask & 0xFF) {
			okiTo(nowTicks());
			oki6295Write(&board.oki, &hw.samples, (uint8_t) data);
		}
		break;
	default:
		break;
	}
}

// --- The picture ---

static void screenShow(unsigned chip, uint32_t* out, int each) {
	static uint32_t colors[COLORS];
	const struct Tile038* const layer = &board.layer[chip];
	for (unsigned i = 0; i < COLORS; i++) {  // (green, red and blue, five bits each)
		uint32_t const c = board.colors[chip][i], r = c >> 5 & 31, g = c >> 10 & 31, b = c & 31;
		colors[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	for (int y = 0; y < HEIGHT; y++, out += each) {
		uint16_t room[WIDTH + 2 * TILE038_MARGIN], *const dots = room + TILE038_MARGIN;
		uint8_t marks[WIDTH + 2 * TILE038_MARGIN], *const mark = marks + TILE038_MARGIN;
		const uint16_t* const sprites = spritePicture[chip][y];
		for (int x = 0; x < WIDTH; x++) {
			dots[x] = BACKGROUND;
		}
		memset(marks, 0, sizeof(marks));
		if (tile038Seen(layer)) {
			tile038Line(layer, &hw.layer[chip], board.video[chip][0], board.video[chip][1], y, dots, mark);
		}
		for (int x = 0; x < WIDTH; x++) {
			unsigned const s = sprites[x];
			out[x] = colors[s && mark[x] <= s >> 14 ? SPRITE_COLOR + (s >> 8 & 63) * 16 + (s & 15) : dots[x]];
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	if (arcMameLike) {             // (its script looks at the first screen)
		screenShow(TOP, arcPicture, WIDTH);
		return;
	}
	for (int y = 0; y < HEIGHT; y++) {
		memset(arcPicture + y * 2 * WIDTH, 0, 2 * WIDTH * sizeof(arcPicture[0]));
	}
	screenShow(TOP, arcPicture + WIDTH / 2, 2 * WIDTH);
	screenShow(LEFT, arcPicture + HEIGHT * 2 * WIDTH, 2 * WIDTH);
	screenShow(RIGHT, arcPicture + HEIGHT * 2 * WIDTH + WIDTH, 2 * WIDTH);
}

// --- Loading ---

static void unload(void) {
	for (unsigned i = 0; i < CHIPS; i++) {
		free(hw.spriteDots[i]), free(hw.tileDots[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

// The dots of a ROM, a byte each: the upper or the lower half of its bytes first
static uint8_t* expand(const struct ArcMemory* rom, bool highFirst) {
	uint8_t* const dots = rom && rom->size >= 64 ? malloc((size_t) rom->size * 2) : NULL;
	for (uint32_t i = 0; dots && i < rom->size; i++) {
		uint8_t const high = rom->data[i] >> 4, low = rom->data[i] & 15;
		dots[2 * i] = highFirst ? high : low, dots[2 * i + 1] = highFirst ? low : high;
	}
	return dots;
}

static bool chipLoad(unsigned chip) {
	static const int8_t moved[CHIPS][2] = { { 2, 0 }, { 1, 0 }, { 0, -57 } };  // what is added to its scroll, and when it is turned over: as MAME has it
	char tag[] = "sprites0";
	tag[7] = (char) ('0' + chip);
	const struct ArcMemory* const sprites = arcMemory(tag);
	char tilesTag[] = "layer0";
	tilesTag[5] = (char) ('0' + chip);
	const struct ArcMemory* const tiles = arcMemory(tilesTag);
	hw.spriteDots[chip] = expand(sprites, false), hw.tileDots[chip] = expand(tiles, true);
	if (!hw.spriteDots[chip] || !hw.tileDots[chip]) {
		return false;
	}
	struct Sprite013Of* const s = &hw.sprites[chip];
	*s = (struct Sprite013Of) { .dots = hw.spriteDots[chip], .size = sprites->size * 2, .mask = 1, .wide = WIDTH, .high = HIGH, .width = WIDTH, .height = HEIGHT,
		.clocks = 448 * 272 * 2 };
	while (s->mask < s->size) {
		s->mask <<= 1;
	}
	s->mask--;
	struct Tile038Of* const l = &hw.layer[chip];
	l->dots = hw.tileDots[chip], l->tiles = tiles->size / 32;
	for (unsigned i = 0; i < 64; i++) {
		l->pens[i] = (uint16_t) (i * 16);
	}
	int const across = 0x12 - (int) chip, more = moved[chip][0], turned = moved[chip][1];
	l->x[0][1] = (int16_t) (more - across), l->x[0][0] = (int16_t) (more - across + 8);
	l->x[1][1] = (int16_t) (turned + across + 2), l->x[1][0] = (int16_t) (turned + across + 2 - 8);
	l->y[0] = 0x12, l->y[1] = 2 - 0x12, l->lineY[0] = -1, l->lineY[1] = 1;
	l->wide = WIDTH, l->high = HIGH, l->width = WIDTH;
	return true;
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) BASE_HERTZ * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
	arcClockRate(&board.okiClock, OKI_HERTZ, (uint64_t) BASE_HERTZ * oki6295Clocks(true));
}

static int64_t inRange(int64_t when, int64_t otherwise) {
	return when >= 0 && when <= DOG_TICKS + TICKS_FRAME ? when : otherwise;
}

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu);
	board.clock.rest %= BASE_HERTZ;
	clocksSet();
	board.okiClock.rest %= board.okiClock.base;
	oki6295Loaded(&board.oki);
	board.oki.bank &= 0x40000;
	eepromLoaded(&eeprom);
	arcStreamLoaded(&oki);
	board.blankEnd = inRange(board.blankEnd, NEVER), board.touchNext = inRange(board.touchNext, 0), board.dogBites = inRange(board.dogBites, DOG_TICKS);
	board.asks &= 3, board.inBlank &= 1, board.late &= 1;
}

static bool load(char* problem, size_t size) {
	static const uint32_t starts[CHIPS] = { 0x800000, 0x000000, 0x400000 };
	static const char* const ports[2][2] = { { "TOUCH1_X", "TOUCH1_Y" }, { "TOUCH2_X", "TOUCH2_Y" } };
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const samples = arcMemory("oki1"), *const first = arcMemory("eeprom");
	memset(&hw, 0, sizeof(hw));
	bool all = program && program->size == 0x40000 && samples && samples->size == 0x80000;
	for (unsigned i = 0; i < CHIPS; i++) {
		all = all && chipLoad(i);
	}
	if (!all) {
		unload();
		snprintf(problem, size, "A memory of this set is missing");
		return false;
	}
	hw.samples = (struct Oki6295Rom) { samples->data, samples->size, 0 };
	hw.system = arcPort("SYSTEM");
	for (unsigned i = 0; i < 4; i++) {
		hw.touch[i / 2][i % 2] = arcPort(ports[i / 2][i % 2]);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0x000000, 0x03FFFF, program->data, NULL);
	arc68kMap(&bus, 0x040000, 0x04FFFF, board.work, board.work);
	for (unsigned i = 0; i < CHIPS; i++) {
		uint32_t const at = starts[i];
		arc68kMap(&bus, at + 0x100000, at + 0x107FFF, board.layer[i].ram, board.layer[i].ram);
		arc68kMap(&bus, at + 0x180000, at + 0x188FFF, board.colors[i], board.colors[i]);
		arc68kMap(&bus, at + 0x1C0000, at + 0x1C7FFF, board.sprites[i], board.sprites[i]);
		arcWatched[1 + i] = (struct ArcWork) { (uint8_t*) board.sprites[i], sizeof(board.sprites[i]), at + 0x1C0000 };
		arcWatched[4 + i] = (struct ArcWork) { (uint8_t*) board.layer[i].ram, sizeof(board.layer[i].ram), at + 0x100000 };
	}
	arcWordsToHost(program->data, program->size);
	arcWatched[0] = arcWork = (struct ArcWork) { (uint8_t*) board.work, sizeof(board.work), 0x040000 };
	arcWatched[7] = (struct ArcWork) { (uint8_t*) board.colors[TOP], sizeof(board.colors[TOP]), 0x980000 };

	arcOutput.frameRate = 1000000.0 / FRAME_US;
	arcOutput.soundRate = SAMPLES * arcOutput.frameRate;
	arcOutput.width = arcMameLike ? WIDTH : 2 * WIDTH, arcOutput.height = arcMameLike ? HEIGHT : 2 * HEIGHT;
	arcOutput.aspect = 4.0 / 3.0;

	memset(&eeprom, 0, sizeof(eeprom));
	memset(eeprom.data, 0xFF, sizeof(eeprom.data));
	if (first && first->size == sizeof(eeprom.data)) {
		memcpy(eeprom.data, first->data, sizeof(eeprom.data));
	}
	arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
	arcStatePart(&eeprom, offsetof(struct Eeprom, data), NULL);
	arcStreamPart(&oki);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(spritePicture, 0, sizeof(spritePicture));
	eepromPower(&eeprom, EEPROM_WORDS);
	clocksSet();
	board.blankEnd = NEVER, board.touchNext = touchTicks(), board.dogBites = DOG_TICKS;
	oki6295Power(&board.oki, true);
	arcStreamSet(&oki, (double) OKI_HERTZ / oki6295Clocks(true), arcOutput.soundRate, 2.0 * 16);
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;      // (MAME's screens start at a blank that nobody is told of)
}

static void reset(void) {          // the watchdog's: the memories stay as they are
	int64_t const at = board.oki.at;
	board.asks = board.inBlank = 0;
	board.blankEnd = NEVER, board.dogBites = runsTo + DOG_TICKS;
	oki6295Power(&board.oki, true);
	board.oki.at = at;
	arc68kReset(&board.cpu, &bus);
	interrupts();
}

static int64_t earlier(int64_t a, int64_t b) {
	return a < b ? a : b;
}

// From one of MAME's blanks to the next, as in cave.c
static void frame(void) {
	int64_t blankStart = board.late ? NEVER : (int64_t) (FRAME_US - AHEAD_US) * TICKS_US;
	board.late = 0;
	clocksSet();
	do {
		runsTo = earlier(earlier(earlier(TICKS_FRAME, blankStart), earlier(board.blankEnd, board.dogBites)), board.touchNext);
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, (uint64_t) runsTo));
		if (runsTo >= board.touchNext) {
			board.touchNext += touchTicks();
			board.asks |= ASKS_TOUCH;
			interrupts();
		}
		if (runsTo >= blankStart) {
			blankStart = NEVER;
			board.asks |= ASKS_BLANK;
			interrupts();
			for (unsigned i = 0; i < CHIPS; i++) {
				sprite013Draw(spritePicture[i], &hw.sprites[i], board.sprites[i] + (board.video[i][4] & 1) * SPRITE013_LIST, board.video[i]);
			}
			board.inBlank = 1;
			board.blankEnd = runsTo + (int64_t) BLANK_US * TICKS_US;
		}
		if (runsTo >= board.blankEnd) {
			board.blankEnd = NEVER;
			board.inBlank = 0;
		}
		if (runsTo >= board.dogBites) {
			reset();
		}
	} while (runsTo < TICKS_FRAME);
	show();

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	okiTo(TICKS_FRAME);
	arcStreamMix(&oki, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);
	oki6295Frame(&board.oki, arcClockFrame(&board.okiClock, TICKS_FRAME));
	board.blankEnd -= board.blankEnd == NEVER ? 0 : TICKS_FRAME;
	board.touchNext -= TICKS_FRAME, board.dogBites -= TICKS_FRAME;
	eepromFrame(&eeprom, FRAME_US);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard ppsatanBoard = { "NEC's 013 and 038, three times", load, unload, power, frame, mode };
