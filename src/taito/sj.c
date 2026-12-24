/* Copyright (c) Nicola Salmoria, Vas Crabb
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/taitosj.cpp and what belongs to it (BSD-3-Clause). */

// Taito's SJ system of 1981 to 1984: characters whose dots are in RAM, three maps of them, each column of which has its own height, and 24
// sprites. A PROM picks, for every dot, whose is seen. The board also notes which sprites touch each other, and which maps they touch. A
// Z80 has four PSGs and a DAC for the sound. Later games have a 68705, which takes the first Z80's bus to work in its memory.

#include "sj.h"
#include "busguard.h"
#include "../psg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, LINES_ALL = 264, TICKS_FRAME = LINES_ALL * 384 * 4,
	CPU_HERTZ = 4000000, SOUND_HERTZ = 3000000, GUARD_HERTZ = 3000000 / 4,
	STEP = 128, STEPS = 4, SAMPLE = STEP * STEPS, SOUND_RATE = BASE_HERTZ / SAMPLE,  // (all of the sound is on this grid, and a frame's end too)
	SOUND_ASK = 81920,               // of the second Z80's cycles from one interrupt to the next
	WIDTH = 256, TOP = 16, HEIGHT = 224, NONE = 0x40, SPRITES = 32,
	RAM = 0x800, VIDEO = 0x1000, MAP = 0x400, LOW = 0x200, COLORS = 0x40, CHARACTERS = 0x3000, SET = 0x1800, LINES = 0x800, BANK = 0x2000, PICTURES = 0x8000,
	WATCHDOG = 128,                  // blanks
};
_Static_assert(TICKS_FRAME % SAMPLE == 0, "a frame is a whole number of samples");
enum Port { IN0, IN1, IN2, IN3, IN4, SWITCH_1, SWITCH_2, SWITCH_3, GEAR_1, GEAR_2, PORTS };
enum Register { ACROSS = 0, DOWN = 1, PAINT = 6, REGISTERS = 8 };   // of each map in turn; and which colors, and characters, each has
enum { TURN_X = 1, TURN_Y = 2, SECOND_LIST = 4, SHOW_MAP = 0x10, SHOW_SPRITES = 0x80 };  // what is shown, and how
enum Trick { NO_TRICK, TOGGLES, ANSWERS, ANSWERS_BANK, INVERTS };   // how some sets make sure that they are on their own board

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, guardClock;
	struct Psg psg[4];
	struct BusGuard guard;
	int64_t ask;                   // when the sound's next interrupt is
	int64_t dacAt, dacSum, dacRest;
	uint8_t ram[RAM], video[VIDEO], low[LOW], characters[CHARACTERS], lines[LINES], colors[2 * COLORS], soundRam[0x400];
	uint8_t registers[REGISTERS], pointer[2], touched[4];
	uint8_t order, shown, bank;    // order: which rows of the PROM; bank: also whether there is any sound, and the coin locks
	uint8_t toSound, toFull, second, wants, asks;  // the sound's latch, a flag beside it, and its NMI
	uint8_t fromSound, dac, dacLoud;
	uint8_t gears[2], trick;
	uint8_t quiet, late;
	uint8_t spare[4];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *program, *pictures, *prom;
	bool guarded, rows;            // rows: the board whose maps each line scrolls, not each column
	enum Trick trick;
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct ArcStream noises[4], voice;

static uint8_t input(enum Port n) {
	return (uint8_t) *hw.port[n];
}

static uint64_t nowTicks(void) {
	return hw.guarded ? busGuardNow() : arcTicks(&board.clock, arcZ80Now());
}

