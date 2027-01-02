/* Copyright (c) Mike Coates
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's exidy/circus.cpp, exidy/circus_a.cpp and exidy/circus_v.cpp (BSD-3-Clause). */

// Exidy's black and white boards of 1977 to 1979: a 6502, one map of 32 x 32 characters, lines that a PROM draws, and one moving object. On most of them the
// object calls the processor at the line where it first touches something. The music is a wire that the program moves; the other sounds are recordings.

#include "blank.h"
#include "circus.h"
#include "../cpu6502.h"
#include "../discrete/discrete.h"
#include "../samples.h"

#include <stdio.h>
#include <string.h>

enum {
	DOTS = 5644500, MAIN_HERTZ = 705562, LINE = 336, LINES = 280, FRAME = LINE * LINES, BLANK_LINES = 24,  // a frame begins with the blank
	WIDTH = 248, HEIGHT = 256, RAM = 0x200, MAP = 0x400, SOUNDS = 800,
};
enum Kind { CIRCUS, TRAPEZE, RIPCORD, CRASH, ROBOT };
enum { MUSIC = NODE_01, BEEPER = NODE_02 };
enum { NOTHING = -1, BEEP = -2 };

static struct {
	struct Arc6502 cpu;
	struct ArcClock clock;
	struct ArcSamples recorded;
	uint8_t ram[RAM], map[MAP];
	uint8_t objectX, objectY, object;       // as MAME counts them: the first one is the line, the other the column, both from the far end
	uint8_t late, muted;
	uint8_t spare[3];
} board;
static struct {
	enum Kind kind;
	bool calls;                             // the object calls the processor
	unsigned side, objects;                 // the object's height and width, and how many pictures it has
	const uint8_t *chars, *pictures;
	const uint32_t *in, *switches, *paddle;
	uint32_t blankBit;
	bool blankLow;
	int64_t visible;                        // the cycle at which the blank ends
	const int8_t* cues;                     // what the 8 numbers of the sound latch start
	struct ArcStream* circuit;
	uint8_t lines[HEIGHT][WIDTH];
} hw;
static struct Arc6502Bus bus;
static struct ArcStream recordings;

// --- Sound ---

DISCRETE_SOUND_START(circusCircuit)
	DISCRETE_INPUTX_NOT(MUSIC, 20000, 0, 1)
	DISCRETE_CRFILTER(NODE_10, MUSIC, RES_K(50), CAP_U(.1))
	DISCRETE_OUTPUT(NODE_10, 1)
DISCRETE_SOUND_END

DISCRETE_SOUND_START(robotCircuit)
	DISCRETE_INPUTX_LOGIC(MUSIC, 30000, 0, 0)
	DISCRETE_RCFILTER(NODE_20, MUSIC, RES_K(10), CAP_U(.47))
	DISCRETE_CRFILTER(NODE_10, NODE_20, RES_K(10) + RES_K(22), CAP_U(.1))
	DISCRETE_OUTPUT(NODE_10, 1)
DISCRETE_SOUND_END

static const discrete_mixer_desc crashMixer = { DISC_MIXER_IS_RESISTOR, { RES_K(22), RES_K(5) }, { 0 }, { CAP_U(.1), CAP_U(.1) }, 0, RES_K(100), 0, CAP_U(.1), 0, 10000 };
static const discrete_555_desc crashOnce = { DISC_555_OUT_SQW | DISC_555_OUT_DC | DISC_555_TRIGGER_IS_LOGIC, 5, DEFAULT_555_VALUES };
static const discrete_555_desc crashTone = { DISC_555_OUT_SQW | DISC_555_OUT_DC, 5, DEFAULT_555_VALUES };
DISCRETE_SOUND_START(crashCircuit)
	DISCRETE_INPUT_LOGIC(MUSIC)
	DISCRETE_INPUT_PULSE(BEEPER, 1)
	DISCRETE_ADJUSTMENT(NODE_10, 0, 5.0 * RES_K(100) / (RES_K(47 + 100)) - 0.5, DISC_LINADJ, 90)  // R63, the music's trimmer
	DISCRETE_ADJUSTMENT(NODE_11, 0, 1, DISC_LINADJ, 40)                                               // R39, the beeper's
	DISCRETE_MULTADD(NODE_20, MUSIC, NODE_10, 0.5)
	DISCRETE_555_MSTABLE(NODE_30, 1, BEEPER, RES_K(22), CAP_U(.47), &crashOnce)
	DISCRETE_555_ASTABLE(NODE_31, NODE_30, RES_K(4.7), RES_K(4.7), CAP_U(.1), &crashTone)
	DISCRETE_MULTIPLY(NODE_21, NODE_31, NODE_11)
	DISCRETE_MIXER2(NODE_90, 1, NODE_20, NODE_21, &crashMixer)
	DISCRETE_OUTPUT(NODE_90, 1)
