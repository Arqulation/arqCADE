/* Copyright (c) Fabio Priuli, Acho A. Tang, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k051960.cpp (BSD-3-Clause). */

#include "k051960.h"

#include <string.h>

enum { SPRITES = 128, BYTES = 8, ACTIVE = 0x80, LINES = 264, BLANK = 240 };
enum { TURNED = 0x08, STOPPED = 0x10, ROM_READ = 0x20 };              // the first register's bits, after those of the interrupts
enum { SHADOWS_LIGHT = 0x01, SHADOWS_ALL = 0x02, SHADOWS_NONE = 0x04 };                     // the second's
enum { CLOCKS_ACTIVE = 32 * 4, CLOCKS_IDLE = 18 * 4, ASIDE = 96 };    // for each sprite, while it reads the list

bool k051960Load(struct K051960Wiring* w, const char* tag, enum K051960Planes planes) {
	static const struct ArcLayout layouts[3] = {
		{ .width = 16, .height = 16, .planes = 4, .step = 1024, .plane = { 0, 8, 16, 24 },
			.x = { 0, 1, 2, 3, 4, 5, 6, 7, 256, 257, 258, 259, 260, 261, 262, 263 },
			.y = { 0, 32, 64, 96, 128, 160, 192, 224, 512, 544, 576, 608, 640, 672, 704, 736 } },
		{ .width = 16, .height = 16, .planes = 4, .step = 1024, .plane = { 24, 16, 8, 0 },
			.x = { 0, 1, 2, 3, 4, 5, 6, 7, 256, 257, 258, 259, 260, 261, 262, 263 },
			.y = { 0, 32, 64, 96, 128, 160, 192, 224, 512, 544, 576, 608, 640, 672, 704, 736 } },
		{ .width = 16, .height = 16, .planes = 4, .step = 1024, .plane = { 0, 1, 2, 3 },
			.x = { 8, 12, 0, 4, 24, 28, 16, 20, 264, 268, 256, 260, 280, 284, 272, 276 },
			.y = { 0, 32, 64, 96, 128, 160, 192, 224, 512, 544, 576, 608, 640, 672, 704, 736 } },
	};
	const struct ArcMemory* const rom = arcMemory(tag);
	struct ArcLayout layout = layouts[planes];
	if (!rom || rom->size < 128 || (rom->size & (rom->size - 1))) {
		return false;
	}
	layout.count = (uint32_t) (rom->size / 128);
	w->rom = rom->data, w->size = (uint32_t) rom->size;
	return arcTilesLoad(&w->tiles, rom, &layout);
}

void k051960Free(struct K051960Wiring* w) {
	arcTilesFree(&w->tiles);
}

void k051960Power(struct K051960* k) {
	memset(k, 0, sizeof(*k));
}

static uint8_t romByte(const struct K051960* k, const struct K051960Wiring* w, unsigned n) {
	uint32_t const line = k->romRead + ((uint32_t) k->bank[0] << 8) + ((uint32_t) (k->bank[1] & 3) << 16);
	struct K051960Cell cell = { .code = line >> 5 & 0x1FFF, .color = (uint32_t) (k->bank[1] >> 2) + ((uint32_t) (k->bank[2] & 3) << 6) };
	w->cell(&cell);
	return w->rom[(cell.code << 7 | (line & 31) << 2 | (n & 3)) & (w->size - 1)];
}

uint8_t k051960Read(struct K051960* k, const struct K051960Wiring* w, unsigned n) {
	if (k->control & ROM_READ) {
		k->romRead = (uint8_t) (n >> 2);
		return romByte(k, w, n);
	}
	return k->ram[n & (K051960_RAM - 1)];
}

void k051960Write(struct K051960* k, unsigned n, uint8_t data) {
	k->ram[n & (K051960_RAM - 1)] = data;
}

uint8_t k051937Read(struct K051960* k, const struct K051960Wiring* w, unsigned n, int64_t clock) {
	if ((k->control & ROM_READ) && (n & 4)) {
		return romByte(k, w, n);
	}
	return (n & 7) == 0 && clock < k->busy;
}

void k051937Write(struct K051960* k, const struct K051960Wiring* w, unsigned n, uint8_t data) {
	switch (n & 7) {
	case 0:
		for (unsigned which = K051960_IRQ; which <= K051960_NMI; which <<= 1) {
			if (k->control & (uint8_t) ~data & which) {
				w->line(which, false);
			}
		}
		k->control = data;
		break;
	case 1: k->shadows = data & 7; break;
	case 2: case 3: case 4: k->bank[(n & 7) - 2] = data; break;
	default: break;
	}
}

void k051960Beam(struct K051960* k, const struct K051960Wiring* w, unsigned line, int64_t clock) {
	if (line == BLANK) {
		if (k->control & K051960_IRQ) {
			w->line(K051960_IRQ, true);
		}
		if (!(k->control & STOPPED)) {
			int32_t clocks = 0;
			memcpy(k->shown, k->ram, sizeof(k->shown));
			for (unsigned i = 0; i < K051960_RAM; i += BYTES) {
				clocks += k->shown[i] & ACTIVE ? CLOCKS_ACTIVE : CLOCKS_IDLE;
			}
			k->busy = (int32_t) clock + clocks;
		}
	}
	if (!(line & 1) && (k->control & K051960_FIRQ)) {
		w->line(K051960_FIRQ, true);
	}
	// Every 32 lines, eight times a frame. MAME counts on from the last of a frame to the first of the next.
	if (arcMameLike ? line == k->nmiLine : !(line & 31) && line < 256) {
		k->nmiLine = (uint16_t) ((line + 32) % LINES);
		if (k->control & K051960_NMI) {
			w->line(K051960_NMI, true);
		}
	}
}

