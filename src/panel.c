/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "panel.h"

#include <math.h>
#include <string.h>

#include "arcade.h"
#include "letters.h"

enum { WIDE = 320, MOST_LINES = 200 };  // the units across; the strip's most lines of dots

static uint32_t strip[ARC_WIDTH_MAX * MOST_LINES];  // as the player sees it
static struct {
	bool off;                        // the player doesn't want it
	bool needed;                     // but the board does
	int width, lines;                // the strip's, in dots; no lines: there is none
	double across, down;             // how many dots a unit is
	uint8_t shown[ARC_PANEL_SHOWN];  // what it was drawn from
	size_t size;
	uint32_t color;
	bool there;                      // it is under the picture now, whose own size and shape are:
	int pictureWidth, pictureHeight;
	double aspect;
} panel;

void arcSetPanel(bool on) {
	panel.off = !on;
}

bool arcPanelOpen(double height, uint32_t color, const void* shown, size_t size) {
	if ((panel.off && !panel.needed) || arcMameLike) {
		panel.lines = 0;
		return false;
	}
	bool const side = arcOutput.rotate & 1;
	int const width = side ? arcOutput.height : arcOutput.width, high = side ? arcOutput.width : arcOutput.height;
	double const down = (side ? 1 / arcOutput.aspect : arcOutput.aspect) * high / WIDE;  // (it's given as the board draws it)
	int lines = (int) ceil(height * down);
	lines = lines > MOST_LINES ? MOST_LINES : lines;
	size = size > ARC_PANEL_SHOWN ? ARC_PANEL_SHOWN : size;
	if (panel.width == width && panel.lines == lines && panel.color == color && panel.size == size && !memcmp(panel.shown, shown, size)) {
		return false;
	}
	panel.width = width, panel.lines = lines, panel.across = (double) width / WIDE, panel.down = down;
	panel.color = color, panel.size = size;
	memcpy(panel.shown, shown, size);
	for (int i = 0; i < width * lines; i++) {
		strip[i] = color;
	}
	return true;
}

static uint32_t mixed(uint32_t under, uint32_t over, double part) {
	uint32_t out = 0;
	for (unsigned shift = 0; shift < 24; shift += 8) {
		double const a = under >> shift & 0xFF, b = over >> shift & 0xFF;
		out |= (uint32_t) (a + (b - a) * part + 0.5) << shift;
	}
	return out;
}

// How much of the dot from `at` on lies between first and last
static double covered(int at, double first, double last) {
	double const from = first > at ? first : at, to = last < at + 1 ? last : at + 1;
	return to > from ? to - from : 0;
}

void arcPanelBox(double x, double y, double width, double height, uint32_t color) {
	double const left = x * panel.across, right = (x + width) * panel.across, top = y * panel.down, bottom = (y + height) * panel.down;
	for (int j = top > 0 ? (int) top : 0; j < panel.lines && j < bottom; j++) {
		for (int i = left > 0 ? (int) left : 0; i < panel.width && i < right; i++) {
			uint32_t* const dot = &strip[j * panel.width + i];
			*dot = mixed(*dot, color, covered(i, left, right) * covered(j, top, bottom));
		}
	}
}

void arcPanelDisc(double x, double y, double across, uint32_t color) {
	enum { PARTS = 4 };                                // (each way, of a dot)
	double const wide = across / 2 * panel.across, high = across / 2 * panel.down, middle = x * panel.across, center = y * panel.down;
	for (int j = center > high ? (int) (center - high) : 0; j < panel.lines && j < center + high; j++) {
		for (int i = middle > wide ? (int) (middle - wide) : 0; i < panel.width && i < middle + wide; i++) {
			int in = 0;
			for (int k = 0; k < PARTS * PARTS; k++) {
				double const right = (i + (k % PARTS + 0.5) / PARTS - middle) / wide, down = (j + (k / PARTS + 0.5) / PARTS - center) / high;
				in += right * right + down * down <= 1;
			}
			uint32_t* const dot = &strip[j * panel.width + i];
			*dot = mixed(*dot, color, (double) in / (PARTS * PARTS));
		}
	}
}

