/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/atarirle.cpp (BSD-3-Clause). */

#include "atarirle.h"

#include <stdlib.h>
#include <string.h>

enum Control { GOES = 1, CLEARS = 2, SECOND = 4 };
enum { SUM_WORDS = 0x10000, SUMS = 256, MOST_ROWS = 1024, MOST_WORDS = 0x8000, OWN_SIZE = 12, KINDS = 5 };

struct Picture {
	const uint16_t* rows;                    // each: how many words of runs, and these; NULL if there is nothing
	const uint16_t* runs;                    // what a byte stands for: how many dots, in the upper byte, and of what color
	int32_t width, height;
	int16_t x, y;                            // where the point of it is that has the object's place
};
struct Part {
	uint8_t word, shift;
	uint16_t mask;
};
static struct AtariRle* r;
static struct {
	const struct AtariRleWiring* w;
	uint16_t* rom;
	uint16_t* list;
	struct Picture* pictures;
	uint32_t count;
	uint16_t sums[SUMS];
	struct Part picture, color, x, y, size, flipX, order, priority, effect;
} hw;
static uint16_t runs[KINDS][256];

static struct Part part(const uint16_t* words) {
	struct Part p = { 0, 0, 0 };
	for (unsigned i = 0; i < ATARI_RLE_WORDS; i++) {
		if (words[i]) {
			p = (struct Part) { (uint8_t) i, (uint8_t) __builtin_ctz(words[i]), (uint16_t) (words[i] >> __builtin_ctz(words[i])) };
		}
	}
	return p;
}
static unsigned take(const uint16_t* words, struct Part p) {
	return words[p.word] >> p.shift & p.mask;
}
static int place(const uint16_t* words, struct Part p) {  // one that may be negative
	int const at = (int) take(words, p);
	return at & (p.mask + 1) >> 1 ? at - (p.mask + 1) : at;
}

// --- Its ROMs ---

static uint16_t run(unsigned byte, unsigned bits) {  // so many bits of a color, and above them how many dots more than one
	return (uint16_t) (((byte >> bits) + 1) << 8 | (byte & ((1u << bits) - 1)));
}
static void runsMake(void) {                 // (where two kinds of bytes are mixed, those without a color are longer)
	for (unsigned i = 0; i < 256; i++) {
		runs[0][i] = run(i, 4);
		runs[1][i] = run(i, i & 15 ? 5 : 4);
		runs[2][i] = run(i, 5);
		runs[3][i] = run(i, i & 15 ? 6 : 4);
		runs[4][i] = run(i, 6);
	}
}

static void pictureMake(uint32_t which, uint32_t size) {
	static const uint8_t kinds[8] = { 0, 1, 2, 2, 3, 4, 3, 4 };
	const uint16_t* const head = hw.rom + which * 4;
	uint32_t const from = (head[2] & 0xFFu) << 16 | head[3];
	struct Picture* const p = &hw.pictures[which];
	*p = (struct Picture) { .runs = runs[kinds[head[2] >> 8 & 7]], .x = (int16_t) head[0], .y = (int16_t) head[1] };
	if (from < which * 4 || from >= size) {
		return;
	}
	p->rows = hw.rom + from;
	uint32_t at = from;
	for (; p->height < MOST_ROWS && at < size; p->height++) {
		if (hw.rom[at] & 0x8000) {           // (some rows have this word turned over)
			hw.rom[at] ^= 0xFFFF;
		}
		int32_t width = 0;
		uint32_t words = hw.rom[at++];
		if (!words) {
			break;
		}
		for (; words && at < size; words--, at++) {
			width += (p->runs[hw.rom[at] & 0xFF] >> 8) + (p->runs[hw.rom[at] >> 8] >> 8);
		}
		p->width = width > p->width ? width : p->width;
	}
}

