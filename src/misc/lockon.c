/* Copyright (c) Philip Bennett
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tatsumi/lockon.cpp and lockon_v.cpp (BSD-3-Clause). */

// Tatsumi's flight cabinet of 1986: three V30s and a Z80. One V30 has the game, the words and the marks on the glass, and may stop the others to get at
// their memories; the second one makes the ground, line by line, and the sky; the third one the objects, which its picture chips draw at any size. All of
// that goes into a frame buffer, larger than the screen, that is then shown turned as the airplane is.

#include "lockon.h"
#include "../adc0808.h"
#include "../classic/resnet.h"
#include "../cpunec.h"
#include "../panel.h"
#include "../tiles.h"
#include "../ym2203.h"

#include <stdio.h>
#include <string.h>

// Times are in cycles of the V30s, 8 MHz, from the blank's end on. A line is 448 dots of 7 MHz
enum {
	WIDTH = 320, HEIGHT = 240, LINES = 280, LINE = 512, FRAME = LINES * LINE, MARK = 239 * LINE + 168 * 8 / 7,  // where the CRT controller's cursor is
	LATE = (LINES - HEIGHT) * LINE, DOG = 4405408,  // the watchdog's 0.55 s
	RAM = 0x4000, MAP = 0x1000, OBJECTS = 0x200, GLASS = 0x200, SOUND_RAM = 0x800, OBJECT_PENS = 0x800, SHADES = 0x800,
	WIDE = 431, HIGH = 416, WHOLE = 512,            // of the frame buffer: what is drawn in it, and what it could hold
	SAMPLES = 860, ADC_CYCLES = 8, INT_VECTOR = 0xFF,
	FROM_OBJECTS = 0x400, FROM_GROUND = 0x800, FROM_SKY = 0xA00, COLORS = 0xC00, FIXED = 0x400,
};
enum { MAIN, GROUND, OBJECT, V30S };
enum { GROUND_STOPS = 4, OBJECT_STOPS = 0x20, SOUND_RUNS = 0x40, SHOWN = 0x80 };  // of the main processor's control register

struct Lists {                                     // what a frame buffer is drawn from
	uint8_t sky[MAP], ground[MAP], objects[OBJECTS], pens[OBJECT_PENS];
	uint16_t across, down;                         // the sky's
	uint8_t banks;                                 // the ground's
	uint8_t none;                                  // no objects: their colors were being set
	uint8_t spare[2];
};
static struct {
	struct ArcNec nec[V30S];
	struct ArcZ80 z80;
	struct Ym2203 opn;
	struct Adc0808 adc;
	int64_t dog;                                   // when the watchdog starts it all anew
	int64_t drawn;                                 // when the ground's list is over; INT64_MAX for never
	struct Lists now, taken;                       // as the processors have them, and as they were at the last blank's end, for the next picture
	uint8_t ram[V30S][RAM], soundRam[SOUND_RAM];
	uint8_t text[MAP], glass[GLASS];
	uint16_t shades[SHADES];                       // the colors of the frame buffer's dots, of those of the PROMs; 0 for black
	uint16_t turn[8];
	uint8_t control, asks;                         // asks: the cursor's interrupt is wanted
	uint8_t pensOpen, pen, penAt;                  // the objects' colors are being set
	uint8_t loud, lamp;
	uint8_t late;
} board;
static struct {
	const struct ArcMemory *sky, *glass, *ground, *objects, *shapes, *chunks, *proms;
	const uint32_t *dips, *switches, *stick[4];
	struct ArcTiles letters;
	uint32_t colors[FIXED];
	uint8_t levels[256][4][2];                     // how loud the PSG's three channels and the FM are for each setting, in halves of a percent
	uint16_t dots[WHOLE * WHOLE];                  // the frame buffer
	uint16_t picture[WIDTH * HEIGHT];
} hw;
static struct ArcNecBus bus[V30S];
static struct ArcZ80Bus z80Bus;
static struct ArcStream music, notes;

static inline unsigned word(const uint8_t* at, unsigned n) {
	return at[2 * n] | (unsigned) at[2 * n + 1] << 8;
}

static inline void put(uint8_t* at, uint16_t data, uint16_t mask) {
	if (mask & 0xFF) {
		at[0] = (uint8_t) data;
	}
	if (mask & 0xFF00) {
		at[1] = (uint8_t) (data >> 8);
	}
}

static inline uint16_t merged(uint16_t was, uint16_t data, uint16_t mask) {
	return (uint16_t) ((was & ~mask) | (data & mask));
}

// --- The sound's side ---

static void soundLines(void) {
	board.z80.irq = ym2203Irq(&board.opn);
	board.z80.event = ym2203Next(&board.opn);
}

static void soundEvent(int64_t now) {
	ym2203ToLevels(&board.opn, now, &music, &notes, (const uint8_t (*)[2]) hw.levels[board.loud]);
	soundLines();
}

