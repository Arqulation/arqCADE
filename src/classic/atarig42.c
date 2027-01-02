/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/atarig42.cpp, atarigx2.cpp and asic65.cpp (BSD-3-Clause). */

// Atari's boards G42 and GX2, of 1991 to 1994: packed objects (atarirle.h) before a map whose tiles have 64 colors, and letters. G42 has a 68000, a guard
// that switches the last part of its program, and a TMS320C15 to do sums (or to know which bank is next). GX2 has a 68EC020 and a guard that deciphers
// (atarixga.h).

#include "../adc0808.h"
#include "../tms32010.h"
#include "atarirle.h"
#include "atarixga.h"

#include <string.h>

enum { WIDTH = 336, HEIGHT = 240, PROGRAM = 0x80000, PALETTE = 0x800, VIDEO = 0x8000, LARGE_WORK = 0x8000, WARDED = 0x78000, BANK = 0x2000 };
enum { MAP = 0x1000, LETTERS = 0x3000, SMALL_LIST = 0, LARGE_LIST = 0x4000, SMALL_COMMAND = 0x3800 };  // words of the memory
enum { COLUMNS = 128, ROWS = 64, HALF = 64, LETTER_ROWS = 32, ORDERS = 48, TILE_COLORS = 32 };
enum { ADC_CLOCK = 16, ADC_FIRST = 2, AXES = 8, ASIC_WORDS = 0x1000, ASIC_RAM = 144, ASIC_HERTZ = 20000000 / TMS32010_CLOCKS, VALUES = 32 };
enum Guard { NO_GUARD, GUARD_STATES, GUARD_SEQUENCE };
enum { LATER_WORD, LATER_COMMAND, LATER_LINE };

static struct {
	struct AtariRle objects;
	struct Adc0808 adc;
	struct AtariXga xga;
	struct Tms32010 asic;
	struct ArcClock asicClock;
	struct Later later;
	int64_t asicAt;                            // how far it is, in the board's units
	uint32_t lately[8];                        // the last words that the guard saw
	uint16_t rest[0x1000];                     // RAM that nothing on the board looks at: G42's first half only
	uint16_t toAsic, toMain;
	uint16_t x, y, bank, bankNext, steps;
	uint8_t tiles, colors;                     // which of the map's
	uint8_t toAsicWaits, toMainWaits, isCommand, flag, asicWaits;  // the chip's latches; and it does nothing until it is interrupted
	uint8_t state;                             // the guard's
	// The chip whose program is unknown, as far as it is used
	int16_t asked;                             // the command, or -1
	uint16_t values[VALUES];
	uint8_t count, given, last, asicHeld;
} board;
static struct {
	bool isLarge;                              // GX2
	enum Guard guard;
	enum AtariXgaKind xga;
	bool hasFeedback, hasAsic, hasAdc;
	uint16_t rom[PROGRAM / 2 + 2], asic[ASIC_WORDS];
	uint16_t base;                             // the map's first color
	uint8_t tileBits;
	struct ArcTiles tiles, letters;
	const uint32_t *in[3], *axis[AXES];
} hw;
static uint16_t letterPens[16][16];

// --- Steering wheels and pedals ---

static int64_t adcTime(unsigned clocks) {
	return (int64_t) clocks * ADC_CLOCK * atariPace()->main;
}
static bool adcRests(void) {
	return !board.adc.busy || atariNow() < board.adc.done - adcTime(ADC0808_CLOCKS - ADC_FIRST);
}
static void adcStart(unsigned input) {
	if (hw.hasAdc) {
		adc0808Start(&board.adc, input, atariNow(), adcTime(ADC0808_CLOCKS));
		atariStop();
	}
}
static uint8_t adcRead(unsigned input) {
	uint8_t const level = hw.hasAdc ? adc0808Read(&board.adc) : 0xFF;
	adcStart(input);
	return level;
}

// --- G42's signal processor ---