static uint64_t soundTicks(void) {
	return arcTicks(&board.soundClock, arcZ80Now());
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The sound ---

static uint8_t switches(unsigned port) {
	return input(port ? SWITCH_3 : SWITCH_2);
}

static void soundAsk(void) {  // for a byte that waits, once it has said that it wants to be told; or for the flag
	bool const now = (board.wants && board.toFull) || board.second;
	board.sound.nmi |= now && !board.asks;
	board.asks = now;
}

static void dacTo(int64_t ticks) {  // (eight resistors, each about twice the next, make how loud it is)
	static const uint16_t pulls[8] = { 234, 482, 1061, 1941, 4081, 7958, 15916, 33863 };
	int64_t loud = 0;
	for (unsigned i = 0; i < 8; i++) {
		loud += board.dacLoud >> i & 1 ? 0 : pulls[i];
	}
	board.dacSum += (board.dac - 128) * loud * (ticks - board.dacAt) / 256, board.dacAt = ticks;
}

static void secondOut(unsigned port, uint8_t data) {
	dacTo((int64_t) soundTicks());
	if (port) {
		board.dacLoud = data;
	} else {
		board.dac = data;
	}
}

static void thirdOut(unsigned port, uint8_t data) {
	board.fromSound = port ? board.fromSound : data & 0xF0;
}

static void fourthOut(unsigned port, uint8_t data) {  // (its other port has capacitors that dull its sound, which aren't here)
	if (port) {
		board.wants = !(data & 1);
		soundAsk();
	}
}

static const struct PsgWiring chips[4] = {
	{ .steps = STEPS, .in = switches }, { .tied = true, .steps = STEPS, .out = secondOut }, { .tied = true, .steps = STEPS, .out = thirdOut },
	{ .tied = true, .steps = STEPS, .out = fourthOut },
};

static void psgRun(unsigned n, uint64_t ticks) {
	unsigned const from = noises[n].count;
	psgTo(&board.psg[n], &chips[n], (int64_t) (ticks / STEP), &noises[n]);
	for (unsigned i = from; i < noises[n].count && !(board.bank & 2); i++) {
		noises[n].left[i] = noises[n].right[i] = 0;
	}
}

static void voiceTo(uint64_t ticks) {
	for (int64_t end = (board.dacAt / SAMPLE + 1) * SAMPLE; end <= (int64_t) ticks; end += SAMPLE) {
		dacTo(end);
		int32_t const sound = board.bank & 2 ? (int32_t) (board.dacSum / SAMPLE - (board.dacRest >> 14)) : 0;
		board.dacRest += sound, board.dacSum = 0;
		arcStreamAdd(&voice, sound, sound);
	}
}

static uint8_t soundRead(uint16_t at) {
	if (at >= 0x4800 && at < 0x5000 && at & 1) {
		unsigned const n = at & 4 ? 3 : 1 + (at >> 1 & 1);
		psgRun(n, soundTicks());
		return psgRead(&board.psg[n], &chips[n]);
	}
	if (at >= 0x5000 && at < 0x5800 && !(at & 2)) {
		if (at & 1) {
			return (uint8_t) ((board.toFull ? 8 : 0) | (board.second ? 4 : 0) | 3);
		}
		board.toFull = 0;
		soundAsk();
		return board.toSound;
	}
	return 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at >= 0x4800 && at < 0x5000) {
		unsigned const n = at & 4 ? 3 : 1 + (at >> 1 & 1);
		psgRun(n, soundTicks());
		if (at & 1) {
			voiceTo(soundTicks());
			psgWrite(&board.psg[n], &chips[n], data);
		} else {
			psgAddress(&board.psg[n], data);
		}
	} else if (at >= 0x5000 && at < 0x5800 && !(at & 2)) {
		if (at & 1) {
			board.second = 0;
			soundAsk();
		} else {
			board.toSound &= 0x7F;
		}
	}
}

static uint8_t nothingIn(uint16_t port) {
	(void) port;
	return 0;
}

