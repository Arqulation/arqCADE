/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/wecleman.cpp and wecleman_v.cpp (BSD-3-Clause). */

#include "wecleman.h"
#include "k007452.h"
#include "k051316.h"
#include "small.h"
#include "../adc0804.h"

#include <stdlib.h>
#include <string.h>

// Nobody has measured the picture's timing: 60 pictures a second of 256 lines, as in MAME. Times are in dots of such a picture.
enum { MAIN_HERTZ = 10000000, SOUND_HERTZ = 3579545, FM_HERTZ = 3579545, ADC_HERTZ = 640000 };
enum { WIDTH = 320, HEIGHT = 224, DOTS = 384, LINES = 256, HERTZ = 60 * DOTS * LINES };
enum { MAIN, SOUND, SUB };                            // processors
enum { IN0, IN1, SWITCHES_1, SWITCHES_2, ACCEL, STEER };  // ports
enum { WORK = 0x2000, SHARED = 0x2000, ROAD = 0x800, SPRITES = 0x800, COLORS = 0x1000, MAPS = 0x2000, TEXT = 0x800, MORE = 0x1000 };  // words
enum { SOUND_RAM = 0x800 };                           // small.ram

static struct {
	uint16_t work[WORK], more[MORE], shared[SHARED], road[ROAD], subWork[MORE / 2], subMore[16];  // in the 68000s' words, as all of these
	uint16_t sprites[SPRITES], colors[COLORS];
	uint16_t maps[MAPS], text[TEXT];                  // hotchase: copies of what the two 051316s have
	uint16_t blitter[9], blend[3];
	uint8_t control, choice, latch, heard;            // the main 68000's registers, and that hotchase's sound processor has taken what is in the latch
	uint8_t blendStays, clouds;
	int16_t cloudBlend, cloudStep;
	uint8_t spare[4];
	uint32_t timer;                                   // hotchase's: towards the next FIRQ
	uint32_t spare2;
	struct K007452 maths;
	uint8_t spare3[4];
	struct Adc0804 converter;                         // (in cycles of the main 68000 since the board was switched on)
	struct K051316 turned[2];
} board;

enum { TILES = 0x1000, ROAD_LINES = 512, ROAD_DOTS = 512, SPRITE_STEP = 8 };
static struct {
	uint8_t tiles[TILES * 64];                        // dots, one to a byte
	uint8_t roads[ROAD_LINES * ROAD_DOTS];
	const struct ArcMemory* shapes;                   // the sprites' dots
	struct K051316Wiring turned[2];
	bool chase;
} hw;

enum Control { SUB_ASKS = 1, SUB_RUNS = 2, SOUND_ASKS = 4, SOUND_RUNS = 8, SHOWN = 0x40 };

// --- The main 68000 ---

static uint16_t withMask(uint16_t old, uint16_t data, uint16_t mask) {
	return (uint16_t) ((old & ~mask) | (data & mask));
}

static uint8_t converted(void) {
	switch (board.choice >> 5 & 3) {
	case 0: return smallPort(ACCEL);
	case 2: return smallPort(STEER);
	default: return 0;
	}
}

static void converterTo(void) {
	adc0804To(&board.converter, (int64_t) smallCycles(MAIN), converted());
}

static void controlWrite(uint8_t data) {
	uint8_t const falls = board.control & ~data;
	board.control = data;
	if (falls & SUB_ASKS) {
		smallLevelOnce(SUB, 4);
	}
	smallHold(SUB, !(data & SUB_RUNS));
	smallTo(SOUND);
	if (falls & SOUND_ASKS) {
		board.heard = 0;
		smallIrqOnce(SOUND);
	}
	smallHold(SOUND, !(data & SOUND_RUNS));
}

// Two colors of four bits a part, mixed in 1024 steps
static uint16_t blended(void) {
	int const step = board.blend[2] & 0x3FF;
	unsigned color = 0;
	for (unsigned mask = 0xF; mask < 0x1000; mask <<= 4) {
		int const from = board.blend[0] & mask, to = board.blend[1] & mask;
		color |= (unsigned) (from + ((to - from) * step >> 10)) & mask;
	}
	return (uint16_t) color;
}

static uint16_t mainRead(uint32_t address, uint16_t mask) {
	(void) mask;
	enum { ADC_READY = 0x08, HEARD = 0x10 };
	if (hw.chase && (address & 0xFFD000) == 0x100000) {
		return board.turned[address >> 13 & 1].ram[(address & 0xFFF) / 2];
	}
	switch (address & ~1u) {
	case 0x060006: return hw.chase ? 0 : blended();
	case 0x140010: return smallPort(IN0);
	case 0x140012:
		converterTo();
		return (uint16_t) ((smallPort(IN1) & ~(ADC_READY | (hw.chase ? HEARD : 0))) | (board.converter.ready ? 0 : ADC_READY) | (hw.chase && board.heard ? HEARD : 0));
	case 0x140014: return smallPort(SWITCHES_1);
	case 0x140016: return smallPort(SWITCHES_2);
	case 0x140020:
		converterTo();
		return adc0804Read(&board.converter);
	default: break;
	}
	return address >= 0x080000 && address < 0x080012 ? board.blitter[(address & 0x1F) / 2] : 0;
}

static void mainWrite(uint32_t address, uint16_t data, uint16_t mask);

