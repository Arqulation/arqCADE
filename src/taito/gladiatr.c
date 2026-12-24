/* Copyright (c) Victor Trucco, Steve Ellenoff, Phil Stroffolino, Tatsuyuki Satoh, Tomasz Slanina, Nicola Salmoria, Vas Crabb
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/gladiatr.cpp and taito/gladiatr_v.cpp (BSD-3-Clause). */

// Taito's boards of 1985 and 1986 of two halves: a Z80 with the picture, a map with objects over it and characters in front; and a Z80
// with the controls and the sound, which is a YM2203 and a 6809 that plays voices on an MSM5205 by hand. The halves have a controller
// each, 8741s, that pass a byte both ways over two wires; two more read the controls and count the coins. The first board's controllers
// were never read out: here is what the programs on both sides of them and the later board's say that they do.

#include "gladiatr.h"
#include "../cpu6809.h"
#include "../dac.h"
#include "../msm5205.h"
#include "../tiles.h"
#include "../upi41.h"
#include "../ym2203.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 12000000, TICKS_FRAME = BASE_HERTZ / 60,    // (its authors' guess)
	TICKS_FIRST = 384 * 264 * 2,                             // the first board's (a guess after another board of that year)
	CPU_HERTZ = 6000000, SUB_HERTZ = 3000000, VOICE_HERTZ = 750000, CHIP_HERTZ = 400000,  // (an 8741 has 15 of its crystal's to a cycle)
	SLICE = 128, SERIAL = 1024,                              // half a turn of the clock for the two wires
	OPN = 2,                                                 // the sub's cycles to one of the YM2203's
	SOUND_RATE = 46875, STEPS = VOICE_HERTZ / SOUND_RATE, VOICE_LATE = 10,  // its cycles until the MSM5205 takes a nibble: six of that one's
	WIDTH = 256, HEIGHT = 224, TOP = 16,
	BLOCK = 0x2000, BANK = 0x6000, VOICE_BANK = 0xC000, COLORS = 0x400, OBJECTS = 0x80, MAP = 0x800,
};
enum Chip { FIRST, SECOND, HANDS, MORE, CHIPS };             // the main half's, the sub's, and the two for the controls
enum Port { SWITCHES_1, SWITCHES_2, SWITCHES_3, P1, P2, P3, COINS, PORTS };  // (the first board's coins are with its start buttons)
enum Latch { BUFFER, OBJECT_BANK, ROM_BANK, SUB_RESET = 4, TURNED = 7 };
enum Register { FRONT_Y, LOOK, FRONT_X, BACK_Y, BACK_X, REGISTERS };
enum Pins { SPEECH_CLOCK = 0x10, SPEECH_RESET = 0x20, SPEECH_BANK = 0x40 };

static struct {
	struct ArcZ80 cpu, sub;
	struct Arc6809 voice;
	struct Upi41 chip[CHIPS];
	struct ArcClock clock, subClock, voiceClock, chipClock;
	struct Ym2203 opn;
	struct Msm5205 msm;
	struct ArcDac dac;
	int64_t due;                     // when the MSM5205 takes its nibble, in the 6809's cycles; or never
	int64_t askNext;                 // MAME's timer for the first board's sub
	uint8_t sprites[0xC00], colors[2 * COLORS], codes[MAP], looks[MAP], text[MAP], ram[0x800];
	uint8_t subRam[0x400];
	uint8_t registers[REGISTERS];
	uint8_t columns[16];             // the first board's map moves in columns of 16 dots
	uint8_t latch[8];
	uint8_t wires[2];                // what each of the two that talk puts on its port 1
	uint8_t stance[2], pressed[2];   // two flip-flops beside each player's buttons
	uint8_t held;                    // a bit for each controller that is in reset
	uint8_t opnWas;
	uint8_t toVoice, full, pins;     // the 6809's latch, and what it last wrote
	uint8_t late;
	uint16_t serial;                 // where in its turn the two wires' clock was at the frame's start
	// The first board's controllers
	uint8_t asked, result, told;     // what its main program last told the one; what the sub said of its test, and whether it has
	uint8_t toMain, toSub;
	uint8_t alive, choice, perCoin, credits, coin;
	uint8_t spare[8];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *program, *voices;
	bool first;                      // the board of 1985
	uint32_t ticks;
	uint8_t chipProgram[CHIPS][0x800];
	struct ArcTiles characters, back, objects;
	uint16_t backPens[32][8], objectPens[32][8], frontPens[2];
} hw;
static struct ArcZ80Bus bus, subBus;
static struct Arc6809Bus voiceBus;
static struct Upi41Bus chipBus[CHIPS];
static struct ArcStream fm, psg, spoken;

