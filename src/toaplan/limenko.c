/* Copyright (c) Pierpaolo Prazzoli
 * Copyright (c) Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/limenko.cpp (BSD-3-Clause). */

// Limenko's board of 2000 (LMSYS): an E1-32XN, three maps of 8x8 tiles, a list of sprites from 8x8 to 64x64 dots that is drawn when the program says so, and a
// QS1000. Another maker's (spotty) has the same graphics chip, with an AT89C4051 and an MSM6295 for the sound.

#include "limenko.h"
#include "../cpu8051.h"
#include "../e132.h"
#include "../eeprom.h"
#include "dots.h"
#include "qsside.h"
#include "side.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 384, HEIGHT = 240, FRAMES = 60, TICKS = 12000000, FRAME = TICKS / FRAMES, MICROSECOND = TICKS / 1000000, CLOCK = 80000000, MCU = 4000000 / ARC_8051_DIVIDER,
	RAM = 0x200000, WINDOW = 0x20000, BACKUP = 0x1000, OTHER = 0x4D4, EDGE = 64,
	VIDEO = 0x20000, MAPS = 3, MAP = 0x8000, ACROSS = 128, DOWN = 64, TILE = 8, LISTS = 0x18000, LIST = 0x1000, TAKEN = LIST + 8, PALETTE = 0x1C000, COLORS = 0x1000,
	PLACES = 0x1FFEC,                        // four longwords: what is on and how many sprites there are, then where the maps are, the front one's first
	ABOVE = 0x2000, BEHIND = 0x1000,         // a sprite's dots: over all of it, or below the front map
};
enum { DATA_AT = 0x40000000, OTHER_AT = 0x40002000, VIDEO_AT = 0x80000000, SWAP_AT = 0x8003E000 };

static struct {
	const uint8_t* dots;
	uint32_t size;
	const uint32_t* inputs[3];
	uint32_t half;                           // the bit of the third port that says which half of the list is shown
	struct Arc8051Bus mcu;
	bool spotty, hearts;
} hw;
static struct {
	struct E132 cpu;
	struct ArcClock clock, mcuClock;
	struct Arc8051 mcu;
	uint16_t video[VIDEO / 2];
	uint16_t taken[TAKEN / 2];               // the list that was drawn last,
	uint16_t shown, next;                    // the number of its sprites less one, and the next one's
	uint16_t other[OTHER / 2];
	uint8_t half, late;
	uint8_t latch, waits;                    // spotty's command, which hasn't been taken yet
	uint8_t bus, lines;                      // what is on the MCU's ports 1 and 3
	uint8_t spare[2];
} board;
static uint16_t ram[RAM / 2];
static struct {
	struct Eeprom chip;                      // (its data are at its end)
	uint16_t backup[BACKUP / 2];             // hrthouse's memory on a battery
} kept;
static struct E132Bus bus;

static uint32_t now(void) {
	return (uint32_t) arcTicks(&board.clock, e132Now());
}

static uint32_t videoLong(uint32_t at) {
	return (uint32_t) board.video[at / 2] << 16 | board.video[at / 2 + 1];
}

// --- spotty's MCU: port 1 is the data bus, port 3 has the strobes ---

static void mcuTo(uint32_t ticks) {
	arc8051Run(&board.mcu, &hw.mcu, arcCycles(&board.mcuClock, ticks));
}

static uint8_t mcuIn(unsigned port) {
	return port == 1 ? board.bus : port == 3 ? (board.waits ? 0 : 4) : 0xFF;
}

static void mcuOut(unsigned port, uint8_t data) {
	uint64_t const at = arcTicks(&board.mcuClock, board.mcu.clock);
	if (port == 1) {
		board.bus = data;
	} else if (port == 3) {
		uint8_t const falls = board.lines & ~data, chip = !(data & 0x80);
		if (falls & 1 && chip) {
			board.bus = sideOkiRead(at, 0);
		}
		if (falls & 2 && chip) {
			sideOkiWrite(at, 0, board.bus);
		}
		if (falls & 8) {
			board.bus = board.latch, board.waits = 0;
		}
		board.lines = data;
	}
}

// --- What the Hyperstone sees beside its memories ---

