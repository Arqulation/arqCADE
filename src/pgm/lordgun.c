/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's igs/lordgun.cpp and lordgun_v.cpp (BSD-3-Clause). */

// IGS's boards of 1994 with the 005 to 008: a 68000 at 10 MHz and a Z80 at 5 MHz, four maps of tiles and up to 256 sprites with 64 colors to a dot, and a
// memory that says which of them is seen. Its address is made of what has a hole at a place and of the priorities of what hasn't. lordgun has light guns, a
// YM3812 and an MSM6295; aliencha a YMF278B and two MSM6295s.

#include "lordgun.h"

#include "../classic/blank.h"
#include "../eeprom.h"
#include "../ppi.h"
#include "../simd.h"
#include "../ym3812.h"
#include "../ymf278b.h"

#include "msm6295.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Samples {
	const uint8_t* rom;
	uint32_t size;
	const uint8_t* half;  // which 256 KB of it the chip reaches
};
static inline uint8_t sampleAt(const struct Samples* m, uint32_t at) {
	uint32_t const from = (uint32_t) *m->half << 18 | at;
	return from < m->size ? m->rom[from] : 0;
}
#define MSM6295_NAME(x) lordgunOki##x
#define MSM6295_BUS const struct Samples
#define MSM6295_ROM(m, s, a) sampleAt((m), (a))
#include "msm6295.inc"

enum {
	CRYSTAL = 20000000, TICKS_SECOND = 3 * CRYSTAL, FRAMES = 60, TICKS_FRAME = TICKS_SECOND / FRAMES, TICKS_US = TICKS_SECOND / 1000000,
	CPU_HERTZ = CRYSTAL / 2, Z80_HERTZ = CRYSTAL / 4, OKI_HERTZ = CRYSTAL / 20, OPL_HERTZ = 3579545, OPL4_HERTZ = 33868800,
	SOUND_RATE = 48000, SAMPLES = SOUND_RATE / FRAMES,
	WIDE = 448, HIGH = 224, LAYERS = 4, HOLE = 0x3F, COLORS = 0x800, STRIP = 8, BLANK_LEVEL = 4,
	SPRITES = 0x100, SPRITE_LEFT = 0x18, SPRITE_SIDE = 16, SPRITE_ROWS = 2 * SPRITE_SIDE,
	GUN_LEFT = 0x3C, GUN_RIGHT = 0x1D8, GUN_TABLE = 0x1A0,
};
static struct {
	struct Arc68k cpu;
	struct ArcZ80 z80;
	struct ArcClock clock, z80Clock, okiClock, fmClock;
	uint16_t work[0x8000], priorities[0x8000], far[0x8000];
	uint16_t layers[0x4000];               // two maps, and memory that nothing shows
	uint16_t text[0x1000], lines[0x800], sprites[0x800], colors[COLORS];
	uint16_t scroll[2][LAYERS];
	uint8_t sound[0x1000];
	struct ArcPpi ppi[2];
	struct Msm6295 oki[2];
	struct Ym3812 opl;
	struct Ymf278b opl4;
	int64_t okiAt[2];
	uint16_t gun[2][2];
	uint8_t command[2];
	uint8_t check;                         // the number in the protection
	uint8_t outputs;                       // what the program last wrote to the first 8255's port B
	uint8_t white;
	uint8_t bank[2];
	uint8_t late;
} board;
static struct {
	struct Eeprom eeprom;                  // (the last: what it holds is kept, and saved apart)
} lasting;
static struct Hardware {
	uint8_t* dots[3];                      // of the two memories of tiles and of the sprites', a byte each, in strips eight wide
	uint32_t strips[3];                    // the rows in all of those strips, less one
	struct Samples samples[2];
	struct Ymf278bRom waves;
	const uint32_t *dips[3], *ports[3], *service, *gun[2][2];
	uint16_t counts[WIDE];                 // what a gun has to read for each place across the picture, by the game's own table
	bool guns, counted;
} hw;
static struct Arc68kBus bus;
static struct ArcZ80Bus soundBus;
static struct ArcStream oki[2], fm;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static int32_t microseconds(void) {
	return (int32_t) (nowTicks() / TICKS_US);
}

