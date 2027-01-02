/* Copyright (c) Zsolt Vasvari, Couriersud, Nicola Salmoria, Angelo Salese, Roberto Zandona'
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/btime.cpp, dataeast/progolf.cpp and sound/ay8910.cpp (BSD-3-Clause). */

// Data East's boards of 1981 to 1983: a 6502 behind logic that hides its program, a map of 32 by 32 letters that is there a second time with rows
// and columns the other way round, eight sprites whose list lies between the letters, and on some a map of larger tiles behind them. A second 6502
// plays two AY-3-8910, or the first one does.

#include "btime.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../cpu6502.h"
#include "../discrete/discrete.h"
#include "../tiles.h"

#include "ay8910.h"
#include "../slices.h"
#define AY8910_NAME(x) btimeAy##x
#define AY8910_PORT_IN(s, n) ((void) (s), (void) (n), 0xFF)
#include "ay8910.inc"

enum {
	SIDE = 256, CELLS = 32, LETTERS = CELLS * CELLS, HUES = 0x60, NO_LIMIT = 0x10000,
	TICKS_LINE = 768, LINES = 272, BOTTOM = 248,        // at 12 MHz: 384 dots of a 6 MHz clock
	GOLF_LINE = 688, GOLF_LINES = 296,                  // as its program sets a 6845 up, whose characters are 16 of its crystal's ticks
	PICTURE_BYTES = 0x6000, PSG_STEP = 8, DC = 14, TO_SAMPLE = 32, CHANNELS = 6, SOUND_DIVIDER = 24,
	SPRITES = 8,
	TEST = 0xC15F, SIGN = 0xFC30,                       // wtennis: where its test begins, and a byte that sends it there
};
enum Port { P1, P2, SYSTEM, DSW1, DSW2, VBLANK, PORTS, NONE };
enum Does {
	NOTHING, LATCH, FLIP, FLIP_TABLE, FLIP_ZOAR, FLIP_DISCO,  // the third: where the DIP switches say that it is a table
	SCROLL_0, SCROLL_1, MAP, LETTER_BANK, SETTLE,             // the last: the interrupt is seen to
	CHIP_1, CHIP_1_DATA, CHIP_2, CHIP_2_DATA, PLANES, SCROLL_HIGH, SCROLL_LOW,
};
struct Place {
	uint16_t at;
	uint8_t read, does;                  // the port that is read there, and what a write does
};
struct Range {
	uint16_t from, to;
};
enum Coins { COINS_NONE, COINS_NMI, COINS_IRQ_FALL, COINS_IRQ_RISE };
enum Sound { SOUND_WIDE, SOUND_NARROW, SOUND_OWN };   // the sound half's two kinds, or the chips are the main processor's
enum Colors { IN_RAM, IN_PROM, IN_PROM_BACKWARDS };
enum Blank { BLANK_HIGH, BLANK_LOW, BLANK_APART };     // the uppermost of the DIP switches says it, or a port of its own
enum Tiles { FRONT, OBJECTS, BACK, TILE_SETS };
struct Machine {
	const char* name;
	enum Arc6502Kind kind, soundKind;
	uint8_t divider;                     // of the crystal, for the main processor
	uint8_t left;                        // of the picture's 256 dots, how many don't show on each side
	uint16_t video, colors, mirror;      // where the letters are and their upper bits, and both the other way round
	uint16_t hues;                       // and the colors, if they are in RAM
	enum Colors colorKind;
	const struct Range *ram, *rom;
	struct Place places[14];
	enum Coins coins;
	enum Sound sound;
	bool gateByWrite;                    // of the sound half's NMI; otherwise by its first AY's port A
	uint8_t chipDivider;                 // for the AYs
	enum Blank blank;
	bool golf, guarded;                  // progolf's picture; mmonkey's guard
	const char *objects, *back;          // the memories with the sprites and the tiles behind
	uint8_t backKind, backColors;
	int8_t up, upTurned;                 // the sprites are higher by so many lines, and lower when the picture is upside down
	bool soundLow;                       // a part of its sound program is there twice
	bool tests;                          // it starts with a test, and goes past it once that has begun and the board is reset
	void (*prepare)(uint8_t* program);
	void (*draw)(void);
};
enum { BACK_16, BACK_NIBBLES, BACK_8 };

static struct {
	struct Arc6502 main, sound;
	struct ArcClock clock, soundClock, chipClock;
	struct Ay8910 chip[2];
	int64_t chipAt[2];
	uint8_t memory[0x10000];             // the main processor's RAM, at its addresses
	uint8_t soundRam[0x1000];
	uint8_t pictures[PICTURE_BYTES];     // progolf's bitmap: three planes
	uint32_t huesSet;                    // which of the colors in RAM have been written
	uint8_t scroll[2], map[4];
	uint8_t flip, palette, letterBank;
	uint8_t latch, gate, eighth, nmiLine;
	uint8_t coins, frames;
	uint8_t command, value, status, answer;  // mmonkey's guard
	uint8_t banks;                       // progolf: the planes that are written, and where the letters' ROMs are to be seen
	uint8_t tested, spare;               // wtennis: its test has begun
	int64_t rest[CHANNELS];              // the levels that the capacitors after the AYs are at
} board;
static struct {
	const uint32_t* port[PORTS];
	const struct Machine* machine;
	struct ArcTiles tiles[TILE_SETS];
	const uint8_t *program, *map, *letters;
	uint32_t hues[HUES];
	uint32_t crystal;
	uint32_t line, lines, bottom, mapSize;  // the picture's, in ticks of the crystal; the bytes of its map
	uint32_t mirrorEnd;
	int32_t level[3][16];                // of an AY's output: as MAME has it by itself, and as a voltage into 5 kilohms and into 1
	uint8_t load[2][3];                  // which of these each output has
	bool filtered;                       // the AYs go through the filter and the mixer that the board has
	struct ArcStream* mixed;             // what comes out of these
} hw;
static struct Arc6502Bus bus, soundBus;
static struct ArcStream streams[CHANNELS];

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, board.main.clock);
}

// --- The sound ---

enum { ALONE, INTO_5K, INTO_1K };

// Each output is a resistor to the supply that a level makes smaller, over the load. As in MAME: into its own scale, or as a voltage
static void levelsMake(void) {
	static const double ohms[16] = { 15950, 15350, 15090, 14760, 14275, 13620, 12890, 11370, 10600, 8590, 7190, 5985, 4820, 3945, 3017, 2345 };
	static const double loads[3] = { [ALONE] = 1000, [INTO_5K] = 5000, [INTO_1K] = 1000 };
	for (unsigned k = 0; k < 3; k++) {
		double level[16];
		for (unsigned i = 0; i < 16; i++) {
			double const up = 1.0 / ohms[i] + (i ? 1.0 / 800000 : 0);
			level[i] = up / (up + 1.0 / 8000000 + 1.0 / loads[k]);
		}
		for (unsigned i = 0; i < 16; i++) {
			hw.level[k][i] = (int32_t) (32767 * (k != ALONE ? level[i] : 0.5 * (level[i] - level[0]) / (level[15] - level[0])));
		}
	}
}

