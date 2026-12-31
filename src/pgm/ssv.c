/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seta/ssv.cpp (BSD-3-Clause). */

// The board that all share has the V60, the ST-0006 for the picture, the ES5506, 64 KB of RAM and more for the sprites. The game's own board has the
// ROMs, the rows of a mahjong cabinet's keys, RAM, a battery, and chips of its own: a uPD96050, an ST-0020, a V810, converters for a gun, a dial or a
// trackball.

#include "ssv.h"
#include "../adc0808.h"
#include "../cpuv60.h"
#include "../eeprom.h"
#include "../es5506.h"
#include "../st0020.h"
#include "../upd4701.h"
#include "../upd7001.h"
#include "../upd96050.h"
#include "ssvsub.h"
#include "ssvvideo.h"
#include "../simd.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum {
	CRYSTAL = 42954545, TICKS_DOT = 6, DOTS = 454, LINES = 262, TICKS_LINE = DOTS * TICKS_DOT, TICKS_FRAME = LINES * TICKS_LINE,
	MAIN_HERTZ = 16000000, DSP_HERTZ = 10000000, GUN_HERTZ = 1000000, DIAL_HERTZ = 1500000, SOUND_RATE = 48000, DOG_SECONDS = 3,
	FRAME_US = 16615, BLANK_LINES = 22,
	RAM = 0x10000, RAM_MOST = 0x51000, MORE = 0x80000, COLORS = 0x20000, SPARE = 0x20000, BATTERY = 0x10000, VECTORS = 0x72,
	TILE_RAM = 0x400000, TILE_BANK = 0x40000, KEYS = 4, SOUND_PARTS = 4,
};
enum { CAUSE_TOP = 1, CAUSE_MIDDLE = 2, CAUSE_BLANK = 3, CAUSE_GUN = 6 };
#define NEVER INT64_MAX

enum Has {
	DOG_READ = 1, DOG_WRITTEN = 2, LOCKS_LOW = 4, STRAIGHT = 8, ASKS_AT_TOP = 0x10, ASKS_IN_MIDDLE = 0x20, HAS_DSP = 0x40, HAS_GUN = 0x80, HAS_DIAL = 0x100,
	HAS_BALL = 0x200, HAS_SUB = 0x400, HAS_BANKS = 0x800, HAS_BUTTONS = 0x1000, HAS_UNKNOWN = 0x2000,
};
struct Rows {                      // of keys
	uint32_t choice, read;         // where they are chosen and read
	uint8_t first;                 // the first one's bit
	bool turned;                   // the six keys the other way round
	char order[KEYS + 1];
	uint16_t others;               // what the other bits read
};
struct Range {
	uint32_t at, size;
};
static const struct Machine {
	const char* name;
	uint16_t width, height;
	uint32_t rom, ram, mirror;     // where the ROM begins, how much RAM there is from 0 on, and where its first 64 KB are once more
	uint16_t has;
	struct Rows rows;
	struct Range more, battery;    // RAM of the game's own
} machines[] = {
	{ "drifto94", 336, 238, 0xC00000, RAM, 0, HAS_DSP | HAS_UNKNOWN, { 0 }, { 0 }, { 0x580000, 0x800 } },
	{ "stmblade", 352, 240, 0xC00000, RAM, 0, HAS_DSP | HAS_UNKNOWN, { 0 }, { 0 }, { 0x580000, 0x800 } },
	{ "twineag2", 336, 240, 0xE00000, 0x40000, 0, DOG_READ | ASKS_AT_TOP | HAS_DSP, { 0 }, { 0 }, { 0 } },
	{ "ultrax", 336, 240, 0xE00000, 0x40000, 0, DOG_READ | ASKS_AT_TOP, { 0 }, { 0 }, { 0 } },
	{ "gdfs", 338, 240, 0xC00000, RAM, 0, HAS_GUN, { 0 }, { 0x400000, 0x40000 }, { 0 } },
	{ "hypreact", 338, 240, 0xF00000, RAM, 0, DOG_READ | LOCKS_LOW, { 0xC00006, 0xC00000, 0, false, "0123", 0x00C0 }, { 0 }, { 0 } },
	{ "hypreac2", 338, 240, 0xE00000, RAM, 0, DOG_READ | LOCKS_LOW | STRAIGHT, { 0x520000, 0x500000, 0, false, "0123", 0x00C0 }, { 0 }, { 0 } },
	{ "janjans1", 336, 240, 0xC00000, RAM, 0, 0, { 0x800000, 0x800002, 1, true, "3210", 0xFFC0 }, { 0 }, { 0 } },
	{ "keithlcy", 336, 238, 0xE00000, RAM, 0, 0, { 0 }, { 0 }, { 0 } },
	{ "pastelis", 352, 240, 0xE00000, RAM, 0, ASKS_IN_MIDDLE, { 0 }, { 0 }, { 0 } },
	{ "meosism", 338, 236, 0xF00000, RAM, 0, DOG_READ, { 0 }, { 0 }, { 0x580000, BATTERY } },
	{ "mslider", 352, 240, 0xF00000, RAM, 0x010000, 0, { 0 }, { 0 }, { 0 } },
	{ "ryorioh", 336, 240, 0xC00000, RAM, 0, DOG_WRITTEN, { 0 }, { 0 }, { 0 } },
	{ "vasara", 336, 240, 0xC00000, RAM, 0, DOG_WRITTEN, { 0 }, { 0 }, { 0 } },
	{ "srmp4", 336, 240, 0xF00000, RAM, 0, DOG_READ, { 0xC0000E, 0xC0000A, 1, true, "3210", 0xFFC0 }, { 0 }, { 0 } },
	{ "srmp7", 336, 239, 0xC00000, RAM_MOST, 0, DOG_READ | LOCKS_LOW | HAS_BANKS, { 0x680000, 0x600000, 1, true, "2103", 0x00C0 }, { 0 }, { 0 } },
	{ "survarts", 336, 240, 0xF00000, RAM, 0, DOG_READ | HAS_BUTTONS, { 0 }, { 0x400000, 0x40000 }, { 0 } },
	{ "dynagear", 336, 240, 0xF00000, RAM, 0, DOG_READ | HAS_BUTTONS, { 0 }, { 0x400000, 0x40000 }, { 0 } },
	{ "cairblad", 338, 240, 0xE00000, RAM, 0, DOG_READ | LOCKS_LOW | STRAIGHT, { 0 }, { 0 }, { 0x580000, BATTERY } },
	{ "sxyreact", 338, 240, 0xE00000, RAM, 0, DOG_READ | LOCKS_LOW | STRAIGHT | HAS_DIAL, { 0 }, { 0 }, { 0x580000, BATTERY } },
	{ "sxyreac2", 336, 240, 0xE00000, RAM, 0, DOG_READ | LOCKS_LOW | STRAIGHT | HAS_DIAL, { 0 }, { 0 }, { 0x580000, BATTERY } },
	{ "eaglshot", 320, 224, 0xF00000, RAM, 0, LOCKS_LOW | STRAIGHT | HAS_BALL, { 0 }, { 0 }, { 0xC00000, 0x800 } },
	{ "jsk", 336, 240, 0xF00000, RAM, 0x050000, DOG_WRITTEN | HAS_SUB, { 0 }, { 0x400000, MORE }, { 0 } },
};