static uint16_t peek(uint32_t address) {
	const uint8_t* const page = smallHw.bus68000[smallHw.slot[MAIN]].read[address >> 12 & 0xFFF];
	return page ? *(const uint16_t*) (const void*) (page + (address & 0xFFE)) : mainRead(address & 0xFFFFFE, 0xFFFF);
}

static void poke(uint32_t address, uint16_t data) {
	uint8_t* const page = smallHw.bus68000[smallHw.slot[MAIN]].write[address >> 12 & 0xFFF];
	if (page) {
		*(uint16_t*) (void*) (page + (address & 0xFFE)) = data;
	} else {
		mainWrite(address & 0xFFFFFE, data, 0xFFFF);
	}
}

// The 007641 (or the 007643 and 007645) copies words, or collects sprites by a list that has their depth and color beside each one's place. What is
// known of it is what the two programs do with it. That a list's end is marked, too, is a guess: nothing else writes a mark there.
static void blit(void) {
	enum { BY_LIST = 2, SPRITE = 16, DEPTH = 14, OWN_COLORS = 0x40 };
	const uint16_t* const r = board.blitter;
	uint32_t from = ((uint32_t) r[2] << 16 | r[3]) & ~1u, list = ((uint32_t) r[4] << 16 | r[5]) & ~1u, to = ((uint32_t) r[6] << 16 | r[7]) & ~1u;
	unsigned const words = r[8] & 0xFF, count = r[0] & 0xFF;
	if (r[0] >> 8 != BY_LIST) {
		for (unsigned i = 0; i < words; i++) {
			poke(to + 2 * i, peek(from + 2 * i));
		}
		return;
	}
	for (unsigned n = 0; n < count; n++, to += SPRITE, list += 4) {
		uint32_t const sprite = from + peek(list + 2);
		for (unsigned i = 0; i < words; i++) {
			poke(to + 2 * i, peek(sprite + 2 * i));
		}
		poke(to + DEPTH, (uint16_t) (peek(list) + (hw.chase ? 0 : OWN_COLORS)));
	}
	poke(to, 0xFFFF);
}

// The clouds of the first game come and go over 32 or 256 pictures. MAME takes that from a word of the program's own RAM, and says there when they
// have come; what does it on the board isn't known.
enum { CLOUD_STEPS = 16, CLOUD_LAST = CLOUD_STEPS * 32 - 1, CLOUDS_AT = 0x494 / 2 };

static void cloudsWrite(uint8_t data) {
	if ((data & 0x7F) == 0 && !board.cloudStep) {
		board.cloudStep = 1;
	} else if ((data & 0x7F) == 1 && !board.clouds) {
		board.cloudStep = -8, board.clouds = 1;
	}
}

static void mainWrite(uint32_t address, uint16_t data, uint16_t mask) {
	bool const low = mask & 0xFF;
	if (address >= 0x080000 && address < 0x080012) {
		unsigned const at = (address & 0x1F) / 2;
		board.blitter[at] = withMask(board.blitter[at], data, mask);
		if (at == 8 && (mask & 0xFF00)) {
			blit();
		}
		return;
	}
	if (!hw.chase && address >> 12 == 0x040) {
		unsigned const at = (address & 0xFFF) / 2;
		board.work[at] = withMask(board.work[at], data, mask);
		if (at == CLOUDS_AT && low) {
			cloudsWrite((uint8_t) data);
		}
		return;
	}
	if (hw.chase && address >= 0x100000 && address < 0x104000) {
		unsigned const which = address >> 13 & 1, at = (address & 0xFFF) / 2;
		uint8_t* const copy = (uint8_t*) (which ? board.text : board.maps);
		if (low && address & 0x1000) {
			k051316Write(&board.turned[which], at & 15, (uint8_t) data);
		} else if (low) {
			board.turned[which].ram[at] = copy[at] = (uint8_t) data;
		}
		return;
	}
	switch (address & ~1u) {
	case 0x060000: case 0x060002: case 0x060004:
		if (!hw.chase) {
			unsigned const at = (address & 7) / 2;
			board.blendStays = at == 2 ? (data & 0x2000) != 0 : board.blendStays;
			board.blend[at] = board.blendStays ? board.blend[at] : withMask(board.blend[at], data, mask);
		}
		break;
	case 0x140000:
		if (low) {
			smallTo(SOUND);
			board.latch = (uint8_t) data;
		}
		break;
	case 0x140002:
		if (low) {
			converterTo();
			board.choice = (uint8_t) data;
		}
		break;
	case 0x140004:
		if (low) {
			controlWrite((uint8_t) data);
		}
		break;
	case 0x140020:
		if (low) {
			converterTo();
			adc0804Start(&board.converter, (int64_t) smallCycles(MAIN), (int64_t) ADC0804_CLOCKS * MAIN_HERTZ / ADC_HERTZ);
		}
		break;
	default: break;
	}
}

static uint16_t subRead(uint32_t address, uint16_t mask) {
	(void) mask;
	return address >= 0x061000 && address < 0x061020 ? board.subMore[(address & 0x1F) / 2] : 0;
}

static void subWrite(uint32_t address, uint16_t data, uint16_t mask) {
	if (address >= 0x061000 && address < 0x061020) {
		board.subMore[(address & 0x1F) / 2] = withMask(board.subMore[(address & 0x1F) / 2], data, mask);
	}
}