static uint32_t in(uint32_t port) {
	uint32_t const settingsBit = 0x00800000;
	switch (port) {
	case 0x0000: e132Steady(); return *hw.inputs[0];
	case 0x0200: e132Steady(); return *hw.inputs[1];
	case 0x0400:
		e132Steady();
		return (*hw.inputs[2] & ~(settingsBit | hw.half)) | (eepromOut(&kept.chip, (int32_t) (now() / MICROSECOND)) ? settingsBit : 0) | (board.half ? hw.half : 0);
	default: return 0;
	}
}

static void out(uint32_t port, uint32_t data) {
	if (port == 0x1200) {
		eepromSet(&kept.chip, data >> 16 & 1, data >> 17 & 1, data >> 18 & 1, (int32_t) (now() / MICROSECOND));
	} else if (port == 0x1400 && hw.spotty) {
		mcuTo(now());
		board.latch = (uint8_t) (data >> 16), board.waits = 1;
	} else if (port == 0x1400) {
		qsSideCommand(now(), (uint8_t) (data >> 16));
	}
}

static uint16_t* smallAt(uint32_t address) {
	if (hw.spotty) {
		return address - OTHER_AT < OTHER ? &board.other[(address - OTHER_AT) / 2] : NULL;
	}
	return hw.hearts && address - DATA_AT < BACKUP ? &kept.backup[(address - DATA_AT) / 2] : NULL;
}

// Where MAME shortens these programs' waiting by 50 cycles a round: they count the rounds, for their random numbers. For the comparison with it only
static const struct {
	uint32_t at, pc;
} waiting[] = { { 0x6626C, 0x8560 }, { 0x2639C, 0xF538 } };  // spotty, hrthouse

static uint16_t readOther(uint32_t address, uint16_t mask) {
	const uint16_t* const word = smallAt(address);
	(void) mask;
	if (address < RAM) {
		if (address == waiting[hw.hearts].at && e132Pc() == waiting[hw.hearts].pc) {
			e132Wait(50);
		}
		return ram[address / 2];
	}
	return word ? *word : 0;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	uint16_t* const word = smallAt(address);
	if (word) {
		*word = (uint16_t) ((*word & ~mask) | (data & mask));
	} else if (address == SWAP_AT) {
		// The program has written a list: from now on it is drawn, while the program has the other half
		board.half ^= 1;
		memcpy(board.taken, board.video + (LISTS + board.half * LIST) / 2, sizeof(board.taken));
		board.shown = board.next;
		board.next = board.video[PLACES / 2] & 0x3FF;
	}
}

static void taken(unsigned line) {
	e132Line(&board.cpu, line, false);
}

// --- The picture ---

static uint16_t sprites[HEIGHT][EDGE + WIDTH + EDGE];

static void spriteDraw(uint32_t place, uint32_t look) {
	int const wide = (int) (place >> 25 & 7) * 8 + 8, high = (int) (place >> 9 & 7) * 8 + 8;
	bool const across = place >> 28 & 1, down = place >> 12 & 1;
	uint32_t const at = (look & 0x7FFFF) * TILE * TILE;
	uint16_t const above = look >> 26 & 1 ? BEHIND : ABOVE, color = (uint16_t) (above | (look >> 28) << 8);
	int left = place >> 16 & 0x1FF, top = place & 0x1FF;
	if (at + (uint32_t) (wide * high) > hw.size) {
		return;
	}
	left -= left >= WIDTH ? 0x200 : 0;       // (it comes in again at the other side)
	if (left <= -wide) {
		return;
	}
	for (int line = 0; line < high; line++) {
		int const y = (top + line) & 0x1FF;
		if (y >= HEIGHT) {
			continue;
		}
		const uint8_t* const from = hw.dots + at + (down ? high - 1 - line : line) * wide;
		uint16_t* const to = sprites[y] + EDGE + left;
		for (int x = 0; x < wide; x += 8) {
			Dots const d = dotsTurned(from + (across ? wide - 8 - x : x), across), below = dotsLoad(to + x);
			dotsStore(to + x, dotsPick((Dots) (d != 0) & (Dots) (below < above), d + color, below));
		}
	}
}