static struct {
	struct ArcV60 cpu;
	struct ArcClock clock, voiceClock, mixClock, dspClock, subClock, gunClock, dialClock;
	struct Es5506 voices;
	int64_t voiceNext;             // when the next sample is due, in the chip's clocks
	struct Upd96050 dsp;
	struct Eeprom settings;
	struct Adc0808 gun;
	struct Upd7001 dial;
	struct Upd4701 ball;
	int64_t gunBegun;              // in ticks, as the next
	int64_t dog;                   // when the watchdog resets the board, or NEVER
	uint32_t random;
	uint16_t regs[SSV_REGS];
	uint16_t vectors[VECTORS / 2];
	uint16_t enabled;              // causes of interrupts, a bit each
	uint16_t rows;                 // of keys, those chosen
	uint16_t turned[2];            // the trackball's counts as the board last looked
	uint8_t asked;
	uint8_t shows;                 // the picture is on
	uint8_t ballLines, gunLines;   // what the program last wrote
	uint8_t romBank, voiceBank;
	uint8_t replan;                // the V60 was stopped to look at what is next
	uint8_t late;
} board;
static uint8_t ram[RAM_MOST], more[MORE], sprites[2 * SSV_SPRITES], colors[COLORS], spare[SPARE], battery[BATTERY];
static uint8_t tileRam[TILE_RAM];  // eaglshot's, or the ST-0020's
static struct {                    // gdfs's own
	struct St0020 zoom;
	uint8_t ram[0x1000];
	uint16_t scroll[0x20];
} guns;
static struct {
	const struct Machine* is;
	const uint8_t *rom, *pictures, *zoomed, *plain;  // the program; what eaglshot's program copies; gdfs's sprites and its map's tiles
	uint32_t romSize, picturesSize, zoomedSize, plainCount;
	struct SsvTiles tiles;
	struct Es5506Rom samples[SOUND_PARTS];
	const uint16_t* bankedSamples[SOUND_PARTS];
	const uint32_t *input[5], *key[KEYS], *extra, *aim[4], *turn[2];
	struct Upd96050Rom dsp;
} hw;
static uint16_t picture[SSV_HEIGHT][SSV_WIDTH];
static int drawn;                  // lines of the present picture
static struct ArcV60Bus bus;
static struct ArcStream notes;

static uint64_t now(void) {
	return arcTicks(&board.clock, arcV60Now());
}

static int32_t microseconds(uint64_t ticks) {
	return (int32_t) (ticks * 1000000 / CRYSTAL);
}

static uint16_t mixed(uint16_t old, uint16_t data, uint16_t mask) {
	return (uint16_t) ((old & ~mask) | (data & mask));
}

// --- Interrupts ---

static void asks(void) {
	arcV60Irq(&board.cpu, board.asked & board.enabled);
}

static void ask(unsigned cause) {
	board.asked |= (uint8_t) (1u << cause);
	asks();
}

