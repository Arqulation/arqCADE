/* Copyright (c) Chris Hardy, Juergen Buchmueller
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/warpwarp.cpp, warpwarp_v.cpp, geebee.cpp and warpwarp_a.cpp (BSD-3-Clause). */

// Namco's first boards of 1978 to 1981: an 8080, a map of characters in two shades, later in 256 colors, a ball that is drawn over it, and simple logic
// for the sounds: a counter's lines or a shift register's noise, dying away as a capacitor empties.

#include "blank.h"
#include "warpwarp.h"
#include "../cpu8080.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	TICKS = 6144000, LINE = 384, FRAME = LINE * 264, WIDTH = 272, HEIGHT = 224,  // ticks: dots. The picture's blank comes first
	SOUNDS = 792, PATIENCE = 182,                                              // three seconds
	RAM = 0x400, MAP = 0x800, COLUMNS = 34, LOUDEST = 0x7FFF,
	OLD_RATE = 8000, NEW_RATE = 192000, STEPS = 4,                             // the counters' beats, and how many of the later one's are a sample
};

static struct {
	struct Arc8080 cpu;
	struct ArcClock clock, beatClock;
	int64_t beats;             // how far the sounds have been made this frame
	int32_t level[2], falls[2];  // of the sound and the music, in 2^-16, and what it loses with a beat
	int32_t carry, slowCarry, sum;
	uint32_t count, musicCount;
	uint16_t noise;
	uint8_t have;
	uint8_t latch, music[2], high[2];  // high: the outputs
	uint8_t ram[RAM], map[MAP];
	uint8_t ballX, ballY, ball, line, shade, turned, kicked, quiet, late;
	uint8_t spare[3];
} board;
static struct {
	bool colored, sticks;
	uint16_t io;
	unsigned wide, tall;       // the ball
	const uint8_t *rom, *dots;
	uint32_t dotsSize;
	const uint32_t *in[4], *paddle[2];
	uint32_t colors[256][2], ballColor;
	int16_t decay[LOUDEST + 1];
} hw;
static struct Arc8080Bus bus;
static struct ArcStream sounds;

static uint64_t now(void) {
	return arcTicks(&board.clock, board.cpu.clock);
}

// --- Picture: as it is at the blank ---

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	for (unsigned y = 0; y < HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			unsigned const u = board.turned ? WIDTH - 1 - x : x, v = board.turned ? HEIGHT - 1 - y : y;
			unsigned const row = v / 8 + 2, column = u / 8 - 1;         // (the first column is number -1)
			unsigned const at = column & 0x20 ? row + (column & 1) * 32 : row * 32 + column, code = board.map[at];
			uint8_t const dots = hw.dots[(code * 8 + (v & 7)) % hw.dotsSize];
			arcPicture[y * WIDTH + x] = hw.colors[hw.colored ? board.map[at + 0x400] : board.shade | (code & 0x80) >> 6][dots >> (7 - (u & 7)) & 1];
		}
	}
	int const left = 264 - board.ballX - (int) hw.wide, top = 240 - board.ballY - (int) hw.tall;
	for (int y = top; board.ball && y < top + (int) hw.tall; y++) {
		for (int x = left; x < left + (int) hw.wide; x++) {
			if (x >= 0 && x < WIDTH && y >= 0 && y < HEIGHT) {
				arcPicture[y * WIDTH + x] = hw.ballColor;
			}
		}
	}
}

// --- Sound ---

static int32_t loud(unsigned which) {
	return hw.decay[board.level[which] >> 16];
}

static void fade(unsigned which) {
	board.level[which] = board.level[which] > board.falls[which] ? board.level[which] - board.falls[which] : 0;
}

static void slowBeat(void) {               // 8,000 a second: every other line of the picture
	unsigned const n = ++board.count;
	if ((n & 3) == 2) {
		board.noise = (uint16_t) (board.noise << 1 | ((board.noise & 1) == (board.noise >> 10 & 1)));
	}
	static const struct { uint8_t line, second; } ways[7] = { { 4, 0 }, { 8, 0 }, { 16, 0 }, { 32, 0 }, { 1, 16 }, { 2, 32 }, { 4, 64 } };
	unsigned const way = board.latch & 7;
	board.high[0] = way == 7 ? board.noise >> 15 : ways[way].second ? !(n & ways[way].line) && !(n & ways[way].second) : (n & ways[way].line) != 0;
}