static void adcTo(void) {
	unsigned const n = board.adc.input;
	if (board.adc.busy && arcZ80Now() * 2 >= board.adc.done) {
		adc0808Done(&board.adc, n < 4 ? (uint8_t) *hw.stick[n] : 0xFF);
	}
}

static uint8_t soundRead(uint16_t at) {
	if ((at & 0xFFF8) == 0x7400) {
		adcTo();
		return adc0808Read(&board.adc);
	}
	return 0xFF;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at == 0x7000) {
		soundEvent(arcZ80Now());
		board.loud = data;
	} else if ((at & 0xFFF8) == 0x7400) {
		adcTo();
		adc0808Start(&board.adc, at & 7, arcZ80Now() * 2, (arcMameLike ? 2 : ADC0808_CLOCKS) * ADC_CYCLES);
	}
}

static uint8_t soundIn(uint16_t port) {
	if (port & 0xFE) {
		return 0xFF;
	}
	int64_t const now = arcZ80Now();
	soundEvent(now);
	if (port & 1 && board.opn.address == 14) {     // the PSG's port A
		return (uint8_t) *hw.switches;
	}
	return ym2203Read(&board.opn, port & 1, now);
}

static void soundOut(uint16_t port, uint8_t data) {
	if (port & 0xFE) {
		return;
	}
	int64_t const now = arcZ80Now();
	soundEvent(now);
	if (port & 1 && board.opn.address == 15) {     // and its port B: the coins' counters, and the lamp
		board.lamp = !(data & 0x10);
	}
	ym2203Write(&board.opn, port & 1, data, now);
	soundLines();
}

// --- The two V30s that draw ---

static uint16_t groundRead(uint32_t at, uint16_t mask) {
	(void) at, (void) mask;
	return 0xFFFF;
}

static void groundWrite(uint32_t at, uint16_t data, uint16_t mask) {
	struct Lists* const l = &board.now;
	switch (at) {
	case 0xC000: l->across = merged(l->across, data, mask) & 0x1FF; break;
	case 0xC002: l->down = merged(l->down, data, mask) & 0x81FF; break;
	case 0xC004: l->banks = mask & 0xFF ? (uint8_t) data : l->banks; break;
	default: break;
	}
}

static uint16_t objectRead(uint32_t at, uint16_t mask) {
	(void) mask;
	if (at >= 0xC000 && at < 0xC000 + OBJECTS) {
		return (uint16_t) word(board.now.objects, (at & (OBJECTS - 1)) >> 1);
	} else if (at == 0x4000) {
		board.nec[OBJECT].polls = 1;
	}
	return 0xFFFF;
}

static void penSet(void) {                         // the chips take a color for the first object's group of them
	board.now.pens[(word(board.now.objects, 1) >> 8 & 0x7F) << 4 | board.penAt] = board.pen;
}

static void objectWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (at >= 0xC000 && at < 0xC000 + OBJECTS) {
		put(board.now.objects + (at & (OBJECTS - 1)), data, mask);
	} else if (at == 0x4000 && mask & 0xFF) {
		board.pensOpen = data & 1;
	} else if (at >= 0x8000 && at < 0x9000 && board.pensOpen && mask & 0xFF) {
		board.pen = (uint8_t) data, board.penAt = at >> 1 & 15;
		penSet();
	}
}

static uint8_t taken(void) {                       // an interrupt of the main V30's or the ground's: both have the same number
	return INT_VECTOR;
}

static uint8_t mainTaken(void) {
	board.nec[MAIN].irq = 0;
	return taken();
}

static uint8_t groundTaken(void) {
	board.nec[GROUND].irq = 0;
	return taken();
}

// --- The main V30 ---

static void sidesTo(int64_t now) {
	arcNecRun(&board.nec[GROUND], &bus[GROUND], now);
	arcNecRun(&board.nec[OBJECT], &bus[OBJECT], now);
	arcZ80Run(&board.z80, &z80Bus, now / 2);
}

// Its windows into the others' memories
static inline uint32_t there(unsigned n, uint32_t at) {
	return (n == GROUND ? (board.control & 3u) << 16 : (board.control & 0x18u) << 13) | (at & 0xFFFF);
}

static uint16_t windowRead(unsigned n, uint32_t at, uint16_t mask) {
	uint32_t const to = there(n, at);
	const uint8_t* const page = bus[n].read[to >> ARC_NEC_PAGE];
	arcNecRun(&board.nec[n], &bus[n], arcNecNow());
	return page ? (uint16_t) word(page, (to & ((1 << ARC_NEC_PAGE) - 1)) >> 1) : bus[n].readOther(to, mask);
}