static uint8_t vector(void) {
	unsigned const waiting = arcMameLike ? board.asked : board.asked & board.enabled;
	for (unsigned i = 0; i < 8; i++) {
		if (waiting >> i & 1) {
			return board.vectors[8 * i] & 7;
		}
	}
	return 0;
}

static void dogKicked(void) {
	board.replan |= board.dog == NEVER;
	board.dog = (int64_t) now() + (int64_t) DOG_SECONDS * CRYSTAL;
	if (board.replan) {
		arcV60Stop();
	}
}

// --- Sound ---

static void voicesTo(uint64_t ticks) {
	for (int64_t const until = arcCycles(&board.voiceClock, ticks); board.voiceNext <= until; board.voiceNext += es5506Clocks(&board.voices)) {
		int32_t out[2 * ES5506_PAIRS], left = 0, right = 0;
		es5506Sample(&board.voices, hw.samples, out);
		for (unsigned i = 0; i < 2 * ES5506_PAIRS; i += 2) {
			left += out[i], right += out[i + 1];
		}
		arcStreamAdd(&notes, left, right);
	}
}

static void voiceRate(void) {
	arcStreamRate(&notes, (double) MAIN_HERTZ / es5506Clocks(&board.voices), SOUND_RATE);
}

static void voiceBankSet(void) {
	for (unsigned i = 2; i < SOUND_PARTS && hw.is->has & HAS_BANKS; i++) {
		hw.samples[i].words = hw.bankedSamples[i] + (board.voiceBank ? hw.samples[i].count : 0);
	}
}

// --- The picture ---

static void plainMapDraw(int from, int to) {  // gdfs's: 256 by 256 tiles of 16x16
	enum { SIZE = 0x1000, ACROSS = 0x8000, UPSIDE_DOWN = 0x4000 };
	for (int y = from; y < to; y++) {
		unsigned const line = (unsigned) (y + guns.scroll[0x10 / 2]) % SIZE;
		for (int x = 0, count; x < hw.is->width; x += count) {  // a tile at a time
			unsigned const from = (unsigned) (x + guns.scroll[0x0C / 2]) % SIZE, in = from % 16;
			uint16_t tile;
			memcpy(&tile, &more[(line / 16 * 256 + from / 16) * 2], sizeof(tile));
			count = hw.is->width - x < 16 - (int) in ? hw.is->width - x : 16 - (int) in;
			const uint8_t* const its = hw.plain + tile % hw.plainCount * 256u + (tile & UPSIDE_DOWN ? 15 - line % 16 : line % 16) * 16;
			uint64_t halves[2];
			memcpy(halves, its, sizeof(halves));
			if (!(halves[0] | halves[1])) {
				continue;
			}
			bool const turned = tile & ACROSS;
			for (int i = 0; count == 16 && i < 16; i += 8) {
				Dots const eight = dotsTurned(its + (i ^ (turned ? 8 : 0)), turned);
				dotsStore(picture[y] + x + i, dotsPick((Dots) (eight != 0), eight, dotsLoad(picture[y] + x + i)));
			}
			for (int i = 0; count < 16 && i < count; i++) {
				unsigned const dot = its[(in + (unsigned) i) ^ (turned ? 15 : 0)];
				picture[y][x + i] = dot ? (uint16_t) dot : picture[y][x + i];
			}
		}
	}
}

static void pictureTo(int line) {
	if (line <= drawn) {
		return;
	}
	if (board.shows) {
		ssvDraw(&(struct SsvPicture) { (const uint16_t*) (const void*) sprites, board.regs, &hw.tiles, hw.is->width, hw.is->height, picture }, drawn, line);
	} else {
		memset(picture[drawn], 0, (size_t) (line - drawn) * sizeof(picture[0]));
	}
	if (hw.is->has & HAS_GUN) {
		st0020Draw(&guns.zoom, tileRam, hw.is->width, drawn, line, picture[0], SSV_WIDTH);
		plainMapDraw(drawn, line);
	}
	drawn = line;
}

static void pictureShow(void) {
	if (arcPictureSkipped) {
		return;
	}
	const uint32_t* const shades = (const uint32_t*) (const void*) colors;
	for (unsigned y = 0; y < hw.is->height; y++) {
		uint32_t* const to = arcPicture + (size_t) y * hw.is->width;
		for (unsigned x = 0; x < hw.is->width; x++) {
			to[x] = shades[picture[y][x]] & 0xFFFFFF;
		}
	}
}

// A line of the picture by the ticks since the blank began
static int lineAt(uint64_t ticks) {
	return (int) ((hw.is->height + (ticks + TICKS_DOT / 2) / TICKS_LINE) % LINES);
}

static uint64_t ticksAt(int line) {
	return (uint64_t) ((line + LINES - hw.is->height) % LINES) * TICKS_LINE;
}

static uint16_t beamRead(void) {
	enum { IN_BLANK = 0x3000, BETWEEN_LINES = 0x800 };
	uint64_t const ticks = now();
	uint64_t const blank = (uint64_t) (arcMameLike ? BLANK_LINES : LINES - hw.is->height) * TICKS_LINE;
	return (uint16_t) ((ticks < blank ? IN_BLANK : 0) | ((int) ((ticks + TICKS_DOT / 2) % TICKS_LINE / TICKS_DOT) >= hw.is->width ? BETWEEN_LINES : 0));
}