static int64_t asicNow(void) {
	return (int64_t) arcTicks(&board.asicClock, board.asic.clock);
}
static void talks(void) {                      // (so that neither comes far before the other)
	atari.fineUntil = atariNow() + atariPace()->second / 50000;
	atariStop();
}

static uint16_t asicIn(unsigned port) {
	if (port & 1) {
		return (uint16_t) (board.toMainWaits << 15 | board.toAsicWaits << 14 | board.isCommand << 13 | 0x1000);
	}
	board.toAsicWaits = 0;
	return board.toAsic;
}
static void asicOut(unsigned port, uint16_t data) {
	if (port & 1) {
		board.flag = data & 1;
	} else {
		board.toMainWaits = 1, board.toMain = data;
	}
}
static bool asicBio(void) {
	if (!board.toAsicWaits) {                  // it goes round there until there is a word for it
		board.asicWaits = 1;
		tms32010Stop(&board.asic);
	}
	return !board.toAsicWaits;
}
static const struct Tms32010Bus asicBus = { .program = hw.asic, .mask = ASIC_WORDS - 1, .words = ASIC_RAM, .in = asicIn, .out = asicOut, .bio = asicBio };

static void asicRun(int64_t until) {
	int64_t const cycles = arcCycles(&board.asicClock, (uint64_t) until);
	if (!board.asicWaits) {
		tms32010Run(&board.asic, &asicBus, cycles);
		board.asic.stops = 0;
	}
	board.asic.clock = board.asicWaits && board.asic.clock < cycles ? cycles : board.asic.clock;
	int64_t const at = asicNow();
	board.asicAt = board.asic.clock >= cycles && at < until ? until : at;  // (a clock of it is many units)
}

static void asicWord(bool isCommand, uint16_t data) {
	board.toAsicWaits = 1, board.toAsic = data, board.isCommand = isCommand;
	board.asicWaits = 0;
	tms32010Interrupt(&board.asic);
}
static void asicHold(bool held) {
	if (board.asic.held && !held) {
		tms32010Reset(&board.asic);
		board.asicWaits = 0;
	}
	board.asic.held = held;
}

static void asicWrite(bool isCommand, uint16_t data) {
	if (hw.hasAsic) {
		laterAdd(&board.later, atariNow(), isCommand ? LATER_COMMAND : LATER_WORD, 0);
		board.later.list[board.later.count - 1].spare[0] = (uint8_t) (data >> 8);
		board.later.list[board.later.count - 1].spare[1] = (uint8_t) data;
		talks();
	} else if (isCommand) {
		board.asked = (int16_t) data, board.count = board.given = 0;
	} else {
		board.values[board.count < VALUES ? board.count : VALUES - 1] = data;
		board.count += board.count < VALUES;
	}
}

static uint16_t asicRead(void) {
	static const uint8_t banks[34] = { 1, 4, 0, 4, 4, 3, 4, 2, 4, 4, 4, 4, 4, 4, 4, 4, 3, 3, 4, 4, 1, 1, 0, 0, 4, 4, 4, 4, 2, 2, 4, 4, 4, 4 };
	static const uint8_t turns[8] = { 0x0, 0xE, 0x2, 0xC, 0x4, 0xA, 0x6, 0x8 };
	static const uint16_t sums[4] = { 0x0EB2, 0x1000, 0x171B, 0x3D28 };
	if (hw.hasAsic) {
		board.toMainWaits = 0;
		talks();
		return board.toMain;
	}
	switch (board.asked) {
	case 0x01: return board.count ? board.values[--board.count] : 0;
	case 0x02: return 0x0027;                  // its program's sum, and its version
	case 0x03: return 0x0013;
	case 0x07: board.count = board.given = 0; return 0;
	case 0x0E: board.last = 0; return 0;
	case 0x0F: {                               // which addresses the guard wants to see for the bank of such a part of the game
		if (!board.count) {
			return 0;
		}
		if (board.values[0] < sizeof(banks) && banks[board.values[0]] < 4) {
			board.last = banks[board.values[0]];
		}
		unsigned const n = board.given < 8 ? board.given : 7;
		board.given += board.given < 8;
		return (uint16_t) (0x77C0 + board.last * 0x10 + turns[n]);
	}
	case 0x10: return sums[board.last];
	default: return 0;
	}
}