static void line(unsigned n) {
	enum { TIMER_HERTZ = 496, STEP = 64 };
	if (n == smallHw.blank) {
		smallLevelOnce(MAIN, 4);
	} else if (!hw.chase && n % STEP == 0) {          // (where it comes from is a guess)
		smallLevelOnce(MAIN, 5);
	}
	board.timer += hw.chase ? TIMER_HERTZ * DOTS : 0;
	if (board.timer >= HERTZ) {
		board.timer -= HERTZ;
		smallFirqOnce(SOUND);
	}
}

// --- The sound sides: a Z80 with an FM chip and a 007232, and a 6809 with three 007232s ---

enum { FM, PCM };

static void volumeOut(unsigned port, uint8_t data) {
	(void) port;
	smallSoundVolume(PCM, 0, (uint8_t) ((data >> 4) * 0x11), 0);
	smallSoundVolume(PCM, 1, 0, (uint8_t) ((data & 15) * 0x11));
}

static uint8_t weclemanRead(uint16_t address) {
	if ((address & 0xFFF8) == 0x9000) {
		return k007452Read(&board.maths, address & 7);
	}
	if ((address & 0xFFF0) == 0xB000 && (address & 15) < 14) {
		return smallSoundRead(PCM, address & 15);
	}
	return address == 0xA000 ? board.latch : (address & 0xFFFE) == 0xC000 ? smallSoundRead(FM, address & 1) : 0;
}

static void weclemanWrite(uint16_t address, uint8_t data) {
	if ((address & 0xFFF8) == 0x9000) {
		k007452Write(&board.maths, address & 7, data);
	} else if ((address & 0xFFF0) == 0xB000 && (address & 15) < 14) {
		smallSoundWrite(PCM, address & 15, data);
	} else if ((address & 0xFFFE) == 0xC000) {
		smallSoundWrite(FM, address & 1, data);
	} else if (address == 0xF000) {
		smallSoundBanks(PCM, 0, ~data & 1);
	}
}

static uint8_t hotchaseRead(uint16_t address) {
	unsigned const chip = (address >> 12) - 1u;
	if (chip < 3 && (address & 0xFFF) < 14) {
		return smallSoundRead(chip, (address & 15) ^ 1);
	}
	return address == 0x6000 ? board.latch : 0;
}

static void hotchaseWrite(uint16_t address, uint8_t data) {
	unsigned const chip = (address >> 12) - 1u, n = address & 7;
	if (chip < 3 && (address & 0xFFF) < 14) {
		smallSoundWrite(chip, (address & 15) ^ 1, data);
	} else if (address == 0x7000) {
		board.heard = 1;
	} else if ((address & 0xFFF8) != 0x4000) {
		return;
	} else if (n < 6) {
		smallSoundVolume(n / 2, n & 1, (uint8_t) ((data & 15) * 8), (uint8_t) ((data >> 4) * 8));
	} else if (n == 6) {
		smallSoundBanks(0, data >> 1 & 1, data >> 3 & 1);
		smallSoundBanks(1, data >> 2 & 1, data >> 4 & 1);
	} else {
		smallSoundBanks(2, data & 7, data >> 3 & 7);
	}
}

// --- The sprites ---

struct Shape {
	int x, y, width, height;                          // on the screen
	int columns, rows;                                // of its dots
	const uint8_t* dots;
	unsigned color, depth;
	bool turnX, turnY, dark;                          // dark: its dots of number 10 are a shadow
};
enum { SHAPES = 0x100, SHADOW = 10 };

static unsigned shapesFind(struct Shape* to) {
	enum { WORDS = 8, END = 0xFFFF, TURN_Y = 0x200, TURN_X = 0x8000, DARK = 0x4000, BANK = 0x8000 };
	int const left = hw.chase ? -0xC0 : -0xB4, top = hw.chase ? 0 : 9;
	unsigned const banks = hw.chase ? 48 : 16;
	unsigned count = 0;
	for (const uint16_t* s = board.sprites; s < board.sprites + SHAPES * WORDS && s[0] != END; s += WORDS) {
		struct Shape* const f = &to[count];
		unsigned const bank = s[1] >> 10, columns = s[2] & 0xFF;
		int const y = s[0] & 0xFF, height = (s[0] >> 8) - y;
		if (height < 1 || bank == 0x3F || !columns) {
			continue;
		}
		*f = (struct Shape) { .x = (s[1] & 0x1FF) + left, .y = y + top, .height = height + 1, .columns = (int) columns * SPRITE_STEP, .color = s[7] & 0xFF,
			.depth = s[7] >> 8, .turnX = s[3] & TURN_X, .turnY = s[1] & TURN_Y, .dark = s[2] & DARK };
		int64_t const at = ((int64_t) ((hw.chase ? bank % banks : bank / 2 % banks) * BANK + (s[3] & 0x7FFF)) + (f->turnX ? 1 - (int) columns : 0)) * SPRITE_STEP;
		int const shrinkX = s[4] & 0xFF, shrinkY = s[4] >> 8;
		if (shrinkY >= 0x80 || shrinkX >= 0x80) {     // (six bits each are known, up to half the size)
			continue;
		}
		f->rows = height * 0x80 / (0x80 - shrinkY);
		f->width = f->columns - f->columns * shrinkX / 0x80;
		if (at < 0 || at + (int64_t) f->columns * f->rows - 1 >= (int64_t) hw.shapes->size) {
			continue;
		}
		f->dots = hw.shapes->data + at;
		count++;
	}
	return count;
}