static void tileBankSet(void) {  // which part of its tiles eaglshot's program sees
	uint8_t* const seen = tileRam + (board.regs[0x76 / 2] & 15u) * (size_t) TILE_BANK;
	for (unsigned i = 0; i < TILE_BANK >> ARC_V60_PAGE; i++) {
		bus.read[(0x180000 >> ARC_V60_PAGE) + i] = bus.write[(0x180000 >> ARC_V60_PAGE) + i] = seen + ((size_t) i << ARC_V60_PAGE);
	}
}

static void videoWrite(unsigned reg, uint16_t data, uint16_t mask) {
	int const line = lineAt(now());
	if (line < hw.is->height) {  // (the line that is being shown stays as it is)
		pictureTo(line);
	}
	board.regs[reg] = mixed(board.regs[reg], data, mask);
	if (hw.is->has & HAS_BALL && reg == 0x76 / 2) {
		tileBankSet();
	}
}

// --- The game's own boards ---

static uint16_t rowsRead(void) {
	const struct Rows* const r = &hw.is->rows;
	unsigned pressed = 0x3F, keys = 0;
	for (unsigned i = 0; i < KEYS; i++) {
		pressed &= board.rows >> (r->first + i) & 1 ? *hw.key[i] : 0x3F;
	}
	for (unsigned i = 0; i < 6; i++) {
		keys |= (pressed >> i & 1) << (r->turned ? 5 - i : i);
	}
	return (uint16_t) (r->others | keys);
}

static uint16_t unknownRead(void) {  // (MAME's way too: nobody knows what is there)
	board.random = 1664525 * board.random + 1013904223;
	return (uint16_t) (board.random >> 16);
}

static void dspTo(uint64_t ticks) {
	upd96050To(&board.dsp, &hw.dsp, arcCycles(&board.dspClock, ticks));
}

static void subTo(uint64_t ticks) {
	ssvSubTo(arcCycles(&board.subClock, ticks));
}

// The gun converter starts to measure as its line falls. MAME's, whose line stays up for longer than two clocks, begins before that and is then
// done within one more.
static void gunWrite(uint8_t data) {
	enum { START = 8 };
	uint64_t const ticks = now();
	eepromSet(&board.settings, data & 0x10, data & 0x20, data & 0x40, microseconds(ticks));
	board.gun.input = data & 7;
	int64_t length = arcTicks(&board.gunClock, ADC0808_CLOCKS) - arcTicks(&board.gunClock, 0);
	if (data & START && !(board.gunLines & START)) {
		board.gunBegun = (int64_t) ticks;
		if (arcMameLike) {
			adc0808Start(&board.gun, data & 7, (int64_t) ticks, length);
		}
	} else if (!(data & START) && board.gunLines & START && (!arcMameLike || board.gun.busy)) {
		int64_t const clock = length / ADC0808_CLOCKS, held = ((int64_t) ticks - board.gunBegun) / clock;
		length = !arcMameLike || held < 1 ? length : held < 2 ? length - clock : clock;
		adc0808Start(&board.gun, data & 7, (int64_t) ticks, length);
	}
	board.gunLines = data;
	board.replan = 1;
	arcV60Stop();
}

static uint16_t gunRead(void) {
	return (uint16_t) (adc0808Read(&board.gun) | eepromOut(&board.settings, microseconds(now())) << 8);
}

static void ballWrite(uint8_t data) {
	enum { RESET_DOWN = 4, RESET_ACROSS = 8, LOOKS = 0x40 };
	uint8_t const rises = data & (uint8_t) ~board.ballLines;
	if (rises & LOOKS) {
		for (unsigned i = 0; i < 2; i++) {
			board.turned[i] = (uint16_t) (upd4701Read(&board.ball, 2 * i, 0) | upd4701Read(&board.ball, 2 * i + 1, 0) << 8);
		}
	}
	if (rises & RESET_ACROSS) {
		upd4701Reset(&board.ball, 0);
	}
	if (rises & RESET_DOWN) {
		upd4701Reset(&board.ball, 1);
	}
	board.ballLines = data;
}

static uint8_t ballRead(void) {
	enum { DOWN = 0x10, UPPER = 0x20, LOOKS = 0x40 };
	uint16_t const count = board.turned[board.ballLines & DOWN ? 1 : 0];
	return board.ballLines & LOOKS ? (uint8_t) (board.ballLines & UPPER ? count >> 8 : count) : 0xFF;
}

static void romBankSet(void) {
	enum { BANK = 0x200000, BANKS = 7 };
	const uint8_t* const seen = hw.pictures + (board.romBank < BANKS - 1 ? board.romBank : BANKS - 1) * (size_t) BANK;
	for (unsigned i = 0; i < BANK >> ARC_V60_PAGE; i++) {
		bus.read[(0xA00000 >> ARC_V60_PAGE) + i] = seen + ((size_t) i << ARC_V60_PAGE);
	}
}