bool atariRleLoad(struct AtariRle* own, const struct AtariRleWiring* w, const char* tag, uint16_t* list) {
	const struct ArcMemory* const from = arcMemory(tag);
	memset(&hw, 0, sizeof(hw));
	r = own, hw.w = w, hw.list = list;
	if (!from || from->size < 8) {
		return false;
	}
	uint32_t const size = (uint32_t) from->size / 2;
	hw.rom = calloc((size_t) size + MOST_WORDS, 2);  // (a row that has no end reads zeros)
	if (!hw.rom) {
		return false;
	}
	for (uint32_t i = 0; i < size; i++) {
		hw.rom[i] = (uint16_t) (from->data[2 * i] << 8 | from->data[2 * i + 1]);
	}
	for (uint32_t i = 0; i < size / SUM_WORDS * SUM_WORDS && i / SUM_WORDS < SUMS; i++) {
		hw.sums[i / SUM_WORDS] = (uint16_t) (hw.sums[i / SUM_WORDS] + hw.rom[i]);
	}
	runsMake();
	uint32_t end = size;                     // of the pictures' heads, which are before all rows
	for (uint32_t i = 0; i + 3 < end; i += 4) {
		uint32_t const rows = (hw.rom[i + 2] & 0xFFu) << 16 | hw.rom[i + 3];
		end = rows > i && rows < end ? rows : end;
	}
	hw.count = end / 4;
	hw.pictures = calloc(hw.count ? hw.count : 1, sizeof(hw.pictures[0]));
	if (!hw.pictures) {
		return false;
	}
	for (uint32_t i = 0; i < hw.count; i++) {
		pictureMake(i, size);
	}
	hw.picture = part(w->picture), hw.color = part(w->color), hw.x = part(w->x), hw.y = part(w->y), hw.size = part(w->size);
	hw.flipX = part(w->flipX), hw.order = part(w->order), hw.priority = part(w->priority), hw.effect = part(w->effect);
	return true;
}
void atariRleUnload(void) {
	free(hw.rom);
	free(hw.pictures);
	memset(&hw, 0, sizeof(hw));
}

// --- Drawing ---

static void pictureDraw(uint16_t* dots, const struct Picture* p, unsigned color, bool flip, int x, int y, int size) {
	int64_t const wide = (((int64_t) size * p->width << (16 - OWN_SIZE)) + 0x7FFF) >> 16, high = (((int64_t) size * p->height << (16 - OWN_SIZE)) + 0x7FFF) >> 16;
	int const width = wide ? (int) wide : 1, height = high ? (int) high : 1, left = hw.w->left, right = hw.w->right;
	int const across = (int) (((int64_t) p->width << 16) / width), down = (int) (((int64_t) p->height << 16) / height);
	int const lastX = x + width - 1, lastY = y + height - 1 < ATARI_RLE_HEIGHT ? y + height - 1 : ATARI_RLE_HEIGHT - 1;
	if (!across || x > right || lastX < left || y >= ATARI_RLE_HEIGHT || lastY < 0) {
		return;
	}
	int64_t from = down / 2 + (y < 0 ? -(int64_t) y * down : 0);
	const uint16_t* row = p->rows;
	int now = 0;
	for (int atY = y < 0 ? 0 : y; atY <= lastY; atY++, from += down) {
		for (; now < (int) (from >> 16); now++) {
			row += 1 + *row;
		}
		const uint16_t* word = row + 1;
		uint16_t* const line = dots + atY * ATARI_RLE_WIDTH;
		int64_t at = across / 2, end = 0;
		int atX = flip ? lastX : x;
		for (unsigned n = 2u * *row; n; n--) {  // (two runs in a word, that in the lower byte first)
			uint16_t const one = p->runs[n & 1 ? *word++ >> 8 : *word & 0xFF];
			unsigned const dot = one & 0xFF;
			end += (int64_t) (one >> 8) << 16;
			for (; at < end; at += across, atX += flip ? -1 : 1) {
				if (dot && atX >= left && atX <= right) {
					line[atX] = (uint16_t) (color + dot);
				}
			}
		}
	}
}