DISCRETE_SOUND_END

static int64_t now(void) {                      // of the access that the processor makes
	return board.cpu.clock > 0 ? board.cpu.clock - 1 : 0;
}

static void tell(int node, unsigned data) {
	arcDiscreteWrite(arcTicks(&board.clock, (uint64_t) now()), node, data);
}

static void soundWrite(uint8_t data) {
	if (hw.kind == ROBOT) {
		static const uint8_t bits[5] = { 0x40, 0x20, 0x10, 0x02, 0x01 };
		for (unsigned i = 0; i < sizeof(bits); i++) {
			if (data & bits[i]) {
				arcSampleStart(&board.recorded, i, i, false);
			}
		}
		tell(MUSIC, data >> 3 & 1);
		return;
	}
	unsigned const number = data >> 4 & 7;
	int const cue = hw.cues[number];
	if (number < 2) {
		tell(MUSIC, number);
	} else if (cue == BEEP) {
		tell(BEEPER, 0);
	} else if (cue != NOTHING) {
		arcSampleStart(&board.recorded, (unsigned) cue, (unsigned) cue, false);
	}
}

// --- The processor's bus ---

static uint8_t readOther(uint16_t at) {
	switch (at >> 12) {
	case 0xA: case 0xB: return (uint8_t) *hw.in;
	case 0xC: return (uint8_t) ((*hw.switches & ~hw.blankBit) | ((now() < hw.visible) != hw.blankLow ? hw.blankBit : 0));
	case 0xD:
		board.cpu.cpu.irq = 0;
		return (uint8_t) *hw.paddle;
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	switch (at >> 12) {
	case 2: board.objectX = data; break;
	case 3: board.objectY = data; break;
	case 8: case 9:
		soundWrite(data);
		board.muted = data >> 7;                // (the amplifier is off)
		board.object = data;
		break;
	default: break;
	}
}

// --- The picture ---

static void lineSet(unsigned x1, unsigned y1, unsigned x2, unsigned y2, unsigned step) {
	unsigned const length = x1 == x2 ? y2 - y1 : x2 - x1;
	for (unsigned i = 0; i <= length; i += step) {
		unsigned const x = x1 == x2 ? x1 : x2 - i, y = x1 == x2 ? y2 - i : y1;
		if (x < WIDTH && y < HEIGHT) {
			hw.lines[y][x] = 1;
		}
	}
}

static void boxSet(unsigned x, unsigned y) {    // for the score of a frame of bowling
	lineSet(x, y, x + 24, y, 1);
	lineSet(x, y + 26, x + 24, y + 26, 1);
	lineSet(x, y, x, y + 26, 1);
	lineSet(x + 24, y, x + 24, y + 26, 1);
	lineSet(x + 8, y + 10, x + 24, y + 10, 1);
	lineSet(x + 8, y, x + 8, y + 10, 1);
	lineSet(x + 16, y, x + 16, y + 10, 1);
}

static void linesSet(void) {
	switch (hw.kind) {
	case CIRCUS:
		lineSet(0, 16, 255, 16, 1);
		lineSet(0, 248, 255, 248, 2);
		lineSet(0, 16, 0, 255, 1);
		lineSet(247, 16, 247, 255, 1);
		for (unsigned y = 136; y <= 192; y += 56) {
			lineSet(0, y, 17, y, 1);
			lineSet(231, y, 248, y, 1);
		}
		break;
	case RIPCORD:
		lineSet(0, 16, 255, 16, 1);
		lineSet(0, 16, 0, 255, 1);
		lineSet(247, 16, 247, 255, 1);
		break;
	case ROBOT:
		for (unsigned side = 0; side <= 152; side += 152) {
			for (unsigned x = 15; x <= 63; x += 24) {
				for (unsigned y = 31; y <= 95; y += 32) {
					boxSet(side + x, y);
				}
			}
			boxSet(side + 39, 127);
			lineSet(side + 39, 137, side + 47, 137, 1);
		}
		lineSet(103, 17, 103, 205, 1);
		lineSet(111, 17, 111, 203, 2);
		lineSet(152, 17, 152, 205, 1);
		lineSet(144, 17, 144, 203, 2);
		break;
	default: break;
	}
}

static bool rowDraw(unsigned y) {               // whether the object touches something there
	uint8_t dots[WIDTH];
	const uint8_t* const map = board.map + (y >> 3) * 32;
	for (unsigned x = 0; x < WIDTH; x++) {
		dots[x] = (hw.chars[map[x >> 3] * 8 + (y & 7)] >> (7 - (x & 7)) & 1) | hw.lines[y][x];
	}
	bool touches = false;
	uint8_t const row = (uint8_t) (y + 1 + board.objectX + hw.side);
	if (row < hw.side) {
		const uint8_t* const picture = hw.pictures + (board.object % hw.objects) * 32 + row;
		for (unsigned i = 0; i < hw.side; i++) {
			uint8_t const x = (uint8_t) (i - board.objectY - hw.side);
			if (x < WIDTH && picture[i >> 3 << 4] >> (7 - (i & 7)) & 1) {
				touches |= dots[x];
				dots[x] = 1;
			}
		}
	}
	for (unsigned x = 0; x < WIDTH; x++) {
		arcPicture[y * WIDTH + x] = dots[x] ? 0xFFFFFF : 0;
	}
	return touches;
}

// --- The board ---

static void clockSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = DOTS;
}