static void windowWrite(unsigned n, uint32_t at, uint16_t data, uint16_t mask) {
	uint32_t const to = there(n, at);
	uint8_t* const page = bus[n].write[to >> ARC_NEC_PAGE];
	arcNecRun(&board.nec[n], &bus[n], arcNecNow());
	if (page) {
		put(page + (to & ((1 << ARC_NEC_PAGE) - 1)), data, mask);
	} else {
		bus[n].writeOther(to, data, mask);
	}
}

static uint16_t mainRead(uint32_t at, uint16_t mask) {
	switch (at >> 16) {
	case 0:
		if (at >= 0x8000 && at < 0x8000 + GLASS) {
			return (uint16_t) word(board.glass, (at & (GLASS - 1)) >> 1);
		}
		return at == 0x6000 ? (uint16_t) *hw.dips : 0xFFFF;
	case 2: {
		int64_t const now = arcNecNow() / 2;
		uint16_t const to = at >> 1 & 0x7FFF;
		arcZ80Run(&board.z80, &z80Bus, now);
		const uint8_t* const page = z80Bus.read[to >> 8];
		return (uint16_t) (0xFF00 | (page ? page[to & 0xFF] : z80Bus.readOther(to)));
	}
	case 3: return windowRead(GROUND, at, mask);
	case 4: return windowRead(OBJECT, at, mask);
	default: return 0xFFFF;
	}
}

static void mainWrite(uint32_t at, uint16_t data, uint16_t mask) {
	switch (at >> 16) {
	case 0: break;
	case 1:                                        // both at once
		if (at < 0x11000) {
			windowWrite(GROUND, at, data, mask);
			windowWrite(OBJECT, at, data, mask);
		}
		return;
	case 2: {
		uint16_t const to = at >> 1 & 0x7FFF;
		arcZ80Run(&board.z80, &z80Bus, arcNecNow() / 2);
		uint8_t* const page = z80Bus.write[to >> 8];
		if (page) {
			page[to & 0xFF] = (uint8_t) data;
		} else {
			z80Bus.writeOther(to, (uint8_t) data);
		}
		return;
	}
	case 3: windowWrite(GROUND, at, data, mask); return;
	case 4: windowWrite(OBJECT, at, data, mask); return;
	default: return;
	}
	switch (at >> 12) {
	case 0x8:
		if (at < 0x8000 + GLASS) {
			put(board.glass + (at & (GLASS - 1)), data, mask);
		}
		break;
	case 0xA:
		if (at == 0xA000 && mask & 0xFF) {
			sidesTo(arcNecNow());
			board.control = (uint8_t) data;
			board.nec[GROUND].held = (data & GROUND_STOPS) != 0, board.nec[OBJECT].held = (data & OBJECT_STOPS) != 0;
			board.z80.held = !(data & SOUND_RUNS);
		}
		break;
	case 0xB: board.turn[at >> 1 & 7] = merged(board.turn[at >> 1 & 7], data, mask); break;
	case 0xC: board.shades[at >> 1 & (SHADES - 1)] = mask & 0xFF ? 0x300 | (data & 0xFF) : board.shades[at >> 1 & (SHADES - 1)]; break;
	case 0xE: board.asks = 1; break;
	case 0xF:
		board.asks = 0;
		board.dog = arcNecNow() + DOG;
		break;
	default: break;                                // (4000: the CRT controller, which is always set the same)
	}
}

// --- The frame buffer ---

static bool seen[WHOLE];                           // the frame buffer's lines that the picture shows some of: only they are drawn

// Eight dots of three bits, a byte each: that of the lowest bits is the lowest byte
static inline uint64_t eightOf(unsigned a, unsigned b, unsigned c) {
	uint64_t const ones = UINT64_C(0x0101010101010101), places = UINT64_C(0x8040201008040201), carry = UINT64_C(0x7F7F7F7F7F7F7F7F);
	uint64_t const first = ((a * ones & places) + carry) >> 7 & ones, second = ((b * ones & places) + carry) >> 7 & ones;
	return first | second << 1 | (((c * ones & places) + carry) >> 7 & ones) << 2;
}

static bool isGround(const struct Lists* l, unsigned y) {  // it covers all of the line, or nothing
	return !(word(l->ground, 3 * y + 3) & 0x8000);
}

static void sky(const struct Lists* l) {
	const uint8_t* const rom = hw.sky->data;
	unsigned const from = (l->across - 8u) & 0x1FF;
	for (unsigned y = 0; y < HIGH; y++) {
		unsigned const row = (y + l->down) & 0x1FF, mask = l->down & 0x8000 && row & 0x100 ? 7 : 0x7FF;  // (so that no second one shows as it turns)
		uint16_t* const to = hw.dots + y * WHOLE;
		if (!seen[y] || isGround(l, y)) {
			continue;
		}
		for (int x = -(int) (from & 7), column = (int) (from >> 3); x < WIDE; x += 8, column = (column + 1) & 63) {
			unsigned const cell = word(l->sky, ((row & ~7u) << 3 | (unsigned) column) & mask), at = (cell & 0xFFF) << 3 | (row & 7);
			unsigned const color = FROM_SKY + ((rom[0x30000 + (cell & 0x7FFF)] & 0x3Fu) << 3), a = rom[at], b = rom[0x10000 + at], c = rom[0x20000 + at];
			uint64_t const eight = eightOf(a, b, c);
			for (int i = x < 0 ? -x : 0, end = x > WIDE - 8 ? WIDE - x : 8; i < end; i++) {
				to[x + i] = (uint16_t) (color + (eight >> 8 * (7 - i) & 7));
			}
		}
	}
}

