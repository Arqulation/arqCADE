/* Copyright (c) Brad Oliver, Aaron Giles, Bernd Wiebelt, Allard van der Bas
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * The lines of the comparisons with MAME after its devices/video/vector.cpp, emu/render.cpp and emu/rendersw.hxx (BSD-3-Clause). */

#include "vector.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

enum {
	STEPS = 16, LEVELS = 1024, FULL = 256,          // the beam's light by the distance from its middle, in 16ths of a dot
	MAME_WIDTH = 640, MAME_HEIGHT = 480,
};
struct Point {
	int32_t x, y;
	uint32_t light;                                 // the brightness, then the color
};
static struct List {
	uint32_t count;
	struct Point point[ARC_VECTOR_POINTS];
} list;
static struct {
	struct ArcVectorArea area;
	unsigned most, flip;
	bool loaded;
} screen;
static struct { int lines; double width, glow; } look = { 960, 1, 0 };
static double acrossScale, downScale;            // dots of the picture to a 65536th of the area's units
static uint16_t level[LEVELS + 1];
static double reach;                                // dots from the beam's middle to where its light ends

// --- As MAME draws them ---

// It rounds a line's ends to whole dots of a picture of 640 by 480, and draws the line one dot wide between them.
static uint32_t added(uint32_t to, uint32_t light) {
	uint32_t const high = 0x808080;
	uint32_t const sum = (to & ~high & 0xFFFFFF) + (light & ~high & 0xFFFFFF), all = sum ^ ((to ^ light) & high);
	uint32_t const over = ((to & light) | ((to | light) & ~all)) & high;
	return all | ((over << 1) - (over >> 7));
}

static uint32_t dimmed(uint32_t light, unsigned part) {  // part: of 256
	return ((light & 0xFF00FF) * part >> 8 & 0xFF00FF) | ((light & 0xFF00) * part >> 8 & 0xFF00);
}

struct Ends { float x0, y0, x1, y1; };

static bool clipped(struct Ends* e) {
	for (;;) {
		unsigned const first = (e->y0 > MAME_HEIGHT) | (e->y0 < 0) << 1 | (e->x0 > MAME_WIDTH) << 2 | (e->x0 < 0) << 3;
		unsigned const last = (e->y1 > MAME_HEIGHT) | (e->y1 < 0) << 1 | (e->x1 > MAME_WIDTH) << 2 | (e->x1 < 0) << 3;
		if (!(first | last)) {
			return false;
		} else if (first & last) {
			return true;
		}
		unsigned const out = first ? first : last;
		float x, y;
		if (out & 3) {
			y = out & 1 ? MAME_HEIGHT : 0;
			x = e->x0 + (e->x1 - e->x0) * (y - e->y0) / (e->y1 - e->y0);
		} else {
			x = out & 4 ? MAME_WIDTH : 0;
			y = e->y0 + (e->y1 - e->y0) * (x - e->x0) / (e->x1 - e->x0);
		}
		if (out == first) {
			e->x0 = x, e->y0 = y;
		} else {
			e->x1 = x, e->y1 = y;
		}
	}
}

static void mameDots(const struct Ends* e, uint32_t light) {
	int x1 = (int) (e->x0 * 65536.0f), y1 = (int) (e->y0 * 65536.0f), x2 = (int) (e->x1 * 65536.0f), y2 = (int) (e->y1 * 65536.0f);
	bool const steep = abs(x1 - x2) < abs(y1 - y2);
	int const wide = steep ? MAME_HEIGHT : MAME_WIDTH, high = steep ? MAME_WIDTH : MAME_HEIGHT, next = steep ? MAME_WIDTH : 1, over = steep ? 1 : MAME_WIDTH;
	if (steep) {
		int const x = x1, xEnd = x2;
		x1 = y1, x2 = y2, y1 = x, y2 = xEnd;
	}
	int const length = abs(x1 - x2), way = x1 <= x2 ? 1 : -1;
	int const slope = y1 == y2 ? 0 : (int) (((int64_t) (y2 - y1) * 65536) / length);
	double const lean = (double) (abs(slope) >> 5) / 2048;
	int const thick = (int) ((uint32_t) (sqrt(1 + lean * lean) * 0x10000000 + 0.5) >> 12);  // the beam's width, straight across the line's longer way
	int x = x1 >> 16, y = y1 - (thick >> 1);
	int const end = x2 >> 16;
	for (;; x += way, y += slope) {
		if (x >= 0 && x < wide) {
			int at = y >> 16, rest = thick - (0x10000 - (y & 0xFFFF));
			uint32_t* const to = arcPicture + x * next;
			if (at >= 0 && at < high) {
				to[at * over] = added(to[at * over], dimmed(light, (unsigned) (~y >> 8) & 0xFF));
			}
			unsigned const last = rest >> 8 & 0xFF;
			for (rest >>= 16, at++; rest > 0; rest--, at++) {
				if (at >= 0 && at < high) {
					to[at * over] = added(to[at * over], light);
				}
			}
			if (at >= 0 && at < high) {
				to[at * over] = added(to[at * over], dimmed(light, last));
			}
		}
		if (x == end) {
			return;
		}
	}
}