static void zoomBankSet(void) {
	uint8_t* const seen = st0020Seen(&guns.zoom, tileRam);
	for (unsigned i = 0; i < ST0020_BANK >> ARC_V60_PAGE; i++) {
		bus.read[(0x900000 >> ARC_V60_PAGE) + i] = bus.write[(0x900000 >> ARC_V60_PAGE) + i] = seen + ((size_t) i << ARC_V60_PAGE);
	}
}

static uint16_t ownRead(uint32_t at) {
	const struct Machine* const m = hw.is;
	unsigned const has = m->has;
	if (at - m->battery.at < m->battery.size) {
		uint16_t data;
		memcpy(&data, &battery[at - m->battery.at], sizeof(data));
		return data;
	} else if (m->rows.read && (at == m->rows.read || (has & STRAIGHT && at == m->rows.read + 2))) {
		return rowsRead();
	} else if (m->rows.read && at == m->rows.choice) {
		return at == 0xC00006 ? board.rows : 0;  // (hypreact's can be read)
	} else if (has & HAS_DSP && at == 0x480000) {
		dspTo(now());
		return upd96050Read(&board.dsp);
	} else if (has & HAS_DSP && at - 0x482000 < 0x1000) {
		dspTo(now());
		return upd96050RamRead(&board.dsp, (at - 0x482000) / 2);
	} else if (has & HAS_UNKNOWN && (at == 0x510000 || at == 0x520000)) {
		return unknownRead();
	} else if (has & HAS_GUN && at == 0x540000) {
		return gunRead();
	} else if (has & HAS_GUN && at - 0x440000 < sizeof(guns.scroll)) {
		return guns.scroll[(at - 0x440000) / 2];
	} else if (has & HAS_BUTTONS && at == 0x500008) {
		return (uint16_t) *hw.extra;
	} else if (has & HAS_DIAL && at == 0x500002) {
		return (uint16_t) *hw.extra;
	} else if (has & HAS_DIAL && at == 0x500004) {
		return upd7001Line(&board.dial, arcCycles(&board.dialClock, now())) ? 0x80 : 0;
	} else if (has & HAS_BALL && at == 0xD00000) {
		return ballRead();
	} else if (has & HAS_SUB && at - 0x900000 < 8) {
		subTo(now());
		return ssvSubRead((at - 0x900000) / 2);
	}
	return 0;
}

static void ownWrite(uint32_t at, uint16_t data, uint16_t mask) {
	const struct Machine* const m = hw.is;
	unsigned const has = m->has;
	bool const low = mask & 0xFF;
	if (at - m->battery.at < m->battery.size) {
		uint16_t old;
		memcpy(&old, &battery[at - m->battery.at], sizeof(old));
		old = mixed(old, data, mask);
		memcpy(&battery[at - m->battery.at], &old, sizeof(old));
	} else if (m->rows.read && at == m->rows.choice) {
		board.rows = mixed(board.rows, data, mask);
	} else if (has & HAS_DSP && at == 0x480000 && low) {
		dspTo(now());
		upd96050Write(&board.dsp, (uint8_t) data);
	} else if (has & HAS_DSP && at - 0x482000 < 0x1000 && low) {
		dspTo(now());
		upd96050RamWrite(&board.dsp, (at - 0x482000) / 2, (uint8_t) data);
	} else if (has & HAS_GUN && at == 0x500000 && mask & 0xFF00) {
		gunWrite((uint8_t) (data >> 8));
	} else if (has & HAS_GUN && at - 0x440000 < sizeof(guns.scroll)) {
		guns.scroll[(at - 0x440000) / 2] = mixed(guns.scroll[(at - 0x440000) / 2], data, mask);
	} else if (has & HAS_GUN && at - 0x8C0000 < 2 * ST0020_REGS) {
		st0020Write(&guns.zoom, tileRam, hw.zoomed, hw.zoomedSize, (at - 0x8C0000) / 2, data, mask);
		zoomBankSet();
	} else if (has & HAS_DIAL && at == 0x520000 && low) {
		upd7001Set(&board.dial, data & 0x20, data & 0x40, (uint8_t) *hw.aim[0], arcCycles(&board.dialClock, now()));
	} else if (has & HAS_BANKS && at == 0x580000 && low) {
		voicesTo(now());
		board.voiceBank = data & 1;
		voiceBankSet();
	} else if (has & HAS_BALL && at == 0x800000 && low) {
		board.romBank = (uint8_t) data;
		romBankSet();
	} else if (has & HAS_BALL && at == 0x900000 && low) {
		ballWrite((uint8_t) data);
	} else if (has & HAS_SUB && at - 0x900000 < 8) {
		subTo(now());
		ssvSubWrite((at - 0x900000) / 2, data);
	}
}