void arcPanelDigit(double x, double y, double height, uint8_t segments, uint32_t color) {
	static double const places[7][4] = {               // in eighths of the height
		{ 1, 0, 3, 1 }, { 4, 0.75, 1, 3 }, { 4, 4.25, 1, 3 }, { 1, 7, 3, 1 }, { 0, 4.25, 1, 3 }, { 0, 0.75, 1, 3 }, { 1, 3.5, 3, 1 },
	};
	double const part = height / 8;
	for (unsigned i = 0; i < 7; i++) {
		uint32_t const shade = segments >> i & 1 ? color : mixed(panel.color, color, 0.12);
		arcPanelBox(x + places[i][0] * part, y + places[i][1] * part, places[i][2] * part, places[i][3] * part, shade);
	}
}

void arcPanelText(double x, double y, double height, const char* text, uint32_t color) {
	double const part = height / 8;
	for (; *text; text++, x += 6 * part) {
		for (unsigned i = 0; i < 40 && *text > 32 && *text < 127; i++) {
			if (arcLetters[*text - 32][i / 5] >> (4 - i % 5) & 1) {
				arcPanelBox(x + i % 5 * part, y + i / 5 * part, part, part, color);
			}
		}
	}
}

void arcPanelShow(void) {
	int const width = arcOutput.width, height = arcOutput.height, lines = panel.lines, across = panel.width;
	if (!lines || panel.there) {
		return;
	}
	arcPictureTouched = true;
	panel.there = true, panel.pictureWidth = width, panel.pictureHeight = height, panel.aspect = arcOutput.aspect;
	bool const side = arcOutput.rotate & 1;
	int const high = side ? width : height;
	arcOutput.aspect *= side ? (double) (high + lines) / high : (double) high / (high + lines);
	if (side) {                                        // the player's lower edge is the picture's left one, or its right one
		int const wide = width + lines;
		bool const left = (arcOutput.rotate & 3) == 1;
		arcOutput.width = wide;
		for (int y = height - 1; y >= 0; y--) {
			uint32_t* const row = arcPicture + y * wide;
			memmove(row + (left ? lines : 0), arcPicture + y * width, (size_t) width * sizeof(*row));
			for (int i = 0; i < lines; i++) {
				row[left ? lines - 1 - i : width + i] = strip[i * across + (left ? y : height - 1 - y)];
			}
		}
		return;
	}
	arcOutput.height = height + lines;
	if (!(arcOutput.rotate & 2)) {
		memcpy(arcPicture + height * width, strip, (size_t) (lines * width) * sizeof(strip[0]));
		return;
	}
	memmove(arcPicture + lines * width, arcPicture, (size_t) (height * width) * sizeof(arcPicture[0]));
	for (int i = 0; i < lines * width; i++) {
		arcPicture[lines * width - 1 - i] = strip[i];
	}
}

void arcPanelAway(void) {
	if (panel.there) {
		panel.there = false;
		arcOutput.width = panel.pictureWidth, arcOutput.height = panel.pictureHeight, arcOutput.aspect = panel.aspect;
	}
}

void arcPanelFree(void) {
	panel.there = panel.needed = false, panel.lines = 0, panel.size = 0;
}

void arcPanelNeeded(void) {
	panel.needed = true;
}

bool arcPanelAt(int across, int down, double height, double* x, double* y) {
	unsigned const turns = arcOutput.rotate & 3;       // (as in arcPanelShow: a quarter's left edge is the player's lower one)
	int const right = turns == 1 ? down : turns == 2 ? -across : turns == 3 ? -down : across;
	int const below = turns == 1 ? -across : turns == 2 ? -down : turns == 3 ? across : down;
	int const high = turns & 1 ? arcOutput.width : arcOutput.height;
	double const part = (below + 32767) / 65534.0;
	*x = (right + 32767) / 65534.0 * WIDE;
	if (arcMameLike) {
		*y = part * height;
		return true;
	}
	*y = panel.lines ? (part * (high + panel.lines) - high) / panel.down : -1;
	return *y >= 0;
}