static void acknowledge(int level) {
	arc68kIrq(&board.cpu, 0);
	(void) level;
}

static inline unsigned bit(unsigned value, unsigned n) {
	return value >> n & 1;
}

// --- Sound ---

static uint64_t z80Ticks(void) {
	return arcTicks(&board.z80Clock, arcZ80Now());
}

static void fmTo(uint64_t ticks) {
	int64_t const clock = arcCycles(&board.fmClock, ticks);
	if (hw.guns) {
		ym3812To(&board.opl, clock, &fm);
	} else {
		ymf278bTo(&board.opl4, &hw.waves, clock, &fm, true);
	}
}

static void okiTo(unsigned n, uint64_t ticks) {
	enum { MOST = 256 };
	int64_t const clock = arcCycles(&board.okiClock, ticks), each = lordgunOkiDivider(&board.oki[n]);
	int32_t out[MOST];
	while (hw.samples[n].rom && clock - board.okiAt[n] >= each) {
		int64_t const due = (clock - board.okiAt[n]) / each;
		unsigned const count = due < MOST ? (unsigned) due : MOST;
		if (!lordgunOkiRun(&hw.samples[n], &board.oki[n], out, count)) {
			memset(out, 0, count * sizeof(out[0]));
		}
		for (unsigned i = 0; i < count; i++) {
			arcStreamAdd(&oki[n], out[i], out[i]);
		}
		board.okiAt[n] += count * each;
	}
}

// What the FM chip's timers ask for, and when they next may
static void fmPins(void) {
	int64_t next = hw.guns ? ym3812Next(&board.opl) : ymf278bNext(&board.opl4);
	board.z80.irq = hw.guns ? ym3812Irq(&board.opl) : ymf278bIrq(&board.opl4);
	if (next != INT64_MAX) {
		uint64_t const ticks = arcTicks(&board.fmClock, next);
		next = arcCycles(&board.z80Clock, ticks);
		next += arcTicks(&board.z80Clock, next) < ticks;
	}
	board.z80.event = next;
}

static void event(int64_t now) {
	fmTo(z80Ticks());
	fmPins();
	board.z80.event = board.z80.event <= now ? now + 1 : board.z80.event;
}

static uint8_t soundIn(uint16_t port) {
	switch (port) {
	case 0x3000: return board.command[1];
	case 0x4000: return board.command[0];
	case 0x2000: case 0x7400: case 0x7800:
		if (hw.guns == (port == 0x2000)) {
			unsigned const n = port == 0x7800;
			okiTo(n, z80Ticks());
			return lordgunOkiRead(&board.oki[n]);
		}
		return 0;
	case 0x7000:
		if (!hw.guns) {
			uint64_t const now = z80Ticks();
			fmTo(now);
			uint8_t const data = ymf278bRead(&board.opl4, &hw.waves, 0, arcCycles(&board.fmClock, now));
			fmPins();
			return data;
		}
		return 0;
	default: return 0;
	}
}

static void okiWrite(unsigned n, uint8_t data) {
	okiTo(n, z80Ticks());
	lordgunOkiWrite(&hw.samples[n], &board.oki[n], data);
}

static void soundOut(uint16_t port, uint8_t data) {
	uint64_t const now = z80Ticks();
	if (hw.guns) {
		if (port == 0x1000 || port == 0x1001) {
			fmTo(now);
			ym3812Write(&board.opl, port & 1, data);
			fmPins();
		} else if (port == 0x2000) {
			okiWrite(0, data);
		} else if (port == 0x6000) {
			okiTo(0, now);
			board.bank[0] = bit(data, 1);
		}
	} else if (port >= 0x7000 && port < 0x7006) {
		fmTo(now);
		ymf278bWrite(&board.opl4, &hw.waves, port & 7, data, arcCycles(&board.fmClock, now));
		fmPins();
	} else if (port == 0x7400 || port == 0x7800) {
		okiWrite(port == 0x7800, data);
	}
}

