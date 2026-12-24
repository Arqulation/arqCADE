/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/scyclone.cpp (BSD-3-Clause). */

// Taito's board of 1980 with one large object: a Z80, a picture of dots in eight colors that is written through masks, a sky of stars, and a second
// Z80 with a DAC for music and a chip for speech. (Two SN76477s make the other noises; nobody has written down what is wired to them.)

#include "scyclone.h"
#include "../cvsd.h"
#include "../dac.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 15000000, TICKS_FRAME = BASE_HERTZ / 60, CPU_HERTZ = BASE_HERTZ / 6,  // (60 frames a second is a guess)
	DAC_STEPS = 52,                                                // cycles of the sound Z80 to a sample
	VOICE_PARTS = 36, VOICE_HALF = 3125, VOICE_HERTZ = 2 * 14400,  // half its clock is 3125 / 36 of the Z80's cycles
	VOICE_SAMPLES = 4,                                             // of its stream, to half a clock
	WIDTH = 256, HEIGHT = 224, RAM = 0x400, PLANE = 0x1C00, PLANES = 3, SOUND_RAM = 0x400, COLORS = 8 + 16, LARGE = 32, SOLID = 7,
};
enum Port { IN0, IN1, DSW0, PORTS };

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock;
	struct ArcDac dac;
	struct ArcCvsd voice;
	int64_t voiceNext;            // in parts of a cycle
	uint32_t frames;
	uint16_t shifted;             // Fujitsu's shifter
	uint8_t shift;
	uint8_t masks[2];             // of the picture's writes: four bits to two dots
	uint8_t objectX, objectY, object, objectColor;
	uint8_t stars, hit, command, speech, voiceHigh, late;
	uint8_t spare[1];
	uint8_t ram[RAM], planes[PLANES * PLANE], soundRam[SOUND_RAM];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* stars;
	struct ArcTiles objects;
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct ArcStream music, voice;

// --- The sound ---

static void soundAcknowledge(void) {
	board.sound.irq = 0;
}

static uint8_t soundRead(uint16_t at) {
	return at == 0x3000 ? board.command : 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0x3000:
		arcDacTo(&board.dac, DAC_STEPS, arcZ80Now(), &music);
		arcDacWrite(&board.dac, data);
		break;
	case 0x3001:
		board.command = 0;
		break;
	case 0x3002:
		board.speech = data;
		break;
	case 0x3003:
		board.voice.quiet = data >> 1 & 1;
		break;
	default:
		break;
	}
}