static void asicLine(bool held) {
	if (hw.hasAsic) {
		laterAdd(&board.later, atariNow(), LATER_LINE, held);
		atariStop();
	} else {
		if (held && !board.asicHeld) {
			board.asked = -1;
		} else if (!held && board.asicHeld) {
			board.count = board.given = 0;
		}
		board.asicHeld = held;
	}
}

// --- What happens by itself ---

static int64_t next(void) {
	int64_t const at = laterNext(&board.later), done = board.adc.busy ? board.adc.done : ATARI_NEVER;
	return at < done ? at : done;
}
static void happen(int64_t now) {
	struct LaterOne one;
	if (!laterTake(&board.later, now, &one)) {
		unsigned const input = board.adc.input;
		adc0808Done(&board.adc, hw.axis[input] ? (uint8_t) *hw.axis[input] : 0);
	} else if (one.what == LATER_LINE) {
		asicHold(one.data & 1);
	} else {
		asicWord(one.what == LATER_COMMAND, (uint16_t) (one.spare[0] << 8 | one.spare[1]));
	}
}

static void others(struct Turns* t) {
	if (hw.hasAsic) {
		t->cpus[t->count++] = (struct TurnsCpu) { asicRun, &board.asicAt, 1, &board.asic.held, 0 };
	}
}

// --- G42's guard ---

static void statesSee(uint32_t at) {
	switch (at) {
	case 0x68000: board.state = 1; break;
	case 0x68EEE: board.state = board.state == 1 ? 2 : board.state; break;
	case 0x00124: case 0x00678: case 0x00ABC: case 0x01024:
		if (board.state == 2) {
			board.bankNext = at == 0x124 ? 0 : at == 0x678 ? 1 : at == 0xABC ? 2 : 3, board.state = 3;
		}
		break;
	case 0x69158: case 0x6A690: case 0x6E708: case 0x71166:
		board.bank = board.state == 3 ? board.bankNext : board.bank, board.state = 0;
		break;
	case 0x5EDB4: case 0x5DB0A:
		if (!board.state) {
			board.state = 10, board.steps = 0;
		}
		board.steps += at == 0x5EDB4 ? 2 : 1;
		break;
	case 0x5F042:
		if (board.state == 10) {
			board.bank = (board.bank + board.steps) & 3, board.steps = 0, board.state = 0;
		}
		break;
	default: break;
	}
}
static void sequenceSee(uint32_t at) {
	if (at < 0x7F7C0) {
		return;
	}
	memmove(board.lately, board.lately + 1, 7 * sizeof(board.lately[0]));
	board.lately[7] = at;
	static const uint8_t turns[8] = { 0x0, 0xE, 0x2, 0xC, 0x4, 0xA, 0x6, 0x8 };
	uint32_t const from = board.lately[0] & ~0x3Fu, bank = board.lately[0] >> 4 & 3;
	for (unsigned i = 0; i < 8; i++) {
		if (from != 0x7F7C0 || board.lately[i] != (from | bank << 4 | turns[i])) {
			return;
		}
	}
	board.bank = (uint16_t) bank;
}
static void see(uint32_t at) {
	if (hw.guard == GUARD_STATES) {
		statesSee(at);
	} else if (hw.guard == GUARD_SEQUENCE) {
		sequenceSee(at);
	}
}

// --- G42's memory ---

