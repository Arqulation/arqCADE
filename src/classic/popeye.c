/* Copyright (c) smf, Nicola Salmoria, Couriersud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nintendo/popeye.cpp, popeye_v.cpp and nl_popeye.cpp, and sound/ay8910.cpp (BSD-3-Clause). */

// Nintendo's boards of 1981 and 1982 with a picture of 448 lines (TNX1, TPP1, TPP2): a Z80 and an AY-3-8910, sprites of thin lines that are copied at
// each blank, characters twice as large, and behind them a map of plain blocks. Whether a blank interrupts the program is a line of its I register,
// which is on the bus while the processor refreshes its memory.

#include "popeye.h"
#include "fields.h"
#include "resnet.h"
#include "../analog.h"
#include "../eeprom.h"
#include "../filter.h"
#include "../psg.h"
#include "../tiles.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

enum {
	TICKS = 5994000, FRAME = 100000, MAIN_HERTZ = 4000000, PSG_HERTZ = 2000000, PSG_STEPS = 4,
	SIDE = 512, HEIGHT = 448, TOP = 32, SOUNDS = 801,
	RAM = 0x800, HIGH = 0x400, LIST = 0x280, MAP = 0x400, BLOCKS = 0x1000, PROGRAM = 0x8000, GUARD = 0x20,
	BACK_PENS = 16, TEXT_PENS = 16, OBJECT_PENS = 32, OBJECT_BANKS = 8, SLOTS = 64, LEVELS = 16,
	NMI_ON = 1, DOG_ON = 2, DOG_LINE = 4, FIELD = 0x10, SECOND_SWITCHES = 0x80, MICROSECONDS = 16683,
};
enum Kind { TNX1, TPP1, TPP1_COPY, TPP2, TPP2_PLAIN, TPP2_SCORES };  // the last without the shifter, and with a board that keeps the scores