static uint8_t soundRead(uint16_t address) {
	(void) address;
	return 0;
}

static void soundWrite(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

static void z80To(uint64_t ticks) {
	arcZ80Run(&board.z80, &soundBus, arcCycles(&board.z80Clock, ticks));
}

// --- The 68000's bus, where it isn't memory ---

// Where a gun points when the program asks for it: in counts of the chip that watches the beam, or 0 and 0 for a gun that sees no light. The program turns
// the counts across into a place with a table. The gun's counts here are those that give the place that is pointed at.
static void gunSee(unsigned which) {
	unsigned x = *hw.gun[which][0], y = *hw.gun[which][1];
	if (x <= GUN_LEFT || y >= HIGH) {
		x = y = 0;
	} else if (hw.counted && !arcMameLike) {
		x = hw.counts[(x - GUN_LEFT) * (WIDE - 1) / (GUN_RIGHT - GUN_LEFT)] + (*hw.dips[0] & 2 ? 0x25 : 0x2C);  // (two makers' guns)
	}
	board.gun[which][0] = (uint16_t) x, board.gun[which][1] = (uint16_t) y;
}

static void outputsSet(uint8_t data) {
	if (hw.guns) {
		for (unsigned i = 0; i < 2; i++) {
			if (data & ~board.outputs & 4 << i) {
				gunSee(i);
			}
		}
		board.white = data >> 7;
		eepromSet(&lasting.eeprom, data & 0x10, data & 0x20, data & 0x40, microseconds());
	} else {
		board.white = !(data & 2);
		eepromSet(&lasting.eeprom, data & 0x20, data & 0x40, data & 0x80, microseconds());
	}
	board.outputs = data;
}

static uint8_t dipsRead(void) {
	uint8_t const which = arcPpiPins(&board.ppi[0], 2, 0xFF);
	unsigned data = 0xFF;
	data &= which & 0x40 ? 0xFF : *hw.dips[0];
	data &= which & 0x20 ? 0xFF : *hw.dips[2];
	data &= which & 0x10 ? 0xFF : *hw.dips[1];
	return (uint8_t) data;
}

static uint8_t ppiRead(unsigned which, unsigned port) {
	unsigned outside = 0xFF;
	if (which) {
		outside = port < 3 ? *hw.ports[port] : 0xFF;
	} else if (hw.guns) {
		outside = port == 0 ? (*hw.dips[0] & 0x7F) | (unsigned) eepromOut(&lasting.eeprom, microseconds()) << 7 : port == 2 ? *hw.service : 0xFF;
	} else {
		outside = port == 0 ? dipsRead() : port == 2 ? (*hw.service & 0xFE) | eepromOut(&lasting.eeprom, microseconds()) : 0xFF;
	}
	return arcPpiRead(&board.ppi[which], port, (uint8_t) outside);
}

static void ppiWrite(unsigned which, unsigned port, uint8_t data) {
	arcPpiWrite(&board.ppi[which], port, data);
	if (!which && (port == 1 || port == 3)) {
		outputsSet(arcPpiPins(&board.ppi[0], 1, 0xFF));
	}
}

// Every board has a small number that certain accesses change, by address lines 6 and 7; the game asks whether it is as it should be.
static uint16_t checkRead(uint32_t address) {
	unsigned const x = board.check, how = address >> 6 & 3;
	if (how == 2) {
		return hw.guns ? ((x & 0x11) == 0x01 || (x & 0x06) == 0x02 || (x & 0x09) == 0x08 ? 0x10 : 0) : ((x & 0x11) == 0 || (x & 0x06) != 0x06 || (x & 0x18) == 0 ? 0x20 : 0);
	} else if (how == 1) {
		board.check = (uint8_t) (hw.guns ? (bit(x, 0) | bit(x, 1)) << 4 | bit(~x, 2) << 3 | (bit(~x, 4) | bit(x, 0)) << 2 | bit(x, 3) << 1 | (bit(~x, 0) | bit(x, 2))
			: (bit(x, 3) ^ bit(x, 2)) << 4 | (bit(x, 2) ^ bit(x, 1)) << 3 | (bit(x, 1) ^ bit(x, 0)) << 2 | (bit(x, 4) ^ bit(x, 0)) << 1 | (bit(x, 4) ^ bit(x, 3)));
	} else if (how == 0 && !hw.guns) {
		board.check = (x - 1) & 0x1F;
	}
	return 0;
}

static void checkWrite(uint32_t address) {
	unsigned const how = address >> 6 & 3;
	if (how == 3) {
		board.check = 0;
	} else if (how == 0 && hw.guns) {
		board.check = (board.check + 1) & 0x1F;
	}
}

static bool isCheck(uint32_t address) {
	uint32_t const at = hw.guns ? 0x50A900 : 0x50B900;
	return address >= at && address < at + 0x100;
}

static uint16_t read(uint32_t address, uint16_t mask) {
	if ((address >= 0x506000 && address < 0x506008) || (address >= 0x508000 && address < 0x508008)) {
		return mask & 0xFF ? ppiRead(address >= 0x508000, address >> 1 & 3) : 0;
	}
	if (hw.guns && address >= 0x503800 && address < 0x504000 && !(address & 0x1FF)) {
		return board.gun[address >> 9 & 1][address >> 10 & 1];
	}
	return isCheck(address) ? checkRead(address) : 0;
}

static void write(uint32_t address, uint16_t data, uint16_t mask) {
	if (address >= 0x502000 && address < 0x503000) {
		if (!(address & 0x1FF)) {
			uint16_t* const to = &board.scroll[address >> 11 & 1][address >> 9 & 3];
			*to = (*to & ~mask) | (data & mask);
		}
	} else if (address == 0x504000) {
		z80To(nowTicks());
		board.command[0] = mask & 0x00FF ? (uint8_t) data : board.command[0];
		board.command[1] = mask & 0xFF00 ? (uint8_t) (data >> 8) : board.command[1];
		board.z80.nmi = 1;
	} else if ((address >= 0x506000 && address < 0x506008) || (address >= 0x508000 && address < 0x508008)) {
		if (mask & 0xFF) {
			ppiWrite(address >= 0x508000, address >> 1 & 3, (uint8_t) data);
		}
	} else if (isCheck(address)) {
		checkWrite(address);
	}
}

// --- The picture ---

static const struct Layer {
	uint8_t side, columns, rows;           // all as powers of two
	uint8_t memory, color;
} layerKinds[LAYERS] = { { 3, 8, 6, 0, 0x14 }, { 4, 7, 5, 1, 0x18 }, { 5, 6, 4, 1, 0x1C }, { 3, 6, 5, 0, 0x10 } };

// Whole strips from `room` on: gives back where in it the line starts
static const uint16_t* layerLine(unsigned which, unsigned line, uint16_t room[WIDE + STRIP]) {
	const struct Layer* const l = &layerKinds[which];
	const uint16_t* const maps[LAYERS] = { board.far, board.layers, board.layers + 0x2000, board.text };
	const uint8_t* const dots = hw.dots[l->memory];
	uint32_t const strips = hw.strips[l->memory];
	unsigned const last = (1u << l->side) - 1, columns = (1u << l->columns) - 1;
	unsigned const y = (line + board.scroll[1][which]) & ((1u << (l->side + l->rows)) - 1);
	unsigned x = board.scroll[0][which] + (which == 1 ? board.lines[2 * y + 1] : 0);
	const uint16_t* const row = maps[which] + ((size_t) (y >> l->side) << l->columns) * 2;
	unsigned const inside = x & 7;
	x &= ~7u;
	for (unsigned at = 0; at < inside + WIDE; at += STRIP, x += STRIP) {
		const uint16_t* const cell = row + (x >> l->side & columns) * 2;
		bool const turned = bit(cell[0], 15);
		unsigned const down = (y & last) ^ (bit(cell[0], 14) ? last : 0), across = (x & last) ^ (turned ? last : 0);
		uint32_t const from = ((((uint32_t) cell[1] << (l->side - 3)) + (across >> 3)) << l->side) + down;
		uint16_t const pens = (uint16_t) ((cell[0] >> 9 & 7) << 11 | (l->color + (cell[0] >> 4 & 3)) << 6);
		Dots const eight = dotsTurned(dots + (size_t) (from & strips) * STRIP, turned);
		dotsStore(room + at, eight | (pens & (Dots) (eight != HOLE)));
	}
	return room + inside;
}

static void spritesDraw(uint16_t* to) {
	for (unsigned i = 0; i < WIDE * HIGH; i++) {
		to[i] = HOLE;
	}
	for (unsigned n = 0; n < SPRITES && !(board.sprites[4 * n + 1] & 0x100); n++) {
		const uint16_t* const s = board.sprites + 4 * n;
		unsigned const attributes = s[1], wide = (attributes & 0x0F) + 1, tall = (s[0] >> 12) + 1;
		bool const flipX = bit(attributes, 15), flipY = bit(attributes, 14);
		uint16_t const pens = (uint16_t) ((attributes >> 9 & 7) << 11 | (attributes & 0x00F0) << 2);
		int const left = (int16_t) (s[3] - SPRITE_LEFT), top = (int) ((s[0] & 0xFFF) ^ 0x800) - 0x800;
		for (unsigned line = 0; line < tall * SPRITE_SIDE; line++) {
			int const y = top + (int) line;
			if (y < 0 || y >= HIGH) {
				continue;
			}
			unsigned const down = flipY ? tall * SPRITE_SIDE - 1 - line : line;
			for (unsigned strip = 0; strip < 2 * wide; strip++) {
				int const x = left + (int) strip * STRIP;
				if (x <= -STRIP || x >= WIDE) {
					continue;
				}
				unsigned const across = flipX ? 2 * wide - 1 - strip : strip;
				uint32_t const code = (uint16_t) (s[2] + (across >> 1) * 0x10 + (down >> 4));
				const uint8_t* const eight = hw.dots[2] + (size_t) ((code * SPRITE_ROWS + (across & 1) * SPRITE_SIDE + (down & 15)) & hw.strips[2]) * STRIP;
				uint16_t* const at = to + y * WIDE + x;
				if (x >= 0 && x <= WIDE - STRIP) {
					Dots const dots = dotsTurned(eight, flipX);
					dotsStore(at, dotsPick((Dots) (dots != HOLE), dots | pens, dotsLoad(at)));
					continue;
				}
				for (int k = x < 0 ? -x : 0, end = WIDE - x < STRIP ? WIDE - x : STRIP; k < end; k++) {
					uint8_t const dot = eight[flipX ? 7 - k : k];
					if (dot != HOLE) {
						at[k] = pens | dot;
					}
				}
			}
		}
	}
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint16_t sprites[WIDE * HIGH];
	uint16_t rooms[LAYERS][WIDE + STRIP];
	static uint32_t colors[COLORS];
	static const uint8_t shown[8] = { 0, 0, 0, 4, 3, 0, 1, 2 };  // what each number in the priorities stands for: a map, or 4 for the sprites
	if (board.white) {
		memset(arcPicture, 0xFF, WIDE * HIGH * sizeof(arcPicture[0]));
		return;
	}
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.colors[i];
		colors[i] = (c & 15) * 0x110000 | (c >> 4 & 15) * 0x1100 | (c >> 8 & 15) * 0x11;
	}
	spritesDraw(sprites);
	for (unsigned y = 0; y < HIGH; y++) {
		uint32_t* const to = arcPicture + y * WIDE;
		const uint16_t* pens[LAYERS + 1] = { [LAYERS] = sprites + y * WIDE };
		for (unsigned i = 0; i < LAYERS; i++) {
			pens[i] = layerLine(i, y, rooms[i]);
		}
		for (unsigned x = 0; x < WIDE; x += 8) {
			static const uint8_t hole[LAYERS + 1] = { 0, 1, 2, 4, 3 }, priority[LAYERS + 1] = { 11, 5, 16, 14, 8 };  // their places in the address (the third's: none)
			Dots at = { 0 };
			for (unsigned i = 0; i <= LAYERS; i++) {
				Dots const eight = dotsLoad(pens[i] + x);
				at |= (Dots) (eight == HOLE) & (uint16_t) (1u << hole[i]);
				at |= i == 2 ? at : eight >> 11 << priority[i];
			}
			uint16_t place[8], dots[8];
			dotsStore(place, at & 0x7FFF);
			Dots const other = (Dots) ((at & 0x7FFF) != place[0]);
			uint64_t others[2];
			memcpy(others, &other, sizeof(others));
			if (!(others[0] | others[1])) {      // as mostly: one layer is in front for all eight
				memcpy(dots, pens[shown[board.priorities[place[0]] & 7]] + x, sizeof(dots));
			} else {
				for (unsigned k = 0; k < 8; k++) {
					dots[k] = pens[shown[board.priorities[place[k]] & 7]][x + k];
				}
			}
			for (unsigned k = 0; k < 8; k++) {
				to[x + k] = colors[dots[k] & 0x7FF];
			}
		}
	}
}