static uint16_t read(uint32_t at, uint16_t mask) {
	if (at < PROGRAM) {
		see(at);
		return hw.rom[(at < WARDED ? at : WARDED + board.bank * BANK + (at & (BANK - 1))) >> 1];
	} else if (at < PROGRAM + 2) {
		return hw.rom[at >> 1];
	} else if (at >= 0xFA0000 && at < 0xFA1000) {
		return atariKeptRead(at & 0xFFF);
	}
	switch (at) {
	case 0xE00000: return (uint16_t) *hw.in[0];
	case 0xE00002: return (uint16_t) *hw.in[1];
	case 0xE00010: {
		unsigned const taken = (hw.hasAdc && !adcRests() ? 8 : 0) | (atari.sound.answerWaits ? 0x10 : 0) | (atari.sound.commandWaits ? 0x20 : 0) | (atariBlank() ? 0x80 : 0);
		return (uint16_t) ((*hw.in[2] | 0xB8) & ~taken);
	}
	case 0xE00012: return atariJsaPort();
	case 0xE00030: return atariSoundAnswer(mask);
	case 0xF40000:
		if (!hw.hasAsic) {
			return 0x4000;
		}
		talks();
		return (uint16_t) (board.toAsicWaits << 15 | board.toMainWaits << 14 | board.flag << 13);
	case 0xF60000: return asicRead();
	default: return at >= 0xE00020 && at < 0xE00030 && mask & 0xFF00 ? (uint16_t) (adcRead(at >> 1 & 7) << 8) : 0;
	}
}

static void commanded(uint16_t data, uint16_t sum) {
	atariRleCommand(data == sum ? ATARI_RLE_SUM : ATARI_RLE_DRAW);
}

static void write(uint32_t at, uint16_t data, uint16_t mask) {
	if (at < PROGRAM) {
		see(at);
		return;
	} else if (at >> 12 == 0xFF7) {
		atariPut(&atari.video[at >> 1 & 0x7FFF], data, mask);
		if (at == 0xFF7000) {
			commanded(data, 0);
		}
		return;
	} else if (at >= 0xFA0000 && at < 0xFA1000) {
		atariKeptWrite(at & 0xFFF, data, mask);
		return;
	}
	switch (at) {
	case 0xE00040: atariSoundCommand(data, mask); break;
	case 0xE00050:
		if (mask & 0xFF00) {
			asicLine(!(data & 0x4000));
			atariRleControl(data >> 11 & 7);
		}
		if (mask & 0xFF) {
			atariSoundHold(!(data & 0x10), !(data & 0x10));
		}
		break;
	case 0xE00060: atariKeptUnlock(); break;
	case 0xE03000: atariAsk(0, 4, false); break;
	case 0xE03800: atariKick(); break;
	case 0xF80000: case 0xF80002: asicWrite(at & 2, data); break;
	default:
		if (at >= 0xE00020 && at < 0xE00030 && mask & 0xFF00) {
			adcStart(at >> 1 & 7);
		}
		break;
	}
}

// --- GX2's memory: what isn't there reads as ones ---

static uint32_t longRead(uint32_t at, uint32_t mask) {
	if (at >= 0xD20000 && at < 0xD21000) {
		return ((uint32_t) (atariKeptRead(at & 0xFFF) & 0xFF) << 24 | (uint32_t) (atariKeptRead((at & 0xFFF) + 2) & 0xFF) << 8) | 0x00FF00FF;
	} else if (at >= 0xD00000 && at < 0xD00010) {
		uint32_t const high = mask & 0xFF000000 ? (uint32_t) adcRead(at >> 1 & 6) << 24 : 0, low = mask & 0xFF00 ? (uint32_t) adcRead((at >> 1 & 6) | 1) << 8 : 0;
		return high | low | 0x00FF00FF;
	} else if (at >= 0xCA0000 && at < 0xCA1000) {
		return hw.xga ? atariXgaRead(&board.xga, hw.xga, at & 0xFFF, mask) : ~0u;
	} else if (hw.hasFeedback && at >= 0xC80F00 && at < 0xC81000) {
		return atariXgaFeedbackRead(&board.xga, at, mask);
	}
	switch (at) {
	case 0xE80000: return *hw.in[0];
	case 0xE82000: {
		unsigned const none = (adcRests() ? 0 : 8) | (atari.sound.answerWaits ? 0x10 : 0) | (atari.sound.commandWaits ? 0x20 : 0);
		unsigned const value = (((*hw.in[1] | 0x38) & ~none) & 0xFF7Fu) | (atariBlank() ? 0x80 : 0);
		return value << 16 | value;
	}
	case 0xE82004: return (*hw.in[2] & 0xFFFF) << 16 | (*hw.in[2] & 0xFFFF);
	case 0xE86000: return mask & 0xFF000000 ? (uint32_t) (atariSoundAnswer(0xFF) & 0xFF) << 24 | 0x00FFFFFF : ~0u;
	default: return ~0u;
	}
}