static void soundTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.beatClock, ticks);
	for (; board.beats < until; board.beats++) {
		if (!hw.colored) {
			int32_t const out = board.high[0] ? loud(0) : 0;
			arcStreamAdd(&sounds, out, out);
			fade(0);
			slowBeat();
			continue;
		}
		board.sum += (board.high[0] ? loud(0) : 0) + (board.high[1] ? loud(1) : 0);
		if (++board.have == STEPS) {
			arcStreamAdd(&sounds, board.sum / STEPS, board.sum / STEPS);
			board.sum = 0, board.have = 0;
		}
		fade(0), fade(1);
		board.carry -= NEW_RATE / (4 * (64 - board.music[0]));
		if (board.carry < 0) {
			board.carry += NEW_RATE;
			unsigned const n = ++board.musicCount;
			board.high[1] = (n & ~board.music[1] & 15) || (board.music[1] & 32 && board.noise & 0x8000);
		}
		board.slowCarry -= OLD_RATE;
		if (board.slowCarry < 0) {
			board.slowCarry += NEW_RATE;
			slowBeat();
		}
	}
}

// How many of its 32,767 steps a level loses with a beat: it is silent after .14 or .29 seconds, in the later boards .96 or 1.92, their music 3.00
static void soundWrite(uint8_t data) {
	soundTo(now());
	board.latch = data & 15, board.level[0] = LOUDEST << 16, board.noise = 0;
	board.falls[0] = hw.colored ? data & 8 ? 11669 : 5835 : data & 8 ? 1909485 : 923728;
}

static void musicWrite(unsigned which, uint8_t data) {
	soundTo(now());
	board.music[which] = data & 0x3F;
	if (which) {
		board.level[1] = LOUDEST << 16, board.falls[1] = data & 0x10 ? 11669 : 3724;
	}
}

// --- The processor ---

static uint8_t stick(uint8_t moves) {      // they stand for a paddle at one of its places
	if (hw.colored) {
		return moves & 1 ? 0x0F : moves & 2 ? 0x3F : moves & 4 ? 0x6F : moves & 8 ? 0x9F : 0xFF;
	}
	return moves & 2 ? 0x9F : moves & 1 ? 0x0F : 0x60;
}

static uint8_t paddle(void) {
	uint8_t const is = (uint8_t) *hw.paddle[board.turned];
	return hw.sticks ? stick(is) : is;
}

static uint8_t oldIn(unsigned which) {
	return (which & 3) == 3 ? paddle() : (uint8_t) *hw.in[which & 3];
}

static void ballWrite(unsigned which, uint8_t data) {
	switch (which & 3) {
	case 0: board.ballX = data; break;
	case 1: board.ballY = data; break;
	case 2:
		if (hw.colored) {
			soundWrite(data);
		}
		break;
	default:
		if (hw.colored) {
			board.kicked = 1, board.quiet = 0;
		} else {
			soundWrite(data);
		}
		break;
	}
}

static void latchWrite(unsigned which, uint8_t on) {
	switch (which & 7) {
	case 4:
		if (strcmp(arcGame.set->machine, "geebeeb")) {
			arcCoinLocks(~0u, on ? 0 : ~0u);
		}
		break;
	case 5: board.shade = on; break;
	case 6:
		board.ball = on;
		if (!on) {
			board.cpu.irq = 0;
		}
		break;
	case 7: board.turned = on; break;
	default: break;
	}
}