// --- The V60's bus, where it isn't memory ---

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0xFFFFFE;
	if (at - 0x1C0000 < 2 * SSV_REGS) {
		return at == 0x1C0000 ? beamRead() : board.regs[(at - 0x1C0000) / 2];
	} else if (at - 0x300000 < 0x80) {
		if (hw.is->has & HAS_BANKS && at == 0x300076 && arcMameLike) {
			return 0x80;
		}
		voicesTo(now());
		return es5506Read(&board.voices, (at - 0x300000) / 2, 0);
	} else if (at == 0x210000 && hw.is->has & DOG_READ) {
		dogKicked();
		return 0;
	} else if (at == 0x210002 || at == 0x210004) {
		return (uint16_t) *hw.input[(at - 0x210002) / 2];
	} else if (at >= 0x210008 && at <= 0x21000C) {
		return (uint16_t) *hw.input[2 + (at - 0x210008) / 2];
	}
	return ownRead(at);
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE;
	if (at - 0x1C0000 < 2 * SSV_REGS) {
		videoWrite((at - 0x1C0000) / 2, data, mask);
	} else if (at - 0x300000 < 0x80) {
		if (mask & 0xFF) {
			voicesTo(now());
			es5506Write(&board.voices, (at - 0x300000) / 2, (uint8_t) data);
			voiceRate();
		}
	} else if (at == 0x210000 && hw.is->has & DOG_WRITTEN) {
		dogKicked();
	} else if (at == 0x21000E && mask & 0xFF) {
		unsigned const open = hw.is->has & LOCKS_LOW ? ~data : data;
		arcCoinLocks(3, (open & 2 ? 0 : 1) | (open & 1 ? 0 : 2));
		board.shows = data >> 7 & 1;
	} else if (at - 0x230000 < VECTORS) {
		board.vectors[(at - 0x230000) / 2] = mixed(board.vectors[(at - 0x230000) / 2], data, mask);
	} else if (at - 0x240000 < VECTORS) {
		board.asked &= (uint8_t) ~(1u << (at >> 4 & 7));
		asks();
	} else if (at == 0x260000) {
		// (A cause that came while it was off isn't heard of until another one comes, or one is answered. As in MAME, and koikois2 counts on it: it
		// switches the vertical blank's on before it has said where to go then, with one still waiting from the start.)
		board.enabled = mixed(board.enabled, data, mask);
	} else {
		ownWrite(at, data, mask);
	}
}

// --- Loading ---

static void map(uint32_t from, uint32_t size, uint8_t* memory) {
	for (uint32_t i = 0; i < size >> ARC_V60_PAGE; i++) {
		bus.read[(from >> ARC_V60_PAGE) + i] = bus.write[(from >> ARC_V60_PAGE) + i] = memory + ((size_t) i << ARC_V60_PAGE);
	}
}

static void mapMake(void) {
	const struct Machine* const m = hw.is;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.vector = vector;
	map(0, m->ram, ram);
	map(m->mirror, m->mirror ? RAM : 0, ram);
	map(0x100000, sizeof(sprites), sprites);
	map(0x140000, COLORS, colors);
	map(0x160000, SPARE, spare);
	map(m->more.at, m->more.size, more);
	map(m->battery.at, m->battery.size, battery);  // (one of less than a page is reached through ownRead)
	if (m->has & HAS_GUN) {
		map(0x600000, sizeof(guns.ram), guns.ram);
		map(0x800000, sizeof(guns.zoom.sprites), (uint8_t*) guns.zoom.sprites);
	}
	for (uint32_t i = 0; m->rom + i < 0x1000000 && i < hw.romSize; i += 1 << ARC_V60_PAGE) {
		bus.read[(m->rom + i) >> ARC_V60_PAGE] = hw.rom + i;
	}
}

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) MAIN_HERTZ * arcCpuPercent, (uint64_t) CRYSTAL * 100);
	arcClockRate(&board.voiceClock, MAIN_HERTZ, CRYSTAL);
	arcClockRate(&board.mixClock, SOUND_RATE, CRYSTAL);
	arcClockRate(&board.dspClock, DSP_HERTZ, CRYSTAL);
	arcClockRate(&board.subClock, SSV_SUB_HERTZ, CRYSTAL);
	arcClockRate(&board.gunClock, GUN_HERTZ, CRYSTAL);
	arcClockRate(&board.dialClock, DIAL_HERTZ, CRYSTAL);
}

static void banksSet(void) {
	voiceBankSet();
	if (hw.is->has & HAS_BALL) {
		tileBankSet();
		romBankSet();
	}
	if (hw.is->has & HAS_GUN) {
		zoomBankSet();
	}
}

static void stateLoaded(void) {
	arcV60Loaded();
	clocksSet();
	es5506Loaded(&board.voices);
	upd96050Loaded(&board.dsp);
	eepromLoaded(&board.settings);
	int64_t const most = (int64_t) DOG_SECONDS * CRYSTAL + TICKS_FRAME;
	board.dog = board.dog == NEVER || (board.dog >= 0 && board.dog <= most) ? board.dog : NEVER;
	board.gun.busy &= board.gun.done >= 0 && board.gun.done <= TICKS_FRAME, board.gun.input &= 7;
	board.voiceNext = board.voiceNext < 0 || board.voiceNext > 2 * 32 * ES5506_CLOCKS ? 0 : board.voiceNext;
	board.voiceBank &= 1, board.shows &= 1, board.late &= 1, board.replan = 0;
	arcStreamLoaded(&notes);
	voiceRate();
	banksSet();
}

static void unload(void) {
	ssvSubUnload();
	memset(&hw, 0, sizeof(hw));
}