static uint32_t mameLight(uint32_t light) {
	float part[4];
	for (unsigned i = 0; i < 4; i++) {
		part[i] = (float) (light >> (24 - 8 * i) & 0xFF) * (1.0f / 255.0f);
		part[i] = part[i] + 1.0f;                     // (its brightness, contrast and gamma, which cost a few bits even when they change nothing)
		part[i] = part[i] - 1.0f;
		part[i] = part[i] < 0 ? 0 : part[i] > 1 ? 1 : part[i];
	}
	uint32_t out = 0;
	for (unsigned i = 1; i < 4; i++) {
		out = out << 8 | (uint32_t) (int) (255.0f * part[i] * part[0]);
	}
	return out;
}

static void mameLine(const struct Point* a, const struct Point* b) {
	float const across = 1.0f / (float) (65536 * (screen.area.right - screen.area.left + 1)), down = 1.0f / (float) (65536 * (screen.area.bottom - screen.area.top + 1));
	float const left = (float) screen.area.left, top = (float) screen.area.top;  // (in 65536ths, unlike what they are taken from)
	struct Ends e = { ((float) a->x - left) * across, ((float) a->y - top) * down, ((float) b->x - left) * across, ((float) b->y - top) * down };
	e.x0 = floorf(e.x0 * (float) MAME_WIDTH + 0.5f), e.y0 = floorf(e.y0 * (float) MAME_HEIGHT + 0.5f);
	e.x1 = floorf(e.x1 * (float) MAME_WIDTH + 0.5f), e.y1 = floorf(e.y1 * (float) MAME_HEIGHT + 0.5f);
	if (!clipped(&e)) {
		mameDots(&e, mameLight(b->light));
	}
}

// --- As a monitor shows them ---

// How bright the beam's light is at a distance from its middle: even over its width, with dots at the edge lit by the part of them that it
// covers, and beside it a glow that fades out.
static void lookSet(void) {
	double const dot = arcOutput.height / 480.0, half = look.width * dot / 2, glow = look.glow * dot, most = half < 0.5 ? 2 * half : 1;
	for (unsigned i = 0; i < LEVELS; i++) {
		double const far = (double) i / STEPS, core = half + 0.5 - far, fade = glow > 0 ? 1 - (far - half) / glow : 0;
		double const lit = core > most ? most : core > 0 ? core : 0, halo = fade > 0 && fade < 1 ? 0.35 * fade * fade : fade >= 1 ? 0.35 : 0;
		level[i] = (uint16_t) ((lit > halo ? lit : halo) * FULL + 0.5);
	}
	level[LEVELS] = 0;
	reach = half + (glow > 0.5 ? glow : 0.5);
}

static inline unsigned levelAt(int32_t distance) {     // in 4096ths of a dot
	uint32_t const at = (uint32_t) abs(distance) / (4096 / STEPS);
	return level[at < LEVELS ? at : LEVELS];
}

// Which blocks of the picture have been drawn in: the next picture clears only these.
enum { BLOCK = 32, ACROSS = ARC_VECTOR_LINES * 4 / 3 / BLOCK, DOWN = ARC_VECTOR_LINES / BLOCK };
static struct {
	int width, height;
	uint8_t block[DOWN][ACROSS];
} drawn;

