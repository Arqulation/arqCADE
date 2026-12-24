/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/inder_vid.cpp (BSD-3-Clause). */

#include "indervid.h"

#include <string.h>

enum { DOTS = 512, LINES = 512, CYCLE_CLOCKS = 8, VIDEO_CLOCKS = 12, ROW = 0x200 };  // the chip's cycle and its video clock, in its crystal's; words in a row

static struct InderVideo* video;
static struct Arc34010Bus bus;
static unsigned hertz, speed, deep;
static uint32_t colors[256], raw[LINES][DOTS];
static struct Arc34010Screen usual;

static void colorSet(unsigned i) {
	colors[i] = (uint32_t) video->shades[0][i] << 16 | (uint32_t) video->shades[1][i] << 8 | video->shades[2][i];
}

static void step(unsigned which) {
	if (++video->part[which] == 3) {
		video->part[which] = 0, video->index[which]++;
	}
}

static uint16_t readOther(uint32_t at) {
	if (at >> 4 == 0x0400001) {
		uint8_t const data = video->shades[video->part[1]][video->index[1]];
		step(1);
		return data;
	}
	return 0;
}

static void writeOther(uint32_t at, uint16_t data) {
	switch (at >> 4) {
	case 0x0400000: video->index[0] = (uint8_t) data, video->part[0] = 0; break;
	case 0x0400001:
		video->shades[video->part[0]][video->index[0]] = (uint8_t) data;
		colorSet(video->index[0]);
		step(0);
		break;
	case 0x0400003: video->index[1] = (uint8_t) data, video->part[1] = 0; break;
	}
}

// A row is taken once and has to be written before another is, as in MAME, which isn't sure that this is the chip's way.
static void rowRead(uint32_t at, uint16_t* row) {
	if (!video->full) {
		memcpy(row, video->vram + ((at & ~0x1FFFu) >> 4 & (INDER_VRAM - 1)), 2 * ROW);
		video->full = 1;
	}
}

static void rowWrite(uint32_t at, const uint16_t* row) {
	memcpy(video->vram + ((at & ~0x1FFFu) >> 4 & (INDER_VRAM - 1)), row, 2 * ROW);
	video->full = 0;
}

static void draw(const struct Arc34010Line* line) {
	if (line->line >= LINES) {
		return;
	}
	uint32_t* const to = raw[line->line];
	const uint16_t* const row = video->vram + ((unsigned) line->row << 8 & (INDER_VRAM - 0x100));
	unsigned column = line->column;
	int const right = line->right < DOTS ? line->right : DOTS;
	memset(to, 0, sizeof(raw[0]));
	if (!line->on) {
		return;
	}
	if (deep == 8) {
		for (int x = line->left; x + 1 < right; x += 2) {
			unsigned const two = row[column++ & 0xFF];
			to[x] = colors[two & 0xFF], to[x + 1] = colors[two >> 8];
		}
	} else {
		for (int x = line->left; x + 3 < right; x += 4) {
			unsigned const four = row[column++ & 0xFF];
			to[x] = colors[four & 15], to[x + 1] = colors[four >> 4 & 15], to[x + 2] = colors[four >> 8 & 15], to[x + 3] = colors[four >> 12];
		}
	}
}

static void clockSet(void) {
	uint64_t const rest = video->clock.rest;
	arcClockSet(&video->clock, (uint64_t) INDER_HERTZ / CYCLE_CLOCKS / 100 * speed, hertz);
	video->clock.rest = rest % video->clock.base;
}

void inderVideoWire(struct InderVideo* state, unsigned base, unsigned percent, unsigned bits, void (*ask)(bool high)) {
	video = state, hertz = base, speed = percent, deep = bits;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.rowRead = rowRead, bus.rowWrite = rowWrite, bus.draw = draw, bus.host = ask;
	bus.clock = &video->clock, bus.dots = 2, bus.halted = true;
	bus.videoTicks = (uint32_t) ((uint64_t) base * VIDEO_CLOCKS / INDER_HERTZ);
	arc34010Map(&bus, 0x00000000, 0x003FFFFF, video->vram, video->vram);
	arc34010Map(&bus, 0x7FC00000, 0x7FFFFFFF, video->ram, video->ram);
	arc34010Map(&bus, 0xFFC00000, 0xFFFFFFFF, video->ram, video->ram);
	arc34010ScreenSet(&usual, (int64_t) bus.videoTicks * 424, 424, 0, INDER_WIDTH, 262, 0, INDER_HEIGHT);  // (until its program has set another up: at
	                                                                                                    // half the speed)
}

void inderVideoPower(void) {
	memset(video, 0, sizeof(*video));
	memset(raw, 0, sizeof(raw));
	clockSet();
	arc34010Power(&video->cpu, &bus);
	video->screen = usual;
	inderVideoLoaded();
}

void inderVideoTo(int64_t ticks) {
	arc34010Run(&video->cpu, &bus, arcCycles(&video->clock, (uint64_t) ticks));
}

uint16_t inderVideoRead(int64_t ticks, unsigned n) {
	inderVideoTo(ticks);
	return arc34010HostRead(&video->cpu, &bus, n);
}

void inderVideoWrite(int64_t ticks, unsigned n, uint16_t data, uint16_t mask) {
	inderVideoTo(ticks);
	arc34010HostWrite(&video->cpu, &bus, n, data, mask);
}

int64_t inderVideoFrame(void (*runTo)(int64_t ticks)) {
	int64_t const ticks = arc34010Picture(&video->cpu, &bus, &video->screen, runTo);
	const struct Arc34010Screen* const s = &video->screen;
	int const right = s->right < DOTS ? s->right : DOTS - 1, bottom = s->bottom < LINES ? s->bottom : LINES - 1;
	arcOutput.width = right - s->left + 1, arcOutput.height = bottom - s->top + 1;
	for (int y = s->top; y <= bottom; y++) {
		memcpy(arcPicture + (y - s->top) * arcOutput.width, raw[y] + s->left, (size_t) arcOutput.width * sizeof(uint32_t));
	}
	arc34010Frame(&video->cpu, arcClockFrame(&video->clock, (uint64_t) ticks), ticks);
	return ticks;
}

void inderVideoLoaded(void) {
	clockSet();
	arc34010Loaded(&video->cpu, &bus);
	arc34010ScreenLoaded(&video->screen, &usual);
	video->part[0] = (uint8_t) (video->part[0] % 3), video->part[1] = (uint8_t) (video->part[1] % 3), video->full &= 1;
	for (unsigned i = 0; i < 256; i++) {
		colorSet(i);
	}
}