static uint8_t input(enum Port n) {
	return (uint8_t) *hw.port[n];
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static uint64_t subTicks(void) {
	return arcTicks(&board.subClock, arcZ80Now());
}

// --- The controllers ---

static uint8_t turnedRound(uint8_t from, const uint8_t order[8]) {  // the highest first
	uint8_t to = 0;
	for (unsigned i = 0; i < 8; i++) {
		to = (uint8_t) (to << 1 | (from >> order[i] & 1));
	}
	return to;
}

static uint8_t firstIn(unsigned port) {
	return port == 1 ? 0xFE | (board.wires[SECOND] & 1) : turnedRound(input(SWITCHES_1), (const uint8_t[]) { 0, 1, 2, 3, 4, 5, 6, 7 });
}

static uint8_t secondIn(unsigned port) {
	return port == 1 ? 0xFE | (board.wires[FIRST] & 1) : turnedRound(input(SWITCHES_2), (const uint8_t[]) { 2, 3, 4, 5, 6, 7, 1, 0 });
}

static uint8_t handsIn(unsigned port) {
	return input(port == 1 ? P1 : P2);
}

static uint8_t moreIn(unsigned port) {
	return port == 1 ? board.stance[0] & input(P3) : board.stance[1];
}

static void firstOut(unsigned port, uint8_t data) {
	board.wires[FIRST] = port == 1 ? data : board.wires[FIRST];
}

static void secondOut(unsigned port, uint8_t data) {
	board.wires[SECOND] = port == 1 ? data : board.wires[SECOND];
}

static void countersOut(unsigned port, uint8_t data) {  // (the coin counters)
	(void) port, (void) data;
}

static bool serialNow(const struct Upi41* u) {
	return (board.serial + arcTicks(&board.chipClock, u->clock)) & SERIAL;
}

static bool firstTest(unsigned n) {
	return n ? board.wires[SECOND] >> 1 & 1 : serialNow(&board.chip[FIRST]);
}

static bool secondTest(unsigned n) {
	return n ? board.wires[FIRST] >> 1 & 1 : serialNow(&board.chip[SECOND]);
}

static bool handsTest(unsigned n) {
	return input(COINS) >> (n ? 0 : 1) & 1;
}

static bool moreTest(unsigned n) {
	return input(COINS) >> (n ? 2 : 3) & 1;
}

static void chipsTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.chipClock, ticks);
	struct Upi41 *const a = &board.chip[FIRST], *const b = &board.chip[SECOND];
	if (hw.first) {
		return;
	}
	for (unsigned n = 0; n < CHIPS; n++) {
		struct Upi41* const u = &board.chip[n];
		if (board.held >> n & 1) {
			u->clock = u->clock < until ? until : u->clock;
		} else if (n >= HANDS) {
			upi41Run(u, &chipBus[n], until);
		}
	}
	while (a->clock < until || b->clock < until) {  // (each looks at what the other puts on the wires: an instruction at a time)
		unsigned const n = a->clock <= b->clock ? FIRST : SECOND;
		upi41Run(&board.chip[n], &chipBus[n], board.chip[n].clock + 1);
	}
}

static void chipHold(enum Chip n, bool hold) {  // after chipsTo
	if (hold && !(board.held >> n & 1)) {
		upi41Reset(&board.chip[n], &chipBus[n]);
	}
	board.held = (uint8_t) (hold ? board.held | 1 << n : board.held & ~(1 << n));
}

// Two flip-flops beside each player's buttons: whether the second is down, and whether it was as the first was pressed
static void stances(void) {
	for (unsigned p = 0; p < 2; p++) {
		uint8_t const now = (uint8_t) ~input(P1 + p) & 0x30, was = board.pressed[p];
		if (now & ~was & 0x10) {
			board.stance[p] = (uint8_t) ((board.stance[p] & 0xFD) | (board.stance[p] & 1) << 1);
		}
		if ((now ^ was) & 0x20) {
			board.stance[p] = (uint8_t) ((board.stance[p] & 0xFE) | now >> 5);
		}
		board.pressed[p] = now;
	}
}

// --- The first board's controllers ---

// The main program first reads its switches there. Then it gives an order at a time: 1 is for what the sub said of its own test, 40 if it
// is well; 2 for the sub's switches; and from 3 on each byte that one side writes is the next that the other reads. Bit 6 is for the parity,
// which the main side has even and the sub side odd: so it goes over the other way round.
enum { WELL = 0x40, NOTHING = 0x17, PARITY = 0x40 };

