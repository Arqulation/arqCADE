/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "picker.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "../src/letters.h"

uint32_t pickerPicture[PICKER_WIDTH * PICKER_HEIGHT];

enum { ROW = 12, ROWS = 14, TOP = 34, LEFT = 12, BACK = 0x101418, INK = 0xD8DCE0, FAINT = 0x7C868E, BAR = 0x1F6F78, BRIGHT = 0xFFFFFF, WRONG = 0xE0785A };

static const struct ArcSet* sets[PICKER_MOST];
static bool refused[PICKER_MOST];
static int count, at, top;
static uint32_t heldWas;
static unsigned heldFor;

static void box(int x, int y, int w, int h, uint32_t color) {
	for (int j = y; j < y + h; j++) {
		for (int i = x; i < x + w; i++) {
			pickerPicture[j * PICKER_WIDTH + i] = color;
		}
	}
}

// Text from x, cut with "..." where it would pass end
static void text(int x, int y, int end, uint32_t color, const char* s) {
	int const room = (end - x) / 6, length = (int) strlen(s);
	for (int i = 0; i < length && i < room; i++, x += 6) {
		int const c = length > room && i >= room - 3 ? '.' : (unsigned char) s[i];
		const uint8_t* const letter = arcLetters[c < 32 || c > 126 ? '?' - 32 : c - 32];
		for (int row = 0; row < 8; row++) {
			for (int column = 0; column < 5; column++) {
				if (letter[row] >> (4 - column) & 1) {
					pickerPicture[(y + row) * PICKER_WIDTH + x + column] = color;
				}
			}
		}
	}
}

static void draw(void) {
	box(0, 0, PICKER_WIDTH, PICKER_HEIGHT, BACK);
	text(LEFT, 14, PICKER_WIDTH - LEFT, BRIGHT, "Which version?");
	char line[32];
	snprintf(line, sizeof(line), "%d of %d", at + 1, count);
	text(PICKER_WIDTH - LEFT - 6 * (int) strlen(line), 14, PICKER_WIDTH - LEFT, FAINT, line);
	for (int i = top; i < count && i < top + ROWS; i++) {
		int const y = TOP + (i - top) * ROW;
		if (i == at) {
			box(LEFT - 4, y - 2, PICKER_WIDTH - 2 * LEFT + 8, ROW, BAR);
		}
		int const name = PICKER_WIDTH - LEFT - 6 * (int) strlen(sets[i]->name);
		text(LEFT, y, name - 6, refused[i] ? WRONG : i == at ? BRIGHT : INK, sets[i]->title);
		text(name, y, PICKER_WIDTH, refused[i] ? WRONG : i == at ? BRIGHT : FAINT, sets[i]->name);
	}
	if (top) {
		text(PICKER_WIDTH / 2 - 3, TOP - ROW + 1, PICKER_WIDTH, FAINT, "^");
	}
	if (top + ROWS < count) {
		text(PICKER_WIDTH / 2 - 3, TOP + ROWS * ROW, PICKER_WIDTH, FAINT, "v");
	}
	text(LEFT, PICKER_HEIGHT - 14, PICKER_WIDTH - LEFT, FAINT, refused[at] ? "This one didn't load: files of it are missing." : "Up and Down to move, Start or A to play");
}

void pickerStart(const struct ArcSet* const* list, int n) {
	count = n < PICKER_MOST ? n : PICKER_MOST;
	memcpy(sets, list, (size_t) count * sizeof(sets[0]));
	memset(refused, 0, sizeof(refused));
	at = top = 0;
	heldWas = ~0u;  // (a button held since before the list came up chooses nothing)
	heldFor = 0;
	draw();
}

void pickerRefused(const struct ArcSet* set) {
	for (int i = 0; i < count; i++) {
		refused[i] |= sets[i] == set;
	}
	draw();
}

const struct ArcSet* pickerFrame(uint32_t held) {
	uint32_t const pressed = held & ~heldWas;
	heldFor = held && held == heldWas ? heldFor + 1 : 0;
	heldWas = held;
	if (pressed & PICKER_CHOOSE) {
		return sets[at];
	}
	uint32_t const moves = pressed | (heldFor > 20 && heldFor % 4 == 0 ? held : 0);
	int const was = at;
	at += (moves & PICKER_DOWN ? 1 : 0) - (moves & PICKER_UP ? 1 : 0) + (moves & PICKER_RIGHT ? ROWS : 0) - (moves & PICKER_LEFT ? ROWS : 0);
	if (moves & (PICKER_LEFT | PICKER_RIGHT) || !pressed) {
		at = at < 0 ? 0 : at >= count ? count - 1 : at;
	} else {
		at = (at + count) % count;  // (one press past an end goes to the other)
	}
	if (at != was) {
		top = at < top ? at : at >= top + ROWS ? at - ROWS + 1 : top;
		draw();
	}
	return NULL;
}