// Where its first line or column is on the screen, the one that no longer counts, and how much of it is left out before the first. MAME loses the
// last of the screen's lines and columns, and what begins beyond its lower edge and is drawn from below begins anywhere.
struct Span {
	int from, to, step, skipped;
};
static struct Span spanOf(int at, int size, bool turned, int first, int last, bool vertical) {
	struct Span s = { at, at + size, turned ? -1 : 1, 0 };
	int const end = last + !arcMameLike;
	int const low = at < first ? first : at, high = at + size > end ? end : at + size;
	if (turned) {
		s.skipped = at + size > end ? vertical && arcMameLike ? last : at + size - end : 0;
		s.from = high - 1, s.to = low - 1;
	} else {
		s.skipped = low - at;
		s.from = low, s.to = high;
	}
	if (low >= high) {
		s.to = s.from;
	}
	return s;
}

// put: a dot, whose number is never 0
static void shapeDraw(const struct Shape* f, int left, int top, void (*put)(const struct Shape* f, int x, int y, unsigned dot)) {
	enum { PLACES = 20 };
	// It begins one dot before its place, or ends one after it when it is turned. (MAME forgets that for those that the left edge cuts.)
	int const x0 = f->x + (arcMameLike ? 0 : f->turnX ? 1 : -1);
	struct Span const down = spanOf(f->y, f->height, f->turnY, top, top + HEIGHT - 1, true);
	struct Span across = spanOf(x0, f->width, f->turnX, left, left + WIDTH - 1, false);
	if (across.from == across.to || down.from == down.to || f->width < 1) {
		return;
	}
	int64_t const stepY = ((int64_t) f->rows << PLACES) / f->height, stepX = ((int64_t) f->columns << PLACES) / f->width;
	int64_t placeY = stepY * down.skipped + (1 << (PLACES - 1));
	if (arcMameLike && across.from > left) {
		across.from -= across.step, across.to -= across.step;
	}
	const uint8_t* const end = hw.shapes->data + hw.shapes->size;
	for (int y = down.from; y != down.to; y += down.step, placeY += stepY) {
		const uint8_t* const dots = f->dots + (placeY >> PLACES) * f->columns;
		int64_t place = stepX * across.skipped;
		if (dots >= end - f->columns) {
			break;
		}
		for (int x = across.from; x != across.to; x += across.step, place += stepX) {
			unsigned const dot = dots[place >> PLACES];
			if (dot && x < left + WIDTH) {
				put(f, x - left, y - top, dot);
			}
		}
	}
}

// --- The first game's picture ---

static uint32_t (*wide)[WIDTH];                       // the picture
static uint32_t inks[0x800];

static void weclemanPut(const struct Shape* f, int x, int y, unsigned dot) {
	uint32_t* const to = &wide[y][x];
	*to = f->dark && dot == SHADOW ? *to >> 1 & 0x7F7F7F : inks[(f->color << 4 | dot) & 0x7FF];
}

static unsigned tileColor(unsigned tile) {
	return ((tile >> 5 & 0x78) + (tile >> 12)) * 8;
}

// A line of a map of `columns` tiles whose words `at` gives, from its dot x on
static void rowDraw(uint32_t* to, unsigned x, unsigned y, unsigned columns, uint16_t (*at)(unsigned column, unsigned row)) {
	unsigned column = x / 8;
	for (int left = -(int) (x % 8); left < WIDTH; left += 8, column++) {
		unsigned const tile = at(column % columns, y / 8), color = tileColor(tile);
		const uint8_t* const dots = hw.tiles + (tile & 0xFFF) * 64 + y % 8 * 8;
		uint64_t eight;
		memcpy(&eight, dots, sizeof(eight));
		if (!eight) {                                 // (many are clear)
			continue;
		}
		for (int i = left < 0 ? -left : 0; i < 8 && left + i < WIDTH; i++) {
			if (dots[i]) {
				to[left + i] = inks[color + dots[i]];
			}
		}
	}
}

static uint16_t textAt(unsigned column, unsigned row) {
	return board.text[row * 64 + column];
}

static uint16_t pagedAt(unsigned pages, unsigned column, unsigned row) {
	static const uint8_t shifts[4] = { 4, 0, 12, 8 };
	unsigned const page = pages >> shifts[column / 64 + row / 32 * 2] & 3;
	return board.maps[page * 0x800 + row % 32 * 64 + column % 64];
}

static uint16_t backAt(unsigned column, unsigned row) {
	return pagedAt(board.text[0xEFE / 2], column, row);
}

static uint16_t frontAt(unsigned column, unsigned row) {
	uint16_t const tile = pagedAt(board.text[0xEFC / 2], column, row);
	return tile && tile != 0xFFFF ? tile : 0x20;
}

static void backdropDraw(void) {                      // lines of one color, where there is no road
	for (unsigned y = 0; y < HEIGHT; y++) {
		if (board.road[y] >> 8 == 2) {
			uint32_t const color = inks[0x7F0 + (board.road[0x200 + y] & 15)];
			for (unsigned x = 0; x < WIDTH; x++) {
				wide[y][x] = color;
			}
		}
	}
}