static bool memoriesFind(void) {
	const struct ArcMemory* const program = arcMemory("maincpu");
	struct ArcMemory* const tiles = arcMemory("sprites");
	unsigned const has = hw.is->has;
	if (!program || program->size < 0x1000000 - hw.is->rom) {
		return false;
	}
	hw.rom = program->data, hw.romSize = (uint32_t) program->size;
	if (has & HAS_BALL) {
		const struct ArcMemory* const pictures = arcMemory("gfxdata");
		if (!pictures || pictures->size < 0xE00000) {
			return false;
		}
		hw.pictures = pictures->data;
		hw.tiles = (struct SsvTiles) { tileRam, TILE_RAM / SSV_TILE, SSV_TILE, SSV_TILE / 4, true };
	} else if (tiles && tiles->size >= SSV_TILE) {
		ssvTilesLoad(&hw.tiles, tiles->data, tiles->size);
		hw.tiles.straight = has & STRAIGHT;
	} else {
		return false;
	}
	if (has & HAS_DSP) {
		const struct ArcMemory *const code = arcMemory("dspprg"), *const table = arcMemory("dspdata");
		if (!code || !table) {
			return false;
		}
		upd96050Load(&hw.dsp, code->data, code->size, table->data, table->size);
	}
	if (has & HAS_GUN) {
		const struct ArcMemory *const zoomed = arcMemory("st0020_spr"), *const plain = arcMemory("tiles");
		if (!zoomed || !plain || plain->size < 256) {
			return false;
		}
		hw.zoomed = zoomed->data, hw.zoomedSize = (uint32_t) zoomed->size;
		hw.plain = plain->data, hw.plainCount = (uint32_t) (plain->size / 256);
	}
	if (has & HAS_SUB) {
		const struct ArcMemory* const sub = arcMemory("sub");
		if (!sub || sub->size < SSV_SUB_ROM) {
			return false;
		}
		ssvSubLoad(sub->data);
	}
	return true;
}

static void samplesFind(void) {
	enum { MOST = 0x200000 };
	for (unsigned i = 0; i < SOUND_PARTS; i++) {
		char tag[] = "ensoniq.0";
		tag[8] = (char) ('0' + i);
		struct ArcMemory* const from = arcMemory(tag);
		if (from) {
			arcWordsToHost(from->data, from->size);
			hw.bankedSamples[i] = (const uint16_t*) (const void*) from->data;
			hw.samples[i] = (struct Es5506Rom) { hw.bankedSamples[i], (uint32_t) (from->size / 2 < MOST ? from->size / 2 : MOST) };
		}
	}
}