static uint8_t subSwitches(void) {  // (its program counts the coins' kinds from open switches on)
	uint8_t const s = input(SWITCHES_2);
	return (uint8_t) (((~s & 0x0F) | (s & 0x10)) << 2);
}

static uint8_t linkRead(unsigned a0) {
	if (a0) {
		return board.asked != 1 || board.told || arcMameLike;
	}
	switch (board.asked) {
	case 0: return (uint8_t) ((input(SWITCHES_1) & 0x1F) << 2);
	case 1: return arcMameLike ? WELL : board.result;
	case 2: return subSwitches();
	default: return board.toMain;
	}
}

static void linkWrite(unsigned a0, uint8_t data) {
	if (!a0) {
		board.toSub = data ^ PARITY;
		return;
	}
	if (data == 3 && board.asked != 3) {
		board.toMain = NOTHING, board.toSub = WELL;
	}
	board.asked = data & 3;
}

static uint8_t subLinkRead(unsigned a0) {
	return a0 ? 1 : !board.told ? subSwitches() : board.asked == 3 ? board.toSub : 0;
}

static void subLinkWrite(unsigned a0, uint8_t data) {
	if (a0) {
		board.told = data == 0xF0 ? 0 : board.told;
	} else if (!board.told) {
		board.result = data, board.told = 1;
	} else {
		board.toMain = data ^ PARITY;
	}
}

// The one with the controls: it is asked for one of three groups, and has a credit to tell of in the highest bit
static uint8_t handsRead(unsigned a0) {
	if (a0) {
		return 1;
	}
	if (board.alive) {
		board.alive = 0;
		return 0x66;
	}
	uint8_t const credit = board.credits ? 0x80 : 0;
	board.credits -= credit != 0;
	return (uint8_t) ((board.choice & 2 ? input(P1) & 0x3F : board.choice & 4 ? input(P2) & 0x3F : input(COINS) & 0x1F) | credit);
}

static void handsWrite(unsigned a0, uint8_t data) {
	if (!a0) {
		board.choice = data & 7;
	} else if (data == 0x80) {
		board.alive = 1;
	} else if ((data & 0xF8) == 0x80) {
		board.perCoin = data & 7;
	}
}

static void coins(void) {
	uint8_t const now = input(COINS) >> 7;
	board.credits = (uint8_t) (now && !board.coin ? board.credits + (board.perCoin ? board.perCoin : 1) : board.credits);
	board.coin = now;
}

// --- The voices ---

static void speechTo(int64_t cycle) {
	if (board.due <= cycle) {
		int level = 0;
		arcDacTo(&board.dac, STEPS, board.due, &spoken);
		if (board.pins & SPEECH_RESET) {
			msm5205Reset(&board.msm);
		} else {
			level = msm5205Next(&board.msm, board.pins & 15);
		}
		arcDacLevels(&board.dac, (int16_t) (level * 8), (int16_t) (level * 8));
		board.due = INT64_MAX;
	}
	arcDacTo(&board.dac, STEPS, cycle, &spoken);
}

static void voiceBankSet(void) {
	if (!hw.first) {
		arc6809Map(&voiceBus, 0x4000, 0xFFFF, hw.voices + (board.pins & SPEECH_BANK ? VOICE_BANK : 0), NULL);
	}
}

static uint8_t voiceRead(uint16_t at) {
	if (at >> 12 == 2) {
		board.full = 0;
		return board.toVoice;
	}
	return 0;
}

static void voiceWrite(uint16_t at, uint8_t data) {
	if (at >> 12 == 1) {
		uint8_t const was = board.pins;
		speechTo(board.voice.clock);
		board.pins = data;
		board.due = was & ~data & SPEECH_CLOCK ? board.voice.clock + VOICE_LATE : board.due;
		if ((was ^ data) & SPEECH_BANK) {
			voiceBankSet();
		}
	}
}

static void voiceTo(uint64_t ticks) {
	arc6809Run(&board.voice, &voiceBus, arcCycles(&board.voiceClock, ticks));
}

// --- The sub's Z80 ---

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static void opnTo(int64_t cycle) {
	ym2203To(&board.opn, cycle / OPN, &fm, &psg);
}