static void drawnMark(bool steep, int from, int to, int top, int bottom) {  // both ends are in the picture; top and bottom are across the line
	for (int a = from / BLOCK; a <= to / BLOCK; a++) {
		for (int b = top / BLOCK; b <= bottom / BLOCK; b++) {
			drawn.block[steep ? a : b][steep ? b : a] = 1;
		}
	}
}

static struct {                                      // the list that the picture shows, if nothing else was changed since
	struct List list;
	bool valid;
} seen;

static bool seenAlready(void) {
	size_t const size = list.count * sizeof(struct Point);
	bool const same = seen.valid && !arcPictureTouched && !arcMameLike && drawn.width == arcOutput.width && drawn.height == arcOutput.height &&
		seen.list.count == list.count && !memcmp(seen.list.point, list.point, size);
	if (!same) {
		seen.valid = !arcMameLike, seen.list.count = list.count;
		memcpy(seen.list.point, list.point, size);
	}
	return same;
}

static void drawnClear(void) {
	int const width = arcOutput.width, height = arcOutput.height;
	if (arcPictureTouched || arcMameLike || drawn.width != width || drawn.height != height) {
		memset(arcPicture, 0, (size_t) width * (size_t) height * sizeof(arcPicture[0]));
		arcPictureTouched = arcMameLike;                  // (its lines aren't marked)
		drawn.width = width, drawn.height = height;
	} else {
		for (int top = 0; top < height; top += BLOCK) {
			const uint8_t* const row = drawn.block[top / BLOCK];
			int const bottom = top + BLOCK < height ? top + BLOCK : height;
			for (int a = 0, b; a * BLOCK < width; a = b) {
				for (b = a + 1; b * BLOCK < width && row[b] == row[a]; b++) {
				}
				int const right = b * BLOCK < width ? b * BLOCK : width;
				for (int y = top; row[a] && y < bottom; y++) {
					memset(arcPicture + y * width + a * BLOCK, 0, (size_t) (right - a * BLOCK) * sizeof(arcPicture[0]));
				}
			}
		}
	}
	memset(drawn.block, 0, sizeof(drawn.block));
}

// The same light added to so many dots in a row, and a row's own to each of them. As 'added'.
typedef uint8_t Bytes __attribute__((vector_size(16)));

static inline Bytes bytesAdded(Bytes to, Bytes light) {
	Bytes const sum = to + light;
	return sum | (Bytes) (sum < to);
}

static void rowLit(uint32_t* to, int count, uint32_t light) {
	uint32_t const four[4] = { light, light, light, light };
	Bytes lights, dots;
	memcpy(&lights, four, sizeof(lights));
	for (; count >= 4; count -= 4, to += 4) {
		memcpy(&dots, to, sizeof(dots));
		dots = bytesAdded(dots, lights);
		memcpy(to, &dots, sizeof(dots));
	}
	for (; count > 0; count--, to++) {
		*to = added(*to, light);
	}
}

static void dotsLit(uint32_t* to, const uint32_t* light, int count) {
	Bytes lights, dots;
	int i = 0;
	for (; i + 4 <= count; i += 4) {
		memcpy(&dots, to + i, sizeof(dots)), memcpy(&lights, light + i, sizeof(lights));
		dots = bytesAdded(dots, lights);
		memcpy(to + i, &dots, sizeof(dots));
	}
	for (; i < count; i++) {
		to[i] = added(to[i], light[i]);
	}
}

// A line along the picture's edge: across it the light is the same all along, but at its ends
enum { ACROSS_MOST = 64 };                           // dots, at the widest look