static const struct { const char* set; uint8_t kind; } kinds[] = {
	{ "skyskipr", TNX1 }, { "popeyej", TPP1 }, { "popeyejo", TPP1 }, { "popeyebl", TPP1_COPY }, { "popeyeb2", TPP1_COPY },
	{ "popeye", TPP2 }, { "popeyeu", TPP2_PLAIN }, { "popeyef", TPP2_PLAIN }, { "popeyeb3", TPP2_PLAIN }, { "popeyehs", TPP2_SCORES },
};

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, stepClock;
	struct Psg psg;
	struct Eeprom scores;
	int64_t after;             // what the capacitor behind the sound's filter holds
	int32_t charge, sum;       // that of the filter, and of the sample it is in
	uint32_t have;
	uint8_t ram[RAM], high[HIGH], text[MAP], shades[MAP], blocks[BLOCKS];
	uint8_t list[LIST];        // the sprites that are shown, and where the blocks are
	uint8_t shifted[2], shift; // a shifter that the program uses to count
	uint8_t field, turned, line;  // line: which of the second switches is seen
	uint8_t dog, late;
	uint8_t spare[4];
} board;
static struct {
	enum Kind kind;
	uint8_t rom[PROGRAM], guard[2][256];
	const uint32_t *in[3], *switches[2];
	uint8_t asked;             // the line of the third port that tells which field it is
	struct ArcTiles characters, objects;
	uint32_t back[2][BACK_PENS], textColors[2][TEXT_PENS], objectColors[OBJECT_BANKS][OBJECT_PENS];
	// The filter: for each level of the first output where it pulls to and how fast, and for the other two outputs what they add
	int32_t target[LEVELS], part[LEVELS], back1, share[LEVELS][LEVELS], add[LEVELS][LEVELS], block;
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream tones;

static bool second(void) {
	return hw.kind >= TPP2;
}

// --- Picture: as it is at the blank ---

static void backLine(unsigned y, uint32_t* out) {
	const uint32_t* const colors = hw.back[board.list[3] >> 3 & 1];
	unsigned const row = (board.turned ? (y / 2) ^ 0xFF : y / 2) + board.list[1];
	unsigned const shown = row >> 8 & 1, line = second() ? row >> 1 & 0x3F : row >> 2 & 0x3F;
	for (unsigned x = 0; x < SIDE / 2; x++) {
		unsigned const column = 0x38 + x + board.list[0] + (second() ? 0 : (board.list[2] & 1u) << 8);
		unsigned const half = second() ? row >> 7 & 1 : hw.kind == TNX1 ? column >> 8 & 1 : row >> 1 & 1;
		uint8_t const pair = board.blocks[shown ? line << 6 | (column >> 2 & 0x3F) : 0];
		out[2 * x] = out[2 * x + 1] = colors[(half ? pair >> 4 : pair) & 0x0F];
	}
}

static void objectLine(int y, uint32_t* out) {         // each of 64 places across has one sprite a line, the last in the list
	struct Slot { const uint8_t* dots; const uint32_t* colors; int x; uint8_t turn; } slots[SLOTS] = { 0 };
	const uint32_t* const colors = hw.objectColors[board.list[3] & 7];
	uint32_t line[SIDE] = { 0 };           // no color, or one with its highest byte set
	for (const uint8_t* s = board.list + 4; s < board.list + LIST; s += 4) {
		int const top = 0x200 - 2 * s[1], row = board.turned ? (top ^ 0x1FF) - y : y - top;
		if (row >= 0 && row < 16) {
			unsigned const tile = ((s[2] & 0x7F) | (s[3] & 0x10) << 3 | (s[3] & 0x04) << 6) ^ 0x1FF;
			unsigned const at = row ^ (s[3] & 0x08 ? 0x0F : 0);
			slots[s[0] >> 2] = (struct Slot) { s[3] & 7 ? hw.objects.dots + (tile % hw.objects.count * 16 + at) * 16 : NULL, colors + (s[3] & 7) * 4, 2 * s[0],
				s[2] & 0x80 ? 0x0F : 0 };
		}
	}
	unsigned turn = 0;
	for (unsigned n = 0; n < SLOTS; n++) {
		const struct Slot* const s = &slots[n];
		if (!s->dots) {
			continue;
		}
		if (hw.kind == TPP1_COPY && turn != s->turn) {  // (the copy's logic loses a dot where that changes)
			if (s->x >= 7) {
				line[board.turned ? (s->x - 7) ^ 0x1FF : s->x - 7] = 0;
			}
			turn = s->turn;
		}
		for (int i = 0; i < 16; i++) {     // (a dot without a color clears what was there)
			int const x = s->x + i - 6;
			if (x >= 0 && x < SIDE) {
				uint8_t const dot = s->dots[i ^ s->turn];
				line[board.turned ? x ^ 0x1FF : x] = dot ? s->colors[dot] | 0xFF000000 : 0;
			}
		}
	}
	for (unsigned x = 0; x < SIDE; x++) {
		out[x] = line[x] ? line[x] & 0xFFFFFF : out[x];
	}
}

static void textLine(unsigned y, uint32_t* out) {
	const uint32_t* const colors = hw.textColors[board.list[3] >> 3 & 1];
	unsigned const row = board.turned ? SIDE - 1 - y : y;
	for (unsigned column = 0; column < 32; column++) {
		unsigned const at = row / 16 * 32 + column;
		const uint8_t* const dots = hw.characters.dots + (board.text[at] * 8 + row / 2 % 8) * 8;
		uint32_t const color = colors[board.shades[at] & 0x0F];
		for (unsigned i = 0; i < 16; i++) {
			if (dots[i / 2]) {
				unsigned const x = column * 16 + i;
				out[board.turned ? SIDE - 1 - x : x] = color;
			}
		}
	}
}

static void show(void) {
	for (unsigned y = 0; y < HEIGHT; y++) {
		uint32_t* const out = &arcPicture[y * SIDE];
		backLine(y + TOP, out);
		objectLine((int) y + TOP, out);
		textLine(y + TOP, out);
	}
}

// --- Sound ---

static uint8_t psgIn(unsigned port) {
	if (port) {
		return 0xFF;
	}
	return (uint8_t) ((*hw.switches[0] & ~SECOND_SWITCHES) | (*hw.switches[1] >> board.line & 1) << 7);
}

// Port B's pins turn the screen and choose one of the second switches. They are high until the program makes the port an output.
static void pinsSet(void) {
	const uint8_t* const r = board.psg.chip.regs;
	uint8_t const pins = r[7] & 0x80 ? r[15] : 0xFF;
	board.turned = pins & 1, board.line = pins >> 1 & 7;
}

static struct PsgWiring const wiring = { .steps = PSG_STEPS, .in = psgIn };

static void filterTake(const uint8_t level[3], unsigned steps) {   // TPP2's: the first output has a capacitor, and all three meet at one behind them
	int32_t const share = hw.share[level[1]][level[2]], add = hw.add[level[1]][level[2]];
	while (steps--) {
		int32_t const out = (int32_t) ((int64_t) board.charge * share >> 30) + add;
		board.charge += (int32_t) (((int64_t) hw.target[level[0]] - board.charge) * hw.part[level[0]] >> 30)
			+ (int32_t) (((int64_t) out - board.charge) * hw.back1 >> 30);
		board.sum += out / PSG_STEPS;
		if (++board.have == PSG_STEPS) {
			int32_t const v = arcBlock(&board.after, hw.block, board.sum) >> 9;
			arcStreamAdd(&tones, v, v);
			board.sum = 0, board.have = 0;
		}
	}
}

static void psgUpTo(uint64_t ticks) {
	int64_t const step = arcCycles(&board.stepClock, ticks);
	if (second()) {
		psgLevels(&board.psg, 1, step, filterTake);
	} else {
		psgTo(&board.psg, &wiring, step, &tones);
	}
}

static void filterLoad(void) {
	// Each level opens a transistor of its own between the supply and the output: how much current one lets through, in microamperes for a volt squared
	static const double opens[LEVELS] = { 0.00076, 0.80536, 1.13106, 1.65952, 2.42261, 3.60536, 5.34893, 8.96871, 10.97202, 19.3237, 29.01935, 38.82026,
		55.50539, 78.44395, 109.49257, 153.72985 };
	double const above = 4.9 - 1.465385778;
	double const step = (double) PSG_CLOCKS / PSG_HERTZ, farads = 47e-9, follower = 0.975, load = 1.0 / 120000 + 1.0 / 156000;
	double volts[LEVELS], behind[LEVELS];  // each output with the 2,000 ohms to ground beside it, and the 2,000 after it
	for (unsigned n = 0; n < LEVELS; n++) {
		double const half = 1 / (2 * opens[n] * 1e-6 * 2000) + above;
		volts[n] = half - sqrt(half * half - above * above);
		double const ohms = 2000 * (5 / volts[n] - 1);
		behind[n] = 2000 * ohms / (2000 + ohms) + 2000;
		hw.target[n] = ARC_VOLTS(volts[n] * follower);
		hw.part[n] = (int32_t) (step / (farads * behind[n]) * (1 << 30) + 0.5);
	}
	hw.back1 = (int32_t) (step / (farads * 20000) * (1 << 30) + 0.5);
	for (unsigned a = 0; a < LEVELS; a++) {
		for (unsigned b = 0; b < LEVELS; b++) {
			double const first = 1 / (behind[a] + 30000), other = 1 / (behind[b] + 30000), all = 1.0 / 20000 + first + other + load;
			hw.share[a][b] = (int32_t) (1.0 / 20000 / all * (1 << 30) + 0.5);
			hw.add[a][b] = ARC_VOLTS((volts[a] * first + volts[b] * other) / all * follower);
		}
	}
	hw.block = arcRcPart(163000, 3.3e-6, 1 / step / PSG_STEPS) >> 2;
}

// --- The processor ---

static uint64_t now(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static int32_t microseconds(void) {
	return (int32_t) (now() * MICROSECONDS / FRAME);
}

static uint8_t readOther(uint16_t at) {
	if (at == 0x9000 && hw.kind == TPP2_SCORES) {
		return eepromOut(&board.scores, microseconds());
	} else if (at == 0xE000 && (hw.kind == TNX1 || hw.kind == TPP1 || hw.kind == TPP2)) {
		return (uint8_t) (board.shifted[1] << board.shift | board.shifted[0] >> (8 - board.shift));
	}
	return 0;
}

static void blockWrite(uint16_t at, uint8_t data) {
	bool const high = second() ? at & 0x1000 : data & 0x80;
	uint8_t* const pair = &board.blocks[at & (BLOCKS - 1)];
	*pair = (uint8_t) (high ? (*pair & 0x0F) | data << 4 : (*pair & 0xF0) | (data & 0x0F));
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0xC000 && at < (second() ? 0xE000 : 0xD000)) {
		blockWrite(at, data);
	} else if (at == 0xE000 && hw.kind != TPP2_PLAIN && hw.kind != TPP2_SCORES) {
		board.shift = data & 7;
	} else if (at == 0xE001) {
		board.shifted[0] = board.shifted[1], board.shifted[1] = data;
	} else if (at == 0x9000 && hw.kind == TPP2_SCORES) {
		eepromSet(&board.scores, data & 4, data & 2, data & 1, microseconds());
	}
}

static uint8_t portIn(uint16_t port) {
	switch (port & 0xFF) {
	case 0: case 1: return (uint8_t) *hw.in[port & 1];
	case 2: return (uint8_t) ((*hw.in[2] & ~hw.asked) | (board.field ? 0 : hw.asked));
	case 3: return psgRead(&board.psg, &wiring);
	default: return 0;
	}
}

static void portOut(uint16_t port, uint8_t data) {
	if ((port & 0xFF) == 0) {
		psgAddress(&board.psg, data);
	} else if ((port & 0xFF) == 1) {
		psgUpTo(now());
		psgWrite(&board.psg, &wiring, data);
		pinsSet();
	}
}

// --- The board ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = TICKS;
	board.stepClock.hertz = PSG_HERTZ / PSG_CLOCKS, board.stepClock.base = TICKS;
}