static void nothingOut(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void soundEvent(int64_t now) {
	if (now >= board.ask) {
		board.sound.irq = 1;
		board.ask += SOUND_ASK;
	}
	board.sound.event = board.ask;
}

static void soundAcknowledge(void) {
	board.sound.irq = 0;
}

// --- The first Z80 ---

static void bankSet(void) {
	arcZ80Map(&bus, 0x6000, 0x7FFF, hw.program + (board.bank & 0x80 ? 0x10000 : 0x6000), NULL);
}

static void bankWrite(uint8_t data) {
	uint64_t const now = nowTicks();
	soundTo(now);
	for (unsigned n = 0; n < 4; n++) {
		psgRun(n, now);
	}
	voiceTo(now);
	board.bank = data;
	arcCoinLocks(15, data & 1 ? 0 : 15);
	bankSet();
}

static uint8_t gear(unsigned player) {
	uint8_t const chosen = input(GEAR_1 + player);
	return board.gears[player] = chosen & 4 ? 1 : chosen & 2 ? 3 : chosen & 1 ? 2 : board.gears[player];
}

static uint8_t guardRead(unsigned which) {
	bool waits, had;
	if (!which) {
		return busGuardRead();
	}
	busGuardFlags(&waits, &had);
	return (uint8_t) ((had ? 0 : 2) | (waits ? 0 : 1));
}

static uint8_t switchesRead(unsigned n) {
	uint8_t const data = input(IN0 + n);
	switch (n) {
	case 2: return hw.trick == ANSWERS || hw.trick == ANSWERS_BANK ? data | board.trick : data;
	case 3: return hw.rows && input(SWITCH_3) & 8 ? (uint8_t) ((data & 0xFC) | gear(0)) : data;
	case 4: return !hw.rows ? (uint8_t) ((data & 0x0F) | board.fromSound) : input(SWITCH_3) & 8 ? (uint8_t) ((data & 0xFC) | gear(1)) : data;
	default: return data;
	}
}

static uint8_t pictureRead(void) {
	unsigned const at = board.pointer[0] | board.pointer[1] << 8;
	board.pointer[0] = (uint8_t) (at + 1), board.pointer[1] = (uint8_t) ((at + 1) >> 8);
	return at < PICTURES ? hw.pictures[at] : 0;
}

static uint8_t readOther(uint16_t at) {
	unsigned const low = at & 0xFF, n = at & 15;
	switch (at >> 8) {
	case 0x88: case 0x89: case 0x8A: case 0x8B: case 0x8C: case 0x8D: case 0x8E: case 0x8F:
		return hw.rows && at > 0x8801 ? 0 : hw.guarded ? guardRead(at & 1) : at & 1 ? 0xFF : 0;
	case 0xD2: return hw.rows && low & 0x80 ? 0 : board.colors[low & 0x7F];
	case 0xD4:
		if (hw.trick == TOGGLES && at == 0xD48B) {
			return board.trick ^= 0xFF;
		}
		if (n >= 8 && n < 14) {
			static const uint8_t which[6] = { IN0, IN1, SWITCH_1, IN2, IN3, IN4 };
			return n == 10 || (n == 11 && at != 0xD40B) ? input(which[n - 8]) : switchesRead(which[n - 8]);
		}
		if (hw.rows && low >= 0x10 && n < 8) {
			return 0;
		}
		if (n < 4) {
			return board.touched[n];
		}
		if (n < 8) {
			return hw.rows && n != 4 ? 0 : pictureRead();
		}
		if (n == 15 && (!hw.rows || low < 0x10)) {
			psgRun(0, nowTicks());
			return psgRead(&board.psg[0], &chips[0]);
		}
		return 0;
	default: return 0;
	}
}

static void registerWrite(unsigned n, uint8_t data) {
	switch (n) {
	case 0x8:
		memset(board.touched, 0, sizeof(board.touched));
		break;
	case 0x9: case 0xA:
		board.pointer[n - 9] = data;
		break;
	case 0xB:
		soundTo(nowTicks());
		board.toSound = data, board.toFull = 1;
		soundAsk();
		break;
	case 0xC:
		soundTo(nowTicks());
		board.second = data & 1;
		soundAsk();
		break;
	case 0xD:
		board.quiet = 0;
		break;
	case 0xE:
		bankWrite(data);
		break;
	default:
		break;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	unsigned const low = at & 0xFF, n = at & 15;
	switch (at >> 8) {
	case 0x88: case 0x89: case 0x8A: case 0x8B: case 0x8C: case 0x8D: case 0x8E: case 0x8F:
		if (hw.guarded && !(at & 1) && (!hw.rows || at == 0x8800)) {
			busGuardWrite(data);
		}
		break;
	case 0xD0:
		if (hw.rows && low < 8) {
			board.registers[(low + PAINT) & 7] = data;
		}
		break;
	case 0xD2:
		if (!hw.rows || low < 0x80) {
			board.colors[low & 0x7F] = data;
		}
		break;
	case 0xD3:
		board.order = !hw.rows || !low ? data : board.order;
		break;
	case 0xD4:
		if (n >= 14 && (!hw.rows || low < 0x10)) {
			psgRun(0, nowTicks());
			if (n & 1) {
				psgWrite(&board.psg[0], &chips[0], data);
			} else {
				psgAddress(&board.psg[0], data);
			}
		}
		break;
	case 0xD5:
		if (n < 8) {
			board.registers[n] = hw.rows ? board.registers[n] : data;
		} else if (!hw.rows || low < 0x10) {
			registerWrite(n, data);
		}
		if (hw.trick == ANSWERS && at == 0xD50F) {
			board.trick = data == 0x05 || data == 0x1D ? 0x18 : data == 0x07 || data == 0x0C || data == 0x0F ? 0 : data == 0x16 ? 8 : data;
		} else if (hw.trick == ANSWERS_BANK && at == 0xD50E) {
			board.trick = data >> 2;
		}
		break;
	case 0xD6:
		board.shown = !hw.rows || !low ? data : board.shown;
		break;
	default:
		if (hw.trick == INVERTS && at >= 0x9000 && at < 0x9000 + CHARACTERS) {
			board.characters[at - 0x9000] = data ^ 0xFC;
		}
	}
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static uint8_t maps[3][256][256 + 8], objects[256][256];  // dots, where the maps and the sprites are in the picture
static uint64_t spread[256];                             // a byte's bits, from the lowest, each a byte

static void dots8(uint8_t* to, const uint8_t* from) {
	uint64_t const dots = spread[from[0]] | spread[from[SET / 3]] << 1 | spread[from[2 * (SET / 3)]] << 2;
	memcpy(to, &dots, 8);
}

static const uint8_t* charactersOf(unsigned map) {
	static const uint8_t bits[3] = { 3, 7, 11 };
	return board.characters + ((board.registers[PAINT] | board.registers[PAINT + 1] << 8) >> bits[map] & 1 ? SET : 0);
}

static void mapDots(unsigned n) {
	static const int8_t first[3] = { 3, 1, -1 }, second[3] = { 8, 10, 12 };
	bool const turnX = board.shown & TURN_X, turnY = board.shown & TURN_Y;
	const uint8_t *const codes = board.video + (n + 1) * MAP, *const from = charactersOf(n);
	uint8_t const across = board.registers[2 * n + ACROSS], down = board.registers[2 * n + DOWN];
	unsigned const fine = ((across + first[n]) & 7) + second[n], left = (turnX ? fine + (across & 0xF8) : fine - (across & 0xF8)) & 255;
	for (unsigned y = 0; y < 256; y++) {
		uint8_t* const to = maps[n][y];
		if (hw.rows) {  // (one line up for the list, as it is written at a line's end)
			const uint8_t* const list = board.lines + (n - 1) * 0x100;
			unsigned const row = (turnY ? 255 - y + down : y - down) & 255, least = n == 1 ? 0x0A : 0x0C;
			unsigned const shift = !n ? 0 : turnY ? list[(row + 1) & 255] + across + least : 0xFF - list[(row - 1) & 255] - across + least + 6;
			for (unsigned column = 0; column < 32; column++) {
				uint8_t dots[8];
				dots8(dots, from + codes[(row >> 3) * 32 + column] * 8 + (row & 7));
				for (unsigned i = 0; i < 8; i++) {
					unsigned const x = column * 8 + i;
					to[((turnX ? 255 - x : x) + shift) & 255] = dots[i];
				}
			}
			continue;
		}
		const uint8_t* const heights = board.low + n * 32;
		if (!turnX && !turnY) {
			for (unsigned column = 0; column < 32; column++) {
				unsigned const row = (y + heights[column] + down) & 255;
				dots8(to + ((column * 8 + left) & 255), from + codes[(row >> 3) * 32 + column] * 8 + (row & 7));
			}
			memcpy(to, to + 256, left & 7);
			continue;
		}
		for (unsigned x = 0; x < 256; x++) {
			unsigned const at = (x - left) & 255, column = at >> 3;
			unsigned const row = turnY ? (y - heights[31 - column] - down) & 255 : (y + heights[column] + down) & 255;
			unsigned const mapX = turnX ? 255 - at : at, mapY = turnY ? 255 - row : row;
			const uint8_t* const dots = from + codes[(mapY >> 3) * 32 + (mapX >> 3)] * 8 + (mapY & 7);
			to[x] = (uint8_t) ((dots[0] >> (mapX & 7) & 1) | (dots[SET / 3] >> (mapX & 7) & 1) << 1 | (dots[2 * (SET / 3)] >> (mapX & 7) & 1) << 2);
		}
	}
}

struct Sprite {
	uint8_t x, y, flipX, flipY;
	bool on;
	const uint8_t *s, *dots;
};

static void spriteRow(const struct Sprite* p, unsigned row, uint8_t* dots) {
	const uint8_t* const from = p->dots + (row >> 3) * 16 + (row & 7);
	dots8(dots, from);
	dots8(dots + 8, from + 8);
}

static unsigned spriteMask(const struct Sprite* p, unsigned row) {  // which of a row's dots there are, the leftmost lowest
	unsigned const at = p->flipY ? 15 - row : row;
	const uint8_t* const from = p->dots + (at >> 3) * 16 + (at & 7);
	unsigned const mask = (from[0] | from[SET / 3] | from[2 * (SET / 3)]) | (from[8] | from[8 + SET / 3] | from[8 + 2 * (SET / 3)]) << 8;
	if (!p->flipX) {
		return mask;
	}
	unsigned turned = 0;
	for (unsigned i = 0; i < 16; i++) {
		turned |= (mask >> i & 1) << (15 - i);
	}
	return turned;
}

static void spritesTouch(const struct Sprite* list) {
	for (unsigned i = 0; i < SPRITES; i++) {
		for (unsigned j = i + 1; list[i].on && j < SPRITES; j++) {
			if (!list[j].on) {
				continue;
			}
			int const across = (int8_t) (list[j].x - list[i].x), down = (int8_t) (list[j].y - list[i].y);
			if (across <= -16 || across >= 16 || down <= -16 || down >= 16) {
				continue;
			}
			if (arcMameLike && ((list[i].x ^ list[j].x) | (list[i].y ^ list[j].y)) & 0x80) {
				continue;  // (on MAME two on either side of the middle don't touch: it takes their places for signed bytes)
			}
			unsigned both = 0;
			for (int row = down > 0 ? down : 0; row < 16 && row - down < 16; row++) {
				unsigned const a = spriteMask(&list[i], (unsigned) row), b = spriteMask(&list[j], (unsigned) (row - down));
				both |= across >= 0 ? a & b << across : a << -across & b;
			}
			if (both) {
				unsigned const told = j == SPRITES - 1 ? i : j;  // (the one that is behind; the last is in front of all)
				board.touched[told >> 3 == 3 ? 2 : told >> 3] |= (uint8_t) (1 << (told & 7));
			}
		}
	}
}

static void show(void) {
	const uint8_t* const lists = board.low + 0x100 + (board.shown & SECOND_LIST ? 0x80 : 0);
	bool const turnX = board.shown & TURN_X, turnY = board.shown & TURN_Y;
	static const uint8_t nothing[256];
	struct Sprite list[SPRITES];
	for (unsigned n = 0; n < 3; n++) {
		if (board.shown & SHOW_MAP << n) {
			mapDots(n);
		}
	}
	memset(objects, NONE, sizeof(objects));
	for (unsigned i = 0; i < SPRITES; i++) {
		const uint8_t* const s = lists + i * 4;
		list[i] = (struct Sprite) { .x = (uint8_t) (s[0] - 1), .y = (uint8_t) (240 - s[1]), .flipX = s[2] & 1, .flipY = s[2] >> 1 & 1, .s = s };
		list[i].on = board.shown & SHOW_SPRITES && list[i].y < 240 && (i < 0x10 || i >= 0x18);
		list[i].dots = board.characters + (s[3] & 0x40 ? SET : 0) + (s[3] & 0x3F) * 32;
	}
	if (board.shown & SHOW_SPRITES) {
		spritesTouch(list);
	}
	int const least = turnX ? 1 : 3, most = turnX ? 252 : 254;  // (what is seen of the sprites)
	for (unsigned k = SPRITES; k--;) {
		const struct Sprite* const p = &list[(k + SPRITES - 1) % SPRITES];  // the first is in front, but for the last
		if (!p->on) {
			continue;
		}
		uint8_t const x = turnX ? (uint8_t) (238 - p->x) : p->x, y = turnY ? (uint8_t) (242 - p->y) : p->y;
		uint8_t const color = (uint8_t) ((board.registers[PAINT + 1] >> 4 & 3) << 4 | (p->s[2] >> 2 & 1) << 3);
		for (unsigned j = 0; j < 16 && y + j < 256; j++) {
			uint8_t dots[16];
			spriteRow(p, p->flipY ^ turnY ? 15 - j : j, dots);
			for (unsigned i = 0; i < 16; i++) {
				uint8_t const dot = dots[p->flipX ^ turnX ? 15 - i : i];
				unsigned const at = x + i;
				if (!dot) {
					continue;
				}
				for (unsigned n = 0; n < 3 && at < 256; n++) {
					board.touched[3] |= (uint8_t) ((board.shown & SHOW_MAP << n && maps[n][y + j][at] ? 1 : 0) << n);
				}
				int const seen = (int) (at & 255);
				if (seen >= least && seen <= most) {
					objects[y + j][seen] = color | dot;
				}
			}
		}
	}

	static const uint8_t levels[8] = { 0, 37, 79, 117, 138, 176, 218, 255 };  // (three resistors)
	uint32_t colors[COLORS + 1];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const word = ~(board.colors[2 * i] << 8 | board.colors[2 * i + 1]) & 0x1FF;
		colors[i] = (uint32_t) levels[word >> 6] << 16 | (uint32_t) levels[word >> 3 & 7] << 8 | levels[word & 7];
	}
	unsigned const paints[4] = { 0, (board.registers[PAINT] & 7u) * 8, (board.registers[PAINT] >> 4 & 7u) * 8, (board.registers[PAINT + 1] & 7u) * 8 };
	colors[NONE] = colors[paints[3]];
	uint8_t picks[16];
	for (unsigned i = 0; i < 16; i++) {
		picks[i] = hw.prom[(board.order & 15) * 16 + i] >> (board.order & 16 ? 2 : 0) & 3;
	}
	for (unsigned y = TOP; y < TOP + HEIGHT; y++) {
		uint32_t* const to = arcPicture + (y - TOP) * WIDTH;
		const uint8_t* const front = board.shown & SHOW_MAP ? maps[0][y] : nothing;
		const uint8_t *const middle = board.shown & SHOW_MAP << 1 ? maps[1][y] : nothing, *const back = board.shown & SHOW_MAP << 2 ? maps[2][y] : nothing;
		const uint8_t* const object = objects[y];
		for (unsigned x = 0; x < WIDTH; x++) {
			unsigned const dots[4] = { object[x], paints[1] + front[x], paints[2] + middle[x], paints[3] + back[x] };
			unsigned const missing = (object[x] == NONE) | (!front[x]) << 1 | (!middle[x]) << 2 | (!back[x]) << 3;
			to[x] = colors[dots[picks[missing]]];
		}
	}
}

// --- The board ---

static void clocksSet(void) {
	arcClockSet(&board.clock, CPU_HERTZ, BASE_HERTZ);
	arcClockSet(&board.soundClock, SOUND_HERTZ, BASE_HERTZ);
	arcClockSet(&board.guardClock, GUARD_HERTZ, BASE_HERTZ);
}

static void stateLoaded(void) {
	uint64_t const rests[3] = { board.clock.rest, board.soundClock.rest, board.guardClock.rest };
	clocksSet();
	board.clock.rest = rests[0] % BASE_HERTZ, board.soundClock.rest = rests[1] % BASE_HERTZ, board.guardClock.rest = rests[2] % BASE_HERTZ;
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	if (hw.guarded) {
		busGuardLoaded();
	}
	for (unsigned i = 0; i < 4; i++) {
		psgLoaded(&board.psg[i]);
		arcStreamLoaded(&noises[i]);
	}
	arcStreamLoaded(&voice);
	board.toFull &= 1, board.second &= 1, board.wants &= 1, board.asks &= 1, board.late &= 1;
	board.ask = board.ask < -ARC_Z80_LATE || board.ask > SOUND_ASK ? SOUND_ASK : board.ask;
	board.sound.event = board.ask;
	board.dacAt = board.dacAt > 0 || board.dacAt < -SAMPLE ? 0 : board.dacAt;
	bankSet();
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "IN3", "IN4", "DSW1", "DSW2", "DSW3", "GEARP1", "GEARP2" };
	const struct ArcSet* const set = arcGame.set;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const guard = arcMemory("bmcu:mcu");
	const struct ArcMemory *const pictures = arcMemory("gfx"), *const prom = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	hw.rows = !strcmp(set->machine, "kikstart"), hw.guarded = hw.rows || !strcmp(set->machine, "mcu");
	if (!program || program->size < 0x10000 + BANK || !sound || sound->size < 0x10000 || !pictures || pictures->size < PICTURES
			|| !prom || prom->size < 0x100 || (hw.guarded ? !guard || guard->size < 0x800 : strcmp(set->machine, "nomcu") != 0)) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	static const struct { const char* name; enum Trick trick; } tricks[] = {
		{ "spacecr", TOGGLES }, { "alpine", ANSWERS }, { "alpinea", ANSWERS_BANK }, { "junglhbr", INVERTS },
	};
	for (unsigned i = 0; i < sizeof(tricks) / sizeof(tricks[0]); i++) {
		hw.trick = !strcmp(set->init, tricks[i].name) ? tricks[i].trick : hw.trick;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.program = program->data, hw.pictures = pictures->data, hw.prom = prom->data;
	for (unsigned i = 0; i < 256; i++) {
		uint8_t dots[8];
		for (unsigned x = 0; x < 8; x++) {
			dots[x] = i >> x & 1;
		}
		memcpy(&spread[i], dots, 8);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothingIn, bus.out = nothingOut, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x5FFF, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x87FF, board.ram, board.ram);
	arcZ80Map(&bus, 0x9000, 0xBFFF, NULL, hw.trick == INVERTS ? NULL : board.characters);
	arcZ80Map(&bus, 0xC000, 0xCFFF, board.video, board.video);
	arcZ80Map(&bus, 0xD100, 0xD1FF, board.low + 0x100, board.low + 0x100);
	arcZ80Map(&bus, 0xE000, hw.rows ? 0xEFFF : 0xFFFF, program->data + 0xE000, NULL);
	if (hw.rows) {
		arcZ80Map(&bus, 0xD800, 0xDFFF, board.lines, board.lines);
	} else {
		arcZ80Map(&bus, 0xD000, 0xD0FF, board.low, board.low);
	}
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = nothingIn, soundBus.out = nothingOut;
	soundBus.event = soundEvent, soundBus.acknowledge = soundAcknowledge;
	arcZ80Map(&soundBus, 0x0000, 0x3FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x4000, 0x43FF, board.soundRam, board.soundRam);
	arcZ80Map(&soundBus, 0xE000, 0xEFFF, sound->data + 0xE000, NULL);
	if (hw.guarded) {
		busGuardWire(&board.guard, &(struct BusGuardWiring) { .program = guard->data, .cpu = &board.cpu, .bus = &bus, .clock = &board.clock, .own = &board.guardClock });
	}

	for (unsigned i = 0; i < 4; i++) {
		arcStreamPart(&noises[i]);
	}
	arcStreamPart(&voice);
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0x8000 };
	arcWatched[1] = (struct ArcWork) { board.video, sizeof(board.video), 0xC000 };
	arcWatched[2] = (struct ArcWork) { board.low, sizeof(board.low), 0xD000 };
	arcWatched[3] = (struct ArcWork) { board.colors, sizeof(board.colors), 0xD200 };
	arcWatched[4] = (struct ArcWork) { board.characters, sizeof(board.characters), 0x9000 };
	arcWatched[5] = (struct ArcWork) { board.lines, sizeof(board.lines), 0xD800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

// Its reset button's part: the watchdog's too
static void reset(void) {
	arcZ80Reset(&board.cpu);
	arcZ80Reset(&board.sound);
	for (unsigned i = 0; i < 4; i++) {
		int64_t const at = board.psg[i].at, rest = board.psg[i].rest;
		psgPower(&board.psg[i]);
		board.psg[i].at = at, board.psg[i].rest = rest;
	}
	board.cpu.irq = board.sound.irq = 0, board.cpu.held = 0, board.quiet = 0;
	board.toSound = 0xFF, board.toFull = board.second = board.wants = board.asks = 0, board.fromSound = 0;
	board.gears[0] = board.gears[1] = 2;
	board.trick = hw.trick == TOGGLES ? 0 : board.trick;
	board.bank = 0;
	arcCoinLocks(15, 15);
	bankSet();
	if (hw.guarded) {
		busGuardReset();
	}
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	if (hw.guarded) {
		busGuardPower();
	}
	for (unsigned i = 0; i < 4; i++) {
		static const double loud[4] = { 0.15 / 2, 0.5, 0.5, 1.0 };  // (a channel by itself is at most the whole here, and half on MAME)
		psgPower(&board.psg[i]);
		arcStreamSet(&noises[i], SOUND_RATE, SOUND_RATE, loud[i]);
	}
	arcStreamSet(&voice, SOUND_RATE, SOUND_RATE, 0.15);
	board.dac = 128, board.dacLoud = 0xFF;
	board.ask = board.sound.event = SOUND_ASK;
	reset();
	board.guard.a = arcMameLike ? 0 : 0xFF;  // (MAME forgets this at its first start: the guard then reads a 0, goes into its test and never answers, until the watchdog)
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	if (!board.late) {
		if (++board.quiet >= WATCHDOG) {
			reset();
		}
		board.cpu.irq = 1;
	}
	board.late = 0;
	board.cpu.vector = board.sound.vector = 0xFF;
	if (hw.guarded) {
		busGuardRun(TICKS_FRAME);
	} else {
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	}
	soundTo(TICKS_FRAME);
	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const count = TICKS_FRAME / SAMPLE;
	memset(sums, 0, 2 * count * sizeof(sums[0]));
	voiceTo(TICKS_FRAME);
	for (unsigned i = 0; i < 4; i++) {
		psgRun(i, TICKS_FRAME);
		arcStreamMix(&noises[i], sums, count);
		psgFrame(&board.psg[i], TICKS_FRAME / STEP);
	}
	arcStreamMix(&voice, sums, count);
	arcSoundFinish(sums, count);
	board.dacAt -= TICKS_FRAME;
	show();
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	int64_t const passed = arcClockFrame(&board.soundClock, TICKS_FRAME);
	arcZ80Frame(&board.sound, passed);
	board.ask -= passed;
	board.guard.cpu.clock -= arcClockFrame(&board.guardClock, TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard sjBoard = { "Taito's SJ system", load, unload, power, frame, mode };