static void mapLine(unsigned map, unsigned y, uint16_t* to, bool solid) {
	uint32_t const place = videoLong(PLACES + 4 + 4 * map);
	unsigned const line = (y + place) % (DOWN * TILE), right = (place >> 16) % (ACROSS * TILE);
	uint32_t const tiles = hw.size / (TILE * TILE);
	to -= right % TILE;
	for (unsigned i = 0; i <= WIDTH / TILE; i++, to += TILE) {
		uint32_t const cell = videoLong(map * MAP + (line / TILE * ACROSS + (right / TILE + i) % ACROSS) * 4);
		Dots const d = dotsWide(hw.dots + (size_t) ((cell & 0x7FFFF) % tiles) * TILE * TILE + line % TILE * TILE), color = d + (uint16_t) ((cell >> 28) << 8);
		dotsStore(to, solid ? color : dotsPick((Dots) (d != 0), color, dotsLoad(to)));
	}
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	unsigned const on = board.video[PLACES / 2 + 1];
	static uint32_t colors[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const w = board.video[PALETTE / 2 + i], red = w & 31, green = w >> 5 & 31, blue = w >> 10 & 31;
		colors[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
	memset(sprites, 0, sizeof(sprites));
	for (unsigned n = 0; n <= board.shown && n < TAKEN / 8 && on & 8; n++) {
		const uint16_t* const s = board.taken + 4 * n;
		if (s[0] & 0x8000) {
			spriteDraw((uint32_t) s[0] << 16 | s[1], (uint32_t) s[2] << 16 | s[3]);
		}
	}
	for (unsigned y = 0; y < HEIGHT; y++) {
		uint16_t line[TILE + WIDTH + TILE], front[TILE + WIDTH + TILE];
		memset(line, 0, sizeof(line)), memset(front, 0, sizeof(front));
		if (on & 4) {
			mapLine(2, y, line + TILE, true);
		}
		if (on & 2) {
			mapLine(1, y, line + TILE, false);
		}
		if (on & 1) {
			mapLine(0, y, front + TILE, false);
		}
		for (unsigned x = 0; x < WIDTH; x += 8) {
			Dots const s = dotsLoad(sprites[y] + EDGE + x), f = dotsLoad(front + TILE + x), own = s & 0x0FFF;
			Dots const below = dotsPick((Dots) (s != 0), own, dotsLoad(line + TILE + x));
			dotsStore(line + TILE + x, dotsPick((Dots) (s >= ABOVE), own, dotsPick((Dots) (f != 0), f, below)));
		}
		for (unsigned x = 0; x < WIDTH; x++) {
			arcPicture[y * WIDTH + x] = colors[line[TILE + x] % COLORS];
		}
	}
}

// --- Loading ---

static bool memoriesLoad(void) {
	struct ArcMemory *const program = arcMemory("maincpu"), *const data = arcMemory("maindata"), *const dots = arcMemory("gfx");
	if (!program || program->size != (hw.spotty ? 0x100000 : 0x200000) || !dots || dots->size < EDGE * EDGE) {
		return false;
	}
	arcWordsToHost(program->data, program->size);
	e132Map(&bus, 0u - program->size, UINT32_MAX, program->data, NULL);
	hw.dots = dots->data, hw.size = dots->size;
	if (hw.spotty) {                         // two dots a byte, and two of each four bytes aren't there
		const struct ArcMemory* const inside = arcMemory("audiocpu");
		if (!inside || inside->size != 0x1000 || !data || data->size != dots->size) {
			return false;
		}
		for (size_t at = 0; at + 3 < dots->size; at += 4) {
			for (unsigned i = 0; i < 4; i++) {
				dots->data[at + i] = data->data[at + i / 2] >> (i & 1) * 4 & 15;
			}
		}
		hw.mcu = (struct Arc8051Bus) { .rom = inside->data, .mask = inside->size - 1, .in = mcuIn, .out = mcuOut };
		return true;
	}
	if (!hw.hearts) {
		if (!data || data->size != 0x400000) {
			return false;
		}
		arcWordsToHost(data->data, data->size);
		e132Map(&bus, DATA_AT, DATA_AT + (data->size - 1), data->data, NULL);
	}
	return qsSideLoad(TICKS, 0x10000, true);
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CLOCK * arcCpuPercent / 100, board.mcuClock.hertz = MCU;
	board.clock.base = board.mcuClock.base = TICKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= TICKS, board.mcuClock.rest %= TICKS;
	board.half &= 1, board.late &= 1;
	e132Loaded(&board.cpu);
	arc8051Loaded(&board.mcu);
	eepromLoaded(&kept.chip);
	sideLoaded();
	if (!hw.spotty) {
		qsSideLoaded();
	}
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	// Where a set's program has its variables, for the comparison with MAME
	static const struct { const char* init; uint32_t at; } windows[] = { { "dynabomb", 0xD0000 }, { "legendoh", 0x20000 }, { "sb2003", 0x120000 }, { "spotty", 0x50000 } };
	static const char* const ports[3] = { "IN0", "IN1", "IN2" };
	memset(&hw, 0, sizeof(hw));
	memset(&bus, 0, sizeof(bus));
	hw.spotty = !strcmp(arcGame.set->machine, "spotty"), hw.hearts = !strcmp(arcGame.set->machine, "hrthouse");
	struct Side side = { .ticks = TICKS, .rate = hw.spotty ? 0 : QS_SIDE_RATE };
	if (hw.spotty) {
		side.oki[0] = (struct SideOki) { "oki", 4000000 / 4, true, 1.0 };
	}
	if ((!hw.spotty && !hw.hearts && strcmp(arcGame.set->machine, "limenko")) || !memoriesLoad() || !sideLoad(&side)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < 3; i++) {
		hw.inputs[i] = arcPort(ports[i]);
	}
	hw.half = hw.spotty ? 0x00080000 : 0x80000000;
	bus.kind = E132_32X, bus.in = in, bus.out = out, bus.acknowledge = taken, bus.readOther = readOther, bus.writeOther = writeOther;
	e132Map(&bus, 0, RAM - 1, ram, ram);
	if (arcMameLike && (hw.spotty || hw.hearts)) {
		uint32_t const page = waiting[hw.hearts].at & ~0xFFFFu;
		e132Map(&bus, page, page + 0xFFFF, NULL, ram + page / 2);
	}
	e132Map(&bus, VIDEO_AT, VIDEO_AT + (VIDEO - 1), board.video, board.video);
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.frameRate = FRAMES, arcOutput.aspect = 4.0 / 3.0;

	memset(kept.chip.data, 0xFF, sizeof(kept.chip.data));
	memset(kept.backup, 0, sizeof(kept.backup));
	arcKept = (struct ArcKept) { kept.chip.data, sizeof(kept.chip.data) + (hw.hearts ? BACKUP : 0) };
	uint32_t window = 0;
	for (size_t i = 0; i < sizeof(windows) / sizeof(windows[0]); i++) {
		window = strcmp(arcGame.set->init, windows[i].init) ? window : windows[i].at;
	}
	arcWork = (struct ArcWork) { ARC_BIG(ram), sizeof(ram), 0 };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) ram + window, WINDOW, window };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.video, MAPS * MAP, VIDEO_AT };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.video + LISTS, 2 * LIST, VIDEO_AT + LISTS };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.video + PALETTE, 2 * COLORS, VIDEO_AT + PALETTE };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.video + PLACES, 0x10, VIDEO_AT + PLACES };
	arcStatePart(ram, sizeof(ram), NULL);
	arcStatePart(&kept, sizeof(kept), NULL);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(ram, 0, sizeof(ram));
	arcClockSet(&board.clock, (uint64_t) CLOCK * arcCpuPercent / 100, TICKS);
	arcClockSet(&board.mcuClock, MCU, TICKS);
	board.lines = 0xFF, board.half = 1;
	eepromPower(&kept.chip, EEPROM_WORDS);
	arc8051Reset(&board.mcu);
	sidePower();
	if (!hw.spotty) {
		qsSidePower();
	}
	e132Power(&board.cpu, &bus);
	board.late = arcMameLike;                // (its screens start at a blank that nobody is told of)
}

static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		e132Line(&board.cpu, E132_INT1, true);
	}
	board.late = 0;
	e132Run(&board.cpu, &bus, arcCycles(&board.clock, FRAME));
	if (hw.spotty) {
		mcuTo(FRAME);
	}
	unsigned const n = sideFrame(FRAME, sums);
	if (hw.spotty) {
		board.mcu.clock -= arcClockFrame(&board.mcuClock, FRAME);
	} else {
		qsSideFrame(FRAME, sums, n);
	}
	draw();
	arcSoundFinish(sums, n);
	eepromFrame(&kept.chip, FRAME / MICROSECOND);
	e132Frame(&board.cpu, arcClockFrame(&board.clock, FRAME));
}

static void mode(void) {
}

const struct ArcBoard limenkoBoard = { "Limenko's board", load, unload, power, frame, mode };