static void subPins(void) {
	int64_t const timer = ym2203Next(&board.opn), next = timer == INT64_MAX ? timer : timer * OPN;
	bool const now = ym2203Irq(&board.opn);
	board.sub.nmi |= now && !board.opnWas && !board.sub.held;
	board.opnWas = now;
	board.sub.event = hw.first && arcMameLike && board.askNext < next ? board.askNext : next;
}

static void subEvent(int64_t now) {
	if (hw.first && arcMameLike && now >= board.askNext) {
		board.sub.irq |= !board.sub.held;
		board.askNext += SUB_HERTZ / 60;
	}
	opnTo(now);
	subPins();
}

static void subAcknowledge(void) {
	board.sub.irq = !arcMameLike || hw.first ? board.sub.irq : 0;
}

static uint8_t subIn(uint16_t port) {
	unsigned const a0 = port & 1;
	int64_t const now = arcZ80Now();
	switch (port >> 5 & 7) {
	case 0:
		if (a0 && (board.opn.address & 0xFE) == 0x0E) {  // (the first board's controls are the other way round)
			return !(board.opn.address & 1) ? 0xFF : hw.first ? (uint8_t) ~input(SWITCHES_3) : input(SWITCHES_3);
		}
		opnTo(now);
		uint8_t const data = ym2203Read(&board.opn, a0, now / OPN);
		subPins();
		return data;
	case 1: case 3: case 4:
		if (hw.first) {
			return port >> 5 & 1 ? (port >> 5 & 2 ? 0 : subLinkRead(a0)) : handsRead(a0);
		}
		chipsTo(subTicks());
		unsigned const n = (port >> 5 & 7) == 1 ? SECOND : port >> 5 & 1 ? MORE : HANDS;
		return upi41Read(&board.chip[n], &chipBus[n], a0);
	default: return 0;
	}
}

static void subOut(uint16_t port, uint8_t data) {
	unsigned const a0 = port & 1;
	int64_t const now = arcZ80Now();
	switch (port >> 5 & 7) {
	case 0:
		opnTo(now);
		ym2203Write(&board.opn, a0, data, now / OPN);
		subPins();
		if (!hw.first && a0 && board.opn.address == 0x0E) {
			chipsTo(subTicks());
			chipHold(HANDS, !(data & 0x80));
			chipHold(MORE, !(data & 0x80));
		}
		break;
	case 1: case 3: case 4:
		if (hw.first) {
			if ((port >> 5 & 7) == 1) {
				subLinkWrite(a0, data);
			} else if ((port >> 5 & 7) == 4) {
				handsWrite(a0, data);
			}
			break;
		}
		chipsTo(subTicks());
		unsigned const n = (port >> 5 & 7) == 1 ? SECOND : port >> 5 & 1 ? MORE : HANDS;
		upi41Write(&board.chip[n], &chipBus[n], a0, data);
		break;
	case 2:
		board.sub.irq = !arcMameLike || hw.first ? 0 : board.sub.irq;
		break;
	case 7:
		voiceTo(subTicks());
		board.toVoice = data;
		if (!board.full) {
			arc6809Nmi(&board.voice);
		}
		board.full = 1;
		break;
	default:  // (5: filters on the sound, whose parts nobody has written down)
		break;
	}
}

// --- The main Z80 ---

static void bankSet(void) {
	if (!hw.first) {
		arcZ80Map(&bus, 0x6000, 0xBFFF, hw.program + 0x10000 + (size_t) board.latch[ROM_BANK] * BANK, NULL);
	}
}

static uint8_t mainIn(uint16_t port) {
	switch (port >> 5 & 7) {
	case 4:
		if (hw.first) {
			return linkRead(port & 1);
		}
		chipsTo(nowTicks());
		return upi41Read(&board.chip[FIRST], &chipBus[FIRST], port & 1);
	case 6: return hw.first && port & 1;  // an 8251, to another board
	default: return 0;
	}
}

static void subReset(bool hold) {  // The main program resets the other half when that doesn't answer. (MAME leaves it out.)
	chipsTo(nowTicks());
	if (hold && !board.sub.held) {
		arcZ80Reset(&board.sub);
		board.sub.irq = 0, board.told = 0;
	}
	board.sub.held = hold;
	chipHold(SECOND, hold && !hw.first);
}