static void stateLoaded(void) {
	clockSet();
	board.clock.rest %= board.clock.base;
	arc6502Loaded(&board.cpu);
	board.cpu.event = INT64_MAX;
	arcStreamLoaded(&recordings);
	board.late &= 1, board.muted &= 1;
}

static void unload(void) {
	arcSamplesFree();
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const program = arcMemory("maincpu"), *const chars = arcMemory("gfx1"), *const pictures = arcMemory("gfx2");
	const char* const machine = arcGame.set->machine;
	memset(&hw, 0, sizeof(hw));
	hw.kind = !strcmp(machine, "ripcord") ? RIPCORD : !strcmp(machine, "crash") ? CRASH : !strcmp(machine, "robotbwl") ? ROBOT
		: !strcmp(arcGame.wiredAs->name, "trapeze") ? TRAPEZE : CIRCUS;
	hw.side = hw.kind == ROBOT ? 8 : 16, hw.objects = hw.kind == ROBOT ? 1 : 16;
	if (!program || program->size < 0x1000 || !chars || chars->size < 0x800 || !pictures || pictures->size < (hw.kind == ROBOT ? 8 : 0x200)) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	hw.calls = hw.kind < CRASH;
	hw.chars = chars->data, hw.pictures = pictures->data;
	hw.in = arcPort("INPUTS"), hw.switches = arcPort("DSW"), hw.paddle = arcPort("PADDLE");
	struct ArcPortLine line;
	if (arcPortLines("DSW", &line, 1)) {
		hw.blankBit = line.mask, hw.blankLow = line.low;
	}
	linesSet();

	static const struct { const char *pack, *names[6]; int8_t cues[8]; const struct ArcNodeEntry* circuit; double gain; } sounds[] = {
		[CIRCUS] = { "circus", { "pop", "miss", "bounce" }, { NOTHING, NOTHING, 0, NOTHING, 1, NOTHING, 2, NOTHING }, circusCircuit, 0.5 },
		[RIPCORD] = { "ripcord", { "splash", "scream", "chute", "whistle" }, { NOTHING, NOTHING, 0, NOTHING, 1, NOTHING, 2, 3 }, circusCircuit, 0.5 },
		[CRASH] = { "crash", { "crash" }, { NOTHING, NOTHING, 0, BEEP, NOTHING, BEEP, NOTHING, NOTHING }, crashCircuit, 0.8 },
		[ROBOT] = { "robotbwl", { "hit", "roll", "balldrop", "demerit", "reward" }, { 0 }, robotCircuit, 1.0 },
	};
	unsigned const n = hw.kind == TRAPEZE ? CIRCUS : hw.kind;
	hw.cues = sounds[n].cues;
	arcSamplesLoad(sounds[n].pack, sounds[n].names, problem, size);

	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_6502, bus.readOther = readOther, bus.writeOther = writeOther;
	for (unsigned at = 0; at < 0x1000; at += RAM) {
		arc6502Map(&bus, at, at + RAM - 1, board.ram, board.ram);
	}
	for (unsigned at = 0x4000; at < 0x6000; at += MAP) {
		arc6502Map(&bus, at, at + MAP - 1, board.map, board.map);
	}
	arc6502Map(&bus, 0x1000, 0x1FFF, program->data, NULL);
	arc6502Map(&bus, 0xE000, 0xEFFF, program->data, NULL);
	arc6502Map(&bus, 0xF000, 0xFFFF, program->data, NULL);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) DOTS / FRAME, arcOutput.soundRate = SOUNDS * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.ram, RAM, 0x0000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.map, MAP, 0x4000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&recordings);
	if (!arcDiscreteLoad(sounds[n].circuit, DOTS, NULL, problem, size)) {
		return false;
	}
	hw.circuit = arcDiscreteOutput(0, arcOutput.soundRate, sounds[n].gain);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	for (unsigned i = 1; i < RAM; i += 2) {
		board.ram[i] = 0xF0;                                // (what its chips start with, as far as anybody can tell)
	}
	clockSet();
	arc6502Power(&board.cpu, &bus);
	board.cpu.event = INT64_MAX;
	arcSamplesPower(&board.recorded);
	arcDiscretePower();
	arcStreamSet(&recordings, arcOutput.soundRate, arcOutput.soundRate, 0.8);
	board.late = arcMameLike;                               // (MAME's screens start at a blank that nobody is told of)
}