static void longPut(uint16_t* to, uint32_t data, uint32_t mask) {
	atariPut(to, (uint16_t) (data >> 16), (uint16_t) (mask >> 16));
	atariPut(to + 1, (uint16_t) data, (uint16_t) mask);
}

static void longWrite(uint32_t at, uint32_t data, uint32_t mask) {
	if (at >> 12 == 0xD7A) {
		longPut(&atari.video[at >> 1 & 0x7FFE], data, mask);
		if (at == 0xD7A200 && mask & 0xFFFF) {
			commanded((uint16_t) data, 2);
		}
		return;
	} else if (at >= 0xD20000 && at < 0xD21000) {
		atariKeptWrite(at & 0xFFF, (uint16_t) (data >> 24), mask >> 24 & 0xFF);
		atariKeptWrite((at & 0xFFF) + 2, (uint16_t) (data >> 8), mask >> 8 & 0xFF);
		return;
	} else if (at >= 0xD80000 && at < 0xDA0000) {
		atariKeptUnlock();
		return;
	} else if (at >= 0xCA0000 && at < 0xCA1000) {
		if (hw.xga) {
			atariXgaWrite(&board.xga, hw.xga, at & 0xFFF, data, mask);
		}
		return;
	} else if (at >> 12 == 0xC80) {
		if (hw.hasFeedback && at >= 0xC80F00) {
			atariXgaFeedbackWrite(&board.xga, at, data, mask);
		} else {
			longPut(&board.rest[at >> 1 & 0x7FE], data, mask);
		}
		return;
	}
	switch (at) {
	case 0xE06000: atariSoundCommand(data >> 24, mask >> 24 & 0xFF); break;
	case 0xE08000:
		if (mask & 0xFF000000) {
			atariRleControl(data >> 27 & 7);
		}
		if (mask & 0xFF0000) {
			atariSoundHold(!(data >> 20 & 1), false);
		}
		break;
	case 0xE0C000: atariAsk(0, 4, false); break;
	default: break;
	}
}

static bool tested(void) {
	return !(*hw.in[hw.isLarge ? 1 : 2] & 0x40);
}
static void blank(void) {
	atariRleBlank();
	atariAsk(0, 4, true);
}

// --- Picture ---

static void changesAt(int line) {              // (MAME draws the first line before its words are looked at)
	atariDrawTo(line || !arcMameLike ? line : 1);
}
static void line(int now) {
	if (now >= LETTER_ROWS * 8) {
		return;
	}
	const uint16_t* word = &atari.video[LETTERS + now / 8 * HALF + ORDERS];
	changesAt(now);
	for (int i = 0; i < 8; i++, word += 2) {
		if (word[0] & 0x8000) {
			uint16_t const x = word[0] >> 5 & 0x3FF;
			uint8_t const colors = word[0] & 0x1F;
			if (x != board.x || colors != board.colors) {
				changesAt(now + i);
				board.x = x, board.colors = colors;
			}
		}
		if (word[1] & 0x8000) {
			uint16_t const y = (uint16_t) (((word[1] >> 6) - (now + i)) & 0x1FF);
			uint8_t const tiles = word[1] & hw.tileBits;
			if (y != board.y || tiles != board.tiles) {
				changesAt(now + i);
				board.y = y, board.tiles = tiles;
			}
		}
	}
}