static void allDraw(void) {
	int16_t first[ATARI_RLE_OBJECTS], next[ATARI_RLE_OBJECTS];
	memset(first, 0xFF, sizeof(first));
	for (unsigned i = 0; i < ATARI_RLE_OBJECTS; i++) {  // (of those with the same order the last one comes first)
		unsigned const order = take(hw.list + i * ATARI_RLE_WORDS, hw.order) & 0xFF;
		next[i] = first[order], first[order] = (int16_t) i;
	}
	for (unsigned order = 1; order < ATARI_RLE_OBJECTS; order++) {
		for (int i = first[order]; i >= 0; i = next[i]) {
			const uint16_t* const object = hw.list + i * ATARI_RLE_WORDS;
			int const size = (int) take(object, hw.size);
			unsigned const which = take(object, hw.picture);
			if (!size || which >= hw.count || !hw.pictures[which].rows) {
				continue;
			}
			const struct Picture* const p = &hw.pictures[which];
			bool const flip = take(object, hw.flipX);
			int const own = (int) ((int64_t) size * p->x >> OWN_SIZE);
			int const x = place(object, hw.x) + hw.w->left - (flip ? (int) ((int64_t) size * p->width >> OWN_SIZE) - own : own);
			int const y = place(object, hw.y) - (int) ((int64_t) size * p->y >> OWN_SIZE);
			unsigned const color = hw.w->colors + (take(object, hw.color) << 4) + (take(object, hw.priority) << ATARI_PRIORITY), hidden = r->control & SECOND ? 0 : 1;
			pictureDraw(hw.w->effects && take(object, hw.effect) ? hw.w->effects[hidden] : r->dots[hidden], p, color, flip, x, y, size);
		}
	}
}

// --- What the program does to it ---

static void clearTo(int line) {              // the picture that is seen, up to there without it
	line = line < ATARI_RLE_HEIGHT ? line : ATARI_RLE_HEIGHT;
	uint16_t* const dots = r->dots[r->control & SECOND ? 1 : 0];
	for (int y = r->erased; y < line && r->control & CLEARS; y++) {
		memset(dots + y * ATARI_RLE_WIDTH + hw.w->left, 0, (size_t) (hw.w->right - hw.w->left + 1) * sizeof(dots[0]));
		if (hw.w->effects) {
			memset(hw.w->effects[r->control & SECOND ? 1 : 0] + y * ATARI_RLE_WIDTH, 0, ATARI_RLE_WIDTH * sizeof(dots[0]));
		}
	}
}

void atariRleCommand(enum AtariRleCommand command) {
	r->command = (uint8_t) command;
}

void atariRleControl(uint8_t data) {
	uint8_t const before = r->control;
	if (data == before) {
		return;
	}
	int const line = atariLine();
	atariDrawTo(line + 1);
	clearTo(line + 1);
	r->control = data;
	if (data & GOES && !(before & GOES)) {
		if (r->command == ATARI_RLE_DRAW) {
			allDraw();
		} else if (r->command == ATARI_RLE_SUM) {
			unsigned const all = hw.list[0] + 1u;
			for (unsigned i = 0; i < (all < SUMS ? all : SUMS); i++) {
				hw.list[i] = hw.sums[i];
			}
		}
	}
	r->erased = line + 1;
}

void atariRleBlank(void) {
	clearTo(ATARI_RLE_HEIGHT);
	r->erased = 0;
}

const uint16_t* atariRleDots(void) {
	return r->dots[r->control & SECOND ? 1 : 0];
}

const uint16_t* atariRleEffects(void) {
	return hw.w->effects[r->control & SECOND ? 1 : 0];
}

void atariRlePower(void) {
	memset(r, 0, sizeof(*r));
}
void atariRleLoaded(void) {
	r->erased = r->erased < 0 ? 0 : r->erased, r->command %= 3;
}
