/* Copyright (c) Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/cyclemb.cpp (BSD-3-Clause). */

// Taito's boards of 1984 and 1985 that Seta made: a Z80 with a map of characters and 64 objects over it, and a second one with a YM2203 and
// the controls. The first board's map scrolls each of its rows by itself; the second's has a daughterboard, on which each column does.
// Controllers that were never read out carry everything between the two halves (pair.h). MAME's authors have the main program read the
// controls and give its orders without them, and leave out the parts of the second program that give up when they get no answer.

#include "cyclemb.h"
#include "pair.h"
#include "../tiles.h"
#include "../ym2203.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 18000000, TICKS_FRAME = 384 * 264 * 3, TICKS_GUESS = BASE_HERTZ / 60,  // (the first after other boards of theirs, the second MAME's)
	CPU_HERTZ = 6000000, SUB_HERTZ = 3000000, OPN = 2,       // the second Z80's cycles to one of the YM2203's
	SOUND_RATE = SUB_HERTZ / OPN / (SSG_SAMPLE / 2),
	WIDTH = 256, HEIGHT = 224, TOP = 16, BLACK = 0,
	MAP = 0x800, OBJECTS = 0x80, BANK = 0x1000, BANKS = 4, COLORS = 256, SUB_RAM = 0x400, PROGRAM = 0x4000,
};
enum Port { SYSTEM, P1, P1_MORE, P2, P2_MORE, SWITCHES_1, SWITCHES_2, SWITCHES_3, DIAL_1, DIAL_2, PORTS };
enum Latch { PAGE = 0x04, TURN = 0x40, RUNS = 0x80 };        // what the main program sets beside the bank: which objects, the picture turned, and the second half running
enum { COINS_LOCKED = 0x10 };                               // the second program's, on the YM2203's port A (bit 0 resets the controllers with the controls)

static struct {
	struct ArcZ80 cpu, sub;
	struct ArcClock clock, subClock;
	struct Ym2203 opn;
	uint8_t codes[MAP], looks[MAP], objects[3 * MAP], ram[MAP], subRam[SUB_RAM];
	struct TaitoPair pair;
	struct TaitoHands hands;
	uint8_t latch, shows, turned;
	uint8_t counts[2], back[2];      // each player's handlebar: a count of five bits that goes on whichever way it turns, and whether that is back
	uint8_t dial[2], dialWas[2];     // in this frame and the one before
	uint8_t moreAlive, moreChoice;   // the controller with the handlebars or the rest of the controls
	uint8_t late;
	// MAME's way around the controllers
	uint8_t begun, answers, reply, group, kind, order, subNew;
	uint8_t spare[3];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* program;
	bool second;                     // the board of 1985
	uint32_t ticks;
	struct ArcTiles characters, small, large;
	uint16_t pens[2][64][4];         // the second with holes
	uint32_t colors[COLORS];
	uint8_t subProgram[PROGRAM];
} hw;
static struct ArcZ80Bus bus, subBus;
static struct ArcStream fm, psg;

static uint8_t input(enum Port n) {
	return (uint8_t) *hw.port[n];
}

// --- The controls ---

// How far a handlebar has turned since the last time
static void turn(unsigned p) {
	int const moved = (int8_t) (board.dial[p] - board.dialWas[p]), count = moved < 0 ? -moved : moved;
	if (moved) {
		board.back[p] = moved < 0;
		board.counts[p] = (uint8_t) ((board.counts[p] + (count > 0x1F ? 0x1F : count)) & 0x1F);
	}
}

static void dialsMove(void) {  // once a frame
	for (unsigned p = 0; p < 2; p++) {
		board.dialWas[p] = board.dial[p], board.dial[p] = input(DIAL_1 + p);
	}
}

static uint8_t more(unsigned p) {  // a player's other controls, as they get to the main program
	return hw.second ? input(p ? P2_MORE : P1_MORE) : (uint8_t) (board.counts[p] | board.back[p] << 7);
}

static uint8_t first(void) {
	return (uint8_t) ((input(SWITCHES_1) & 0x1F) << 2);
}

static uint8_t second(void) {
	return (uint8_t) ((input(SWITCHES_2) & 0x1F) << 2);
}