static struct ArcCell tile(unsigned column, unsigned row) {
	uint16_t const data = atari.video[MAP + (column < HALF ? HALF * ROWS : 0) + row * HALF + column % HALF];
	unsigned const color = ((unsigned) (board.colors & 3) << 3) + (data >> 12 & 7);
	return (struct ArcCell) { (unsigned) board.tiles << 12 | (data & 0xFFF), &atariPens[hw.base + color * TILE_COLORS], data >> 15, false };
}
static struct ArcCell letter(unsigned column, unsigned row) {
	uint16_t const data = atari.video[LETTERS + row * HALF + column];
	return (struct ArcCell) { data & 0xFFF, letterPens[data >> 12], false, false };
}

static void draw(struct ArcCanvas* c, struct ArcCanvas* o) {
	(void) o;
	const uint16_t* const objects = atariRleDots();
	unsigned const before = (unsigned) (board.colors >> 2 & 7) << ATARI_PRIORITY;
	arcMap(c, &hw.tiles, COLUMNS, ROWS, board.x, board.y, false, false, tile);
	for (int i = c->top * WIDTH; i < c->bottom * WIDTH; i++) {
		c->dots[i] = objects[i] && objects[i] >= before ? objects[i] & ATARI_COLOR : c->dots[i];
	}
	arcMap(c, &hw.letters, HALF, LETTER_ROWS, 0, 0, false, false, letter);
}

static void color(unsigned at, uint32_t* colors) {
	colors[at] = atariColor(atari.palette[at]);
}

bool atariSixLoad(struct ArcTiles* t) {                  // the two highest bits of a dot are in the last third of the ROMs
	const struct ArcMemory* const from = arcMemory("tiles");
	if (!from || from->size < 3 * 16) {
		return false;
	}
	uint32_t const part = (uint32_t) (from->size / 3) * 8;
	struct ArcLayout low = { .width = 8, .height = 8, .planes = 4, .count = part / 128, .step = 128, .plane = { 0, 1, 2, 3 } };
	struct ArcLayout high = { .width = 8, .height = 8, .planes = 2, .count = part / 128, .step = 128, .plane = { 2 * part, 2 * part + 4 } };
	for (unsigned i = 0; i < 8; i++) {
		low.x[i] = (i & 2 ? 0 : part) + (i & 4) * 2 + (i & 1) * 4, low.y[i] = high.y[i] = i * 16;
		high.x[i] = (i & 4) * 2 + 3 - i % 4;
	}
	struct ArcTiles top = { 0 };
	bool const good = arcTilesLoad(t, from, &low) && arcTilesLoad(&top, from, &high);
	for (size_t i = 0; good && i < (size_t) t->count * 64; i++) {
		t->dots[i] |= (uint8_t) (top.dots[i] << 4);
	}
	arcTilesFree(&top);
	return good;
}

// --- The boards ---

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.letters);
	atariRleUnload();
}

static void loaded(void) {
	atariRleLoaded();
	tms32010Loaded(&board.asic);
	laterLoaded(&board.later);
	arcClockRate(&board.asicClock, ASIC_HERTZ, (uint64_t) atariPace()->second);
	board.asicAt = asicNow();
	board.x &= 0x3FF, board.y &= 0x1FF, board.tiles &= hw.tileBits, board.colors &= 0x1F, board.bank &= 3, board.bankNext &= 3, board.last &= 3;
	board.adc.busy &= 1, board.adc.done = board.adc.done < 0 ? 0 : board.adc.done, board.asic.held &= 1;
	board.toAsicWaits &= 1, board.toMainWaits &= 1, board.isCommand &= 1, board.flag &= 1, board.asicWaits &= 1;
	board.count = board.count > VALUES ? VALUES : board.count;
}

#define OBJECT_WORDS .left = 0, .right = WIDTH - 1, .picture = { 0x7FFF }, .x = { 0, 0, 0xFFC0 }, .y = { 0, 0, 0, 0xFFC0 }, .size = { 0, 0, 0, 0, 0xFFFF }, \
	.flipX = { 0x8000 }, .order = { 0, 0, 0, 0, 0, 0, 0xFF }, .priority = { 0, 0x0E00 }