static void chipTo(unsigned n, uint64_t ticks) {
	enum { TO_STEP = TO_SAMPLE / PSG_STEP };
	struct Ay8910* const s = &board.chip[n];
	unsigned const each = hw.filtered ? 1 : hw.machine->chipDivider < 8 ? 2 * TO_STEP : TO_STEP;
	int64_t left = (arcCycles(&board.chipClock, ticks) - board.chipAt[n]) / each * each;
	board.chipAt[n] += left > 0 ? left : 0;
	int64_t sums[3] = { 0, 0, 0 };
	unsigned have = 0;
	while (left > 0) {
		uint8_t level[3];
		btimeAyLevels(s, level);
		unsigned count = btimeAySkip(s, left < 4096 ? (unsigned) left : 4096, 7);
		if (!count) {
			btimeAyStep(s, level);
			count = 1;
		}
		left -= count;
		while (count) {
			unsigned const part = count < each - have ? count : each - have;
			have += part, count -= part;
			for (unsigned c = 0; c < 3; c++) {
				sums[c] += (int64_t) part * hw.level[hw.load[n][c]][level[c]];
			}
			if (have == each) {
				for (unsigned c = 0; c < 3; c++) {
					int64_t* const rest = &board.rest[3 * n + c];
					int32_t out = (int32_t) (sums[c] / each);
					if (!hw.filtered) {  // (the filter has capacitors of its own)
						out -= (int32_t) (*rest >> DC), *rest += out;
					}
					arcStreamAdd(&streams[3 * n + c], out, out);
					sums[c] = 0;
				}
				have = 0;
			}
		}
	}
}

// The second AY's first output goes through a band-pass filter, the five others straight into the mixer. (R51 is 1 kilohm on the board. MAME takes 5,
// with which the filter is as loud as on the recordings: its formula leaves out what the AY's own resistance does to it.)
static const discrete_mixer_desc mixerParts = { DISC_MIXER_IS_OP_AMP, { RES_K(100), RES_K(100) }, { 0, 0 }, { 0, 0 }, 0, RES_K(10), CAP_P(150), 0, 0, 1 };
static const discrete_op_amp_filt_info filterParts = { RES_K(5), 0, RES_K(10), 0, RES_K(47), CAP_U(0.068), CAP_U(0.068), 0, 0, 5.0, -5.0 };
DISCRETE_SOUND_START(filters)
	DISCRETE_INPUTX_STREAM(NODE_01, 0, 5.0 / 32767.0, 0)
	DISCRETE_INPUTX_STREAM(NODE_02, 1, 5.0 / 32767.0, 0)
	DISCRETE_INPUTX_STREAM(NODE_03, 2, 5.0 / 32767.0, 0)
	DISCRETE_INPUTX_STREAM(NODE_04, 3, 5.0 / 32767.0, 0)
	DISCRETE_INPUTX_STREAM(NODE_05, 4, 5.0 / 32767.0, 0)
	DISCRETE_INPUTX_STREAM(NODE_06, 5, 5.0 / 32767.0, 0)
	DISCRETE_ADDER3(NODE_20, 1, NODE_01, NODE_02, NODE_03)
	DISCRETE_ADDER3(NODE_21, 1, NODE_20, NODE_05, NODE_06)
	DISCRETE_MULTIPLY(NODE_22, NODE_21, 0.2)
	DISCRETE_OP_AMP_FILTER(NODE_30, 1, NODE_04, NODE_NC, DISC_OP_AMP_FILTER_IS_BAND_PASS_1M, &filterParts)
	DISCRETE_MIXER2(NODE_40, 1, NODE_22, NODE_30, &mixerParts)
	DISCRETE_CRFILTER(NODE_41, NODE_40, RES_K(10), CAP_U(10))
	DISCRETE_CRFILTER(NODE_43, NODE_41, 3.0, CAP_U(100))  // (the amplifier's, into a loudspeaker of 4 ohms)
	DISCRETE_OUTPUT(NODE_43, 32767.0 / 5.0 * 35.0)
DISCRETE_SOUND_END

static void nmiLook(void) {
	bool const now = board.eighth && board.gate;
	board.sound.cpu.nmi = board.sound.cpu.nmi || (now && !board.nmiLine);
	board.nmiLine = now;
}

static void chipWrite(unsigned n, bool data, uint8_t value, uint64_t ticks) {
	enum { MODES = 7, PORT_A = 14, OUTPUT_A = 0x40 };
	struct Ay8910* const s = &board.chip[n];
	if (!data) {
		s->address = value;
		return;
	}
	if (s->address > 15) {
		return;
	}
	chipTo(n, ticks);
	btimeAyStore(s, s->address, value);
	if (!n && hw.machine->sound != SOUND_OWN && !hw.machine->gateByWrite) {
		board.gate = s->regs[MODES] & OUTPUT_A && !(s->regs[PORT_A] & 1);
		nmiLook();
	}
}

static uint64_t soundTicks(void) {
	return arcTicks(&board.soundClock, board.sound.clock);
}

static uint8_t wideRead(uint16_t a) {
	if (a >> 13 != 0xA000 >> 13) {
		return 0;
	}
	board.sound.cpu.irq = 0;
	return board.latch;
}

static void wideWrite(uint16_t a, uint8_t data) {
	unsigned const at = a >> 13;    // 1: the first one's data, 2: its register, 3 and 4: the other's
	if (at >= 1 && at <= 4) {
		chipWrite((at - 1) >> 1, at & 1, data, soundTicks());
	} else if (at == 6 && hw.machine->gateByWrite) {
		board.gate = data & 1;
		nmiLook();
	}
}

static uint8_t narrowRead(uint16_t a) {
	unsigned const at = a >> 12;
	if (at == 8) {
		return board.latch;
	}
	const struct Ay8910* const s = &board.chip[at == 6];
	return at == 4 || at == 6 ? s->address < 14 ? s->regs[s->address & 15] : 0xFF : 0;
}

static void narrowWrite(uint16_t a, uint8_t data) {
	unsigned const at = a >> 12;
	if (at >= 4 && at <= 7) {
		chipWrite((at - 4) >> 1, !(at & 1), data, soundTicks());
	} else if (at == 8) {
		board.sound.cpu.irq = 0;
	}
}

static void soundTo(uint64_t ticks) {
	if (hw.machine->sound != SOUND_OWN) {
		arc6502Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
	}
}