// The second controller's pins are the other way round, and bit 5 of them is bit 4 or 7 of what the second program makes of it.
static uint8_t moreRead(unsigned a0) {
	if (a0) {
		return 1;
	}
	if (board.moreAlive) {
		board.moreAlive = 0;
		return 0x11;
	}
	uint8_t const now = more(board.moreChoice >> 2 & 1);
	return (uint8_t) (~(hw.second ? (now & 0x0F) | (now & 0x10) << 1 : (now & 0x1F) | (now & 0x80) >> 2) & 0x3F);
}

static void moreWrite(unsigned a0, uint8_t data) {
	if (!a0) {
		board.moreChoice = data & 7;
	} else if (data == 0x81) {
		board.moreAlive = 1;
	}
}

// --- MAME's way around the controllers ---

static uint8_t shortRead(unsigned a0) {
	if (a0) {
		return 1;
	}
	if (!board.begun) {
		return first();
	}
	if (board.answers) {
		static const uint8_t ports[4] = { 0, SYSTEM, P1, P2 };
		board.kind ^= board.group ? 0x20 : 0;
		if (!board.group) {
			board.reply = 0;
		} else if (board.kind) {
			if (board.group > 1) {
				turn(board.group - 2u);
			}
			board.reply = (uint8_t) (((board.group == 1 ? input(SWITCHES_3) : more(board.group - 2u)) & 0x9F) | 0x20);
		} else {
			board.reply = (uint8_t) ((input(ports[board.group]) & 0x1F) | (input(SYSTEM) & 0x80));
		}
		board.reply |= __builtin_parity(board.reply) ? 0x40 : 0;
	}
	return board.reply;
}

static void shortWrite(unsigned a0, uint8_t data) {
	if (!a0) {
		board.subNew = 0;
		board.group = data == 0x41 ? 1 : data == 0x42 ? 2 : data == 0x44 ? 3 : board.group;
		board.order = data == 0x41 || data == 0x42 || data == 0x44 ? board.order : data;
	} else if (data < 4) {
		board.begun = 1, board.answers = data == 3;
		board.reply = data == 2 ? second() : data == 3 ? board.reply : 0x40;
		board.group = data ? board.group : 0;
	}
}

static uint8_t shortSubRead(unsigned a0) {
	uint8_t const order = board.order;
	if (a0) {
		return 1;
	}
	board.order = board.subNew ? order : 0;
	return board.subNew ? 0x40 : order;
}

// --- The second Z80 ---

static void opnTo(int64_t cycle) {
	ym2203To(&board.opn, cycle / OPN, &fm, &psg);
}

static uint8_t subIn(uint16_t port) {
	unsigned const a0 = port & 1;
	int64_t const now = arcZ80Now();
	switch (port >> 6 & 3) {
	case 0:
		if (a0 && board.opn.address == 0x0F) {  // (five of the eight switches get to the main program, bit 4 of them from here or from bit 5)
			uint8_t const switches = input(SWITCHES_3);
			return (uint8_t) ~((switches & 0x9F) | (switches & 0x10) << 1);
		}
		opnTo(now);
		return ym2203Read(&board.opn, a0, now / OPN);
	case 1: return arcMameLike ? shortSubRead(a0) : taitoPairRead(&board.pair, a0, second());
	default: return 0;
	}
}

static void subOut(uint16_t port, uint8_t data) {
	unsigned const a0 = port & 1;
	int64_t const now = arcZ80Now();
	switch (port >> 6 & 3) {
	case 0:
		opnTo(now);
		if (a0 && board.opn.address == 0x0E && !arcMameLike) {
			arcCoinLocks(1, data & COINS_LOCKED ? 1 : 0);
		}
		ym2203Write(&board.opn, a0, data, now / OPN);
		break;
	case 1:
		if (!arcMameLike) {
			taitoPairWrite(&board.pair, a0, data);
		} else if (a0 && data == 0xF0) {
			board.subNew = 1;
		}
		break;
	case 2:
		board.sub.irq = arcMameLike ? board.sub.irq : 0;
		break;
	default:
		break;
	}
}