static void call(void) {
	board.cpu.cpu.irq = 1;
	arc6502Seen(&board.cpu);
}

static void frame(void) {
	if (hw.kind == CRASH && !board.late) {
		call();
	}
	board.late = 0;
	hw.visible = blankCycles(&board.clock, BLANK_LINES * LINE, DOTS);
	if (hw.calls) {
		for (unsigned y = 0; y < HEIGHT; y++) {
			arc6502Run(&board.cpu, &bus, blankCycles(&board.clock, (BLANK_LINES + y) * LINE, DOTS));
			if (rowDraw(y)) {
				call();
			}
		}
	} else if (hw.kind == CRASH) {
		arc6502Run(&board.cpu, &bus, hw.visible);
		call();                                             // (at the blank's end as well as at its start)
	}
	arc6502Run(&board.cpu, &bus, blankCycles(&board.clock, FRAME, DOTS));
	if (!hw.calls) {
		for (unsigned y = 0; y < HEIGHT; y++) {
			rowDraw(y);
		}
	}

	static int32_t sums[2 * SOUNDS];
	memset(sums, 0, sizeof(sums));
	arcSamplesTo(&board.recorded, SOUNDS, (unsigned) arcOutput.soundRate, &recordings);
	arcStreamMix(&recordings, sums, SOUNDS);
	arcDiscreteFrame(FRAME);
	arcStreamMix(hw.circuit, sums, SOUNDS);
	if (board.muted && !arcMameLike) {                      // (MAME's recordings are made ahead of its amplifier)
		memset(sums, 0, sizeof(sums));
	}
	arcSoundFinish(sums, SOUNDS);
	arc6502Frame(&board.cpu, arcClockFrame(&board.clock, FRAME));
}

static void mode(void) {
}

const struct ArcBoard circusBoard = { "Exidy's black and white board of 1977", load, unload, power, frame, mode };