// --- The main processor's memory ---

static uint64_t mameRate(void) {         // its dots or pictures a second
	return hw.machine->golf ? 57 : 6000000;
}

static bool isBlank(void) {
	enum { GOLF_MAME = 3072 };  // microseconds
	bool const golf = hw.machine->golf;
	uint32_t const blank = golf && arcMameLike ? (uint32_t) ((uint64_t) hw.crystal * GOLF_MAME / 1000000) : (hw.lines - (golf ? SIDE : 240)) * hw.line;
	int64_t const cycle = board.main.clock - 1;  // (its clock has the cycle of the read in it already)
	return !isOver(&board.clock, cycle, blank, mameRate()) || isThere(&board.clock, cycle, hw.lines * hw.line, mameRate());
}

static uint8_t port(unsigned n) {
	uint8_t const data = (uint8_t) *hw.port[n];
	enum Blank const how = hw.machine->blank;
	return n == (how == BLANK_APART ? VBLANK : DSW1) ? (uint8_t) ((data & 0x7F) | (isBlank() != (how == BLANK_LOW) ? 0x80 : 0)) : data;
}

static uint16_t crossed(uint16_t a) {    // rows for columns
	unsigned const at = a & (LETTERS - 1);
	return (uint16_t) ((a & LETTERS) | at % CELLS * CELLS | at / CELLS);
}

static uint8_t guardRead(uint16_t a);
static void guardWrite(uint16_t a, uint8_t data);

static uint8_t planesRead(uint16_t a) {
	uint8_t all = 0;
	for (unsigned i = 0; i < 3; i++) {
		all |= board.banks >> i & 1 ? board.pictures[i * 0x2000 + (a & 0x1FFF)] : 0;
	}
	return all;
}

static uint8_t mainRead(uint16_t a) {
	const struct Machine* const m = hw.machine;
	if (m->mirror && a >= m->mirror && a < hw.mirrorEnd) {
		return board.memory[m->video + crossed(a - m->mirror)];
	} else if (m->golf && a >= 0x6000 && a < 0x9000) {
		if (a < 0x8000) {
			return planesRead(a);
		}
		// One half of the letters' map gives way to a part of their ROMs
		unsigned const which = board.banks >> 4 & 3, half = a >> 11 & 1;
		return which && half == (board.banks >> 6 & 1) ? hw.letters[(which - 1) * 0x1000 + (a & 0xFFF)] : board.memory[a];
	} else if (m->guarded && a >= 0xB000 && a < 0xC000) {
		return guardRead(a & 0xFFF);
	} else if (m->tests && a >= 0xC000) {
		board.tested |= a == TEST;
		return a == SIGN && board.tested ? 0 : hw.program[a];
	}
	for (const struct Place* p = m->places; p->at; p++) {
		if (p->at == a) {
			if (p->does == CHIP_1 || p->does == CHIP_1_DATA) {
				board.main.cpu.irq = 0;
				return 0;
			}
			return p->read < PORTS ? port(p->read) : 0;
		}
	}
	return board.memory[a];
}

static void videoWrite(uint16_t a, uint8_t data) {
	const struct Machine* const m = hw.machine;
	board.memory[a] = data;
	if (m->colors == 0x7800) {           // (these letters' upper bits are written along with them)
		board.memory[m->colors + (a & (LETTERS - 1))] = board.letterBank;
	}
}

static void does(enum Does what, uint16_t a, uint8_t data) {
	bool const table = *hw.port[DSW1] & 0x40;
	switch (what) {
	case NOTHING: break;
	case LATCH:
		soundTo(nowTicks());
		board.latch = data;
		board.sound.cpu.irq = 1;
		break;
	case FLIP: board.flip = data & 1; break;
	case FLIP_TABLE: board.flip = table ? data & 1 : board.flip; break;
	case FLIP_ZOAR:
		board.palette = data >> 3 & 6;
		board.flip = table ? data >> 7 : board.flip;
		break;
	case FLIP_DISCO:
		board.palette = data >> 2 & 3;
		board.flip = table ? board.flip : data & 1;
		break;
	case SCROLL_0: board.scroll[0] = data; break;
	case SCROLL_1: board.scroll[1] = data; break;
	case MAP: board.map[a & 3] = data; break;
	case LETTER_BANK: board.letterBank = data; break;
	case SETTLE: board.main.cpu.irq = 0; break;
	case CHIP_1: case CHIP_1_DATA: case CHIP_2: case CHIP_2_DATA:
		chipWrite((what - CHIP_1) >> 1, (what - CHIP_1) & 1, data, nowTicks());
		break;
	case PLANES: board.banks = data; break;
	case SCROLL_HIGH: board.scroll[0] = data; break;
	case SCROLL_LOW: board.scroll[1] = data; break;
	}
}

static void mainWrite(uint16_t a, uint8_t data) {
	const struct Machine* const m = hw.machine;
	if (a >= m->video && a < m->video + LETTERS) {
		videoWrite(a, data);
		return;
	} else if (m->mirror && a >= m->mirror && a < hw.mirrorEnd) {
		uint16_t const at = m->video + crossed(a - m->mirror);
		if (at < m->video + LETTERS) {
			videoWrite(at, data);
		} else {
			board.memory[at] = data;
		}
		return;
	} else if (m->hues && a >= m->hues && a < m->hues + 16) {
		board.memory[a] = data, board.huesSet |= 1u << (a & 15);
		return;
	} else if (m->golf && a >= 0x6000 && a < 0x9000) {
		if (a >= 0x8000) {
			board.memory[a] = data;
			return;
		}
		for (unsigned i = 0; i < 3; i++) {
			uint8_t* const to = &board.pictures[i * 0x2000 + (a & 0x1FFF)];
			*to = !(board.banks & 7) ? 0 : board.banks >> i & 1 ? data : *to;
		}
		return;
	} else if (m->guarded && a >= 0xB000 && a < 0xC000) {
		guardWrite(a & 0xFFF, data);
		return;
	}
	for (const struct Place* p = m->places; p->at; p++) {
		if (p->at == a) {
			does((enum Does) p->does, a, data);
			return;
		}
	}
	for (const struct Range* r = m->ram; r->to; r++) {   // (a page that isn't all of one kind)
		if (a >= r->from && a <= r->to) {
			board.memory[a] = data;
		}
	}
}

// mmonkey: a chip that adds six figures to six, or finds a byte in a table
static uint8_t* guardMemory(void) {
	return board.memory + 0xB000;
}

static uint8_t guardRead(uint16_t a) {
	return a == 0 ? board.status : a == 0xE00 ? board.answer : a >= 0xD00 && a <= 0xD02 ? guardMemory()[a] : 0;
}

