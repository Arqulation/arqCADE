/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/mogura.cpp (BSD-3-Clause). */

#include "mogura.h"
#include "layers.h"
#include "small.h"

#include <string.h>

// Everything comes from 24 MHz, dots of 6 MHz too. The program makes its tiles itself, two bits to a dot.
enum { MAIN_HERTZ = 3000000, DAC_HERTZ = 3200000 };   // (the last: how finely its changes are taken)
enum { FIRST = 16, BLANK = 240, WIDTH = 320 };
enum { MAIN };                                        // processors
enum { SYSTEM, P1, P2, P3, P4, SERVICE };             // ports
enum { CONTROL };                                     // small.registers
enum { CONTROL_ASKS = 8 };
enum { WORK = 0x0000, TILES = 0x2000, MAP = 0x3000, HOW = 0x3800, RAM_ALL = 0x4000, RAM_AT = 0xC000 };  // small.ram
enum { TILE_BYTES = 16, COLUMNS = 64 };

static uint16_t pens[8][4];

static uint8_t portsRead(uint16_t port) {
	switch (port & 0xFF) {
	case 0x08: return smallPort(SYSTEM);
	case 0x0C: return smallPort(P1);
	case 0x0D: return smallPort(P2);
	case 0x0E: return smallPort(P3);
	case 0x0F: return smallPort(P4);
	case 0x10: return smallPort(SERVICE);
	default: return 0;
	}
}

static void portsWrite(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 0x00:
		small.registers[CONTROL] = data;
		if (!(data & CONTROL_ASKS)) {
			smallIrq(MAIN, false);
		}
		break;
	case 0x14:                                        // a DAC in each half of the byte
		smallSoundWrite(0, 0, data & 0xF0);
		smallSoundWrite(0, 1, (uint8_t) (data << 4));
		break;
	default: break;
	}
}

static void map(void) {
	smallMap(MAIN, 0x0000, 0x7FFF, smallRom(MAIN, 0, 0x8000), NULL);
	smallMap(MAIN, 0xC000, 0xFFFF, small.ram, small.ram);
}

static bool boardLoad(void) {
	const struct ArcMemory* const proms = arcMemory("proms");
	if (!proms || proms->size < 32 || !smallRom(MAIN, 0, 0x8000)) {
		return false;
	}
	smallColorsRound(proms->data, 32, false);
	for (unsigned i = 0; i < 32; i++) {               // which lines of the PROM a tile's color and a dot's bits are
		unsigned const pen = (i & 4) << 2 | (i & 2) << 2 | (i & 1) << 2 | i >> 3;
		pens[pen >> 2][pen & 3] = (uint16_t) i;
	}
	arcWatched[0] = (struct ArcWork) { small.ram + WORK, 0x2000, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + TILES, 0x1000, 0 };
	arcWatched[2] = (struct ArcWork) { small.ram + MAP, 0x1000, 0 };
	return true;
}

static void line(unsigned n) {
	if (n == BLANK && small.registers[CONTROL] & CONTROL_ASKS) {
		smallIrq(MAIN, true);
	}
}

static void show(struct KonamiPicture* p) {
	for (int y = p->from; y < p->to; y++) {
		unsigned const down = (unsigned) (y + p->top);
		uint16_t* to = p->dots + (size_t) y * (size_t) p->width;
		for (unsigned column = 0; column < WIDTH / 8; column++, to += 8) {
			unsigned const place = down / 8 * COLUMNS + (column ^ (column >> 1 & 0x10) ^ 0x20);  // (the dots' counter doesn't begin at 0)
			const uint8_t* const row = small.ram + TILES + small.ram[MAP + place] * TILE_BYTES + down % 8 * 2;
			const uint16_t* const colors = pens[small.ram[HOW + place] >> 1 & 7];
			unsigned const dots = row[0] << 8 | row[1];
			for (unsigned x = 0; x < 8; x++) {
				to[x] = colors[dots >> (14 - 2 * x) & 3];
			}
		}
	}
}

// --- The machine ---

static const struct SmallChip chips[] = { { .kind = SMALL_S_DAC, .sides = true, .hertz = DAC_HERTZ, .gain = 0.25 }, { .kind = SMALL_S_END } };

static const struct SmallMachine machines[] = {
	{ .name = "mogura", .width = WIDTH, .first = FIRST, .seen = BLANK - FIRST, .ram = RAM_ALL, .ramAt = RAM_AT, .chips = chips,
		.ports = { "SYSTEM", "P1", "P2", "P3", "P4", "SERVICE" }, .load = boardLoad, .map = map, .line = line, .show = show,
		.cpus = { { SMALL_Z80, MAIN_HERTZ, "maincpu", NULL, NULL, portsRead, portsWrite, false } } },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard moguraBoard = { "Konami mogura", load, smallUnload, smallPower, smallFrame, smallMode };