static void psgReset(void) {
	for (unsigned i = 0; i < 16; i++) {
		psgAddress(&board.psg, (uint8_t) i);
		psgWrite(&board.psg, &wiring, 0);
	}
	pinsSet();
}

static void blank(void) {
	memcpy(board.list, board.high, LIST);
	board.field ^= 1;
	uint8_t const lines = (uint8_t) (board.cpu.cpu.ir.word >> 8);
	board.cpu.nmi |= lines & NMI_ON && !board.cpu.held;
	if (second()) {                        // it counts blanks that don't interrupt while a line tells it to
		uint8_t const dog = lines & NMI_ON || !(lines & DOG_ON) ? 0 : (board.dog + 1) & 15;
		if ((dog ^ board.dog) & DOG_LINE) {
			arcZ80Reset(&board.cpu);
			board.cpu.held = dog & DOG_LINE;
			psgReset();
		}
		board.dog = dog;
	}
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base, board.stepClock.rest %= board.stepClock.base;
	arcZ80Loaded(&board.cpu);
	board.cpu.event = INT64_MAX;
	psgLoaded(&board.psg);
	eepromLoaded(&board.scores);
	arcStreamLoaded(&tones);
	board.have %= PSG_STEPS;
	board.shift &= 7, board.field &= 1, board.turned &= 1, board.line &= 7, board.dog &= 15, board.late &= 1;
}

