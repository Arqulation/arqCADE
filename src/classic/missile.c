/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/missile.cpp (BSD-3-Clause). */

// Atari's board of 1980 whose picture is all of its RAM: 256 lines of 256 dots with two bits each, and a third bit in the lowest 32 lines. Its program
// reaches a single dot by one way of addressing, LDA and its kin by a pointer that X picks: the board sees that instruction begin and takes the
// address of its last cycle for a dot's, not a byte's. Its 6502 runs at half its speed where a third bit has to be fetched.

#include "missile.h"
#include "../cpu6502.h"
#include "../pokey.h"

#include <stdio.h>
#include <string.h>

// Units: 1024 to a tick of the crystal's, 10 MHz
enum { TICK = 1024, LINE = 640 * TICK, FRAME = 256 * LINE, FAST = 8 * TICK, TOP = 25, SIDE = 256, SAMPLES = 786, WATCHDOG = 8, SLOW_FROM = 224 };
#define NEVER INT64_MAX

static struct {
	struct Arc6502 cpu;
	struct Pokey pokey;
	struct PokeySound pokeySound;
	int64_t cycle, at;               // the processor's cycle that began then,
	int64_t irqAt, paceAt;           // and when the next line comes at which its interrupt or its speed may change
	uint8_t irqLine, paceLine;       // which one: as the board counts them, backwards where the picture is turned round
	uint8_t slow;                    // it runs at half its speed
	uint8_t asks, pin;               // the interrupt's flip-flop, and the pin, which follows where an instruction begins
	uint8_t ball, turned;            // whether the trackball is read, not the coins; and the picture stands on its head
	uint8_t row;                     // the next line to be drawn
	uint8_t dog, late, spare[6];
	uint8_t ram[0x4000], colors[8];
} board;

static struct {
	bool sounds, isCombat;
	uint8_t rom[0x8000];             // what the processor sees from 5000 to 7FFF
	const uint8_t* masks;            // which bits of a byte a dot has
	const uint32_t *in0, *in1, *option1, *option2, *track[4];
	struct ArcPortLine blank;
	struct PokeyWiring pokey;
	unsigned accesses;               // of the instruction under way
} hw;
static struct Arc6502Bus bus, dotBus;  // for an instruction that reaches a dot
static struct ArcStream voices;
static uint8_t picture[256][SIDE];

// --- Time ---

static int64_t stepOf(bool isSlow) {
	return (int64_t) FAST * (isSlow ? 200 : 100) / arcCpuPercent;
}
static int64_t cycleOf(int64_t units) {  // how many have gone by then
	int64_t const step = stepOf(board.slow), past = units - board.at;
	return board.cycle + (past >= 0 ? past / step : -((step - 1 - past) / step));
}
static int64_t now(void) {               // of the access under way
	int64_t const cycle = board.cpu.clock - 1, turn = cycleOf(board.paceAt);
	int64_t const slower = cycle > turn ? cycle - turn : 0;
	return board.at + (cycle - slower - board.cycle) * stepOf(board.slow) + slower * stepOf(board.paceLine == SLOW_FROM);
}

static unsigned rowOf(unsigned line) {   // the board's count of a line as the picture's
	return board.turned ? (256 - line) & 0xFF : line;
}
static int64_t whenOf(unsigned line, int64_t from) {
	int64_t const at = (int64_t) rowOf(line) * LINE;
	return at <= from ? at + FRAME : at;
}

// --- Picture ---

static unsigned thirdOf(unsigned dot) {  // the byte that has the third bit of a dot
	return (dot & 0x0800) >> 1 | (~dot & 0x0800) >> 2 | (dot & 0x07F8) >> 2 | (dot & 0x1000) >> 12;
}