// The speech chip's clock, which is the program's beat too
static void voiceEvent(int64_t now) {
	(void) now;
	int32_t level;
	board.voiceHigh ^= 1;
	if (board.voiceHigh) {
		level = arcCvsdRise(&board.voice, board.speech >> 7);
		board.speech = (uint8_t) (board.speech << 1);
		board.sound.irq = 1;
	} else {
		level = arcCvsdFall(&board.voice);
	}
	for (unsigned i = 0; i < VOICE_SAMPLES; i++) {
		arcStreamAdd(&voice, level, level);
	}
	board.voiceNext += VOICE_HALF;
	board.sound.event = (board.voiceNext + VOICE_PARTS - 1) / VOICE_PARTS;
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The game's bus ---

static uint8_t readOther(uint16_t at) {  // (all three planes at once is a guess: the program looks there for what it has hit)
	unsigned const i = at - 0x4400u;
	return i < PLANE ? board.planes[i] | board.planes[PLANE + i] | board.planes[2 * PLANE + i] : 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	unsigned const i = at - 0x4400u;
	for (unsigned n = 0; i < PLANE && n < PLANES; n++) {
		// (each half of a mask is for two dots)
		unsigned const kept = ((board.masks[1] >> n & 1) * 0x03u) | ((board.masks[1] >> (4 + n) & 1) * 0x0Cu) | ((board.masks[0] >> n & 1) * 0x30u) |
			((board.masks[0] >> (4 + n) & 1) * 0xC0u);
		board.planes[n * PLANE + i] = (uint8_t) (data & ~kept);
	}
}

static uint8_t in(uint16_t port) {
	switch (port & 0xFF) {
	case 0: return (uint8_t) (board.shifted >> (~board.shift & 7));
	case 1: return (uint8_t) *hw.port[IN0];
	case 2: return (uint8_t) ((*hw.port[IN1] & 0xFE) | board.hit);
	case 3: return (uint8_t) *hw.port[DSW0];
	default: return 0;
	}
}

static void out(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 0x00:
		board.shift = data & 7;
		break;
	case 0x01:
		board.shifted = (uint16_t) (board.shifted >> 8 | data << 7);
		break;
	case 0x04:
		board.objectX = data;
		break;
	case 0x05:
		board.objectY = data;
		break;
	case 0x08:
		board.objectColor = data & 3;
		break;
	case 0x09:
		board.object = data & 7;
		break;
	case 0x0A:
		board.stars = data;
		break;
	case 0x0F:
		soundTo(arcTicks(&board.clock, arcZ80Now()));
		board.command = data;
		break;
	case 0x40:
		board.masks[0] = data;
		break;
	case 0x80:
		board.masks[1] = data;
		break;
	default:  // (03: the second player's turn, the coin lock and two unknown bits. MAME doesn't turn the picture either: a cabinet with two seats
		break;  // needs it, but the program asks for it in the others too.)
	}
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static void show(void) {
	static uint8_t dots[HEIGHT][WIDTH];
	memset(dots, 0, sizeof(dots));
	for (unsigned y = 4; y < 32; y++) {
		for (unsigned x = 0; x < 32; x++) {
			unsigned const star = hw.stars[y << 5 | ((x + (board.stars >> 3)) & 31)] & 15, across = x << 3 | (~board.stars & 7u);
			if (star && across >= 64) {
				dots[y * 8 - 25][across] = (board.frames + (star << 2)) >> 3 & 7;
			}
		}
	}
	// What the program wants to know: whether the object is over something white
	board.hit = 0;
	int const left = 0xE0 - board.objectX, top = 0xE0 - board.objectY;
	const uint8_t* const object = hw.objects.dots + (size_t) board.object * LARGE * LARGE;
	uint32_t* to = arcPicture;
	for (int y = 0; y < HEIGHT; y++) {
		const uint8_t* const from = board.planes + y * (WIDTH / 8);
		bool const near = y >= top && y < top + LARGE;
		for (int x = 0; x < WIDTH; x++) {
			unsigned const n = (unsigned) x >> 3, bit = x & 7;
			unsigned const dot = (from[n] >> bit & 1) | (from[PLANE + n] >> bit & 1) << 1 | (from[2 * PLANE + n] >> bit & 1) << 2;
			unsigned color = dot ? dot : dots[y][x];
			if (near && x >= left && x < left + LARGE) {
				unsigned const pen = object[(y - top) * LARGE + x - left];
				if (pen) {
					color = 8 + board.objectColor * 4u + pen;
					board.hit |= dot == SOLID;
				}
			}
			*to++ = hw.colors[color];
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.soundClock.hertz = CPU_HERTZ;
	board.clock.base = board.soundClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	board.clock.rest %= BASE_HERTZ, board.soundClock.rest %= BASE_HERTZ;
	clocksSet();
	arcDacLoaded(&board.dac, DAC_STEPS);
	arcCvsdLoaded(&board.voice);
	arcStreamLoaded(&music);
	arcStreamLoaded(&voice);
	if (board.voiceNext < -ARC_Z80_LATE * VOICE_PARTS || board.voiceNext > VOICE_HALF) {
		board.voiceNext = VOICE_HALF;
	}
	board.sound.event = (board.voiceNext + VOICE_PARTS - 1) / VOICE_PARTS;
	board.shift &= 7, board.object &= 7, board.objectColor &= 3, board.hit &= 1, board.voiceHigh &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "DSW0" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const second = arcMemory("subcpu"), *const stars = arcMemory("stars"), *const objects = arcMemory("gfx1"),
		*const colors = arcMemory("gfx1pal");
	struct ArcLayout large = { LARGE, LARGE, 2, 8, 2048, { 0, 4 }, { 0 }, { 0 } };
	for (unsigned i = 0; i < LARGE; i++) {
		large.x[i] = (i >> 2) * 256 + (i & 3), large.y[i] = i * 8;
	}
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x3000 || !second || second->size < 0x2000 || !stars || stars->size < 0x400 || !colors || colors->size < 16 || !objects ||
			!arcTilesLoad(&hw.objects, objects, &large)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.stars = stars->data;
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const bits = i < 8 ? i : colors->data[i - 8];
		unsigned const red = i < 8 ? bits & 1 : bits >> 2 & 1, blue = i < 8 ? bits >> 2 & 1 : bits & 1;
		hw.colors[i] = red * 0xFF0000u | (bits >> 1 & 1) * 0xFF00u | blue * 0xFFu;
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x2FFF, program->data, NULL);
	arcZ80Map(&bus, 0x4000, 0x43FF, board.ram, board.ram);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.event = voiceEvent, soundBus.acknowledge = soundAcknowledge;
	arcZ80Map(&soundBus, 0x0000, 0x1FFF, second->data, NULL);
	arcZ80Map(&soundBus, 0x2000, 0x23FF, board.soundRam, board.soundRam);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = (double) CPU_HERTZ / DAC_STEPS;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0x4000 };
	arcWatched[1] = (struct ArcWork) { board.planes, PLANE, 0x4400 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&music);
	arcStreamPart(&voice);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	board.cpu.vector = 0xD7;  // RST 10
	board.shift = 7;
	board.voiceNext = VOICE_HALF, board.sound.event = (VOICE_HALF + VOICE_PARTS - 1) / VOICE_PARTS;
	arcDacPower(&board.dac);
	arcCvsdPower(&board.voice);
	arcStreamSet(&music, arcOutput.soundRate, arcOutput.soundRate, 0.1);
	arcStreamSet(&voice, VOICE_HERTZ * VOICE_SAMPLES, arcOutput.soundRate, 0.4);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	soundTo(TICKS_FRAME);
	arcDacTo(&board.dac, DAC_STEPS, arcCycles(&board.soundClock, TICKS_FRAME), &music);
	show();
	board.frames++;

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const n = music.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&music, sums, n);
	arcStreamMix(&voice, sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	int64_t const passed = arcClockFrame(&board.soundClock, TICKS_FRAME);
	arcZ80Frame(&board.sound, passed);
	arcDacFrame(&board.dac, passed);
	board.voiceNext -= passed * VOICE_PARTS;
}

static void mode(void) {
}

const struct ArcBoard scycloneBoard = { "Taito's board of 1980 with one large object", load, unload, power, frame, mode };