// Three words a line: where it is in the picture and in the tables, where it begins, and how far it goes on with each dot
static void ground(const struct Lists* l) {
	const uint8_t *const shapes = hw.ground->data, *const table = shapes + (l->banks & 0xC ? 0x40000 : 0x30000), *const colors = shapes + 0x50000;
	unsigned const bank = (l->banks & 3u) << 14, colorBank = (l->banks & 0x70u) << 8, shapeBank = (l->banks & 0x40u) << 9;
	for (unsigned y = 0; y < HIGH; y++) {
		unsigned const where = word(l->ground, 3 * y + 3), start = word(l->ground, 3 * y + 4), step = word(l->ground, 3 * y + 5);
		if (!seen[y] || !isGround(l, y)) {
			continue;
		}
		uint16_t* const to = hw.dots + y * WHOLE;
		unsigned const line = where & 7, strip = where >> 3 & 3, row = bank + ((where & 0x7FE0) >> 1);
		uint8_t at = (uint8_t) (start >> 8), part = (uint8_t) start;
		unsigned bit = (at & 3u) << 1 | part >> 7, before = bit;
		uint64_t eight = 0;
		unsigned color = FROM_GROUND;
		bool fetch = bit != 0;                     // (a line that begins at a tile's first dot hasn't any until the next one)
		for (unsigned x = 0; x < WIDE; x++) {
			bit = (at & 3u) << 1 | part >> 7;
			if (fetch || bit < before) {
				unsigned const tile = table[row + (at >> 4)], shape = shapeBank | tile << 7 | strip << 5 | (at & 0xCu) << 1 | line;
				color = FROM_GROUND + ((unsigned) colors[(tile << 4 | colorBank | strip << 2 | (at & 0xCu) >> 2) & 0xFFFF] << 3);
				eight = eightOf(shapes[shape], shapes[0x10000 + shape], shapes[0x20000 + shape]);
				fetch = false;
			}
			before = bit;
			to[x] = (uint16_t) (color + (eight >> 8 * bit & 7));
			unsigned const sum = part + (step & 0xFF);
			part = (uint8_t) sum;
			at = (uint8_t) (at + (sum > 0xFF || step & 0x100));
		}
	}
}

// How far the ground's list goes: the last line that says that it is the last one. When the chips are there, the other two V30s hear of it
static int64_t groundEnd(const uint8_t* list) {
	for (unsigned y = HIGH; y--;) {
		if (word(list, 3 * y + 8) & 0x8000) {
			return (int64_t) (WIDE * y * 4 + 4) / 5;  // a dot takes 100 ns
		}
	}
	return INT64_MAX;
}

static void object(const struct Lists* l, unsigned n) {
	unsigned const first = word(l->objects, n), second = word(l->objects, n + 1), chunk = word(l->objects, n + 2), left = word(l->objects, n + 3) & 0x7FF;
	unsigned const high = first >> 10 & 3, wide = first >> 12 & 3, scale = second & 0xFF, lines = scale >> (3 - high);
	bool const flipY = first >> 14 & 1, flipX = first >> 15;
	const uint8_t *const pens = l->pens + ((second >> 8 & 0x7F) << 4), *const sizes = hw.proms->data + 0x800 + ((scale & 0x7F) << 4);
	for (unsigned y = 0; y < HIGH; y++) {
		unsigned const down = (y + (first & 0x3FF) - 1) & 0x3FF;
		if (down & 0x300) {
			continue;
		} else if (down >= lines) {
			break;
		} else if (!seen[y]) {
			continue;
		}
		unsigned const at = (hw.shapes->data[scale << 8 | down] & 0x7Fu) ^ (flipY ? 7 : 0), row = at & 7;
		uint8_t part = (uint8_t) (at >> 3 << wide);
		part ^= (uint8_t) ((flipX ? 7u >> (3 - wide) : 0) ^ (flipY ? 0xFu >> (3 - high) << wide : 0));
		part = (uint8_t) (part + chunk);
		uint16_t* const to = hw.dots + y * WHOLE;
		unsigned x = left;
		for (unsigned tile = 0; tile < 1u << wide; tile++, part = (uint8_t) (part + (flipX ? -1 : 1))) {
			unsigned const found = word(hw.chunks->data, (chunk & 0xFF00) + part);
			unsigned const shape = (found >> 12 & 3) * 0x40000 + ((found & 0xFFF) << 3) + row;
			for (unsigned half = 0; half < 2; half++) {
				const uint8_t* const rom = hw.objects->data + shape + 0x20000 * (half ^ flipX);
				unsigned const d = rom[0] ^ 0xFFu, c = rom[0x8000] ^ 0xFFu, b = rom[0x10000] ^ 0xFFu, a = rom[0x18000] ^ 0xFFu, size = sizes[2 * tile + half];
				for (unsigned i = 0; i < 8; i++) {
					unsigned const bit = flipX ? i : 7 - i, dot = (d >> bit & 1) << 3 | (c >> bit & 1) << 2 | (b >> bit & 1) << 1 | (a >> bit & 1);
					for (unsigned times = (scale >> 7) + (size >> i & 1); times; times--, x = (x + 1) & 0x7FF) {  // left out, or there once or twice
						if (x < WIDE && dot != 15 && !(pens[dot] == 0xFF && (to[x] & 0xE00) == FROM_SKY)) {  // (there are no shadows on the sky)
							to[x] = FROM_OBJECTS + pens[dot];
						}
					}
				}
			}
		}
	}
}