static void guardAdd(uint8_t* figures) {
	unsigned over = 0;
	for (unsigned i = 0; i < 3; i++) {
		unsigned const low = (figures[i] & 15u) + (figures[3 + i] & 15u) + over, high = (figures[i] >> 4) + (figures[3 + i] >> 4) + low / 10u;
		figures[i] = (uint8_t) (high % 10 << 4 | low % 10);
		over = high / 10;
	}
}

static void guardWrite(uint16_t a, uint8_t data) {
	uint8_t* const m = guardMemory();
	if (a == 0 && data == 0) {
		if (board.command == 0) {
			guardAdd(m + 0xD00);
		} else if (board.command == 1) {
			for (unsigned i = 0; i < 0x100; i++) {
				if (m[0xF00 + i] == board.value) {
					board.answer = (uint8_t) i;
					break;
				}
			}
		}
		board.status = 0;
	} else if (a == 0xC00) {
		board.command = data;
	} else if (a == 0xE00) {
		board.value = data;
	} else if (a >= 0xF00 || (a >= 0xD00 && a <= 0xD05)) {
		m[a] = data;
	}
}

// --- The picture ---

static uint16_t dots[SIDE * SIDE], pens[2][HUES];        // the color of each dot: as it is, or none for each eighth
static struct ArcCanvas canvas = { .dots = dots, .width = SIDE, .height = SIDE };

static void ramTiles(void) {                             // disco's letters and sprites, out of the same RAM
	const uint8_t* const from = board.memory + 0x2000;
	for (unsigned set = FRONT; set <= OBJECTS; set++) {
		struct ArcTiles* const t = &hw.tiles[set];
		uint8_t* to = t->dots;
		unsigned const bytes = set == FRONT ? 8 : 32;
		for (unsigned i = 0; i < t->count; i++) {
			for (unsigned y = 0; y < t->height; y++) {
				for (unsigned x = 0; x < t->width; x++) {
					unsigned const at = i * bytes + y + (set == OBJECTS && x < 8 ? 16 : 0), bit = 7 - (x & 7);
					*to++ = (uint8_t) ((from[0x4000 + at] >> bit & 1) << 2 | (from[0x2000 + at] >> bit & 1) << 1 | (from[at] >> bit & 1));
				}
			}
		}
	}
}

// The picture is made as if it weren't upside down; at the end all of it is turned.
static void letters(bool clear, unsigned color, int which) {
	const uint8_t* const v = board.memory + hw.machine->video;
	const uint8_t* const upper = board.memory + hw.machine->colors;
	for (int i = 0; i < LETTERS; i++) {
		uint32_t const code = v[i] | (upper[i] & 3u) << 8;
		if (which < 0 || (int) (code >> 7 & 1) == which) {
			arcDraw(&canvas, &hw.tiles[FRONT], code, pens[clear] + 8 * color, false, false, 8 * (31 - i / CELLS), 8 * (i % CELLS));
		}
	}
}

static void sprites(const uint8_t* s, unsigned apart, unsigned color) {
	int const up = board.flip ? hw.machine->upTurned - hw.machine->up : hw.machine->up;
	for (unsigned i = 0; i < SPRITES; i++, s += 4 * apart) {
		if (!(s[0] & 1)) {
			continue;
		}
		int const x = 240 - s[3 * apart], y = 240 - s[2 * apart] - up;
		for (int again = 0; again <= SIDE; again += SIDE) {
			arcDraw(&canvas, &hw.tiles[OBJECTS], s[apart], pens[1] + 8 * color, s[0] & 4, s[0] & 2, x, y + again);
		}
	}
}

static void background(const uint8_t* map, unsigned color) {
	int scroll = -(board.scroll[1] | (board.scroll[0] & 3) << 8);
	for (unsigned i = 0; i < 5; i++, scroll += SIDE) {
		if (scroll > SIDE || scroll < -SIDE) {
			continue;
		}
		for (int at = 0; at < 0x100; at++) {
			uint8_t const code = hw.map[(map[i & 3] * 0x100u + (unsigned) at) & (hw.mapSize - 1)];
			arcDraw(&canvas, &hw.tiles[BACK], code, pens[0] + color, false, false, 239 - (at & ~15) - scroll, 16 * (at & 15));
		}
	}
}

static void drawPlain(void) {
	letters(false, 0, -1);
	sprites(board.memory + hw.machine->video, CELLS, 0);
}

static void drawBtime(void) {
	bool const more = board.scroll[0] & 0x10;
	if (more) {
		uint8_t map[4];
		for (unsigned i = 0; i < 4; i++) {
			map[i] = (uint8_t) (((i + !board.flip) & 3) | (board.scroll[0] & 4));
		}
		background(map, hw.machine->backColors);
	}
	letters(more, 0, -1);
	sprites(board.memory + hw.machine->video, CELLS, 0);
}

static void drawZoar(void) {
	bool const more = board.scroll[0] & 4;
	if (more) {
		background(board.map, 8 * board.palette);
	}
	letters(more, board.palette + 1u, -1);
	sprites(board.memory + hw.machine->video + 0x1F, CELLS, board.palette + 1u);
	sprites(board.memory + hw.machine->video, CELLS, board.palette + 1u);
}

static void drawBnj(void) {
	enum { MAP_AT = 0x5000, MAP_BYTES = 0x200, WIDE = 512 };
	if (!board.scroll[0]) {
		drawPlain();
		return;
	}
	int const scroll = 256 - (board.scroll[0] & 2) * 128 + board.scroll[1] + board.flip;
	for (int at = MAP_BYTES - 1; at >= 0; at--) {
		int const x = 496 - 16 * ((at % 0x80) / 8 + (at < 0x100 ? 0 : 16)), y = 16 * (at % 8 + (at % 0x100 < 0x80 ? 0 : 8));
		uint32_t const code = (board.memory[MAP_AT + at] >> 4) + ((at & 0x80u) >> 3) + 32u;
		int const shown = (x + scroll) & (WIDE - 1);
		arcDraw(&canvas, &hw.tiles[BACK], code, pens[0] + 8, false, false, shown, y);
		arcDraw(&canvas, &hw.tiles[BACK], code, pens[0] + 8, false, false, shown - WIDE, y);
	}
	letters(true, 0, 1);
	sprites(board.memory + hw.machine->video, CELLS, 0);
	letters(true, 0, 0);
}

static void drawCookrace(void) {
	const uint8_t* const map = board.memory + 0xD400;
	for (int i = 0; i < LETTERS; i++) {
		arcDraw(&canvas, &hw.tiles[BACK], map[i], pens[0] + 8, false, false, 8 * (31 - i / CELLS), 8 * (i % CELLS));
	}
	letters(true, 0, -1);
	sprites(board.memory + hw.machine->video, CELLS, 0);
}