static void drawTo(unsigned last) {
	for (; board.row <= last; board.row++) {
		unsigned const line = board.turned ? (256 + 24 - board.row) & 0xFF : board.row;
		const uint8_t* const from = &board.ram[line * 64];
		const uint8_t* const third = line >= SLOW_FROM ? &board.ram[thirdOf(line << 8)] : NULL;
		uint8_t* const to = picture[board.row];
		for (unsigned x = 0; x < SIDE; x++) {
			unsigned const two = from[x / 4] >> (x & 3);
			to[x] = (uint8_t) ((two >> 2 & 4) | (two << 1 & 2) | (third ? third[x / 8 * 2] >> (x & 7) & 1 : 0));
		}
		if (board.row == 255) {
			break;
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	uint32_t colors[8];
	for (unsigned i = 0; i < 8; i++) {
		unsigned const c = board.colors[i];
		colors[i] = (c >> 3 & 1) * 0xFF0000 | (c >> 2 & 1) * 0xFF00 | (c >> 1 & 1) * 0xFF;
	}
	uint32_t* to = arcPicture;
	for (unsigned y = TOP; y < 256; y++) {
		for (unsigned x = 0; x < SIDE; x++) {
			*to++ = colors[picture[y][x]];
		}
	}
}

// --- Memory ---

static void soundTo(int64_t units) {
	if (hw.sounds) {
		pokeyTo(&board.pokey, &board.pokeySound, &hw.pokey, units / FAST, &voices);
	}
}

static uint8_t options(void) {
	return (uint8_t) *hw.option2;
}

static uint8_t otherRead(uint16_t at) {
	at &= 0x7FFF;
	switch (at >> 8) {
	case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
		if (!hw.sounds) {
			return at < 0x4100 ? options() : 0xFF;
		}
		soundTo(now());
		return pokeyBoardRead(&board.pokey, &hw.pokey, at & 15);
	case 0x48:
		if (board.ball) {
			unsigned const side = board.turned ? 2 : 0;
			return (uint8_t) ((*hw.track[side + 1] << 4 & 0xF0) | (*hw.track[side] & 0x0F));
		}
		return (uint8_t) *hw.in0;
	case 0x49: {
		unsigned const line = rowOf((unsigned) ((now() + TICK) / LINE) & 0xFF);
		return (uint8_t) ((*hw.in1 & ~hw.blank.mask) | ((line < 24) != hw.blank.low ? hw.blank.mask : 0));
	}
	case 0x4A: return (uint8_t) *hw.option1;
	default: return 0xFF;
	}
}

static void otherWrite(uint16_t at, uint8_t data) {
	at &= 0x7FFF;
	switch (at >> 8) {
	case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
		if (hw.sounds) {
			soundTo(now());
			pokeyBoardWrite(&board.pokey, &hw.pokey, at & 15, data);
		}
		break;
	case 0x48: board.ball = data & 1, board.turned = !(data & 0x40); break;
	case 0x49: board.dog = hw.isCombat ? WATCHDOG : board.dog; break;
	case 0x4B: board.colors[at & 7] = (uint8_t) ~data; break;
	case 0x4C: board.dog = hw.isCombat ? board.dog : WATCHDOG; break;
	case 0x4D: board.asks = 0; break;
	default: break;
	}
}

static uint8_t anyRead(uint16_t at) {
	at &= 0x7FFF;
	return at < 0x4000 ? board.ram[at] : at >= 0x5000 ? hw.rom[at] : otherRead(at);
}

static uint8_t dotRead(uint16_t at) {    // the first five accesses find the address, and the sixth is for the dot
	if (++hw.accesses != 6) {
		return anyRead(at);
	}
	uint8_t const two = board.ram[at >> 2] & (uint8_t) (0x11 << (at & 3));
	uint8_t data = (uint8_t) (0x3F | (two & 0xF0 ? 0x80 : 0) | (two & 0x0F ? 0x40 : 0));
	if (at >= 0xE000) {
		data &= board.ram[thirdOf(at)] >> (at & 7) & 1 ? 0xFF : 0xDF;
		board.cpu.clock++;
	}
	return data;
}

static void dotWrite(uint16_t at, uint8_t data) {
	if (++hw.accesses != 6) {
		if (at < 0x4000 || (at >= 0x8000 && at < 0xC000)) {
			board.ram[at & 0x3FFF] = data;
		} else {
			otherWrite(at, data);
		}
		return;
	}
	uint8_t const two = (uint8_t) ((data & 0x80 ? 0xF0 : 0) | (data & 0x40 ? 0x0F : 0)), keep = hw.masks[(at & 7) | 0x10];
	board.ram[at >> 2] = (uint8_t) ((board.ram[at >> 2] & keep) | (two & ~keep));
	if (at >= 0xE000) {
		uint8_t* const third = &board.ram[thirdOf(at)];
		uint8_t const kept = hw.masks[(at & 7) | 0x18];
		*third = (uint8_t) ((*third & kept) | ((data & 0x20 ? 0xFF : 0) & ~kept));
		board.cpu.clock++;
	}
}

// --- The board ---

static void one(void) {                  // an instruction, or an interrupt
	if (board.pin != board.asks) {
		board.pin = board.asks;
		board.cpu.cpu.irq = board.pin;
		if (board.pin) {
			arc6502Seen(&board.cpu);
		}
	}
	uint16_t const pc = board.cpu.cpu.pc & 0x7FFF;
	uint8_t const op = pc < 0x4000 ? board.ram[pc] : hw.rom[pc];
	hw.accesses = 0;
	arc6502Run(&board.cpu, !board.pin && (op & 0x1F) == 1 ? &dotBus : &bus, board.cpu.clock + 1);
}

static void reset(void) {
	arc6502Reset(&board.cpu, &bus);
	board.cpu.cpu.irq = 0;
	board.asks = board.pin = 0;
	board.dog = WATCHDOG;
}

static void stateLoaded(void) {
	arc6502Loaded(&board.cpu);
	board.cpu.event = NEVER;
	if (hw.sounds) {
		pokeyBoardLoaded(&board.pokey, &board.pokeySound);
	}
	board.cycle = board.cycle < -100000 || board.cycle > 100000 ? 0 : board.cycle, board.at = board.at < -FRAME || board.at > FRAME ? 0 : board.at;
	board.irqAt = board.irqAt < 0 || board.irqAt > FRAME ? 0 : board.irqAt, board.paceAt = board.paceAt < 0 || board.paceAt > FRAME ? 0 : board.paceAt;
	board.slow &= 1, board.asks &= 1, board.pin &= 1, board.ball &= 1, board.turned &= 1, board.late &= 1;
	board.paceLine = board.paceLine ? SLOW_FROM : 0;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

// suprmatk has a small board on top whose ROMs stand in for 64 bytes in many places
static void patchesPut(const uint8_t* from) {
	static const uint8_t places[64] = {      // 64ths of the program
		0xF3, 0x51, 0x6C, 0x5D, 0x80, 0x95, 0xD4, 0xC4, 0xE0, 0x56, 0x4E, 0xA4, 0xB8, 0xB3, 0xF7, 0x6E, 0x40, 0xC9, 0xC1, 0x8B, 0xA1, 0xFB, 0xF5, 0x9B,
		0xCB, 0xC2, 0xF4, 0x7C, 0x57, 0x6A, 0x82, 0xC5, 0xC0, 0x84, 0x50, 0x6F, 0xF8, 0xC7, 0x81, 0xB9, 0x60, 0xF6, 0xEA, 0x4F, 0x85, 0x9C, 0xCA, 0xFC,
		0x52, 0xC3, 0xFE, 0x5E, 0x9A, 0xC8, 0xF9, 0xEB, 0x8C, 0xC6, 0xFA, 0x8A, 0xFD, 0x9D, 0xD3, 0xFF,
	};
	for (unsigned i = 0; i < 64; i++) {
		memcpy(&hw.rom[(places[i] + 0x100u) * 0x40 & 0x7FFF], from + i * 0x40, 0x40);
	}
}

static void multiPut(const uint8_t* from) {  // missilem's ROM has its lines crossed
	for (unsigned i = 0; i < 0x10000; i++) {
		unsigned at = i;
		at ^= ~at >> 1 & 0x400;
		at ^= ~at >> 4 & 0x100;
		at ^= at >> 7 & 0x100;
		if (at < 0x8000) {
			static const uint8_t lines[16] = { 11, 10, 12, 13, 14, 6, 4, 1, 5, 7, 9, 8, 0, 3, 2, 15 }, bits[8] = { 0, 7, 1, 6, 5, 4, 2, 3 };
			unsigned place = 0, data = 0;
			for (unsigned n = 0; n < 16; n++) {
				place |= (i >> lines[n] & 1) << n;
			}
			for (unsigned n = 0; n < 8; n++) {
				data |= (from[place] >> bits[n] & 1u) << n;
			}
			hw.rom[at] = (uint8_t) data;
		}
	}
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory *const rom = arcMemory("maincpu"), *const masks = arcMemory("proms"), *const multi = arcMemory("user1");
	const char* const init = arcGame.set->init;
	if (!rom || rom->size < 0x8000 || !masks || masks->size < 0x20 || (!strcmp(init, "suprmatk") && rom->size < 0x9000)
			|| (!strcmp(init, "missilem") && (!multi || multi->size < 0x10000))) {
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	}
	memcpy(hw.rom, rom->data, sizeof(hw.rom));
	if (!strcmp(init, "suprmatk")) {
		patchesPut(rom->data + 0x8000);
	} else if (!strcmp(init, "missilem")) {
		multiPut(multi->data);
	}
	hw.sounds = !strcmp(arcGame.set->machine, "missile"), hw.isCombat = !strcmp(arcGame.set->machine, "missileb");
	hw.masks = masks->data;
	hw.in0 = arcPort("IN0"), hw.in1 = arcPort("IN1"), hw.option1 = arcPort("R10"), hw.option2 = arcPort("R8");
	hw.track[0] = arcPort("TRACK0_X"), hw.track[1] = arcPort("TRACK0_Y"), hw.track[2] = arcPort("TRACK1_X"), hw.track[3] = arcPort("TRACK1_Y");
	arcPortLines("IN1", &hw.blank, 1);
	arcOutput.aspect = 4.0 / 3.0;
	arcOutput.width = SIDE, arcOutput.height = 256 - TOP;
	arcOutput.frameRate = 10000000.0 * TICK / FRAME;
	arcOutput.soundRate = SAMPLES * arcOutput.frameRate;
	pokeyWire(&hw.pokey, POKEY_PULLED, 10e3, 0.1e-6, 5.0, 1250000);
	hw.pokey.all = options;
	hw.pokey.coupled = true;

	memset(&bus, 0, sizeof(bus)), memset(&dotBus, 0, sizeof(dotBus));
	bus.kind = dotBus.kind = ARC_6502;
	bus.readOther = otherRead, bus.writeOther = otherWrite;
	dotBus.readOther = dotRead, dotBus.writeOther = dotWrite;
	for (unsigned at = 0; at < 0x10000; at += 0x8000) {
		arc6502Map(&bus, at, at + 0x3FFF, board.ram, board.ram);
		arc6502Map(&bus, at + 0x5000, at + 0x7FFF, hw.rom + 0x5000, NULL);
	}

	arcWork = (struct ArcWork) { board.ram, sizeof(board.ram), 0 };
	arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	if (hw.sounds) {
		arcStreamPart(&voices);
	}
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.cpu.event = NEVER;
	if (hw.sounds) {
		pokeyPower(&board.pokey, &board.pokeySound);
		arcStreamSet(&voices, 1250000.0 / POKEY_SAMPLE, arcOutput.soundRate, 32768.0 / POKEY_FULL);
	}
	arc6502Power(&board.cpu, &bus);
	board.cpu.event = NEVER;
	reset();
	for (unsigned i = 0; i < 8; i++) {     // (as MAME's colors are before they are set)
		board.colors[i] = (uint8_t) ((i & 1) << 3 | (i >> 1 & 1) << 2 | (i >> 2 & 1) << 1);
	}
	board.irqAt = board.paceAt = FRAME;
	board.late = arcMameLike;
}

static void frame(void) {
	if (!board.late && board.dog && !--board.dog) {
		reset();
	}
	board.row = TOP;
	for (;;) {
		int64_t const event = board.irqAt < board.paceAt ? board.irqAt : board.paceAt;
		int64_t const until = cycleOf(event < FRAME ? event : FRAME);
		while (board.cpu.clock < until) {
			one();
		}
		if (event >= FRAME) {
			break;
		}
		if (board.paceAt == event) {
			board.at += (until - board.cycle) * stepOf(board.slow), board.cycle = until;
			board.slow = board.paceLine == SLOW_FROM;
			board.paceLine ^= SLOW_FROM;
			board.paceAt = whenOf(board.paceLine, event);
		} else {
			board.asks = !(board.irqLine >> 5 & 1);
			drawTo(rowOf(board.irqLine));
			pokeySlice(event / FAST);
			board.irqLine = (uint8_t) (board.turned ? (board.irqLine - 32) | 0x10 : (board.irqLine + 32) & ~0x10);
			board.irqAt = whenOf(board.irqLine, event);
		}
	}
	drawTo(255);
	show();

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	if (hw.sounds) {
		soundTo(FRAME);
		arcStreamMix(&voices, sums, SAMPLES);
		pokeyBoardFrame(&board.pokeySound, FRAME / FAST);
	}
	arcSoundFinish(sums, SAMPLES);

	int64_t const cycles = cycleOf(FRAME);
	board.at += (cycles - board.cycle) * stepOf(board.slow) - FRAME, board.cycle = 0;
	arc6502Frame(&board.cpu, cycles);
	board.irqAt -= FRAME, board.paceAt -= FRAME;
	board.late = 0;
}

static void mode(void) {
}

const struct ArcBoard missileBoard = { "Atari's board that draws in its RAM", load, unload, power, frame, mode };