static bool stripsLoad(unsigned which, const char* tag) {
	const struct ArcMemory* const m = arcMemory(tag);
	uint32_t const third = m ? (uint32_t) (m->size / 3) : 0, strips = third / 2;
	if (!third || (strips & (strips - 1))) {
		return false;
	}
	uint8_t* const dots = malloc((size_t) strips * STRIP);
	if (!dots) {
		return false;
	}
	for (uint32_t i = 0; i < strips; i++) {
		const uint8_t* const from = m->data + 2 * i;
		for (unsigned x = 0; x < STRIP; x++) {
			unsigned dot = 0;
			for (unsigned part = 3; part-- > 0;) {
				const uint8_t* const two = from + (size_t) part * third;
				dot = dot << 2 | bit(two[1], 7 - x) << 1 | bit(two[0], 7 - x);
			}
			dots[(size_t) i * STRIP + x] = (uint8_t) dot;
		}
	}
	hw.dots[which] = dots, hw.strips[which] = strips - 1;
	return true;
}

// The program's table from a gun's counts to places, by the instructions that look into it, turned round
static void countsMake(const uint16_t* program, uint32_t words) {
	static const uint16_t looks[] = { 0x3570, 0x0800, 0x0022 };  // MOVE.W (0,A0,D0.L),(34,A2), after a MOVEA.L #table,A0
	for (uint32_t i = 3; i + 3 <= words && !hw.counted; i++) {
		if (memcmp(program + i, looks, sizeof(looks)) || program[i - 3] != 0x207C) {
			continue;
		}
		uint32_t const table = ((uint32_t) program[i - 2] << 16 | program[i - 1]) / 2;
		if (table + GUN_TABLE > words) {
			continue;
		}
		for (unsigned x = 0, n = 0; x < WIDE; x++) {
			while (n + 1 < GUN_TABLE && program[table + n] < x) {
				n++;
			}
			hw.counts[x] = (uint16_t) n;
		}
		hw.counted = true;
	}
}

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) CPU_HERTZ * arcCpuPercent / 100, TICKS_SECOND);
	arcClockRate(&board.z80Clock, Z80_HERTZ, TICKS_SECOND);
	arcClockRate(&board.okiClock, OKI_HERTZ, TICKS_SECOND);
	arcClockRate(&board.fmClock, hw.guns ? OPL_HERTZ : OPL4_HERTZ, TICKS_SECOND);
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	arcZ80Loaded(&board.z80);
	board.bank[0] &= 1, board.bank[1] = 0, board.white &= 1, board.late &= 1, board.check &= 0x1F;
	if (hw.guns) {
		ym3812Loaded(&board.opl);
	} else {
		ymf278bLoaded(&board.opl4);
	}
	arcStreamLoaded(&fm);
	for (unsigned i = 0; i < 2 && hw.samples[i].rom; i++) {
		lordgunOkiLoaded(&board.oki[i]);
		arcStreamLoaded(&oki[i]);
	}
	eepromLoaded(&lasting.eeprom);
}