static const struct AtariRleWiring fewColors = { .colors = 0x200, .color = { 0, 0x01F0 }, OBJECT_WORDS };
static const struct AtariRleWiring manyColors = { .colors = 0x400, .color = { 0, 0x03F0 }, OBJECT_WORDS };

static bool loadAny(bool isLarge, bool isFew) {
	memset(&hw, 0, sizeof(hw));
	const char* const set = arcGame.set->name;
	hw.isLarge = isLarge, hw.hasAdc = isLarge || isFew, hw.tileBits = isLarge ? 15 : 7, hw.base = isFew ? 0x400 : 0;
	hw.hasAsic = !isLarge && isFew;
	hw.guard = isLarge || !strcmp(set, "dangerex") ? NO_GUARD : isFew ? GUARD_STATES : GUARD_SEQUENCE;
	hw.xga = !isLarge || !strncmp(set, "rrreveng", 8) ? ATARI_XGA_NONE : isFew ? ATARI_XGA_094 : ATARI_XGA_095;
	hw.hasFeedback = hw.xga == ATARI_XGA_095;
	if (!atariWords(hw.rom, "maincpu", isLarge ? PROGRAM : PROGRAM + 4) || !atariSixLoad(&hw.tiles) || !atariPackedLoad(&hw.letters, "chars") ||
		!atariRleLoad(&board.objects, isFew ? &fewColors : &manyColors, "rle", atari.video + (isLarge ? LARGE_LIST : SMALL_LIST)) ||
		(hw.hasAsic && !atariWords(hw.asic, "asic65:asic65cpu", sizeof(hw.asic)))) {
		return false;
	}
	for (unsigned i = 0; i < 16 * 16; i++) {   // (the second half of the colors has a background)
		letterPens[i / 16][i % 16] = i % 16 || i >= 8 * 16 ? (uint16_t) i : ARC_CLEAR;
	}
	static const char* const axes[AXES] = { "A2D0", "A2D1", "A2D2", "A2D3", "A2D4", "A2D5", "A2D6", "A2D7" };
	static const char* const ports[2][3] = { { "IN0", "IN1", "IN2" }, { "P1_P2", "SERVICE", "SPECIAL" } };
	for (unsigned i = 0; i < 3; i++) {
		hw.in[i] = arcPort(ports[isLarge][i]);
	}
	for (unsigned i = 0; i < (isLarge ? AXES : 2u); i++) {
		hw.axis[i] = arcPort(axes[i]);
	}
	arcStatePart(&board, sizeof(board), loaded);

	uint32_t const memory = isLarge ? 0xD70000 : 0xFF0000, palette = isLarge ? 0xD40000 : 0xFC0000;
	if (isLarge) {
		struct Arc68020Bus* const b = &atariTwentyBus;
		arc68020Map(b, 0, PROGRAM - 1, hw.rom, NULL);
		arc68020Map(b, memory, memory + 0xFFFF, atari.video, atari.video);
		arc68020Map(b, 0xD7A000, 0xD7AFFF, atari.video + 0x5000, NULL);
		arc68020Map(b, palette, palette + 0xFFF, atari.palette, atari.palette);
		arc68020Map(b, 0xFF8000, 0xFFFFFF, atari.ram, atari.ram);
		if (!hw.hasFeedback) {
			arc68020Map(b, 0xC80000, 0xC80FFF, board.rest, board.rest);
		} else {
			arc68020Map(b, 0xC80000, 0xC80FFF, NULL, NULL);
		}
		b->readOther = longRead, b->writeOther = longWrite;
	} else {
		static const uint8_t states[] = { 0x00, 0x01, 0x5D, 0x5E, 0x5F, 0x68, 0x69, 0x6A, 0x6E, 0x71 };
		struct Arc68kBus* const b = &atariBus[0];
		hw.rom[PROGRAM / 2] = hw.guard == GUARD_SEQUENCE ? 0x4E75 : hw.rom[PROGRAM / 2];  // (the program calls what is behind it)
		arc68kMap(b, 0, PROGRAM - 1, hw.rom, NULL);
		if (hw.guard) {
			arc68kMap(b, WARDED, PROGRAM - 1, NULL, NULL);
		}
		for (unsigned i = 0; hw.guard == GUARD_STATES && i < sizeof(states); i++) {
			arc68kMap(b, states[i] * 0x1000u, states[i] * 0x1000u + 0xFFF, NULL, NULL);
		}
		arc68kMap(b, memory, 0xFFFFFF, atari.video, atari.video);
		arc68kMap(b, 0xFF7000, 0xFF7FFF, atari.video + SMALL_COMMAND, NULL);
		arc68kMap(b, palette, palette + 0xFFF, atari.palette, atari.palette);
		arc68kMap(b, 0xE80000, 0xE80FFF, board.rest, board.rest);
	}
	arcWork = isLarge ? (struct ArcWork) { ARC_BIG(atari.ram), LARGE_WORK, 0xFF8000 } : (struct ArcWork) { ARC_BIG(atari.video + 0x4000), 0x8000, 0xFF8000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) atari.video, 0x8000, memory };
	if (isLarge) {
		arcWatched[2] = (struct ArcWork) { (uint8_t*) (atari.video + 0x4000), 0x8000, 0xD78000 };
	}
	arcWatched[isLarge ? 3 : 2] = (struct ArcWork) { (uint8_t*) atari.palette, PALETTE * 2, palette };
	return true;
}
static bool loadSmallFew(void) {
	return loadAny(false, true);
}
static bool loadSmallMany(void) {
	return loadAny(false, false);
}
static bool loadLargeFew(void) {
	return loadAny(true, true);
}
static bool loadLargeMany(void) {
	return loadAny(true, false);
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.adc.result = 0xFF;
	tms32010Power(&board.asic);
	arcClockSet(&board.asicClock, ASIC_HERTZ, (uint64_t) atariPace()->second);
}
static void mix(int32_t* sums, unsigned n, int64_t frame) {  // (nothing to hear: its times go on to the next frame)
	(void) sums, (void) n;
	board.adc.done = board.adc.busy ? board.adc.done - frame : 0;
	laterFrame(&board.later, frame);
	board.asic.clock = hw.hasAsic ? board.asic.clock - arcClockFrame(&board.asicClock, (uint64_t) frame) : 0;
	board.asicAt = asicNow();
}