static void mainOut(uint16_t port, uint8_t data) {
	switch (port >> 5 & 7) {
	case 0:
		board.latch[port & 7] = data & 1;
		if ((port & 7) == ROM_BANK) {
			bankSet();
		} else if ((port & 7) == SUB_RESET) {
			if (arcMameLike) {  // (MAME's way to begin the sub's interrupts late enough. The second board's are the blank's too, but its program
				board.sub.irq |= !hw.first;  // resets the sub if that got tired of waiting for the main program's own test to end.)
			} else {
				subReset(data & 1);
			}
		}
		break;
	case 4:
		if (hw.first) {
			linkWrite(port & 1, data);
		} else {
			chipsTo(nowTicks());
			upi41Write(&board.chip[FIRST], &chipBus[FIRST], port & 1, data);
		}
		break;
	default:  // (5: the watchdog, whose time isn't known)
		break;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at < 0xCC00 || at >= 0xD000) {
		return;
	}
	if (hw.first) {
		switch (at >> 8 & 3) {
		case 0:
			board.columns[at & 15] = data;
			break;
		case 2:
			board.registers[FRONT_Y] = data;
			break;
		case 3:
			board.registers[LOOK] = data;
			break;
		default:
			break;
		}
	} else {
		static const uint8_t which[8] = { FRONT_Y, LOOK, FRONT_X, FRONT_X, BACK_Y, BACK_Y, BACK_X, BACK_X };
		board.registers[which[at >> 7 & 7]] = data;
	}
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static struct ArcCell backCell(unsigned column, unsigned row) {
	unsigned const at = row * (hw.first ? 32 : 64) + column, look = board.looks[at];
	return (struct ArcCell) { board.codes[at] | (look & 7) << 8 | (hw.first ? 0 : board.registers[LOOK] >> 4 & 1u) << 11, hw.backPens[(look >> 3) ^ 31], false, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return (struct ArcCell) { board.text[row * (hw.first ? 32 : 64) + column] | (board.registers[LOOK] & 3u) << 8, hw.frontPens, false, false };
}

static void objects(struct ArcCanvas* c) {
	bool const turned = board.latch[TURNED];  // (their places are as they are seen either way)
	unsigned const second = hw.first ? 1 : board.latch[OBJECT_BANK] ? 4 : 2;
	for (unsigned i = 0; i < OBJECTS; i += 2) {
		const uint8_t* const o = board.sprites + (board.latch[BUFFER] ? OBJECTS : 0) + i;
		unsigned const look = o[0x800], large = look >> 4 & 1, tile = o[0] + 256 * ((look & 1) + (look & 2 ? second : 0));
		int const x = o[0x401] + 256 * (o[0x801] & 1) - 0x38, y = 240 - o[0x400] - (large ? 16 : 0) - TOP;
		bool const flipX = (look >> 2 & 1) != turned, flipY = (look >> 3 & 1) != turned;
		for (unsigned j = 0; j <= large; j++) {
			for (unsigned k = 0; k <= large; k++) {
				unsigned const piece = tile + 2 * (flipY ? large - j : j) + (flipX ? large - k : k);
				for (int again = 0; again <= 256; again += 256) {
					arcDraw(c, &hw.objects, piece, hw.objectPens[o[1] & 31], flipX, flipY, x + (int) k * 16, y + (int) j * 16 + again);
				}
			}
		}
	}
}

static uint32_t five(unsigned high, unsigned low) {
	unsigned const x = (high & 15) << 1 | (low & 1);
	return x << 3 | x >> 2;
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT], front[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT }, text = { .dots = front, .width = WIDTH, .height = HEIGHT };
	const uint8_t* const r = board.registers;
	bool const turned = board.latch[TURNED];
	uint32_t colors[COLORS + 1];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const low = board.colors[i], high = board.colors[COLORS + i];
		colors[i] = five(low, high >> 4) << 16 | five(low >> 4, high >> 5) << 8 | five(high, high >> 6);
	}
	colors[COLORS] = 0;
	arcCanvasStart(&canvas, COLORS);
	if (hw.first) {
		for (unsigned i = 0; i < 16; i++) {
			canvas.left = (int) (turned ? 15 - i : i) * 16, canvas.right = canvas.left + 16;
			arcMap(&canvas, &hw.back, 32, 64, 0, (TOP + 0x100 - board.columns[i]) & 511, turned, turned, backCell);
		}
		canvas.left = 0, canvas.right = WIDTH;
		objects(&canvas);
		unsigned const down = r[FRONT_Y] + (r[FRONT_Y] & 0x80 ? 0x100u : 0);
		arcCanvasStart(&text, 0);
		arcMap(&text, &hw.characters, 32, 64, 0, (turned ? 512 + 272 - down : TOP + down) & 511, turned, turned, frontCell);
		for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {  // (what is under them has other colors there)
			dots[i] = (uint16_t) (front[i] ? dots[i] + 0x200 : dots[i]);
		}
	} else if (r[LOOK] & 0x20) {
		unsigned const back = r[BACK_X] | (r[LOOK] & 4u) << 6, over = r[FRONT_X] | (r[LOOK] & 8u) << 5;
		arcMap(&canvas, &hw.back, 64, 32, (turned ? (back ^ 15) + 512 - 303 : back + 0x30) & 511, (TOP + r[BACK_Y]) & 255, turned, turned, backCell);
		objects(&canvas);
		arcMap(&canvas, &hw.characters, 64, 32, (turned ? (over ^ 15) + 512 - 303 : over + 0x30) & 511, (TOP + r[FRONT_Y]) & 255, turned, turned, frontCell);
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.subClock.hertz = SUB_HERTZ;
	board.voiceClock.hertz = VOICE_HERTZ, board.chipClock.hertz = CHIP_HERTZ;
	board.clock.base = board.subClock.base = board.voiceClock.base = board.chipClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sub);
	arc6809Loaded(&board.voice);
	for (unsigned n = 0; n < CHIPS && !hw.first; n++) {
		upi41Loaded(&board.chip[n]);
	}
	board.clock.rest %= BASE_HERTZ, board.subClock.rest %= BASE_HERTZ, board.voiceClock.rest %= BASE_HERTZ, board.chipClock.rest %= BASE_HERTZ;
	clocksSet();
	ym2203Loaded(&board.opn);
	msm5205Loaded(&board.msm);
	arcDacLoaded(&board.dac, STEPS);
	arcStreamLoaded(&fm);
	arcStreamLoaded(&psg);
	arcStreamLoaded(&spoken);
	for (unsigned i = 0; i < 8; i++) {
		board.latch[i] &= 1;
	}
	board.due = board.due < 0 ? 0 : board.due, board.askNext = board.askNext < 0 || board.askNext > SUB_HERTZ ? 0 : board.askNext;
	board.late &= 1, board.asked &= 3, board.serial &= 2 * SERIAL - 1;
	bankSet();
	voiceBankSet();
	subPins();
}