static void buffer(void) {
	const struct Lists* const l = &board.taken;
	sky(l);
	ground(l);
	for (unsigned n = 0; n < OBJECTS / 2 && !l->none; n += 4) {
		object(l, n);
		if (word(l->objects, n + 1) & 0x8000) {
			break;
		}
	}
}

// --- The picture ---

// The buffer's place for the first dot of a line, and what it moves by with each dot and each line: whole dots, or parts of them that add up
struct Walk {
	unsigned at;
	uint8_t part;
};

static inline void walk(struct Walk* w, unsigned step, bool whole, bool up) {
	bool on = whole;
	if (!whole) {
		int const sum = up ? w->part + (int) step : w->part - (int) step;
		w->part = (uint8_t) sum;
		on = sum < 0 || sum > 0xFF;
	}
	w->at += on ? up ? 1u : ~0u : 0;
}

static struct {
	uint32_t across[HEIGHT], down[HEIGHT];             // where each line of the picture begins, in 256ths of a dot
	uint32_t right, below;                             // and what each dot adds
} turn;

static void turnSet(void) {
	const uint16_t* const t = board.turn;
	bool const lineRight = t[0] >> 8 & 1, dotDown = t[7] >> 9 & 1;
	struct Walk x = { t[0] & 0xFF, (uint8_t) t[1] }, y = { t[4] & 0x1FF, (uint8_t) t[5] };
	turn.right = t[3] >> 8 & 1 ? 256 : t[3] & 0xFF, turn.below = (t[7] >> 8 & 1 ? 256 : t[7] & 0xFFu) * (dotDown ? 1u : ~0u);
	memset(seen, 0, sizeof(seen));
	for (unsigned line = 0; line < HEIGHT; line++) {
		uint32_t down = turn.down[line] = (uint32_t) y.at << 8 | y.part;
		turn.across[line] = (uint32_t) x.at << 8 | x.part;
		for (unsigned i = 0; i < WIDTH; i++, down += turn.below) {
			seen[down >> 8 & (WHOLE - 1)] = true;
			if (!turn.below) {
				break;
			}
		}
		walk(&x, t[2] & 0xFF, t[2] >> 8 & 1, lineRight);
		walk(&y, t[6] & 0xFF, t[6] >> 8 & 1, true);
		x.at &= 0xFF, y.at &= 0x1FF;
	}
}

static void turned(void) {
	uint16_t* to = hw.picture;
	for (unsigned line = 0; line < HEIGHT; line++) {
		uint32_t across = turn.across[line], down = turn.down[line];
		for (unsigned i = 0; i < WIDTH; i++, across += turn.right, down += turn.below) {
			*to++ = hw.dots[(down >> 8 & (WHOLE - 1)) * WHOLE + (across >> 8 & (WHOLE - 1))];
		}
	}
}

static struct ArcCell letter(unsigned column, unsigned row) {
	static uint16_t pens[4];
	unsigned const cell = word(board.text, row * 64 + column), color = (cell >> 10 & 0x1F) << 2 | (cell & 0x8000 ? 0x100 : 0);
	pens[0] = ARC_CLEAR;
	for (unsigned i = 1; i < 4; i++) {
		pens[i] = (uint16_t) (color + i);
	}
	return (struct ArcCell) { cell & 0x3FF, pens, false, false };
}