static void drawDisco(void) {
	ramTiles();
	letters(false, board.palette, -1);
	sprites(board.memory + 0x8800, 1, board.palette);
}

static void drawProgolf(void) {
	enum { COLUMNS = 128, WIDE = 1024 };
	int const scroll = board.scroll[1] | (board.scroll[0] & 3) << 8;
	for (int i = 0; i < COLUMNS * CELLS; i++) {
		int const x = 256 - i / CELLS * 8 + scroll;
		for (int again = 0; again <= WIDE; again += WIDE) {
			arcDraw(&canvas, &hw.tiles[FRONT], board.memory[0x8000 + i], pens[0] + 8, false, false, x - again, i % CELLS * 8);
		}
	}
	for (int y = 0; y < SIDE; y++) {
		for (int x = 8; x < SIDE; x++) {  // (its first eight dots would be to the right of the picture)
			unsigned const at = (unsigned) ((SIDE - (x & ~7)) / 8 * SIDE + y), bit = 7 - (x & 7);
			const uint8_t* const p = board.pictures + (at & 0x1FFF);
			unsigned const dot = (p[0] >> bit & 1) | (p[0x2000] >> bit & 1) << 1 | (p[0x4000] >> bit & 1) << 2;
			dots[y * SIDE + x] = dot ? (uint16_t) dot : dots[y * SIDE + x];
		}
	}
}

static uint32_t hueOf(uint8_t v, bool wideBlue) {
	uint32_t const red = 0x21 * (v & 1) + 0x47 * (v >> 1 & 1) + 0x97 * (v >> 2 & 1), green = 0x21 * (v >> 3 & 1) + 0x47 * (v >> 4 & 1) + 0x97 * (v >> 5 & 1);
	uint32_t const blue = wideBlue ? 0x52 * (v >> 6 & 1) + 0xAD * (v >> 7) : 0x47 * (v >> 6 & 1) + 0x97 * (v >> 7);
	return red << 16 | green << 8 | blue;
}

static void show(void) {
	const struct Machine* const m = hw.machine;
	unsigned const turn = board.flip ? SIDE - 1 : 0, top = m->golf ? 0 : 8;
	for (unsigned i = 0; m->hues && i < 16; i++) {
		unsigned const v = (uint8_t) ~board.memory[m->hues + i], red = v & 7, green = v >> 3 & 7;
		uint32_t const hue = (red << 5 | red << 2 | red >> 1) << 16 | (green << 5 | green << 2 | green >> 1) << 8 | (v >> 6) * 0x55;
		hw.hues[i] = board.huesSet >> i & 1 ? hue : hw.hues[i];
	}
	arcCanvasStart(&canvas, 0);
	m->draw();
	uint32_t* to = arcPicture;
	for (int y = 0; y < arcOutput.height; y++) {
		for (int x = 0; x < arcOutput.width; x++) {
			*to++ = hw.hues[dots[((top + (unsigned) y) ^ turn) * SIDE + ((m->left + (unsigned) x) ^ turn)]];
		}
	}
}

// --- The boards ---

static void prepareZoar(uint8_t* program) {              // (it waits there for a part of the board that nobody has worked out)
	memset(program + 0xD50A, 0xEA, 8);
}

static void prepareTisland(uint8_t* program) {
	program[0xA2B6] = 0x24;
}

static void prepareRockduck(uint8_t* program) {
	struct ArcMemory* const tiles = arcMemory("gfx1");
	(void) program;
	for (size_t i = 0x2000; tiles && !strcmp(arcGame.wiredAs->name, "rockduck") && i < 0x6000 && i < tiles->size; i++) {
		static const uint8_t from[8] = { 5, 7, 4, 1, 6, 3, 0, 2 };
		uint8_t const v = tiles->data[i];
		uint8_t out = 0;
		for (unsigned bit = 0; bit < 8; bit++) {
			out |= (uint8_t) ((v >> from[bit] & 1) << bit);
		}
		tiles->data[i] = out;
	}
}

static const struct Range btimeRam[] = { { 0x0000, 0x07FF }, { 0x1000, 0x17FF }, { 0, 0 } }, btimeRom[] = { { 0xB000, 0xFFFF }, { 0, 0 } };
static const struct Range tislandRom[] = { { 0x9000, 0xFFFF }, { 0, 0 } };
static const struct Range cookraceRam[] = { { 0x0000, 0x03FF }, { 0xC000, 0xC7FF }, { 0xD000, 0xD7FF }, { 0, 0 } };
static const struct Range cookraceRom[] = { { 0x0500, 0x3FFF }, { 0xFF00, 0xFFFF }, { 0, 0 } };
static const struct Range zoarRam[] = { { 0x0000, 0x07FF }, { 0x8000, 0x87FF }, { 0, 0 } }, zoarRom[] = { { 0xD000, 0xFFFF }, { 0, 0 } };
static const struct Range lncRam[] = { { 0x0000, 0x3BFF }, { 0xB000, 0xB1FF }, { 0, 0 } }, lncRom[] = { { 0xC000, 0xFFFF }, { 0, 0 } };
static const struct Range mmonkeyRam[] = { { 0x0000, 0x3BFF }, { 0, 0 } };
static const struct Range bnjRam[] = { { 0x0000, 0x07FF }, { 0x4000, 0x47FF }, { 0x5000, 0x53FF }, { 0, 0 } }, bnjRom[] = { { 0xA000, 0xFFFF }, { 0, 0 } };
static const struct Range discoRam[] = { { 0x0000, 0x04FF }, { 0x2000, 0x7FFF }, { 0x8000, 0x88FF }, { 0, 0 } };
static const struct Range dommyRam[] = { { 0x0000, 0x07FF }, { 0x2000, 0x27FF }, { 0, 0 } };
static const struct Range screggRom[] = { { 0x3000, 0x7FFF }, { 0xF000, 0xFFFF }, { 0, 0 } };
static const struct Range progolfRam[] = { { 0x0000, 0x5FFF }, { 0, 0 } };

#define BTIME .kind = ARC_DECO_CPU7, .divider = 8, .left = 8, .video = 0x1000, .colors = 0x1400, .mirror = 0x1800, .hues = 0x0C00, .ram = btimeRam, \
	.coins = COINS_IRQ_RISE, .gateByWrite = true, .chipDivider = 8, .back = "gfx2", .up = 1, .draw = drawBtime