static uint8_t swapped(unsigned data, const uint8_t order[8]) {  // the lines of a byte in another order, the highest first
	unsigned out = 0;
	for (unsigned n = 0; n < 8; n++) {
		out = out << 1 | (data >> order[n] & 1);
	}
	return (uint8_t) out;
}

static bool programLoad(void) {                        // the ROMs' lines are crossed
	static const uint8_t lines[8] = { 3, 4, 2, 5, 1, 6, 0, 7 }, scoreLines[8] = { 1, 4, 5, 7, 6, 0, 3, 2 }, scorePages[8] = { 7, 2, 0, 1, 5, 6, 4, 3 };
	static const uint8_t first[10] = { 8, 7, 0, 1, 2, 4, 5, 9, 3, 6 }, last[10] = { 8, 7, 6, 3, 9, 5, 4, 2, 1, 0 };
	const struct ArcMemory* const from = arcMemory(hw.kind == TPP2_SCORES ? "brazehs" : "maincpu");
	const struct ArcMemory* const guard = arcMemory("blprot");
	if (!from || from->size < PROGRAM) {
		return false;
	}
	for (unsigned at = 0; at < PROGRAM; at++) {
		if (hw.kind == TPP1_COPY) {
			hw.rom[at] = from->data[at];
		} else if (hw.kind == TPP2_SCORES) {
			hw.rom[at] = swapped(from->data[(unsigned) swapped(at >> 8, scorePages) << 8 | (at & 0xFF)], scoreLines);
		} else {
			const uint8_t* const order = second() ? last : first;
			unsigned place = at >> 10;
			for (unsigned n = 0; n < 10; n++) {
				place = place << 1 | (at >> order[n] & 1);
			}
			hw.rom[at] = swapped(from->data[place ^ (second() ? 0x3F : 0xFC)], lines);
		}
	}
	if (hw.kind == TPP1_COPY) {
		if (!guard || guard->size < 0x100) {
			return false;
		}
		for (unsigned at = 0; at < GUARD; at++) {
			hw.guard[0][at] = guard->data[at] ^ 0x0F, hw.guard[1][at] = guard->data[0x80 + at] ^ 0x03;
		}
	}
	return true;
}