static const struct AtariJsaWiring smallSound = {
	.kind = ATARI_JSA_III, .sides = ATARI_JSA_ONE, .gain = 0.8, .tested = tested, .answers = atariSoundAnswers, .asks = atariSoundAsks,
};
static const struct AtariJsaWiring largeSound = {
	.kind = ATARI_JSA_IIIS, .sides = ATARI_JSA_STEREO, .gain = 0.7, .tested = tested, .answers = atariSoundAnswers, .asks = atariSoundAsks,
};
#define ALL \
	.pace = { .second = 14318181ll * 4, .dot = 8, .main = 4, .sound = 32 }, \
	.mame = { .second = 14318181ll * 7159090, .dot = 14318181, .main = 7159090, .sound = 57272740 }, .dots = 14318181 / 2.0, \
	.width = WIDTH, .height = HEIGHT, .lineDots = 456, .lines = 262, .kept = 0x800, .soundLevel = 5, .palette = PALETTE, .color = color, .draw = draw, \
	.unload = unload, .power = power, .blank = blank, .every = 8, .line = line, .next = next, .happen = happen, .others = others, .mix = mix
#define SMALL ALL, .mains = 1, .sound = &smallSound, .read = read, .write = write
#define LARGE ALL, .isTwenty = true, .open = 0xFFFF, .sound = &largeSound
const struct AtariMachine g42x200 = { .name = "atarig42_0x200", SMALL, .load = loadSmallFew }, g42x400 = { .name = "atarig42_0x400", SMALL, .load = loadSmallMany };
const struct AtariMachine gx2x200 = { .name = "atarigx2_0x200", LARGE, .load = loadLargeFew }, gx2x400 = { .name = "atarigx2_0x400", LARGE, .load = loadLargeMany };