#define BTIME_PLACES { 0x4000, P1, NOTHING }, { 0x4001, P2, NOTHING }, { 0x4002, SYSTEM, FLIP }, { 0x4003, DSW1, LATCH }, { 0x4004, DSW2, SCROLL_0 }
#define LNC .kind = ARC_DECO_222, .divider = 8, .left = 8, .video = 0x3C00, .colors = 0x7800, .mirror = 0x7C00, .colorKind = IN_PROM_BACKWARDS, .rom = lncRom, \
	.places = { { 0x8000, DSW1, NOTHING }, { 0x8001, DSW2, FLIP_TABLE }, { 0x8003, NONE, LETTER_BANK }, { 0x9000, P1, NOTHING }, { 0x9001, P2, NOTHING }, \
		{ 0x9002, SYSTEM, LATCH } }, .coins = COINS_NMI, .chipDivider = 8, .objects = "gfx1", .draw = drawPlain
#define BNJ .kind = ARC_DECO_222, .divider = 16, .video = 0x4000, .colors = 0x4400, .mirror = 0x4800, .hues = 0x5C00, .ram = bnjRam, .rom = bnjRom, \
	.places = { { 0x1000, DSW1, NOTHING }, { 0x1001, DSW2, FLIP_TABLE }, { 0x1002, P1, LATCH }, { 0x1003, P2, NOTHING }, { 0x1004, SYSTEM, NOTHING }, \
		{ 0x5400, NONE, SCROLL_0 }, { 0x5800, NONE, SCROLL_1 } }, .coins = COINS_NMI, .gateByWrite = true, .chipDivider = 8, .objects = "gfx1", .back = "gfx2", \
	.backKind = BACK_NIBBLES, .draw = drawBnj
#define DISCO(switches) .kind = ARC_DECO_CPU7, .divider = 16, .left = 8, .video = 0x8000, .colors = 0x8400, .colorKind = IN_PROM, .ram = discoRam, .rom = bnjRom, \
	.places = { { 0x9000, SYSTEM, NOTHING }, { 0x9200, P1, NOTHING }, { 0x9400, P2, NOTHING }, { 0x9800, DSW1, NOTHING }, { 0x9A00, switches, LATCH }, \
		{ 0x9A01, DSW2, NOTHING }, { 0x9C00, VBLANK, FLIP_DISCO } }, .coins = COINS_IRQ_RISE, .sound = SOUND_NARROW, .chipDivider = 8, .blank = BLANK_APART, \
	.draw = drawDisco
#define SCREGG .kind = ARC_6502, .divider = 8, .left = 8, .colorKind = IN_PROM, .sound = SOUND_OWN, .chipDivider = 8, .objects = "gfx1", .draw = drawPlain
#define PROGOLF .divider = 8, .video = 0x8000, .colorKind = IN_PROM, .ram = progolfRam, .rom = btimeRom, .places = { { 0x9000, SYSTEM, PLANES }, \
	{ 0x9200, P1, SCROLL_HIGH }, { 0x9400, P2, SCROLL_LOW }, { 0x9600, VBLANK, FLIP }, { 0x9800, DSW1, NOTHING }, { 0x9A00, DSW2, LATCH } }, .coins = COINS_NMI, \
	.sound = SOUND_NARROW, .chipDivider = 8, .blank = BLANK_APART, .golf = true, .objects = NULL, .draw = drawProgolf
static const struct Machine machines[] = {
	{ .name = "btime", BTIME, .backColors = 8, .objects = "gfx1", .rom = btimeRom, .places = { BTIME_PLACES } },
	{ .name = "tisland", BTIME, .objects = "gfx3", .rom = tislandRom, .places = { BTIME_PLACES, { 0x4005, NONE, SCROLL_1 } }, .prepare = prepareTisland },
	{ .name = "cookrace", .kind = ARC_DECO_222, .divider = 8, .left = 8, .video = 0xC000, .colors = 0xC400, .mirror = 0xC800, .colorKind = IN_PROM, .ram = cookraceRam,
		.rom = cookraceRom, .places = { { 0xE000, DSW1, FLIP_TABLE }, { 0xE001, DSW2, LATCH }, { 0xE002, P1, NOTHING }, { 0xE003, P2, NOTHING },
			{ 0xE004, SYSTEM, NOTHING }, { 0xE300, DSW1, NOTHING } }, .coins = COINS_NMI, .gateByWrite = true, .chipDivider = 8, .objects = "gfx1",
		.back = "gfx2", .backKind = BACK_8, .up = 1, .soundLow = true, .draw = drawCookrace },
	{ .name = "zoar", .kind = ARC_DECO_CPU7, .divider = 8, .video = 0x8000, .colors = 0x8400, .mirror = 0x8800, .colorKind = IN_PROM, .ram = zoarRam, .rom = zoarRom,
		.places = { { 0x9000, NONE, FLIP_ZOAR }, { 0x9800, DSW1, MAP }, { 0x9801, DSW2, MAP }, { 0x9802, P1, MAP }, { 0x9803, P2, MAP }, { 0x9804, SYSTEM, SCROLL_1 },
			{ 0x9805, NONE, SCROLL_0 }, { 0x9806, NONE, LATCH } }, .coins = COINS_IRQ_FALL, .chipDivider = 4, .blank = BLANK_LOW, .objects = "gfx3", .back = "gfx2",
		.up = 1, .upTurned = 2, .prepare = prepareZoar, .draw = drawZoar },
	{ .name = "lnc", LNC, .ram = lncRam, .up = 1, .upTurned = 2 },
	{ .name = "wtennis", LNC, .ram = lncRam, .soundLow = true, .tests = true },
	{ .name = "mmonkey", LNC, .ram = mmonkeyRam, .guarded = true },
	{ .name = "bnj", BNJ },
	{ .name = "sdtennis", BNJ, .soundKind = ARC_DECO_222 },
	{ .name = "disco", DISCO(DSW2) },
	{ .name = "protenn", DISCO(NONE) },
	{ .name = "dommy", SCREGG, .video = 0x2000, .colors = 0x2400, .mirror = 0x2800, .ram = dommyRam, .rom = bnjRom,
		.places = { { 0x4000, DSW1, SETTLE }, { 0x4001, DSW2, FLIP }, { 0x4002, P1, NOTHING }, { 0x4003, P2, NOTHING }, { 0x4004, NONE, CHIP_1 },
			{ 0x4005, NONE, CHIP_1_DATA }, { 0x4006, NONE, CHIP_2 }, { 0x4007, NONE, CHIP_2_DATA } } },
	{ .name = "scregg", SCREGG, .video = 0x1000, .colors = 0x1400, .mirror = 0x1800, .ram = btimeRam, .rom = screggRom, .prepare = prepareRockduck,
		.places = { { 0x2000, DSW1, FLIP }, { 0x2001, DSW2, SETTLE }, { 0x2002, P1, NOTHING }, { 0x2003, P2, NOTHING }, { 0x2004, NONE, CHIP_1 },
			{ 0x2005, NONE, CHIP_1_DATA }, { 0x2006, NONE, CHIP_2 }, { 0x2007, NONE, CHIP_2_DATA } } },
	{ .name = "progolf", PROGOLF, .kind = ARC_DECO_222 },
	{ .name = "progolfa", PROGOLF, .kind = ARC_DECO_CPU6 },
};

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.crystal / hw.machine->divider * arcCpuPercent / 100;
	board.soundClock.hertz = hw.crystal / SOUND_DIVIDER, board.chipClock.hertz = hw.crystal / hw.machine->chipDivider / PSG_STEP;
	board.clock.base = board.soundClock.base = board.chipClock.base = hw.crystal;
}