static uint32_t color(const struct Net* net, uint8_t bits) {
	return (uint32_t) netLevel(net, 0, bits & 7) << 16 | (uint32_t) netLevel(net, 1, bits >> 3 & 7) << 8 | netLevel(net, 2, bits >> 6);
}

static bool colorsLoad(void) {
	static struct Net const back = { NET_TTL, NET_SANYO, 5000,
		{ { NET_DARLINGTON, 3, 470, 0, { 1200, 680, 470 } }, { NET_DARLINGTON, 3, 470, 0, { 1200, 680, 470 } }, { NET_DARLINGTON, 2, 680, 0, { 680, 470 } } } };
	static struct Net const front = { NET_TTL, NET_SANYO, 5000,
		{ { NET_DARLINGTON, 3, 470, 0, { 1000, 470, 220 } }, { NET_DARLINGTON, 3, 470, 0, { 1000, 470, 220 } }, { NET_DARLINGTON, 2, 680, 0, { 470, 220 } } } };
	const struct ArcMemory *const proms = arcMemory("proms"), *const objects = arcMemory("sprpal");
	if (!proms || proms->size < 0x40 || !objects || objects->size < 0x100) {
		return false;
	}
	for (unsigned bank = 0; bank < 2; bank++) {        // (one of the PROMs' address lines is another's double)
		for (unsigned i = 0; i < 16; i++) {
			unsigned const at = bank * 16 + i;
			hw.back[bank][i] = color(&back, proms->data[at]);
			hw.textColors[bank][i] = color(&front, proms->data[0x20 + (hw.kind == TNX1 ? at : (at & 0x0F) | (at & 0x08) << 1)]);
		}
	}
	for (unsigned at = 0; at < OBJECT_BANKS * OBJECT_PENS; at++) {
		hw.objectColors[at / OBJECT_PENS][at % OBJECT_PENS] = color(&front, objects->data[hw.kind == TNX1 ? (at & 0x3F) | (at & 0x20) << 1 : at]);
	}
	return true;
}

static bool tilesLoad(void) {
	const struct ArcMemory *const characters = arcMemory("gfx1"), *const objects = arcMemory("gfx2");
	if (!characters || !objects) {
		return false;
	}
	uint32_t const quarter = objects->size / 4 * 8;
	struct ArcLayout character = { .width = 8, .height = 8, .planes = 1, .count = 256, .step = 64 };
	struct ArcLayout object = { .width = 16, .height = 16, .planes = 2, .count = quarter / 128, .step = 128, .plane = { 0, 2 * quarter } };
	for (unsigned i = 0; i < 16; i++) {
		character.x[i] = 7 - (i & 7), character.y[i] = 8 * i;
		object.x[i] = (i < 8 ? quarter : 0) + 7 - (i & 7), object.y[i] = 8 * (15 - i);
	}
	return arcTilesLoad(&hw.characters, characters, &character) && arcTilesLoad(&hw.objects, objects, &object);
}