static uint8_t readOther(uint16_t at) {
	if (!hw.colored) {
		return at >= 0x5000 && at < 0x5400 ? oldIn(at) : 0;
	}
	switch (at - hw.io) {      // a switch at a time, or the whole paddle
	case 0x00 ... 0x0F: return *hw.in[0] >> (at & 7) & 1;
	case 0x10 ... 0x1F: return paddle();
	case 0x20 ... 0x2F: return *hw.in[1] >> (at & 7) & 1;
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (!hw.colored) {
		if (at >= 0x6000 && at < 0x7000) {
			ballWrite(at, data);
		} else if (at >= 0x7000 && at < 0x8000) {
			latchWrite(at, data & 1);
		}
		return;
	}
	switch (at - hw.io) {
	case 0x00 ... 0x0F: ballWrite(at, data); break;
	case 0x10 ... 0x1F: musicWrite(0, data); break;
	case 0x20 ... 0x2F: musicWrite(1, data); break;
	case 0x30 ... 0x3F: latchWrite(at, data & 1); break;
	default: break;
	}
}

static uint8_t portIn(uint8_t port) {
	return !hw.colored && port >= 0x50 && port < 0x54 ? oldIn(port) : 0;
}

static void portOut(uint8_t port, uint8_t data) {
	if (!hw.colored && port >= 0x60 && port < 0x80) {
		writeOther((uint16_t) (port << 8 | port), data);
	}
}

// --- The board ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) TICKS / 3 * arcCpuPercent / 100, board.clock.base = TICKS;
	board.beatClock.hertz = hw.colored ? NEW_RATE : OLD_RATE, board.beatClock.base = TICKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base, board.beatClock.rest %= board.beatClock.base;
	arc8080Loaded(&board.cpu);
	arcStreamLoaded(&sounds);
	board.beats = 0;
	for (unsigned i = 0; i < 2; i++) {
		board.level[i] = board.level[i] < 0 ? 0 : board.level[i], board.falls[i] = board.falls[i] < 0 ? 0 : board.falls[i];
		board.music[i] &= 0x3F, board.high[i] &= 1;
	}
	board.carry = board.carry < 0 || board.carry >= NEW_RATE ? 0 : board.carry, board.slowCarry = board.slowCarry < 0 || board.slowCarry >= NEW_RATE ? 0 : board.slowCarry;
	board.have &= STEPS - 1, board.latch &= 15, board.shade &= 1, board.turned &= 1, board.ball &= 1, board.kicked &= 1, board.late &= 1;
	board.sum = board.sum < 0 || board.sum > STEPS * 2 * LOUDEST ? 0 : board.sum;
}

static void unload(void) {
}