static void stateLoaded(void) {
	arc6502Loaded(&board.main);
	arc6502Loaded(&board.sound);
	board.main.event = board.sound.event = INT64_MAX;
	for (unsigned i = 0; i < 2; i++) {
		btimeAyLoaded(&board.chip[i]);
	}
	clocksSet();
	board.clock.rest %= hw.crystal, board.soundClock.rest %= hw.crystal, board.chipClock.rest %= hw.crystal;
	board.flip &= 1, board.gate &= 1, board.eighth &= 1, board.nmiLine &= 1;
	board.palette &= hw.machine->blank == BLANK_APART ? 3 : 6;
	for (unsigned i = 0; i < CHANNELS; i++) {
		arcStreamLoaded(&streams[i]);
	}
}

static void unload(void) {
	for (unsigned i = 0; i < TILE_SETS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

// 8 by 8 or 16 by 16 dots, a third of the memory to a plane
static bool tilesLoad(enum Tiles set, const char* tag, bool large) {
	const struct ArcMemory* const from = arcMemory(tag);
	uint32_t const third = from ? (uint32_t) from->size / 3 * 8 : 0;
	struct ArcLayout l = { .width = large ? 16 : 8, .height = large ? 16 : 8, .planes = 3, .step = large ? 256 : 64 };
	l.count = third / l.step;
	l.plane[0] = 2 * third, l.plane[1] = third, l.plane[2] = 0;
	for (unsigned i = 0; i < l.width; i++) {
		l.x[i] = !large ? i : i < 8 ? 128 + i : i - 8;
		l.y[i] = i * 8;
	}
	return from && arcTilesLoad(&hw.tiles[set], from, &l);
}

static bool nibblesLoad(const char* tag) {               // bnj's: two planes in the first half, one in the other
	const struct ArcMemory* const from = arcMemory(tag);
	uint32_t const half = from ? (uint32_t) from->size / 2 * 8 : 0;
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 3, .step = 512, .count = half / 512 };
	l.plane[0] = half + 4, l.plane[1] = 0, l.plane[2] = 4;
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = (3 - i / 4) * 128 + i % 4;
		l.y[i] = i * 8;
	}
	return from && arcTilesLoad(&hw.tiles[BACK], from, &l);
}

static bool ramTilesMake(void) {
	hw.tiles[FRONT] = (struct ArcTiles) { calloc(1024, 64), 1024, 8, 8 };
	hw.tiles[OBJECTS] = (struct ArcTiles) { calloc(256, 256), 256, 16, 16 };
	return hw.tiles[FRONT].dots && hw.tiles[OBJECTS].dots;
}

static bool picturesLoad(const struct Machine* m) {
	if (m->draw == drawDisco) {
		return ramTilesMake();
	}
	bool const back = !m->back || (m->backKind == BACK_NIBBLES ? nibblesLoad(m->back) : tilesLoad(BACK, m->back, m->backKind == BACK_16));
	return back && tilesLoad(FRONT, "gfx1", false) && (!m->objects || tilesLoad(OBJECTS, m->objects, true));
}

static void huesMake(const struct Machine* m) {
	const struct ArcMemory* const proms = arcMemory("proms");
	for (unsigned i = 0; proms && i < HUES && i < proms->size; i++) {
		uint8_t v = proms->data[i];
		if (m->colorKind == IN_PROM_BACKWARDS) {
			v = (uint8_t) ((v & 0x01) << 7 | (v & 0x02) << 5 | (v & 0x04) << 3 | (v & 0x08) << 1 | (v & 0x10) >> 1 | (v & 0x20) >> 3 | (v & 0x40) >> 5 | v >> 7);
		}
		hw.hues[i] = hueOf(v, !m->golf);
	}
	for (unsigned i = 0; i < HUES; i++) {
		pens[0][i] = (uint16_t) i, pens[1][i] = i & 7 ? (uint16_t) i : ARC_CLEAR;
	}
}

static void busesMake(const struct Machine* m, const uint8_t* soundProgram) {
	memset(&bus, 0, sizeof(bus));
	memset(&soundBus, 0, sizeof(soundBus));
	bus.readOther = mainRead, bus.writeOther = mainWrite, bus.kind = m->kind;
	for (const struct Range* r = m->rom; r->to; r++) {
		arc6502Map(&bus, r->from, r->to, hw.program + r->from, NULL);
	}
	for (const struct Range* r = m->ram; r->to; r++) {
		arc6502Map(&bus, r->from, r->to, board.memory + r->from, board.memory + r->from);
	}
	if (m->tests) {
		bus.read[TEST >> 8] = bus.read[SIGN >> 8] = NULL;
	}
	if (m->sound == SOUND_OWN) {
		return;
	}
	soundBus.kind = m->soundKind;
	if (m->sound == SOUND_WIDE) {
		soundBus.readOther = wideRead, soundBus.writeOther = wideWrite;
		for (unsigned at = 0; at < 0x2000; at += 0x400) {
			arc6502Map(&soundBus, at, at + 0x3FF, board.soundRam, board.soundRam);
		}
		for (unsigned at = 0x200; m->soundLow && at < 0x1000; at += 0x100) {
			arc6502Map(&soundBus, at, at + 0xFF, soundProgram + 0xE000 + at, board.soundRam + (at & 0x300));
		}
		arc6502Map(&soundBus, 0xE000, 0xEFFF, soundProgram + 0xE000, NULL);
		arc6502Map(&soundBus, 0xF000, 0xFFFF, soundProgram + 0xE000, NULL);
	} else {
		soundBus.readOther = narrowRead, soundBus.writeOther = narrowWrite;
		arc6502Map(&soundBus, 0, m->golf ? 0xFFF : 0x3FF, board.soundRam, board.soundRam);
		arc6502Map(&soundBus, 0xF000, 0xFFFF, soundProgram + 0xF000, NULL);
	}
}