static void unload(void) {
	for (unsigned i = 0; i < 3; i++) {
		free(hw.dots[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	const char* const machine = arcGame.set->machine;
	memset(&hw, 0, sizeof(hw));
	hw.guns = !strcmp(machine, "lordgun");
	if (!hw.guns && strcmp(machine, "aliencha")) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("soundcpu");
	const struct ArcMemory *const samples[2] = { arcMemory("oki1"), arcMemory("oki2") }, *const waves = arcMemory("ymf"), *const first = arcMemory("eeprom");
	if (!program || program->size < 0x100000 || !sound || sound->size < 0x10000 || !samples[0] || (!hw.guns && (!samples[1] || !waves))
			|| !stripsLoad(0, "tiles0") || !stripsLoad(1, "tiles1") || !stripsLoad(2, "sprites")) {
		snprintf(problem, size, "A memory of this set is missing");
		unload();
		return false;
	}
	arcWordsToHost(program->data, program->size);
	uint16_t* const words = (uint16_t*) program->data;
	for (uint32_t i = 0; hw.guns && i < program->size / 2; i++) {
		words[i] ^= (i & 0x0120) == 0x0100 || (i & 0x0A00) == 0x0800 ? 0x0010 : 0;
	}
	if (hw.guns) {
		countsMake(words, (uint32_t) program->size / 2);
	}
	for (unsigned i = 0; i < 2 && samples[i]; i++) {
		hw.samples[i] = (struct Samples) { samples[i]->data, (uint32_t) samples[i]->size, &board.bank[i] };
	}
	if (waves) {
		hw.waves = (struct Ymf278bRom) { .data = waves->data, .size = (uint32_t) waves->size };
	}
	hw.dips[0] = arcPort(hw.guns ? "DIP" : "DIP1"), hw.dips[1] = arcPort("DIP2"), hw.dips[2] = arcPort("DIP3");
	hw.ports[0] = arcPort(hw.guns ? "START1" : "P1"), hw.ports[1] = arcPort(hw.guns ? "START2" : "P2"), hw.ports[2] = arcPort("COIN");
	hw.service = arcPort("SERVICE");
	hw.gun[0][0] = arcPort("LIGHT0_X"), hw.gun[0][1] = arcPort("LIGHT0_Y"), hw.gun[1][0] = arcPort("LIGHT1_X"), hw.gun[1][1] = arcPort("LIGHT1_Y");

	memset(&bus, 0, sizeof(bus));
	bus.readOther = read, bus.writeOther = write, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0x000000, (uint32_t) program->size - 1, words, NULL);
	arc68kMap(&bus, 0x200000, 0x20FFFF, board.work, board.work);
	arc68kMap(&bus, 0x210000, 0x21FFFF, board.priorities, board.priorities);
	arc68kMap(&bus, 0x300000, 0x30FFFF, board.far, board.far);
	arc68kMap(&bus, 0x310000, 0x317FFF, board.layers, board.layers);
	arc68kMap(&bus, 0x318000, 0x319FFF, board.text, board.text);
	arc68kMap(&bus, 0x31C000, 0x31CFFF, board.lines, board.lines);
	arc68kMap(&bus, 0x400000, 0x400FFF, board.sprites, board.sprites);
	arc68kMap(&bus, 0x500000, 0x500FFF, board.colors, board.colors);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.event = event;
	arcZ80Map(&soundBus, 0x0000, 0xEFFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0xF000, 0xFFFF, board.sound, board.sound);

	arcOutput.width = WIDE, arcOutput.height = HIGH;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(board.work), sizeof(board.work), 0x200000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.priorities, sizeof(board.priorities), 0x210000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.far, sizeof(board.far), 0x300000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.layers, sizeof(board.layers), 0x310000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.text, sizeof(board.text), 0x318000 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.lines, 0x800, 0x31C000 };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) board.sprites, 0x800, 0x400000 };
	arcWatched[7] = (struct ArcWork) { (uint8_t*) board.colors, sizeof(board.colors), 0x500000 };

	uint8_t* const settings = lasting.eeprom.data;
	memset(settings, 0xFF, sizeof(lasting.eeprom.data));
	for (unsigned i = 0; first && first->size == sizeof(lasting.eeprom.data) && i < sizeof(lasting.eeprom.data); i++) {
		settings[i] = first->data[i ^ 1];  // (the dump has the words' low bytes first)
	}
	arcKept = (struct ArcKept) { settings, sizeof(lasting.eeprom.data) };
	arcStatePart(&lasting, offsetof(__typeof__(lasting), eeprom) + offsetof(struct Eeprom, data), NULL);
	arcStreamPart(&fm);
	for (unsigned i = 0; i < 2 && hw.samples[i].rom; i++) {
		arcStreamPart(&oki[i]);
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcPpiReset(&board.ppi[0]);
	arcPpiReset(&board.ppi[1]);
	eepromPower(&lasting.eeprom, true);
	if (hw.guns) {
		ym3812Power(&board.opl);
		arcStreamSet(&fm, (double) OPL_HERTZ / YM3812_SAMPLE, SOUND_RATE, 1.0);
	} else {
		ymf278bPower(&board.opl4);
		arcStreamSet(&fm, (double) OPL4_HERTZ / YMF278B_SAMPLE, SOUND_RATE, 0.5);
	}
	for (unsigned i = 0; i < 2 && hw.samples[i].rom; i++) {
		lordgunOkiPower(&board.oki[i], true);
		arcStreamSet(&oki[i], (double) OKI_HERTZ / lordgunOkiDivider(&board.oki[i]), SOUND_RATE, hw.guns ? 16.0 : 8.0);
	}
	arcZ80Power(&board.z80);
	fmPins();
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void soundFrame(void) {
	static int32_t sums[2 * SAMPLES];
	z80To(TICKS_FRAME);
	fmTo(TICKS_FRAME);
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&fm, sums, SAMPLES);
	if (hw.guns) {
		ym3812Frame(&board.opl, arcClockFrame(&board.fmClock, TICKS_FRAME));
	} else {
		for (unsigned i = 0; i < SAMPLES; i++) {  // (one speaker)
			sums[2 * i] = sums[2 * i + 1] = sums[2 * i] + sums[2 * i + 1];
		}
		ymf278bFrame(&board.opl4, arcClockFrame(&board.fmClock, TICKS_FRAME));
	}
	okiTo(0, TICKS_FRAME);
	okiTo(1, TICKS_FRAME);
	int64_t const okiFrame = arcClockFrame(&board.okiClock, TICKS_FRAME);
	for (unsigned i = 0; i < 2 && hw.samples[i].rom; i++) {
		arcStreamMix(&oki[i], sums, SAMPLES);
		board.okiAt[i] -= okiFrame;
	}
	arcZ80Frame(&board.z80, arcClockFrame(&board.z80Clock, TICKS_FRAME));
	arcSoundFinish(sums, SAMPLES);
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (!board.late) {
		arc68kIrq(&board.cpu, BLANK_LEVEL);
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, blankCycles(&board.clock, TICKS_FRAME, FRAMES));
	draw();
	soundFrame();
	eepromFrame(&lasting.eeprom, TICKS_FRAME / TICKS_US);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard lordgunBoard = { "IGS's 005 to 008", load, unload, power, frame, mode };