// The curbs stand up: they cover some of the lines further away, up to 5 of them for the inner ones and 7 for the outer
static void roadDraw(void) {
	static const uint16_t colors[3][2][8] = {
		{ { 0x3F1, 0x3F3, 0x3F5, 0x3FD, 0x3FD, 0x3FB, 0x3FD, 0x7FF }, { 0x3F0, 0x3F2, 0x3F4, 0x3FC, 0x3FC, 0x3FB, 0x3FC, 0x7FE } },
		{ { 0, 0, 0, 0x3F9, 0x3F9 }, { 0, 0, 0, 0x3F8, 0x3F8 } },
		{ { 0, 0, 0, 0x3F7 }, { 0, 0, 0, 0x3F6 } },
	};
	enum { LEFT = 0x18 - 0xE00, INNER = 5, OUTER = 7, BESIDE = 7 };
	for (unsigned y = 0; y < HEIGHT; y++) {
		unsigned const number = board.road[y] & 0xFF, inner = number * INNER >> 8, outer = number * OUTER >> 8, set = board.road[0x200 + y] & 1;
		if (board.road[y] >> 8 != 4) {
			continue;
		}
		const uint8_t* const dots = hw.roads + number * ROAD_DOTS;
		for (int x = 0; x < WIDTH; x++) {
			int const at = board.road[0x100 + y] + LEFT + x;
			unsigned const dot = at >= 0 && at < ROAD_DOTS ? dots[at] : BESIDE;
			wide[y][x] = inks[colors[0][set][dot]];
			if (colors[1][set][dot] && y >= inner) {
				wide[y - inner][x] = inks[colors[1][set][dot]];
			}
			if (colors[2][set][dot] && y >= outer) {
				wide[y - outer][x] = inks[colors[2][set][dot]];
			}
		}
	}
}

static uint32_t mixed(uint32_t under, uint32_t over, int part) {  // part: of 32, how much of what is under stays
	uint32_t sum = 0;
	for (unsigned shift = 3; shift < 24; shift += 8) {
		int const u = under >> shift & 31, o = over >> shift & 31;
		// (MAME counts from what is under, and not from the clouds, which are then lighter than either)
		unsigned const mix = (unsigned) (((u - o) * part >> 5) + (arcMameLike ? u : o)) & 31;
		sum |= (mix << 3 | mix >> 2) << (shift - 3);
	}
	return sum;
}

static void cloudsDraw(void) {
	enum { ROWS = 20, COLUMNS = 64, FROM = 0x1800, RIGHT = 8 };
	unsigned const left = board.text[0xFEE / 2] + 0xB0u, top = board.text[0xF26 / 2], part = (unsigned) board.cloudBlend / CLOUD_STEPS;
	int const last = ROWS * 8 - (int) (top % 8), first = RIGHT - (int) (left % 8);
	for (int y = 0; y < last && y < HEIGHT; y++) {
		unsigned const line = (top + (unsigned) y) & 0xFF;
		for (int x = first; x < WIDTH; x++) {
			unsigned const at = (left + (unsigned) (x - RIGHT)) & 0x1FF, tile = board.maps[FROM + line / 8 * COLUMNS + at / 8];
			uint32_t const color = inks[tileColor(tile) + hw.tiles[(tile & 0xFFF) * 64 + line % 8 * 8 + at % 8]];
			wide[y][x] = part ? mixed(wide[y][x], color, (int) part) : color;
		}
	}
}

static void cloudsMove(void) {
	board.cloudBlend = (int16_t) (board.cloudBlend + board.cloudStep);
	if (board.cloudBlend < 0) {
		board.cloudBlend = 0, board.cloudStep = 0;
		board.work[CLOUDS_AT] |= 1;
	} else if (board.cloudBlend > CLOUD_LAST) {
		board.cloudBlend = CLOUD_LAST, board.cloudStep = 0, board.clouds = 0;
	}
}

static void inksMake(void) {
	for (unsigned i = 0; i < 0x800; i++) {
		uint16_t const color = board.colors[i];
		inks[i] = (color & 15) * 0x110000u | (color >> 4 & 15) * 0x1100u | (color >> 8 & 15) * 0x11u;
	}
	inks[0x27] = inks[0x24];                          // (without it the list of the best has marks between its letters: why, isn't known)
	if (board.clouds) {
		inks[0x00] = inks[0x40] = inks[0x200] = inks[0x205];
	}
}

static void shapesDraw(int left, int top, void (*put)(const struct Shape* f, int x, int y, unsigned dot)) {
	static struct Shape shapes[SHAPES];
	unsigned const count = shapesFind(shapes);
	uint8_t order[SHAPES];
	for (unsigned i = 0; i < count; i++) {
		order[i] = (uint8_t) i;
	}
	// The first game's have a depth: the lowest first, and of equal ones the last. (MAME looks for the next of equal ones by a number that is too old
	// after it has found a lower one.)
	for (unsigned i = 0; !hw.chase && i + 1 < count; i++) {
		unsigned next = i, highest = order[i];
		for (unsigned k = i + 1; k < count; k++) {
			unsigned const a = shapes[order[next]].depth, b = shapes[order[k]].depth;
			if (a > b) {
				next = k, highest = arcMameLike ? highest : order[k];
			} else if (a == b && highest <= order[k]) {
				next = k, highest = order[k];
			}
		}
		uint8_t const first = order[next];
		order[next] = order[i], order[i] = first;
	}
	for (unsigned i = 0; i < count; i++) {
		shapeDraw(&shapes[order[i]], left, top, put);
	}
}