static void settled(void) {                              // (these interrupts end when they are taken)
	board.main.cpu.irq = 0;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SYSTEM", "DSW1", "DSW2", "VBLANK" };
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(arcGame.set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const sound = arcMemory("audiocpu"), *const map = arcMemory("bg_map"), *const front = arcMemory("gfx1");
	if (!m || !program || program->size < 0x10000 || (m->sound != SOUND_OWN && (!sound || sound->size < 0x10000))
		|| ((m->draw == drawBtime || m->draw == drawZoar) && (!map || map->size < 0x800)) || (m->golf && (!front || front->size < 0x3000))) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	if (m->prepare) {
		m->prepare(program->data);
	}
	hw.program = program->data, hw.map = map ? map->data : NULL, hw.letters = front ? front->data : NULL;
	if (!picturesLoad(m)) {
		unload();
		snprintf(problem, size, "a memory is missing or too small");
		return false;
	}
	hw.mapSize = map ? (uint32_t) map->size : 0;
	hw.mirrorEnd = m->mirror + (m->colors == m->video + LETTERS ? 2 * LETTERS : LETTERS);  // their upper bits as well, if they come next
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(i == SYSTEM && m->golf ? "COINS" : tags[i]);
	}
	hw.crystal = m->golf ? 10595000 : 12000000;
	hw.line = m->golf ? GOLF_LINE : TICKS_LINE, hw.lines = m->golf ? GOLF_LINES : LINES, hw.bottom = m->golf ? SIDE : BOTTOM;
	hw.filtered = m->sound != SOUND_OWN && !m->golf && m->chipDivider == 8;
	for (unsigned c = 0; c < 3; c++) {                    // (zoar's first AY goes into 5 kilohms as well, but into no filter)
		hw.load[0][c] = hw.filtered || m->chipDivider == 4 ? INTO_5K : ALONE;
		hw.load[1][c] = !hw.filtered ? ALONE : c ? INTO_5K : INTO_1K;
	}
	levelsMake();
	huesMake(m);
	busesMake(m, sound ? sound->data : NULL);
	bus.acknowledge = m->coins == COINS_IRQ_FALL || m->coins == COINS_IRQ_RISE ? settled : NULL;

	arcOutput.width = SIDE - 2 * m->left, arcOutput.height = m->golf ? SIDE : 240;
	arcOutput.frameRate = (double) hw.crystal / (hw.line * hw.lines);
	arcOutput.soundRate = hw.filtered ? ARC_DISCRETE_RATE : (double) hw.crystal / 8 / TO_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.memory, 0x400, 0 };
	arcWork.size = m->ram->to + 1u;
	arcWatched[1] = (struct ArcWork) { board.memory + m->video, LETTERS, 0 };
	arcWatched[2] = (struct ArcWork) { board.memory + (m->golf ? m->video + LETTERS : m->colors), LETTERS, 0 };
	static uint8_t nothing[PICTURE_BYTES];
	uint8_t* const more = m->golf ? board.pictures : m->draw == drawDisco ? board.memory + 0x2000 : m->draw == drawBnj ? board.memory + 0x5000 : nothing;
	arcWatched[3] = (struct ArcWork) { more, PICTURE_BYTES, 0 };
	if (hw.filtered && !arcDiscreteLoad(filters, hw.crystal, NULL, problem, size)) {
		unload();
		return false;
	}
	for (unsigned i = 0; i < CHANNELS; i++) {
		arcStreamPart(&streams[i]);
		if (hw.filtered) {
			arcStreamPartFast(&streams[i]);
			arcDiscreteStream(i, &streams[i], (double) hw.crystal / 8 / PSG_STEP, 1);
		}
	}
	hw.mixed = hw.filtered ? arcDiscreteOutput(0, ARC_DISCRETE_RATE, 1) : NULL;
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	const struct Machine* const m = hw.machine;
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc6502Power(&board.main, &bus);
	if (m->sound != SOUND_OWN) {
		arc6502Power(&board.sound, &soundBus);
	}
	board.main.event = board.sound.event = INT64_MAX;
	for (unsigned i = 0; i < 2; i++) {
		btimeAyPower(&board.chip[i]);
	}
	for (unsigned i = 0; i < CHANNELS; i++) {
		arcStreamSet(&streams[i], arcOutput.soundRate, arcOutput.soundRate, 0.23);
	}
	if (hw.filtered) {
		hw.mixed->at = 0, hw.mixed->count = 1, hw.mixed->left[0] = hw.mixed->right[0] = 0;
		arcDiscretePower();
	}
}

static void coinsLook(void) {
	uint8_t const now = (uint8_t) (*hw.port[SYSTEM] & 0xC0) | (hw.machine->golf ? *hw.port[DSW1] >> 1 & 0x20 : 0);
	uint8_t const before = board.frames ? board.coins : now;
	board.coins = now, board.frames = 1;
	switch (hw.machine->coins) {
	case COINS_NONE: break;
	case COINS_NMI: board.main.cpu.nmi = board.main.cpu.nmi || (before & ~now); break;
	case COINS_IRQ_FALL: board.main.cpu.irq |= (before & ~now) != 0; break;
	case COINS_IRQ_RISE: board.main.cpu.irq |= (~before & now) != 0; break;
	}
}

// From one blank's start to the next
static void frame(void) {
	uint64_t const length = (uint64_t) hw.line * hw.lines;
	clocksSet();
	coinsLook();
	for (unsigned line = 0; line < hw.lines; line += 8) {
		uint64_t const end = (uint64_t) (line + 8) * hw.line;
		board.eighth = (line + hw.bottom) % hw.lines >> 3 & 1;
		if (hw.machine->sound == SOUND_OWN) {
			board.main.cpu.irq = board.eighth;
		} else if (!hw.machine->golf) {
			nmiLook();
		}
		arc6502Run(&board.main, &bus, cyclesBefore6502(&board.clock, end, mameRate()));
		soundTo(end);
	}
	show();
	chipTo(0, length);
	chipTo(1, length);

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned n = (streams[0].count < streams[3].count ? streams[0].count : streams[3].count) - 1;
	if (hw.filtered) {
		arcDiscreteFrame(length);
		n = hw.mixed->count - 1;
	}
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	if (hw.filtered) {
		arcStreamMix(hw.mixed, sums, n);
	}
	for (unsigned i = 0; i < CHANNELS && !hw.filtered; i++) {
		arcStreamMix(&streams[i], sums, n);
	}
	arcSoundFinish(sums, n);
	arc6502Frame(&board.main, arcClockFrame(&board.clock, length));
	int64_t const cycles = arcClockFrame(&board.soundClock, length), steps = arcClockFrame(&board.chipClock, length);
	if (hw.machine->sound != SOUND_OWN) {
		arc6502Frame(&board.sound, cycles);
	}
	board.chipAt[0] -= steps, board.chipAt[1] -= steps;
	board.main.event = board.sound.event = INT64_MAX;
}

static void mode(void) {
}

const struct ArcBoard btimeBoard = { "Data East's boards of 1981 to 1983", load, unload, power, frame, mode };