static void straight(bool steep, int first, int last, int start, int count, int32_t far, double from, double longer, double spread, uint32_t light) {
	int const width = arcOutput.width;
	unsigned part[ACROSS_MOST];
	uint32_t lit[ACROSS_MOST];
	for (int i = 0; i < count; i++) {
		part[i] = levelAt(far + i * 4096);
		lit[i] = part[i] == FULL ? light : dimmed(light, part[i]);
	}
	int64_t const whole = (int64_t) (longer * 4096);
	int inside = last + 1, after = last + 1;          // where its even part begins and ends
	for (int x = first; x <= last; x++) {
		double const gone = x + 0.5 - from;
		if (gone > spread && gone < longer - spread) {
			inside = x < inside ? x : inside;
			continue;
		}
		after = inside <= last && x > inside && after > last ? x : after;
		int64_t const past = (int64_t) (gone * 4096);
		unsigned const end = past < 0 ? levelAt((int32_t) past) : past > whole ? levelAt((int32_t) (past - whole)) : FULL;
		uint32_t* dot = steep ? arcPicture + x * width + start : arcPicture + start * width + x;
		for (int i = 0; i < count; i++, dot += steep ? 1 : width) {
			unsigned const here = part[i] * end >> 8;
			if (here) {
				*dot = added(*dot, here == FULL ? light : dimmed(light, here));
			}
		}
	}
	if (steep) {
		for (int x = inside; x < after; x++) {
			dotsLit(arcPicture + x * width + start, lit, count);
		}
	} else {
		for (int i = 0; i < count && inside < after; i++) {
			if (part[i]) {
				rowLit(arcPicture + (start + i) * width + inside, after - inside, lit[i]);
			}
		}
	}
}

// The beam goes at an even speed, so its light is the same all along a line, and ends with the beam's own shape.
static void beam(double x0, double y0, double x1, double y1, uint32_t light) {
	int const width = arcOutput.width, height = arcOutput.height;
	bool const steep = fabs(y1 - y0) > fabs(x1 - x0);
	int const wide = steep ? height : width, high = steep ? width : height, next = steep ? width : 1, over = steep ? 1 : width;
	double from = steep ? y0 : x0, to = steep ? y1 : x1, side = steep ? x0 : y0, sideEnd = steep ? x1 : y1;
	if (from > to) {
		double const f = from, s = side;
		from = to, side = sideEnd, to = f, sideEnd = s;
	}
	double const longer = to - from, across = sideEnd - side, length = sqrt(longer * longer + across * across);
	double const slope = longer > 0 ? across / longer : 0, cosine = longer > 0 ? longer / length : 1, sine = longer > 0 ? across / length : 0;
	double const spread = reach / cosine;
	int const first = from - reach > 0 ? (int) (from - reach) : 0, last = to + reach < wide - 1 ? (int) (to + reach) : wide - 1;
	int32_t const step = (int32_t) (cosine * 4096), along = (int32_t) (sine * 4096);
	double middle = side + (first + 0.5 - from) * slope;
	for (int x = first; x <= last; x += BLOCK) {          // (as far as it may reach, and a dot more)
		int const end = x + BLOCK - 1 < last ? x + BLOCK - 1 : last;
		double const here = middle + (x - first) * slope, there = middle + (end - first) * slope;
		double const top = (here < there ? here : there) - spread - 1, bottom = (here < there ? there : here) + spread + 1;
		if (bottom >= 0 && top < high) {
			drawnMark(steep, x, end, top > 0 ? (int) top : 0, bottom < high - 1 ? (int) bottom : high - 1);
		}
	}
	if (slope == 0 && cosine == 1) {
		double const top = middle - spread, bottom = middle + spread;
		int const start = top > 0 ? (int) top : 0, stop = bottom < high ? (int) bottom : high - 1;
		if (bottom <= 0 || top >= high) {
			return;
		}
		if (longer > 0 && stop - start < ACROSS_MOST) {
			straight(steep, first, last, start, stop - start + 1, (int32_t) ((start + 0.5 - middle) * 4096), from, longer, spread, light);
			return;
		}
	}
	for (int x = first; x <= last; x++, middle += slope) {
		double const top = middle - spread, bottom = middle + spread;
		if (bottom <= 0 || top >= high) {
			continue;
		}
		int const start = top > 0 ? (int) top : 0, stop = bottom < high ? (int) bottom : high - 1;
		uint32_t* dot = arcPicture + x * next + start * over;
		int32_t far = (int32_t) ((start + 0.5 - middle) * cosine * 4096);
		double const gone = x + 0.5 - from;
		if (gone > spread && gone < longer - spread) {
			for (int y = start; y <= stop; y++, far += step, dot += over) {
				unsigned const part = levelAt(far);
				if (part) {
					*dot = added(*dot, part == FULL ? light : dimmed(light, part));
				}
			}
			continue;
		}
		int64_t past = (int64_t) ((gone * cosine + (start + 0.5 - side) * sine) * 4096);  // how far along the line from its start
		int64_t const whole = (int64_t) (length * 4096);
		for (int y = start; y <= stop; y++, far += step, past += along, dot += over) {
			unsigned const part = levelAt(far) * (past < 0 ? levelAt((int32_t) past) : past > whole ? levelAt((int32_t) (past - whole)) : FULL) >> 8;
			if (part) {
				*dot = added(*dot, part == FULL ? light : dimmed(light, part));
			}
		}
	}
}