static void colorsMake(void) {
	const char* const machine = arcGame.set->machine;
	uint32_t const white = 0xFFFFFF;
	memset(hw.colors, 0, sizeof(hw.colors));
	if (hw.colored) {
		struct ArcWire const wires[3] = { { 3, { 1600, 820, 390 }, 150, 0 }, { 2, { 820, 390 }, 150, 0 }, { 1, { 220 }, 150, 0 } };
		uint8_t levels[3][256];
		arcWires(wires, 3, levels);
		for (unsigned i = 0; i < 256; i++) {
			hw.colors[i][1] = (uint32_t) levels[0][i & 7] << 16 | (uint32_t) levels[0][i >> 3 & 7] << 8 | levels[1][i >> 6];
		}
		hw.ballColor = levels[2][1] * 0x010101u;
	} else if (!strcmp(machine, "kaitei")) { // cyan and green on a color monitor
		const uint32_t* const monitor = arcPort("CONFIG");
		bool const color = !monitor || *monitor & 1;
		hw.colors[0][1] = hw.colors[1][0] = color ? 0x00FFFF : white, hw.colors[2][1] = hw.colors[3][0] = color ? 0x00FF00 : white;
		hw.ballColor = color ? 0xFF0000 : white;
	} else if (!strcmp(machine, "sos")) {
		hw.colors[0][0] = hw.colors[1][1] = hw.colors[2][0] = hw.colors[3][1] = hw.ballColor = white;
	} else {                                 // codes from 80h on are darker, unless there is a larger ROM
		uint32_t const darker = strcmp(machine, "navarone") ? 0x7F7F7F : white;
		hw.colors[0][1] = hw.colors[1][0] = hw.ballColor = white, hw.colors[2][1] = hw.colors[3][0] = darker;
	}
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const dots = arcMemory("gfx1");
	static const char* const tags[2][4] = { { "SW0", "SW1", "DSW2", "IN1" }, { "IN0", "DSW1", "IN0", "IN0" } };
	int16_t* const decay = hw.decay;
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x4000 || !dots || dots->size < 0x800) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	bool const last = !strcmp(set->machine, "warpwarp");
	hw.colored = last || !strcmp(set->machine, "bombbee"), hw.io = last ? 0xC000 : 0x6000;
	hw.sticks = strcmp(set->init, "geebee") && strcmp(set->init, "bombbee") && strcmp(set->init, "kaitei");
	hw.wide = strncmp(set->machine, "kaitei", 6) ? 4 : 1, hw.tall = hw.wide == 1 ? 16 : strcmp(set->machine, "sos") ? 4 : 2;
	hw.rom = program->data, hw.dots = dots->data, hw.dotsSize = 0x800;
	for (unsigned i = 0; i < 4; i++) {
		hw.in[i] = arcPort(tags[hw.colored][i]);
	}
	hw.paddle[0] = arcPort(hw.colored ? "VOLIN1" : "IN1"), hw.paddle[1] = arcPort(hw.colored ? "VOLIN2" : "IN2");
	uint64_t level = (uint64_t) LOUDEST << 32;
	for (unsigned i = 0; i <= LOUDEST; i++) { // each step is e^(-1/4096) of the one before
		decay[LOUDEST - i] = (int16_t) (level >> 32);
		level = (level >> 16) * (281406265621845 >> 16) >> 16;
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut;
	arc8080Map(&bus, 0x0000, last ? 0x3FFF : 0x1FFF, hw.rom, NULL);
	if (hw.colored) {
		arc8080Map(&bus, last ? 0x8000 : 0x2000, last ? 0x83FF : 0x23FF, board.ram, board.ram);
		arc8080Map(&bus, 0x4000, 0x47FF, board.map, board.map);
		arc8080Map(&bus, 0x4800, 0x4FFF, hw.dots, NULL);
	} else {
		arc8080Map(&bus, 0x2000, 0x23FF, board.map, board.map);
		arc8080Map(&bus, 0x2400, 0x27FF, board.map, board.map);
		arc8080Map(&bus, 0x3000, 0x37FF, hw.dots, NULL);
		arc8080Map(&bus, 0x4000, 0x40FF, board.ram, board.ram);
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) TICKS / FRAME, arcOutput.soundRate = SOUNDS * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.ram, hw.colored ? RAM : 0x100, last ? 0x8000 : hw.colored ? 0x2000 : 0x4000 };
	arcWatched[0] = (struct ArcWork) { board.ram, RAM, arcWork.address };
	arcWatched[1] = (struct ArcWork) { board.map, MAP, hw.colored ? 0x4000 : 0x2000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&sounds);
	return true;
}

static void reset(void) {                  // its memories stay as they are
	arc8080Reset(&board.cpu);
	board.quiet = 0;
	for (unsigned i = 0; i < 8; i++) {
		latchWrite(i, 0);
	}
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	colorsMake();
	arc8080Power(&board.cpu);
	arcStreamSet(&sounds, hw.colored ? (double) NEW_RATE / STEPS : OLD_RATE, arcOutput.soundRate, hw.colored ? 0.5 : 1.0);
	reset();
	board.late = arcMameLike;              // (MAME's screens start at a blank that nobody is told of)
}

static void frame(void) {
	clocksSet();
	if (!board.late) {
		if (board.kicked && ++board.quiet >= PATIENCE) {
			reset();
		}
		board.cpu.irq |= board.ball;
	}
	board.late = 0;
	int64_t const cycles = arcCycles(&board.clock, FRAME);
	arc8080Run(&board.cpu, &bus, blankCycles(&board.clock, FRAME, TICKS));
	soundTo(FRAME);
	show();

	static int32_t sums[2 * SOUNDS];
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&sounds, sums, SOUNDS);
	arcSoundFinish(sums, SOUNDS);
	arcClockFrame(&board.clock, FRAME);
	board.beats -= arcClockFrame(&board.beatClock, FRAME);
	arc8080Frame(&board.cpu, cycles);
}

static void mode(void) {
}

const struct ArcBoard warpwarpBoard = { "Namco's first boards, of 1978 to 1981", load, unload, power, frame, mode };