static void inputsFind(void) {
	static const char* const tags[5] = { "DSW1", "DSW2", "P1", "P2", "SYSTEM" };
	static const char* const aims[4] = { "GUNX1", "GUNY1", "GUNX2", "GUNY2" };
	for (unsigned i = 0; i < 5; i++) {
		hw.input[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < KEYS; i++) {
		char tag[] = "KEY0";
		tag[3] = hw.is->rows.read ? hw.is->rows.order[i] : '0';
		hw.key[i] = arcPort(tag);
		hw.aim[i] = arcPort(hw.is->has & HAS_DIAL ? "PADDLE" : aims[i]);
	}
	hw.extra = arcPort(hw.is->has & HAS_DIAL ? "SERVICE" : "ADD_BUTTONS");
	hw.turn[0] = arcPort("TRACKX"), hw.turn[1] = arcPort("TRACKY");
}

static void statesSet(void) {
	const struct Machine* const m = hw.is;
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(ram, m->ram, NULL);
	arcStatePart(sprites, sizeof(sprites), NULL);
	arcStatePart(colors, sizeof(colors), NULL);
	arcStatePart(spare, sizeof(spare), NULL);
	if (m->more.size) {
		arcStatePart(more, m->more.size, NULL);
	}
	if (m->battery.size) {
		arcStatePart(battery, m->battery.size, NULL);
	}
	if (m->has & (HAS_BALL | HAS_GUN)) {
		arcStatePart(tileRam, sizeof(tileRam), NULL);
	}
	if (m->has & HAS_GUN) {
		arcStatePart(&guns, sizeof(guns), NULL);
	}
	arcStreamPart(&notes);
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.is = strcmp(arcGame.set->machine, machines[i].name) ? hw.is : &machines[i];
	}
	if (!hw.is || !memoriesFind()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	samplesFind();
	inputsFind();
	memset(battery, 0, sizeof(battery));
	memset(board.settings.data, 0xFF, sizeof(board.settings.data));
	arcKept = hw.is->has & HAS_GUN ? (struct ArcKept) { board.settings.data, sizeof(board.settings.data) }
		: hw.is->battery.size ? (struct ArcKept) { battery, hw.is->battery.size } : (struct ArcKept) { NULL, 0 };

	arcOutput.width = hw.is->width, arcOutput.height = hw.is->height;
	arcOutput.frameRate = (double) CRYSTAL / TICKS_FRAME;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { ram, hw.is->ram, 0 };
	arcWatched[0] = (struct ArcWork) { ram, RAM, 0 };
	arcWatched[1] = (struct ArcWork) { sprites, sizeof(sprites), 0 };
	arcWatched[2] = (struct ArcWork) { colors, sizeof(colors), 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.regs, sizeof(board.regs), 0 };
	statesSet();
	return true;
}

// --- Running ---

static void power(void) {
	uint8_t settings[sizeof(board.settings.data)];
	memcpy(settings, board.settings.data, sizeof(settings));
	memset(&board, 0, sizeof(board));
	memcpy(board.settings.data, settings, sizeof(settings));
	memset(ram, 0, sizeof(ram)), memset(more, 0, sizeof(more)), memset(sprites, 0, sizeof(sprites));
	memset(colors, 0, sizeof(colors)), memset(spare, 0, sizeof(spare));
	if (hw.is->has & (HAS_BALL | HAS_GUN)) {
		memset(tileRam, 0, sizeof(tileRam)), memset(&guns, 0, sizeof(guns));
	}
	clocksSet();
	mapMake();
	banksSet();
	eepromPower(&board.settings, EEPROM_WORDS);
	es5506Power(&board.voices);
	arcStreamSet(&notes, (double) MAIN_HERTZ / es5506Clocks(&board.voices), SOUND_RATE, 1.2 / 16);
	upd96050Reset(&board.dsp);
	if (hw.is->has & HAS_SUB) {
		ssvSubPower();
	}
	arcV60Power(&board.cpu, false);
	board.dial.clock = 1;
	board.dog = NEVER;
	board.shows = 1;
	board.random = 0x9D14ABD7;
	for (unsigned i = 0; i < 2; i++) {
		upd4701Move(&board.ball, i, *hw.turn[i]);
		upd4701Reset(&board.ball, i);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// The watchdog's: the memories stay as they are
static void restart(void) {
	int64_t const clock = board.cpu.clock;
	board.dog = NEVER;
	board.asked = 0;
	arcV60Power(&board.cpu, false);
	board.cpu.clock = clock;
	upd96050Reset(&board.dsp);
	if (hw.is->has & HAS_SUB) {
		ssvSubReset();
	}
}

static void runTo(uint64_t ticks) {
	int64_t const end = arcCycles(&board.clock, ticks);
	while (board.cpu.clock < end) {
		int64_t const gun = board.gun.busy ? arcCycles(&board.clock, (uint64_t) board.gun.done) : NEVER;
		int64_t const dog = board.dog == NEVER ? NEVER : arcCycles(&board.clock, (uint64_t) board.dog);
		int64_t next = gun < dog ? gun : dog;
		next = next < end ? next : end;
		board.replan = 0;
		arcV60Run(&board.cpu, &bus, next);
		if (board.replan && board.cpu.clock < next) {
			continue;
		}
		if (board.gun.busy && board.cpu.clock >= gun) {
			adc0808Done(&board.gun, (uint8_t) *hw.aim[board.gun.input & 3]);
			ask(CAUSE_GUN);
		}
		if (board.dog != NEVER && board.cpu.clock >= dog) {
			restart();
		}
	}
}

// From one blank's start to the next
static void frame(void) {
	enum { BLANK_LINE = 240, MIDDLE_LINE = 120 };
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	drawn = 0;
	for (unsigned i = 0; i < 2; i++) {
		upd4701Move(&board.ball, i, *hw.turn[i]);
	}
	if (arcMameLike) {  // (at this line whatever the picture's height)
		runTo(ticksAt(BLANK_LINE));
	}
	if (!board.late) {
		ask(CAUSE_BLANK);
	}
	board.late = 0;
	runTo(ticksAt(0));
	if (hw.is->has & ASKS_AT_TOP) {
		ask(CAUSE_TOP);
	}
	if (hw.is->has & ASKS_IN_MIDDLE) {
		runTo(ticksAt(MIDDLE_LINE));
		ask(CAUSE_MIDDLE);
	}
	runTo(TICKS_FRAME);
	pictureTo(hw.is->height);
	pictureShow();

	voicesTo(TICKS_FRAME);
	unsigned const samples = (unsigned) arcClockFrame(&board.mixClock, TICKS_FRAME);
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&notes, sums, samples);
	arcSoundFinish(sums, samples);
	board.voiceNext -= arcClockFrame(&board.voiceClock, TICKS_FRAME);
	if (hw.is->has & HAS_DSP) {
		dspTo(TICKS_FRAME);
		board.dsp.clock -= arcClockFrame(&board.dspClock, TICKS_FRAME);
	}
	if (hw.is->has & HAS_SUB) {
		subTo(TICKS_FRAME);
		ssvSubFrame(arcClockFrame(&board.subClock, TICKS_FRAME));
	}
	if (hw.is->has & HAS_DIAL) {
		upd7001Frame(&board.dial, arcClockFrame(&board.dialClock, TICKS_FRAME));
	}
	if (hw.is->has & HAS_GUN) {
		board.gun.done -= board.gun.busy ? TICKS_FRAME : 0;
		board.gunBegun = board.gunBegun < TICKS_FRAME ? 0 : board.gunBegun - TICKS_FRAME;
		eepromFrame(&board.settings, FRAME_US);
	}
	board.dog -= board.dog == NEVER ? 0 : TICKS_FRAME;
	board.cpu.clock -= arcClockFrame(&board.clock, TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard ssvBoard = { "Seta, Sammy and Visco's SSV", load, unload, power, frame, mode };