static void weclemanPaint(uint32_t* to) {
	enum { LEFT = 0xB0, TEXT_LEFT = 176, HIGH = 0x1FF, ROWS_AT = 0xF80 / 2 };
	bool const on = board.control & SHOWN;
	wide = (uint32_t (*)[WIDTH]) (void*) to;
	inksMake();
	memset(to, 0, sizeof(wide[0]) * HEIGHT);
	if (on) {
		backdropDraw();
		for (unsigned y = 0; y < HEIGHT; y++) {
			rowDraw(wide[y], (board.text[ROWS_AT + y / 8 * 2 + 1] + LEFT) & 0x3FFu, (y + board.text[0xF26 / 2]) & HIGH, 128, backAt);
		}
	}
	if (board.clouds) {
		if (on) {
			cloudsDraw();
		}
		cloudsMove();
	}
	if (on) {
		for (unsigned y = 0; y < HEIGHT; y++) {
			rowDraw(wide[y], (board.text[ROWS_AT + y / 8 * 2] + LEFT) & 0x3FFu, (y + board.text[0xF24 / 2]) & HIGH, 128, frontAt);
		}
		roadDraw();
		shapesDraw(8, 8, weclemanPut);
		for (unsigned y = 0; y < HEIGHT; y++) {
			rowDraw(wide[y], TEXT_LEFT, y, 64, textAt);
		}
	}
}

// --- The second game's ---

enum { NOTHING = 0x800 };                             // the color of what nothing is drawn on, which no shadow reaches
static struct KonamiPicture* picture;

static void hotchasePut(const struct Shape* f, int x, int y, unsigned dot) {
	uint16_t* const to = picture->dots + y * WIDTH + x;
	if (!f->dark || dot != SHADOW) {
		*to = (uint16_t) ((f->color & 0x7F) << 4 | dot | (f->color & 0x80 ? KONAMI_DARK : 0));
	} else if (*to != NOTHING) {
		*to |= KONAMI_DARK;
	}
}

static void hotchaseShow(struct KonamiPicture* p) {
	enum { LEFT = 352, ROUND = 2 * ROAD_DOTS - 1, ROAD_COLORS = 0x700 };
	konamiPictureFill(p, NOTHING);
	if (!(board.control & SHOWN)) {
		return;
	}
	k051316Draw(&board.turned[0], &hw.turned[0], p, K051316_SEEN, 0);
	for (unsigned y = 0; y < HEIGHT; y++) {
		uint32_t const how = (uint32_t) board.road[2 * y] << 16 | board.road[2 * y + 1];
		const uint8_t* const dots = hw.roads + (how & 0x1FF) * ROAD_DOTS;
		unsigned const color = ROAD_COLORS + (how >> 20 & 15) * 16, left = (how >> 10 & 0x1FF) * 2 + LEFT;
		for (unsigned x = 0; x < WIDTH; x++) {
			uint8_t const dot = dots[((x + left) & ROUND) / 2];
			p->dots[y * WIDTH + x] = dot ? (uint16_t) (color + dot) : p->dots[y * WIDTH + x];
		}
	}
	picture = p;
	shapesDraw(0, 0, hotchasePut);
	k051316Draw(&board.turned[1], &hw.turned[1], p, K051316_SEEN, 0);
}

static uint32_t five(unsigned level) {
	return level << 3 | level >> 2;
}

static void hotchaseColors(uint32_t* to) {
	for (unsigned i = 0; i < 0x800; i++) {
		unsigned const c = board.colors[i];
		unsigned const red = (c << 1 & 0x1E) | (c >> 12 & 1), green = (c >> 3 & 0x1E) | (c >> 13 & 1), blue = (c >> 7 & 0x1E) | (c >> 14 & 1);
		to[i] = five(red) << 16 | five(green) << 8 | five(blue);
		smallHw.dark[i] = five(red / 2) / 2 << 16 | five(green / 2) / 2 << 8 | five(blue / 2) / 2;
	}
	to[NOTHING] = 0;
}

static void backCell(struct K051316Cell* c) {
	c->code |= (c->color & 3) << 8, c->color >>= 2;
}

static void frontCell(struct K051316Cell* c) {
	c->color = (c->color & 0x3F) << 1 | (c->code >> 7 & 1);
}

// --- Loading ---

// The first game's ROMs have their address lines mixed up: wires[n] says which one of the board's is the ROMs' line n
static bool wiresUndo(struct ArcMemory* m, const uint8_t wires[21]) {
	uint8_t* const old = malloc(m->size);
	if (!old) {
		return false;
	}
	memcpy(old, m->data, m->size);
	for (size_t i = 0; i < m->size; i++) {
		size_t from = i >> 21 << 21;
		for (unsigned bit = 0; bit < 21; bit++) {
			from |= (i >> wires[bit] & 1) << bit;
		}
		m->data[i] = from < m->size ? old[from] : 0;
	}
	free(old);
	return true;
}

static uint8_t without15(uint8_t dots) {              // number 15 is clear, as 0 is
	uint8_t const left = (dots & 0xF0) == 0xF0 ? 0 : dots & 0xF0, right = (dots & 0x0F) == 0x0F ? 0 : dots & 0x0F;
	return left | right;
}

static bool weclemanShapes(struct ArcMemory* m) {
	static const uint8_t wires[21] = { 2, 3, 12, 5, 13, 11, 10, 15, 8, 7, 4, 6, 16, 9, 14, 17, 18, 19, 20, 1, 0 };
	for (size_t i = 0; i < m->size; i++) {
		uint8_t const b = m->data[i];
		uint8_t turned = b & 0x80;
		for (unsigned bit = 0; bit < 7; bit++) {
			turned |= (uint8_t) ((b >> bit & 1) << (6 - bit));
		}
		m->data[i] = turned;
	}
	if (!wiresUndo(m, wires)) {
		return false;
	}
	for (size_t i = m->size / 2; i-- > 0;) {
		uint8_t const dots = without15(m->data[i]);
		m->data[2 * i + 1] = dots & 15, m->data[2 * i] = dots >> 4;
	}
	return true;
}