static void spriteDraw(const struct K051960* k, const struct K051960Wiring* w, struct KonamiPicture* p, const uint8_t* s, int which) {
	// The blocks of a sprite in the ROMs: a bit of the column and one of the row in turn
	static const uint8_t acrossOf[8] = { 0, 1, 4, 5, 16, 17, 20, 21 }, downOf[8] = { 0, 2, 8, 10, 32, 34, 40, 42 };
	static const uint8_t widths[8] = { 1, 2, 1, 2, 4, 2, 4, 8 }, heights[8] = { 1, 1, 2, 2, 2, 4, 4, 8 };
	// How many of 128 lines a sprite loses, as seen on a board's screen
	static const uint8_t lost[64] = {
		0, 1, 3, 5, 7, 9, 10, 12, 14, 15, 17, 18, 20, 21, 22, 24, 25, 26, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41,
		42, 43, 44, 45, 46, 46, 47, 48, 49, 49, 50, 51, 52, 52, 53, 54, 54, 55, 56, 56, 57, 57, 58, 59, 59, 60, 60, 61, 61, 62, 62, 63,
	};
	struct KonamiClip const clip = konamiClip(p);
	struct K051960Cell cell = { .code = s[2] | (uint32_t) (s[1] & 31) << 8, .color = s[3], .under = 0,
		.shadow = !(k->shadows & SHADOWS_NONE) && ((k->shadows & SHADOWS_ALL) || (s[3] & 0x80)) };
	int const width = widths[s[1] >> 5], height = heights[s[1] >> 5];
	bool const light = w->lights && (k->shadows & SHADOWS_LIGHT);
	bool turnX = s[6] & 2, turnY = s[4] & 2;
	int x = (s[6] << 8 | s[7]) & 0x1FF, y = 256 - ((s[4] << 8 | s[5]) & 0x1FF);
	w->cell(&cell);
	if (which != K051960_ALL && cell.under != (uint32_t) which) {
		return;
	}
	cell.code &= ~(uint32_t) (acrossOf[width - 1] | downOf[height - 1]);
	int const wide = 128 - (s[6] >> 2);
	int high = 128 - lost[s[4] >> 2];
	for (int i = 0; i < 3; i++) {
		high = height <= 1 << i ? (high + 1) / 2 : high;
	}
	high *= 8 / height;
	// 128 is a block at its full size, for which a dot is 8
	if (k->control & TURNED) {
		x = 512 - (wide * width >> 3) - x, y = 256 - (high * height >> 3) - y;
		turnX = !turnX, turnY = !turnY;
	}
	// (What a color's number has above it for a mixer, a shadow has too.)
	uint16_t const shade = (uint16_t) ((light ? KONAMI_BRIGHT : KONAMI_DARK) | (cell.color * 16 & (KONAMI_BRIGHT - 0x800)));
	struct KonamiStamp stamp = { .color = cell.color * 16, .under = which == K051960_ALL ? cell.under : 0, .shade = shade, .last = 15,
		.kind = cell.shadow ? w->far || light ? KONAMI_SHADOW_FAR : KONAMI_SHADOW : KONAMI_OPAQUE, .turnX = turnX, .turnY = turnY, .plain = which != K051960_ALL };
	for (int row = 0; row < height; row++) {
		int const top = y + ((high * row + 4) >> 3), bottom = y + ((high * (row + 1) + 4) >> 3);
		for (int column = 0; column < width; column++) {
			int const left = x + ((wide * column + 4) >> 3), right = x + ((wide * (column + 1) + 4) >> 3);
			uint32_t const code = cell.code + acrossOf[turnX ? width - 1 - column : column] + downOf[turnY ? height - 1 - row : row];
			stamp.dots = w->tiles.dots + (size_t) (code % w->tiles.count) * 256;
			konamiStamp(p, &clip, &stamp, (left & 0x1FF) - ASIDE, top, right - left, bottom - top);
		}
	}
}

void k051960Draw(const struct K051960* k, const struct K051960Wiring* w, struct KonamiPicture* p, int which) {
	const uint8_t* order[SPRITES] = { 0 };
	for (unsigned i = 0; i < K051960_RAM; i += BYTES) {
		if (k->shown[i] & ACTIVE) {
			order[k->shown[i] & 0x7F] = &k->shown[i];
		}
	}
	for (unsigned i = 0; i < SPRITES; i++) {
		const uint8_t* const s = order[which == K051960_ALL ? SPRITES - 1 - i : i];  // from the front, if marks keep what is behind out
		if (s) {
			spriteDraw(k, w, p, s, which);
		}
	}
}

void k051960Frame(struct K051960* k, int32_t clocks) {
	k->busy = k->busy > clocks ? k->busy - clocks : 0;
}

void k051960Loaded(struct K051960* k) {
	k->shadows &= 7;
	k->nmiLine %= LINES;
	k->busy = k->busy < 0 || k->busy > 1000000 ? 0 : k->busy;
}