static uint8_t subRead(uint16_t at) {
	unsigned const a0 = at & 1;
	switch (arcMameLike ? 0 : at >> 13) {
	case 4: return taitoHandsRead(&board.hands, a0, input(SYSTEM), input(P1), input(P2));
	case 5: return moreRead(a0);
	default: return 0;
	}
}

static void subWrite(uint16_t at, uint8_t data) {
	if (at >> 13 == 4) {
		taitoHandsWrite(&board.hands, at & 1, data);
	} else if (at >> 13 == 5) {
		moreWrite(at & 1, data);
	}
}

static void subAcknowledge(void) {
	board.sub.irq = arcMameLike ? 0 : board.sub.irq;
}

static void subTo(uint64_t ticks) {
	arcZ80Run(&board.sub, &subBus, arcCycles(&board.subClock, ticks));
}

// --- The main Z80 ---

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static void bankSet(void) {
	arcZ80Map(&bus, 0x8000, 0x8FFF, hw.program + 0x10000 + (board.latch & (BANKS - 1)) * BANK, NULL);
}

static uint8_t mainIn(uint16_t port) {
	if ((port >> 5 & 7) != 4) {
		return 0;
	}
	subTo(arcTicks(&board.clock, arcZ80Now()));
	return arcMameLike ? shortRead(port & 1) : taitoPairMainRead(&board.pair, port & 1, first(), second());
}

static void mainOut(uint16_t port, uint8_t data) {
	switch (port >> 5 & 7) {
	case 0:
		subTo(arcTicks(&board.clock, arcZ80Now()));
		if (!arcMameLike) {  // (the main program resets the other half when that doesn't answer: MAME leaves it out. Until it writes here, that runs.)
			if (!(data & RUNS) && !board.sub.held) {
				arcZ80Reset(&board.sub);
				board.sub.irq = 0, board.pair.told = 0;
			}
			board.sub.held = !(data & RUNS);
		}
		board.latch = data;
		board.turned = !arcMameLike || hw.second ? !(data & TURN) == hw.second : board.turned;
		bankSet();
		break;
	case 1:
		board.shows = data & 1;
		break;
	case 4:
		subTo(arcTicks(&board.clock, arcZ80Now()));
		if (arcMameLike) {
			shortWrite(port & 1, data);
		} else {
			taitoPairMainWrite(&board.pair, port & 1, data);
		}
		break;
	case 5:  // its interrupt is seen to (which MAME takes to turn the first board's picture)
		if (!arcMameLike) {
			board.cpu.irq = 0;
		} else if (!hw.second && (port & 0xFF) == 0xBF) {
			board.turned = data & 1;
		}
		break;
	default:
		break;
	}
}

static void acknowledge(void) {
	board.cpu.irq = arcMameLike ? 0 : board.cpu.irq;
}

// --- The picture ---

static void character(struct ArcCanvas* canvas, unsigned at, unsigned color, int x, int y) {
	bool const turned = board.turned;
	arcDraw(canvas, &hw.characters, board.codes[at] | (board.looks[at] & 3u) << 8, hw.pens[0][color & 63], turned, turned, x, y - TOP);
}

static void firstMap(struct ArcCanvas* canvas) {
	for (unsigned row = 0; row < 32; row++) {
		unsigned const from = row / 2 + (row & 1) * 0x40, scroll = (board.codes[from] + (board.looks[from] << 8) + 48u) & 0x1FF;
		for (unsigned column = 0; column < 64; column++) {
			unsigned const at = row * 64 + column, look = board.looks[at], color = (look >> 3 ^ 31) + (look & 4 ? 0 : 32);
			int const x = board.turned ? 504 - (int) (column * 8 + scroll) : (int) (column * 8) - (int) scroll, y = (int) (board.turned ? 31 - row : row) * 8;
			character(canvas, at, color, x, y);
			character(canvas, at, color, x + 512, y);
		}
	}
}