static void glass(void) {                          // the marks on the glass, of one color, over all but some of the letters
	const uint8_t* const rom = hw.glass->data;
	for (unsigned n = 0; n < GLASS / 2 && !(word(board.glass, n + 1) & 0x8000); n += 2) {
		unsigned const first = word(board.glass, n), second = word(board.glass, n + 1), code = first >> 9, kind = code >> 5, high = kind == 3 ? 32 : kind == 2 ? 16 : 8;
		for (unsigned y = 0; y < HEIGHT; y++) {
			unsigned const down = (first & 0x1FF) - 1 + y;
			if (down < 0x200) {
				continue;
			} else if ((down & 0xFF) == high) {
				break;
			}
			for (unsigned tile = 0; tile <= (second >> 12 & 7); tile++) {
				unsigned const place = kind == 3 ? (down >> 3 & 3) << 2 | (tile & 3) : kind == 2 ? (code & 1) << 3 | (tile & 2) << 1 | (down >> 3 & 1) << 1 | (tile & 1) : (code & 1) << 3 | tile;
				unsigned const row = rom[((code & 0x7E) << 6 | place << 3 | (down & 7)) & (hw.glass->size - 1)];
				for (unsigned i = 0, x = (second & 0x1FF) + tile * 8; row && i < 8; i++, x++) {
					uint16_t* const to = hw.picture + y * WIDTH + x;
					if (x < WIDTH && row >> (7 - i) & 1 && *to > 0xFF) {
						*to = (uint16_t) (0x200 + (second >> 9 & 7));
					}
				}
			}
		}
	}
}

static void lamp(void) {                           // the lamp in the cabinet that says that a missile has found its mark
	if (arcPanelOpen(16, 0x181818, &board.lamp, sizeof(board.lamp))) {
		arcPanelDisc(134, 8, 8, board.lamp ? 0xFF3018 : 0x401008);
		arcPanelText(144, 4, 8, "LOCK ON", board.lamp ? 0xFFFFFF : 0x606060);
	}
	arcPanelShow();
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	struct ArcCanvas canvas = { .dots = hw.picture, .width = WIDTH, .height = HEIGHT, .right = WIDTH, .bottom = HEIGHT };
	uint32_t colors[COLORS];
	if (!(board.control & SHOWN)) {
		memset(arcPicture, 0, WIDTH * HEIGHT * sizeof(*arcPicture));
	} else {
		turnSet();
		buffer();
		turned();
		arcMap(&canvas, &hw.letters, 64, 32, 0, 0, false, false, letter);
		glass();
		memcpy(colors, hw.colors, sizeof(hw.colors));
		for (unsigned i = 0; i < SHADES; i++) {
			colors[FIXED + i] = board.shades[i] ? hw.colors[board.shades[i]] : 0;
		}
		for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
			arcPicture[i] = hw.picture[i] < COLORS ? colors[hw.picture[i]] : 0;
		}
	}
	lamp();
}

// The buffers change places, and the chips begin to draw what the lists have now
static void begin(void) {
	if (board.pensOpen) {
		penSet();
	}
	board.now.none = board.pensOpen;
	board.taken = board.now;
	board.drawn = groundEnd(board.now.ground);
}

// --- Loading ---

static void stateLoaded(void) {
	for (unsigned i = 0; i < V30S; i++) {
		arcNecLoaded(&board.nec[i], &bus[i]);
	}
	arcZ80Loaded(&board.z80);
	ym2203Loaded(&board.opn);
	arcStreamLoaded(&music);
	arcStreamLoaded(&notes);
	board.dog = board.dog < 0 || board.dog > DOG ? DOG : board.dog;
	board.drawn = board.drawn < 0 ? INT64_MAX : board.drawn;
	board.adc.done = board.adc.done > FRAME ? FRAME : board.adc.done;
	board.adc.input &= 7;
	board.penAt &= 15;
	for (unsigned i = 0; i < SHADES; i++) {
		board.shades[i] = board.shades[i] ? 0x300 | (board.shades[i] & 0xFF) : 0;
	}
	board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.letters);
	memset(&hw, 0, sizeof(hw));
}

static void colorsLoad(void) {
	#define WIRE(down) { NET_NONE, 5, 560, down, { 4700, 2200, 1000, 470, 220 } }
	static struct Net const nets[2] = { { NET_TTL, NET_PLAIN, 5000, { WIRE(580), WIRE(580), WIRE(580) } }, { NET_TTL, NET_PLAIN, 5000, { WIRE(0), WIRE(0), WIRE(0) } } };
	#undef WIRE
	const uint8_t* const p = hw.proms->data;
	for (unsigned i = 0; i < FIXED; i++) {
		unsigned const all = p[i] | (unsigned) p[FIXED + i] << 8;
		const struct Net* const n = &nets[all >> 15];
		hw.colors[i] = (uint32_t) netLevel(n, 0, all >> 10 & 31) << 16 | (uint32_t) netLevel(n, 1, all >> 5 & 31) << 8 | netLevel(n, 2, all & 31);
	}
}