static void unload(void) {
	arcTilesFree(&hw.characters);
	arcTilesFree(&hw.back);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

// The third bit of each dot is in ROMs whose bytes have it for two rows of four dots: each gets a byte of its own, as the other two have
static void spread(uint8_t* rom, unsigned blocks) {
	for (unsigned j = blocks; j-- > 0;) {
		for (unsigned i = 0; i < BLOCK; i++) {
			uint8_t const both = rom[j * BLOCK + i];
			rom[(2 * j + 1) * BLOCK + i] = both >> 4;
			rom[2 * j * BLOCK + i] = both;
		}
	}
}

static void swap(uint8_t* a, uint8_t* b, size_t size) {
	for (size_t i = 0; i < size; i++) {
		uint8_t const x = a[i];
		a[i] = b[i], b[i] = x;
	}
}

static bool tilesLoad(const struct ArcMemory* characters, const struct ArcMemory* back, const struct ArcMemory* objects) {
	static const struct ArcLayout one = { 8, 8, 1, 1024, 64, { 0 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	struct ArcLayout small = { 8, 8, 3, 0, 128, { 4 }, { 0, 1, 2, 3, 64, 65, 66, 67 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	struct ArcLayout large = { 16, 16, 3, 0, 512, { 4 }, { 0, 1, 2, 3, 64, 65, 66, 67, 128, 129, 130, 131, 192, 193, 194, 195 }, { 0 } };
	for (unsigned i = 0; i < 16; i++) {
		large.y[i] = i * 8 + (i & 8) * 24;
	}
	small.count = (uint32_t) back->size / 32, large.count = (uint32_t) objects->size / 128;
	small.plane[1] = (uint32_t) back->size * 4, small.plane[2] = small.plane[1] + 4;
	large.plane[1] = (uint32_t) objects->size * 4, large.plane[2] = large.plane[1] + 4;
	return arcTilesLoad(&hw.characters, characters, &one) && arcTilesLoad(&hw.back, back, &small) && arcTilesLoad(&hw.objects, objects, &large);
}

static bool chipsLoad(void) {
	static const char* const tags[CHIPS] = { "ucpu", "csnd", "ccpu", "cctl" };
	for (unsigned n = 0; n < CHIPS; n++) {
		const struct ArcMemory* const m = arcMemory(tags[n]);
		if (!m || m->size < 0x400) {
			return false;
		}
		for (unsigned i = 0; i < 0x800; i++) {
			hw.chipProgram[n][i] = m->data[i % (m->size < 0x800 ? 0x400 : 0x800)];
		}
	}
	// (Two were read out with a wrong first byte, as the others of their kind show: a credit came with the reset.)
	hw.chipProgram[HANDS][0] = hw.chipProgram[MORE][0] = 0x22;
	return true;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[2][PORTS] = { { "DSW1", "DSW2", "DSW3", "IN0", "IN1", "IN2", "COINS" }, { "DSW1", "DSW2", "DSW3", "P1", "P2", "", "SYSTEM" } };
	struct ArcMemory *const program = arcMemory("maincpu"), *const sub = arcMemory("sub"), *const voices = arcMemory("audiocpu");
	struct ArcMemory *const characters = arcMemory("tx_tiles"), *const back = arcMemory("bg_tiles"), *const objects = arcMemory("sprites");
	bool const first = !strcmp(arcGame.set->machine, "ppking");
	memset(&hw, 0, sizeof(hw));
	hw.first = first, hw.ticks = first ? TICKS_FIRST : TICKS_FRAME;
	bool good = program && program->size >= (first ? 0xC000u : 0x1C000u) && sub && sub->size >= 0x8000 && voices && voices->size >= (first ? 0x10000u : 0x28000u)
		&& characters && characters->size >= BLOCK && back && back->size >= (first ? 0x8000u : 0x20000u) && objects && objects->size >= (first ? 0x10000u : 0x30000u)
		&& (first || chipsLoad());
	if (good) {
		spread(back->data, first ? 1 : 4);
		spread(objects->data, first ? 2 : 6);
		if (!first) {  // (its ROMs of twice the size are wired so)
			swap(back->data + 0x14000, back->data + 0x18000, 0x4000);
			swap(objects->data + 0x1A000, objects->data + 0x1C000, 0x2000);
			swap(objects->data + 0x22000, objects->data + 0x28000, 0x2000);
			swap(objects->data + 0x26000, objects->data + 0x2C000, 0x2000);
			swap(objects->data + 0x24000, objects->data + 0x28000, 0x4000);
		}
		good = tilesLoad(characters, back, objects);
	}
	if (!good) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[first][i]);
	}
	for (unsigned c = 0; c < 32; c++) {
		for (unsigned i = 0; i < 8; i++) {
			hw.backPens[c][i] = (uint16_t) (c * 8 + i);
			hw.objectPens[c][i] = i ? (uint16_t) (0x100 + c * 8 + i) : ARC_CLEAR;
		}
	}
	hw.frontPens[0] = ARC_CLEAR, hw.frontPens[1] = 0x201;
	hw.program = program->data, hw.voices = voices->data + 0x10000;

	memset(&bus, 0, sizeof(bus));
	bus.readOther = nothing, bus.writeOther = writeOther, bus.in = mainIn, bus.out = mainOut, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0xBFFF, program->data, NULL);
	arcZ80Map(&bus, 0xC000, 0xCBFF, board.sprites, board.sprites);
	arcZ80Map(&bus, 0xD000, 0xD7FF, board.colors, board.colors);
	arcZ80Map(&bus, 0xD800, 0xDFFF, board.codes, board.codes);
	arcZ80Map(&bus, 0xE000, 0xE7FF, board.looks, board.looks);
	arcZ80Map(&bus, 0xE800, 0xEFFF, board.text, board.text);
	arcZ80Map(&bus, 0xF000, 0xF7FF, board.ram, board.ram);
	bankSet();
	memset(&subBus, 0, sizeof(subBus));
	subBus.readOther = nothing, subBus.writeOther = nowhere, subBus.in = subIn, subBus.out = subOut, subBus.event = subEvent, subBus.acknowledge = subAcknowledge;
	arcZ80Map(&subBus, 0x0000, 0x7FFF, sub->data, NULL);
	for (unsigned at = 0x8000; at < 0xC000; at += 0x400) {
		arcZ80Map(&subBus, at, at + 0x3FF, board.subRam, board.subRam);
	}
	memset(&voiceBus, 0, sizeof(voiceBus));
	voiceBus.readOther = voiceRead, voiceBus.writeOther = voiceWrite;
	if (first) {
		arc6809Map(&voiceBus, 0x8000, 0xFFFF, voices->data + 0x8000, NULL);
	}
	voiceBankSet();
	static uint8_t (*const ins[CHIPS])(unsigned) = { firstIn, secondIn, handsIn, moreIn };
	static void (*const outs[CHIPS])(unsigned, uint8_t) = { firstOut, secondOut, countersOut, countersOut };
	static bool (*const tests[CHIPS])(unsigned) = { firstTest, secondTest, handsTest, moreTest };
	for (unsigned n = 0; n < CHIPS; n++) {
		chipBus[n] = (struct Upi41Bus) { hw.chipProgram[n], ins[n], outs[n], tests[n] };
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / hw.ticks;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcKept.data = board.ram, arcKept.size = sizeof(board.ram);
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xF000 };
	arcWatched[1] = (struct ArcWork) { board.sprites, sizeof(board.sprites), 0xC000 };
	arcWatched[2] = (struct ArcWork) { board.colors, sizeof(board.colors), 0xD000 };
	arcWatched[3] = (struct ArcWork) { board.codes, sizeof(board.codes), 0xD800 };
	arcWatched[4] = (struct ArcWork) { board.looks, sizeof(board.looks), 0xE000 };
	arcWatched[5] = (struct ArcWork) { board.text, sizeof(board.text), 0xE800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&fm);
	arcStreamPart(&psg);
	arcStreamPart(&spoken);
	return true;
}

// --- Running ---

static void power(void) {
	static uint8_t kept[sizeof(board.ram)];
	memcpy(kept, board.ram, sizeof(kept));
	memset(&board, 0, sizeof(board));
	memcpy(board.ram, kept, sizeof(kept));
	clocksSet();
	board.wires[FIRST] = board.wires[SECOND] = 0xFF;
	board.stance[0] = board.stance[1] = arcMameLike ? 0xFF : 0xFC;  // (as after the second button's release)
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sub);
	voiceBankSet();
	arc6809Power(&board.voice, &voiceBus);
	ym2203Power(&board.opn);
	board.opn.ssg.sample = SSG_SAMPLE / 2;  // (its clock is a slow one)
	msm5205Reset(&board.msm);
	arcDacPower(&board.dac);
	arcStreamSet(&fm, (double) SUB_HERTZ / OPN / YM2203_FM, SOUND_RATE, 0.50);
	arcStreamSet(&psg, SOUND_RATE, SOUND_RATE, 0.60);
	arcStreamSet(&spoken, SOUND_RATE, SOUND_RATE, 0.60);
	for (unsigned n = 0; n < CHIPS && !hw.first; n++) {
		upi41Power(&board.chip[n], &chipBus[n]);
	}
	board.due = INT64_MAX, board.askNext = SUB_HERTZ / 60;
	bankSet();
	subPins();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (hw.first) {
		coins();
	} else {
		stances();
	}
	if (!board.late) {
		board.cpu.irq = 1;
		board.sub.irq |= !arcMameLike && !board.sub.held;  // until its program says that it has seen to it
	}
	board.late = 0;
	for (uint32_t at = SLICE; at < hw.ticks + SLICE; at += SLICE) {
		uint32_t const until = at < hw.ticks ? at : hw.ticks;
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, until));
		arcZ80Run(&board.sub, &subBus, arcCycles(&board.subClock, until));
	}
	chipsTo(hw.ticks);
	voiceTo(hw.ticks);
	int64_t const steps = arcCycles(&board.voiceClock, hw.ticks);
	speechTo(steps);
	opnTo(arcCycles(&board.subClock, hw.ticks));
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const n = spoken.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n);
	arcStreamMix(&psg, sums, n);
	arcStreamMix(&spoken, sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, hw.ticks));
	int64_t const passed = arcClockFrame(&board.subClock, hw.ticks), voiced = arcClockFrame(&board.voiceClock, hw.ticks);
	arcZ80Frame(&board.sub, passed);
	ym2203Frame(&board.opn, passed / OPN);
	board.askNext -= hw.first && arcMameLike ? passed : 0;
	board.voice.clock -= voiced;
	board.due -= board.due == INT64_MAX ? 0 : voiced;
	arcDacFrame(&board.dac, voiced);
	int64_t const turns = arcClockFrame(&board.chipClock, hw.ticks);
	for (unsigned i = 0; i < CHIPS; i++) {
		board.chip[i].clock -= hw.first ? 0 : turns;
	}
	board.serial = (uint16_t) ((board.serial + hw.ticks) & (2 * SERIAL - 1));
}

static void mode(void) {
}

const struct ArcBoard gladiatrBoard = { "Taito's boards of 1985 and 1986 in two halves", load, unload, power, frame, mode };