static void secondMap(struct ArcCanvas* canvas, int left) {
	int const scroll = (board.codes[0] | (board.looks[0] & 1) << 8) - 0xC0;
	for (unsigned column = 2; column < 62; column++) {
		unsigned const down = board.codes[column % 32 * 64 + column / 32];
		int const x = (board.turned ? 504 - (int) column * 8 : (int) column * 8) + scroll - left;
		for (unsigned row = 0; row < 32; row++) {
			unsigned const at = row * 64 + column, look = board.looks[at], color = (look >> 2) ^ 63 ^ (look & 0x40 ? board.looks[0] >> 4 : 0);
			int const y = (int) ((row * 8 - down) & 0xFF);
			for (int n = -1; n < 2; n++) {
				character(canvas, at, color, x + n * 480, board.turned ? 248 - y : y);
			}
		}
	}
}

static void objects(struct ArcCanvas* canvas, int left) {
	const uint8_t* const first = board.objects + (board.latch & PAGE ? OBJECTS : 0);
	for (const uint8_t* o = first; o < first + OBJECTS; o += 2) {
		const uint8_t *const at = o + MAP, *const look = o + 2 * MAP;
		bool const large = look[0] & 0x10, turned = board.turned;
		unsigned const code = o[0] | (look[0] & 3u) << 8;
		int x = at[1] + (look[1] & 1) * 256, y = at[0];
		if (hw.second) {
			x = 312 - x - (large ? 16 : 0), y = y - 1;
		} else {
			x = x - 56, y = 241 - y - (large ? 16 : 0);
		}
		arcDraw(canvas, large ? &hw.large : &hw.small, large ? code >> 2 : code, hw.pens[1][o[1] & 63], !(look[0] & 4) == turned, !(look[0] & 8) == turned, x - left, y - TOP);
	}
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	int const left = hw.second ? 16 : 0;
	arcCanvasStart(&canvas, BLACK);
	if (board.shows) {
		if (hw.second) {
			secondMap(&canvas, left);
		} else {
			firstMap(&canvas);
		}
		objects(&canvas, left);
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.subClock.hertz = SUB_HERTZ;
	board.clock.base = board.subClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sub);
	board.clock.rest %= BASE_HERTZ, board.subClock.rest %= BASE_HERTZ;
	clocksSet();
	ym2203Loaded(&board.opn);
	arcStreamLoaded(&fm);
	arcStreamLoaded(&psg);
	taitoPairLoaded(&board.pair);
	for (unsigned p = 0; p < 2; p++) {
		board.counts[p] &= 0x1F, board.back[p] &= 1;
	}
	board.shows &= 1, board.turned &= 1, board.late &= 1, board.group &= 3, board.kind &= 0x20;
	bankSet();
}

static void unload(void) {
	arcTilesFree(&hw.characters);
	arcTilesFree(&hw.small);
	arcTilesFree(&hw.large);
	memset(&hw, 0, sizeof(hw));
}