// The music goes through four resistors in a row for each side, which the setting's bits bridge with an analog switch of 250 ohms each. The PSG's first
// channel isn't touched by it.
static void levelsLoad(void) {
	static double const ohms[4] = { 5600, 10000, 22000, 47000 };
	for (unsigned setting = 0; setting < 256; setting++) {
		for (unsigned side = 0; side < 2; side++) {
			double row = 0;
			for (unsigned i = 0; i < 4; i++) {
				row += setting >> (side * 4 + i) & 1 ? 1 / (1 / 250.0 + 1 / ohms[i]) : ohms[i];
			}
			hw.levels[setting][0][side] = 80;
			for (unsigned i = 1; i < 4; i++) {
				hw.levels[setting][i][side] = (uint8_t) (200 / (1 + 100000 / row) + 0.5);
			}
		}
	}
}

static bool load(char* problem, size_t size) {
	static struct ArcLayout const layout = { 8, 8, 2, 0x400, 64, { 0, 0x10000 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	static const char *const programs[V30S] = { "maincpu", "ground", "object" }, *const sticks[4] = { "ADC_BANK", "ADC_PITCH", "ADC_MISSILE", "ADC_HOVER" };
	const struct ArcMemory *program[V30S], *const sound = arcMemory("audiocpu"), *const letters = arcMemory("gfx1");
	memset(&hw, 0, sizeof(hw));
	hw.sky = arcMemory("gfx2"), hw.glass = arcMemory("gfx3"), hw.ground = arcMemory("gfx4"), hw.objects = arcMemory("gfx5");
	hw.shapes = arcMemory("user1"), hw.chunks = arcMemory("user2"), hw.proms = arcMemory("proms");
	bool good = sound && sound->size >= 0x8000 && letters && letters->size >= 0x4000 && hw.sky && hw.sky->size >= 0x40000 && hw.glass && hw.glass->size == 0x2000
		&& hw.ground && hw.ground->size >= 0x60000 && hw.objects && hw.objects->size >= 0x100000 && hw.shapes && hw.shapes->size >= 0x10000
		&& hw.chunks && hw.chunks->size >= 0x20000 && hw.proms && hw.proms->size >= 0x1000;
	for (unsigned i = 0; i < V30S; i++) {
		program[i] = arcMemory(programs[i]);
		good = good && program[i] && program[i]->size >= 0x80000;
	}
	if (!good || !arcTilesLoad(&hw.letters, letters, &layout)) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	colorsLoad();
	levelsLoad();
	hw.dips = arcPort("DSW"), hw.switches = arcPort("YM2203");
	for (unsigned i = 0; i < 4; i++) {
		hw.stick[i] = arcPort(sticks[i]);
	}

	memset(bus, 0, sizeof(bus));
	for (unsigned i = 0; i < V30S; i++) {
		bus[i].kind = ARC_V30;
		arcNecMap(&bus[i], 0, RAM - 1, board.ram[i], board.ram[i]);
	}
	for (uint32_t at = 0x50000; at < 0x100000; at += at == 0x7F000 ? 0x51000 : 0x1000) {
		arcNecMap(&bus[MAIN], at, at + 0xFFF, program[MAIN]->data + (at & 0x7FFFF), NULL);
	}
	arcNecMap(&bus[MAIN], 0x9000, 0x9FFF, board.text, board.text);
	arcNecMap(&bus[GROUND], 0x4000, 0x4FFF, board.now.sky, board.now.sky);
	arcNecMap(&bus[GROUND], 0x8000, 0x8FFF, board.now.ground, board.now.ground);
	for (uint32_t at = 0; at < 0x100000; at += 0x40000) {
		arcNecMap(&bus[GROUND], at + 0x20000, at + 0x3FFFF, program[GROUND]->data + 0x20000, NULL);
		arcNecMap(&bus[OBJECT], at + 0x30000, at + 0x3FFFF, program[OBJECT]->data + 0x30000, NULL);
	}
	bus[MAIN].readOther = mainRead, bus[MAIN].writeOther = mainWrite, bus[MAIN].vector = mainTaken;
	bus[GROUND].readOther = groundRead, bus[GROUND].writeOther = groundWrite, bus[GROUND].vector = groundTaken;
	bus[OBJECT].readOther = objectRead, bus[OBJECT].writeOther = objectWrite;
	memset(&z80Bus, 0, sizeof(z80Bus));
	arcZ80Map(&z80Bus, 0x0000, 0x6FFF, sound->data, NULL);
	arcZ80Map(&z80Bus, 0x7800, 0x7FFF, board.soundRam, board.soundRam);
	arcZ80Map(&z80Bus, 0xF800, 0xFFFF, board.soundRam, board.soundRam);
	z80Bus.readOther = soundRead, z80Bus.writeOther = soundWrite, z80Bus.in = soundIn, z80Bus.out = soundOut, z80Bus.event = soundEvent;

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = 8000000.0 / FRAME;
	arcOutput.soundRate = arcOutput.frameRate * SAMPLES;
	arcOutput.aspect = 4.0 / 3.0;
	arcOutput.panel = true;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram[MAIN], RAM, 0 };
	arcWatched[1] = (struct ArcWork) { board.text, MAP, 0x9000 };
	arcWatched[2] = (struct ArcWork) { board.glass, GLASS, 0x8000 };
	arcWatched[3] = (struct ArcWork) { board.now.sky, MAP, 0x4000 };
	arcWatched[4] = (struct ArcWork) { board.now.ground, MAP, 0x8000 };
	arcWatched[5] = (struct ArcWork) { board.now.objects, OBJECTS, 0xC000 };
	arcWatched[6] = (struct ArcWork) { board.ram[GROUND], RAM, 0 };
	arcWatched[7] = (struct ArcWork) { board.soundRam, SOUND_RAM, 0x7800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&music);
	arcStreamPart(&notes);
	return true;
}

// --- Running ---

static void streams(void) {
	arcStreamSet(&music, 4000000.0 / YM2203_FM, arcOutput.soundRate, 0.5);
	arcStreamSet(&notes, 4000000.0 / YM2203_PSG, arcOutput.soundRate, 0.5);
}

static void registers(void) {                      // as they are when all of it starts
	struct Lists* const l = &board.now;
	l->across = l->down = 0, l->banks = 0;
	memset(board.turn, 0, sizeof(board.turn));
	board.control = 0, board.asks = 0, board.pensOpen = 0, board.pen = 0, board.penAt = 0;
	board.dog = DOG;
}

static void cuts(void) {                           // (MAME's turns end where its sound does: cpunec.inc)
	for (unsigned i = 0; i < V30S && arcMameLike; i++) {
		board.nec[i].gap = (int64_t) (65536.0 * FRAME / arcOutput.frameRate);
	}
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	for (unsigned i = 0; i < V30S; i++) {
		arcNecPower(&board.nec[i], &bus[i]);
		board.nec[i].cut = INT64_C(8000000) / 50 << 16;
	}
	cuts();
	arcZ80Power(&board.z80);
	ym2203Power(&board.opn);
	streams();
	registers();
	board.drawn = INT64_MAX;
	board.late = arcMameLike;  // (MAME's screens start at a blank, which nobody is told of)
}

static void restart(int64_t now) {                 // by the watchdog
	for (unsigned i = 0; i < V30S; i++) {
		arcNecReset(&board.nec[i], &bus[i]);
		board.nec[i].held = board.nec[i].irq = board.nec[i].polls = 0;
	}
	arcZ80Reset(&board.z80);
	board.z80.held = 0;
	soundEvent(now / 2);
	ym2203Reset(&board.opn);
	soundLines();
	registers();
	board.dog += now;
}

static void runTo(int64_t until) {
	while (board.dog < until) {
		int64_t const now = board.dog;
		arcNecRun(&board.nec[MAIN], &bus[MAIN], now);
		sidesTo(now);
		if (board.dog == now) {
			restart(now);
		}
	}
	arcNecRun(&board.nec[MAIN], &bus[MAIN], until);
	sidesTo(until);
}

static void passed(int64_t cycles) {
	ym2203ToLevels(&board.opn, cycles / 2, &music, &notes, (const uint8_t (*)[2]) hw.levels[board.loud]);
	for (unsigned i = 0; i < V30S; i++) {
		arcNecFrame(&board.nec[i], &bus[i], cycles);
	}
	cuts();
	arcZ80Frame(&board.z80, cycles / 2);
	ym2203Frame(&board.opn, cycles / 2);
	soundLines();
	board.dog -= cycles;
	board.adc.done = board.adc.busy ? board.adc.done - cycles : 0;
}

// From one blank's end to the next
static void frame(void) {
	static int32_t sums[2 * SAMPLES];
	if (board.late) {
		runTo(LATE);
		passed(LATE);
		streams();
		board.late = 0;
	}
	int64_t const drawn = board.drawn;
	if (drawn <= MARK) {
		runTo(drawn);
		board.nec[GROUND].irq = 1, board.nec[OBJECT].polls = 0;
	}
	runTo(MARK);
	board.nec[MAIN].irq |= board.asks;
	if (drawn > MARK && drawn < FRAME) {
		runTo(drawn);
		board.nec[GROUND].irq = 1, board.nec[OBJECT].polls = 0;
	}
	runTo(FRAME);
	show();
	begin();

	passed(FRAME);
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&music, sums, SAMPLES);
	arcStreamMix(&notes, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);
}

static void mode(void) {
}

const struct ArcBoard lockonBoard = { "Tatsumi's flight cabinet with three V30s", load, unload, power, frame, mode };