static void line(const struct Point* a, const struct Point* b) {
	double x0 = a->x * acrossScale, y0 = a->y * downScale, x1 = b->x * acrossScale, y1 = b->y * downScale;
	if (screen.flip & ARC_VECTOR_FLIP_X) {
		x0 = arcOutput.width - x0, x1 = arcOutput.width - x1;
	}
	if (screen.flip & ARC_VECTOR_FLIP_Y) {
		y0 = arcOutput.height - y0, y1 = arcOutput.height - y1;
	}
	unsigned const bright = b->light >> 24;
	beam(x0, y0, x1, y1, dimmed(b->light & 0xFFFFFF, bright + (bright >> 7)));
}

// --- The list ---

static void sizeSet(void) {
	int const lines = arcMameLike ? MAME_HEIGHT : look.lines;
	arcOutput.width = lines * 4 / 3, arcOutput.height = lines;
	acrossScale = arcOutput.width / (65536.0 * (screen.area.right - screen.area.left + 1));
	downScale = arcOutput.height / (65536.0 * (screen.area.bottom - screen.area.top + 1));
	lookSet();
	seen.valid = false;
}

static void listLoaded(void) {
	list.count = list.count > screen.most ? screen.most : list.count;
}

void arcVectorLoad(const struct ArcVectorArea* area, unsigned most, bool kept, unsigned flip) {
	screen.area = *area, screen.most = most > ARC_VECTOR_POINTS ? ARC_VECTOR_POINTS : most, screen.flip = flip, screen.loaded = true;
	memset(&list, 0, sizeof(list));
	arcOutput.aspect = 4.0 / 3.0, arcOutput.vector = true;
	sizeSet();
	if (kept) {
		arcStatePart(&list, offsetof(struct List, point) + screen.most * sizeof(struct Point), listLoaded);
	}
}

void arcVectorFree(void) {
	screen.loaded = false;
}

void arcVectorLook(int lines, double width, double glow) {
	look.lines = lines < 240 ? 240 : lines > ARC_VECTOR_LINES ? ARC_VECTOR_LINES : lines & ~3;
	look.width = width < 0.5 ? 0.5 : width > 8 ? 8 : width, look.glow = glow < 0 ? 0 : glow > 12 ? 12 : glow;
	if (screen.loaded) {
		sizeSet();
		arcVectorShow();
	}
}

void arcVectorClear(void) {
	list.count = 0;
}

void arcVectorAdd(int32_t x, int32_t y, uint32_t color, int brightness) {
	uint32_t const light = brightness < 0 ? 0 : brightness > 255 ? 255 : (uint32_t) brightness;
	list.point[list.count] = (struct Point) { x, y, light << 24 | (color & 0xFFFFFF) };
	list.count += list.count + 1 < screen.most;       // (one too many takes the last one's place)
}

void arcVectorShow(void) {
	static const struct Point corner;
	const struct Point* before = &corner;
	if (arcPictureSkipped) {
		return;
	}
	if (seenAlready()) {
		return;
	}
	drawnClear();
	for (uint32_t i = 0; i < list.count; before = &list.point[i++]) {
		if (list.point[i].light >> 24) {
			(arcMameLike ? mameLine : line)(before, &list.point[i]);
		}
	}
}