static void colorsLoad(const uint8_t* proms) {
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const bits = proms[i | 0x100] | (unsigned) proms[i] << 4;
		unsigned const red = (bits & 1) * 0x21 + (bits >> 1 & 1) * 0x47 + (bits >> 2 & 1) * 0x97;
		unsigned const green = (bits >> 3 & 1) * 0x21 + (bits >> 4 & 1) * 0x47 + (bits >> 5 & 1) * 0x97;
		unsigned const blue = (bits >> 6 & 1) * 0x47 + (bits >> 7 & 1) * 0x97;
		hw.colors[i] = red << 16 | green << 8 | blue;
		hw.pens[0][i >> 2][i & 3] = (uint16_t) i, hw.pens[1][i >> 2][i & 3] = i & 3 ? (uint16_t) i : ARC_CLEAR;
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "SYSTEM", "P1_0", "P1_1", "P2_0", "P2_1", "DSW1", "DSW2", "DSW3", "DIAL_P1", "DIAL_P2" };
	// (each of a character's rows is in two bytes, eight apart; sixteen of an object's in four, and of a large one's in eight)
	struct ArcLayout characters = { 8, 8, 2, 0x400, 128, { 0, 4 }, { 0 }, { 0 } }, small = { 16, 16, 2, 0x400, 512, { 0, 4 }, { 0 }, { 0 } }, large = { 32, 32, 2, 0x100, 2048, { 0, 4 }, { 0 }, { 0 } };
	for (unsigned i = 0; i < 32; i++) {
		characters.x[i] = small.x[i] = large.x[i] = (i & 3) + (i >> 2 & 3) * 64 + (i >> 4) * 512;
		characters.y[i] = small.y[i] = large.y[i] = (i & 7) * 8 + (i >> 3 & 1) * 256 + (i >> 4) * 1024;
	}
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const proms = arcMemory("proms");
	const struct ArcMemory *const front = arcMemory("tilemap_data"), *const pieces = arcMemory("sprite_data");
	bool const second = !strcmp(arcGame.set->machine, "skydest");
	memset(&hw, 0, sizeof(hw));
	if ((!second && strcmp(arcGame.set->machine, "cyclemb")) || !program || program->size < 0x10000 + BANKS * BANK || !sound || sound->size < PROGRAM || !proms || proms->size < 0x200
			|| !front || !arcTilesLoad(&hw.characters, front, &characters) || !pieces || !arcTilesLoad(&hw.small, pieces, &small) || !arcTilesLoad(&hw.large, pieces, &large)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.program = program->data, hw.second = second, hw.ticks = arcMameLike ? TICKS_GUESS : TICKS_FRAME;
	colorsLoad(proms->data);
	memcpy(hw.subProgram, sound->data, PROGRAM);
	if (arcMameLike) {  // the places where the second program gives up
		memset(hw.subProgram + (second ? 0x286 : 0x282), 0, 3);
		memset(hw.subProgram + 0xA36, 0, 3);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = nothing, bus.writeOther = nowhere, bus.in = mainIn, bus.out = mainOut, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x7FFF, hw.program, NULL);
	arcZ80Map(&bus, 0x9000, 0x97FF, board.codes, board.codes);
	arcZ80Map(&bus, 0x9800, 0x9FFF, board.looks, board.looks);
	arcZ80Map(&bus, 0xA000, 0xB7FF, board.objects, board.objects);
	arcZ80Map(&bus, 0xB800, 0xBFFF, board.ram, board.ram);
	memset(&subBus, 0, sizeof(subBus));
	subBus.readOther = subRead, subBus.writeOther = subWrite, subBus.in = subIn, subBus.out = subOut, subBus.acknowledge = subAcknowledge;
	arcZ80Map(&subBus, 0x0000, 0x3FFF, hw.subProgram, NULL);
	arcZ80Map(&subBus, 0x6000, 0x63FF, board.subRam, board.subRam);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / hw.ticks;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xB800 };
	arcWatched[1] = (struct ArcWork) { board.codes, sizeof(board.codes), 0x9000 };
	arcWatched[2] = (struct ArcWork) { board.looks, sizeof(board.looks), 0x9800 };
	arcWatched[3] = (struct ArcWork) { board.objects, sizeof(board.objects), 0xA000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&fm);
	arcStreamPart(&psg);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sub);
	ym2203Power(&board.opn);
	board.opn.ssg.sample = SSG_SAMPLE / 2;  // (its clock is a slow one)
	arcStreamSet(&fm, (double) SUB_HERTZ / OPN / YM2203_FM, SOUND_RATE, 0.50);
	arcStreamSet(&psg, SOUND_RATE, SOUND_RATE, 0.50);
	board.dial[0] = input(DIAL_1), board.dial[1] = input(DIAL_2);
	board.shows = 1;
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
	bankSet();
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	dialsMove();
	if (!arcMameLike) {  // (MAME's takes only what moved in the frame that it is asked in)
		taitoHandsCoin(&board.hands, input(SYSTEM) >> 7);
		turn(0);
		turn(1);
	}
	if (!board.late) {
		board.cpu.irq = 1;
		board.sub.irq |= !board.sub.held;
	}
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, hw.ticks));
	subTo(hw.ticks);
	opnTo(arcCycles(&board.subClock, hw.ticks));
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const n = psg.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n);
	arcStreamMix(&psg, sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, hw.ticks));
	int64_t const passed = arcClockFrame(&board.subClock, hw.ticks);
	arcZ80Frame(&board.sub, passed);
	ym2203Frame(&board.opn, passed / OPN);
}

static void mode(void) {
}

const struct ArcBoard cyclembBoard = { "Taito's boards of 1984 and 1985 that Seta made", load, unload, power, frame, mode };