static bool hotchaseShapes(struct ArcMemory* m) {     // two bytes from each half of a megabyte in turn
	enum { BANK = 0x100000 };
	uint8_t* const old = malloc(BANK);
	if (!old) {
		return false;
	}
	for (size_t bank = m->size / (2 * BANK); bank-- > 0;) {
		uint8_t* to = m->data + 2 * bank * BANK;
		memcpy(old, m->data + bank * BANK, BANK);
		for (size_t i = 0; i < BANK / 2; i += 2) {
			for (unsigned k = 0; k < 4; k++) {
				uint8_t const dots = without15(old[(k & 2 ? BANK / 2 : 0) + i + (k & 1)]);
				*to++ = dots >> 4, *to++ = dots & 15;
			}
		}
	}
	free(old);
	return true;
}

// Three planes of single bits, the left dot in the highest one and the others from the lowest on
static uint8_t planesDot(const uint8_t* highest, const uint8_t* middle, const uint8_t* lowest, unsigned at) {
	unsigned const bit = (at + 7) % 8;
	return (uint8_t) ((highest[at / 8] >> bit & 1) << 2 | (middle[at / 8] >> bit & 1) << 1 | (lowest[at / 8] >> bit & 1));
}

static bool weclemanLoad(void) {
	static const uint8_t tilesWires[21] = { 0, 1, 10, 3, 11, 9, 8, 13, 6, 5, 2, 4, 14, 7, 12, 15, 16, 17, 18, 19, 20 };
	static const uint8_t roadWires[21] = { 0, 1, 10, 3, 11, 9, 8, 13, 6, 5, 2, 4, 12, 7, 14, 15, 16, 17, 18, 19, 20 };
	enum { PLANE = 0x8000, ROAD_PLANE = 0x4000, STRAY = 0xACA * 64 + 7 };
	struct ArcMemory* const tiles = arcMemory("layers");
	struct ArcMemory* const road = arcMemory("road");
	if (!tiles || tiles->size < 3 * PLANE || !road || road->size < 3 * ROAD_PLANE || !wiresUndo(tiles, tilesWires) || !wiresUndo(road, roadWires)) {
		return false;
	}
	for (unsigned i = 0; i < TILES * 64; i++) {
		hw.tiles[i] = planesDot(tiles->data, tiles->data + PLANE, tiles->data + 2 * PLANE, i);
	}
	hw.tiles[STRAY] = arcMameLike ? 0 : hw.tiles[STRAY];  // (MAME takes a dot out that it sees in the sky)
	for (unsigned i = 0; i < 0x100 * ROAD_DOTS; i++) {
		hw.roads[i] = planesDot(road->data + 2 * ROAD_PLANE, road->data + ROAD_PLANE, road->data, i);
	}
	return true;
}

static bool hotchaseLoad(void) {
	const struct ArcMemory* const road = arcMemory("road");
	if (!road || road->size < ROAD_LINES * ROAD_DOTS / 2) {
		return false;
	}
	for (unsigned i = 0; i < ROAD_LINES * ROAD_DOTS; i++) {
		hw.roads[i] = road->data[i / 2] >> (i & 1 ? 0 : 4) & 15;
	}
	for (unsigned i = 0; i < 2; i++) {
		hw.turned[i].bits = 4, hw.turned[i].right = 8, hw.turned[i].down = -16;
		hw.turned[i].cell = i ? frontCell : backCell;
		if (!k051316Load(&hw.turned[i], i ? "k051316_2" : "k051316_1")) {
			return false;
		}
	}
	return true;
}

static void mainMap(void) {
	smallMap16(MAIN, 0x000000, 0x03FFFF, smallRom(MAIN, 0, 0x40000), NULL);
	if (hw.chase) {
		smallMap16(MAIN, 0x040000, 0x041FFF, board.more, board.more);
		smallMap16(MAIN, 0x060000, 0x063FFF, board.work, board.work);
		smallMap16(MAIN, 0x120000, 0x123FFF, board.shared, board.shared);
	} else {
		smallMap16(MAIN, 0x040000, 0x043FFF, board.work, board.work);
		smallMap16(MAIN, 0x040000, 0x040FFF, board.work, NULL);
		smallMap16(MAIN, 0x100000, 0x103FFF, board.maps, board.maps);
		smallMap16(MAIN, 0x108000, 0x108FFF, board.text, board.text);
		smallMap16(MAIN, 0x124000, 0x127FFF, board.shared, board.shared);
	}
	smallMap16(MAIN, 0x110000, hw.chase ? 0x111FFF : 0x110FFF, board.colors, board.colors);
	smallMap16(MAIN, 0x130000, 0x130FFF, board.sprites, board.sprites);
}

static void subMap(void) {
	if (hw.chase) {
		smallMap16(SUB, 0x000000, 0x01FFFF, smallRom(SUB, 0, 0x20000), NULL);
		smallMap16(SUB, 0x020000, 0x020FFF, board.road, board.road);
		smallMap16(SUB, 0x040000, 0x043FFF, board.shared, board.shared);
		smallMap16(SUB, 0x060000, 0x060FFF, board.subWork, board.subWork);
	} else {
		smallMap16(SUB, 0x000000, 0x00FFFF, smallRom(SUB, 0, 0x10000), NULL);
		smallMap16(SUB, 0x060000, 0x060FFF, board.road, board.road);
		smallMap16(SUB, 0x070000, 0x073FFF, board.shared, board.shared);
	}
}