static void unload(void) {
	arcTilesFree(&hw.characters);
	arcTilesFree(&hw.objects);
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	memset(&hw, 0, sizeof(hw));
	bool known = false;
	for (unsigned i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
		if (!strcmp(kinds[i].set, arcGame.wiredAs->name)) {
			hw.kind = kinds[i].kind, known = true;
		}
	}
	if (!known || !programLoad() || !colorsLoad() || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->name);
		return false;
	}
	filterLoad();
	hw.in[0] = arcPort("P1"), hw.in[1] = arcPort("P2"), hw.in[2] = arcPort("SYSTEM"), hw.switches[0] = arcPort("DSW0"), hw.switches[1] = arcPort("DSW1");
	fieldsAsked("SYSTEM", &hw.asked);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut;
	arcZ80Map(&bus, 0x0000, 0x7FFF, hw.rom, NULL);
	if (second()) {
		arcZ80Map(&bus, 0x8800, 0x8BFF, board.ram, board.ram);
	} else {
		arcZ80Map(&bus, 0x8000, 0x87FF, board.ram, board.ram);
	}
	arcZ80Map(&bus, 0x8C00, 0x8FFF, board.high, board.high);
	arcZ80Map(&bus, 0xA000, 0xA3FF, NULL, board.text);
	arcZ80Map(&bus, 0xA400, 0xA7FF, NULL, board.shades);
	if (hw.kind == TPP1_COPY) {
		arcZ80Map(&bus, 0xE000, 0xE0FF, hw.guard[1], NULL);
		bus.fetch[0xE0] = hw.guard[0];
	}

	arcOutput.width = SIDE, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) TICKS / FRAME, arcOutput.soundRate = SOUNDS * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.ram, RAM, second() ? 0x8800 : 0x8000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.high, HIGH, 0x8C00 };
	arcWatched[2] = (struct ArcWork) { board.text, MAP, 0xA000 };
	arcWatched[3] = (struct ArcWork) { board.shades, MAP, 0xA400 };
	arcWatched[4] = (struct ArcWork) { board.blocks, BLOCKS, 0xC000 };
	if (hw.kind == TPP2_SCORES) {
		arcKept = (struct ArcKept) { board.scores.data, sizeof(board.scores.data) };
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&tones);
	return true;
}

static void power(void) {
	uint8_t kept[sizeof(board.scores.data)];
	memcpy(kept, board.scores.data, sizeof(kept));
	memset(&board, 0, sizeof(board));
	memcpy(board.scores.data, kept, sizeof(kept));
	clocksSet();
	arcZ80Power(&board.cpu);
	psgPower(&board.psg);
	pinsSet();
	eepromPower(&board.scores, false);
	arcStreamSet(&tones, (double) PSG_HERTZ / PSG_CLOCKS / PSG_STEPS, arcOutput.soundRate, second() ? 1.0 : 0.2);
	board.late = arcMameLike;              // (MAME's screens start at a blank that nobody is told of)
}

static void frame(void) {
	clocksSet();
	if (!board.late) {
		blank();
	}
	board.late = 0;
	int64_t const cycles = arcCycles(&board.clock, FRAME);
	arcZ80Run(&board.cpu, &bus, cycles);
	psgUpTo(FRAME);
	show();

	static int32_t sums[2 * SOUNDS];
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&tones, sums, SOUNDS);
	arcSoundFinish(sums, SOUNDS);
	arcClockFrame(&board.clock, FRAME);
	psgFrame(&board.psg, arcClockFrame(&board.stepClock, FRAME));
	arcZ80Frame(&board.cpu, cycles);
	eepromFrame(&board.scores, MICROSECONDS);
}

static void mode(void) {
}

const struct ArcBoard popeyeBoard = { "Nintendo's boards with a picture of 448 lines", load, unload, power, frame, mode };