static bool boardLoad(void) {
	uint8_t* const ram = small.ram;
	struct ArcMemory* const shapes = arcMemory("sprites");
	hw.chase = !strcmp(smallHw.machine->name, "hotchase");
	hw.shapes = shapes;
	const uint8_t* const program = smallRom(SOUND, hw.chase ? 0x8000 : 0, 0x8000);
	bool const programs = smallRom(MAIN, 0, 0x40000) && smallRom(SUB, 0, hw.chase ? 0x20000 : 0x10000) && program;
	if (!programs || !shapes || !(hw.chase ? hotchaseShapes(shapes) && hotchaseLoad() : weclemanShapes(shapes) && weclemanLoad())) {
		return false;
	}
	mainMap();
	subMap();
	if (hw.chase) {
		smallMap(SOUND, 0x0000, 0x07FF, ram, ram);
		smallMap(SOUND, 0x8000, 0xFFFF, program, NULL);
	} else {
		smallMap(SOUND, 0x0000, 0x7FFF, program, NULL);
		smallMap(SOUND, 0x8000, 0x83FF, ram, ram);
	}
	arcStatePart(&board, sizeof(board), NULL);
	arcWork = (struct ArcWork) { ARC_BIG(board.work), sizeof(board.work), hw.chase ? 0x060000 : 0x040000 };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) board.work, sizeof(board.work), 0 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.shared, sizeof(board.shared), 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.road, sizeof(board.road), 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.sprites, sizeof(board.sprites), 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.colors, sizeof(board.colors), 0 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.maps, sizeof(board.maps), 0 };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) board.text, sizeof(board.text), 0 };
	return true;
}

static void unload(void) {
	k051316Free(&hw.turned[0]);
	k051316Free(&hw.turned[1]);
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.cloudBlend = CLOUD_LAST;
	for (unsigned i = 0; i < 2; i++) {
		k051316Power(&board.turned[i]);
	}
	board.turned[0].endless = 1;
}

static void reset(void) {
	board.control = 0;
	if (hw.chase) {
		memset(board.colors, 0xFF, sizeof(board.colors));  // (a photo of the test's first picture shows a colorful one: what it is made of isn't known)
	} else {
		smallSoundBanks(PCM, 0, 1);
	}
	if (!arcMameLike) {                               // the register's outputs are all low then, and two of them are the others' resets
		smallHold(SUB, true);
		smallHold(SOUND, true);
	}
}

static void loaded(void) {
	board.converter.busy &= 1, board.converter.ready &= 1;
	board.cloudBlend = board.cloudBlend < 0 || board.cloudBlend > CLOUD_LAST ? CLOUD_LAST : board.cloudBlend;
	board.cloudStep = board.cloudStep > 0 ? 1 : board.cloudStep < 0 ? -8 : 0;
	board.timer %= HERTZ;
}

// --- The machines ---

#define VOICES(tag, two) { .kind = SMALL_S_PCM, .hertz = SOUND_HERTZ, .gain = 0.2, .rom = tag, .sides = two }
static const struct SmallChip weclemanChips[] = {
	{ .kind = SMALL_S_OPM, .hertz = FM_HERTZ, .gain = 0.85, .sides = true },
	{ .kind = SMALL_S_PCM, .hertz = SOUND_HERTZ, .gain = 0.2, .rom = "k007232_1", .out = volumeOut }, { .kind = SMALL_S_END },
};
static const struct SmallChip hotchaseChips[] = { VOICES("k007232_1", true), VOICES("k007232_2", true), VOICES("k007232_3", true), { .kind = SMALL_S_END } };

#define MACHINE .hertz = HERTZ, .lines = LINES, .width = WIDTH, .seen = HEIGHT, .ram = SOUND_RAM, .load = boardLoad, .unload = unload, .power = power, \
	.reset = reset, .line = line, .loaded = loaded
#define TWO(readSub, writeSub) { .kind = SMALL_68000, .hertz = MAIN_HERTZ, .rom = "maincpu", .read16 = mainRead, .write16 = mainWrite }, \
	[SUB] = { .kind = SMALL_68000, .hertz = MAIN_HERTZ, .rom = "sub", .read16 = readSub, .write16 = writeSub }

static const struct SmallMachine machines[] = {
	{ .name = "wecleman", MACHINE, .left = 8, .first = 8, .chips = weclemanChips, .paint = weclemanPaint,
		.ports = { "IN0", "IN1", "DSWA", "DSWB", "ACCEL", "STEER" },
		.cpus = { TWO(NULL, NULL), [SOUND] = { .kind = SMALL_Z80, .hertz = SOUND_HERTZ, .rom = "audiocpu", .read = weclemanRead, .write = weclemanWrite } } },
	{ .name = "hotchase", MACHINE, .chips = hotchaseChips, .colors = hotchaseColors, .show = hotchaseShow,
		.ports = { "IN0", "IN1", "DSW2", "DSW1", "ACCEL", "STEER" },
		.cpus = { TWO(subRead, subWrite),
			[SOUND] = { .kind = SMALL_6809, .hertz = SOUND_HERTZ / 2, .rom = "audiocpu", .read = hotchaseRead, .write = hotchaseWrite } } },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard weclemanBoard = { "Konami wecleman", load, smallUnload, smallPower, smallFrame, smallMode };
