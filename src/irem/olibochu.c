/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's irem/olibochu.cpp (BSD-3-Clause). */

// Irem's M47 of 1981: two Z80s with an interrupt at the blank and one in the middle of the picture, a map, 16 small sprites and 8 large ones. The
// second Z80 plays an AY-3-8910 and has a speech chip read its bits out of a ROM. What sound the first wants it writes as a bit of 16, and
// priority encoders make the number from it that the second sees.

#include "olibochu.h"
#include "../cvsd.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	DOTS = 18432000 / 3, LINE = 384, LINES = 256, TICKS_FRAME = LINE * LINES,  // a tick is a dot
	CPU_HERTZ = DOTS / 2,
	TOP = 8, WIDTH = 256, HEIGHT = 240, BLANK = 248, MIDDLE = 128,  // lines
	PSG_TICKS = 4 * PSG_CLOCKS, PSG_STEPS = 4, SOUND_RATE = DOTS / PSG_TICKS / PSG_STEPS,
	VOICE_HALF = LINE / 2, VOICE_SAMPLES = 3,  // the speech chip has a bit a line; samples of its stream, to half of that
	WORK = 0x1000, VIDEO = 0x800, SMALL = 0x40, LARGE = 0x20, SOUND_RAM = 0x400,
	VOICE_ROM = 0x2000,
	PENS = 512, COLORS = 32,
};
enum Port { SYSTEM, PLAYER1, PLAYER2, SWITCHES1, UNUSED, SWITCHES2, PORTS };

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock;
	struct Psg psg;
	struct ArcCvsd voice;
	int64_t voiceNext;               // when its clock changes
	uint8_t work[WORK], video[VIDEO], small[SMALL], large[LARGE], soundRam[SOUND_RAM];
	uint16_t wanted;                 // the sounds, a bit each
	uint16_t voiceAt;                // a bit of its ROM
	uint8_t number[2];               // what the encoders made of the ten higher bits and of the six lower ones
	uint8_t voiceFirst, voiceHigh;
	uint8_t flip, late;
} board;
static struct {
	const uint32_t *port[PORTS], *colorSet;
	const uint8_t* voice;
	struct ArcTiles tiles, bodies;
	uint32_t colors[2][PENS];        // of the two games: a jumper says which half of the PROM is taken
	uint16_t pens[64][4], clear[64][4], bodyPens[64][4];
} hw;
static struct ArcZ80Bus bus, soundBus;
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcStream notes, speech;

// --- Drawing ---

static bool before;                  // the tiles that are before the sprites are drawn now

static struct ArcCell cell(unsigned column, unsigned row) {
	static const uint16_t none[4] = { ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR };
	unsigned const place = row * 32 + column, other = board.video[0x400 + place], color = (other & 31) | 32;
	bool const front = other & 0x20;
	return (struct ArcCell) { board.video[place] | (front ? 0x100u : 0), front != before ? none : front ? hw.clear[color] : hw.pens[color],
		other & 0x40, other & 0x80 };
}

static void draw(void) {
	bool const turned = board.flip;
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&c, 0);
	before = false, arcMap(&c, &hw.tiles, 32, 32, 0, TOP, turned, turned, cell);
	for (int at = SMALL - 4; at >= 0; at -= 4) {
		const uint8_t* const s = board.small + at;
		arcDraw(&c, &hw.tiles, s[0], hw.clear[s[1] & 63], !(s[1] & 0x40) == turned, !(s[1] & 0x80) == turned,
			turned ? 248 - s[3] : s[3], (turned ? 248 - s[2] : s[2]) - TOP);
	}
	for (int at = LARGE - 4; at >= 0; at -= 4) {
		const uint8_t* const s = board.large + at;
		int const y = ((s[2] + 8) & 255) - 8;
		arcDraw(&c, &hw.bodies, s[0], hw.bodyPens[s[1] & 63], !(s[1] & 0x40) == turned, !(s[1] & 0x80) == turned,
			turned ? 240 - s[3] : s[3], (turned ? 240 - y : y) - TOP);
	}
	before = true, arcMap(&c, &hw.tiles, 32, 32, 0, TOP, turned, turned, cell);
	arcCanvasShow(&c, 0, 0, hw.colors[*hw.colorSet & 1]);
}

// --- Sound ---

static const struct PsgWiring wiring = { .steps = PSG_STEPS };

static void voiceTo(int64_t ticks) {
	for (; board.voiceNext <= ticks; board.voiceNext += VOICE_HALF) {
		int32_t level;
		board.voiceHigh ^= 1;
		if (board.voiceHigh) {
			level = arcCvsdRise(&board.voice, hw.voice[board.voiceAt >> 3 & (VOICE_ROM - 1)] >> (~board.voiceAt & 7) & 1);
			board.voiceAt++;
		} else {
			level = arcCvsdFall(&board.voice);
		}
		for (unsigned i = 0; i < VOICE_SAMPLES; i++) {
			arcStreamAdd(&speech, level, level);
		}
	}
}

static uint8_t soundRead(uint16_t address) {
	return address == 0x7000 ? (uint8_t) ((board.number[0] & 15) | board.number[1] << 4) : 0;
}

static void soundWrite(uint16_t address, uint8_t data) {
	int64_t const now = (int64_t) arcTicks(&board.soundClock, arcZ80Now());
	switch (address) {
	case 0x7000:
		psgAddress(&board.psg, data);
		break;
	case 0x7001:
		psgTo(&board.psg, &wiring, now / PSG_TICKS, &notes);
		psgWrite(&board.psg, &wiring, data);
		break;
	case 0x7004:
		board.voiceFirst = data;
		break;
	case 0x7006:
		voiceTo(now);
		if (data & 0x80) {
			board.number[1] = 0;
			board.voiceAt = (uint16_t) (board.voiceFirst << 8);
		}
		board.voice.quiet = !(data & 0x80);
		break;
	}
}

static void soundTaken(void) {
	board.sound.irq = 0;
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static void soundWant(unsigned half, uint8_t data) {
	unsigned const old = board.wanted & 0x3F;
	soundTo(arcTicks(&board.clock, arcZ80Now()));
	board.wanted = (uint16_t) (half ? (board.wanted & 0xFF00) | data : (board.wanted & 0x00FF) | data << 8);
	// The six lowest bits: 0 for the highest of them to 5, kept until another is wanted. The other ten: 1 for the highest to 10, the lowest that is
	// set counts, and 0 for none.
	unsigned const low = board.wanted & 0x3F, high = board.wanted >> 6;
	if (low && low != old) {
		for (board.number[1] = 0; !(low << board.number[1] & 0x20); board.number[1]++) {
		}
	}
	board.number[0] = 0;
	for (unsigned i = 0; i < 10 && !board.number[0]; i++) {
		board.number[0] = (uint8_t) (high >> i & 1 ? 10 - i : 0);
	}
}

// --- The first Z80's bus ---

static uint8_t readOther(uint16_t address) {
	return address >= 0xA000 && address < 0xA000 + PORTS ? (uint8_t) *hw.port[address - 0xA000] : 0;
}

static void writeOther(uint16_t address, uint8_t data) {
	if (address >= 0x9000 && address < 0x9000 + LARGE) {
		board.large[address - 0x9000] = data;
	} else if (address >= 0x9800 && address < 0x9800 + SMALL) {
		board.small[address - 0x9800] = data;
	} else if (address == 0xA800 || address == 0xA801) {
		soundWant(address & 1, data);
	} else if (address == 0xA802) {
		board.flip = data >> 7;      // (what its other bits do isn't known: they change between the parts of the game)
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- Loading ---

static bool colorsLoad(void) {
	const struct ArcMemory* const proms = arcMemory("proms");
	uint8_t levels[2][256];
	const struct ArcWire wires[2] = { { .count = 3, .ohms = { 1000, 470, 220 } }, { .count = 2, .ohms = { 470, 220 } } };
	uint32_t colors[COLORS];
	if (!proms || proms->size < 0x20 + PENS) {
		return false;
	}
	arcWires(wires, 2, levels);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = proms->data[i];
		colors[i] = (uint32_t) levels[0][c & 7] << 16 | (uint32_t) levels[0][c >> 3 & 7] << 8 | levels[1][c >> 6];
	}
	for (unsigned i = 0; i < PENS; i++) {
		unsigned const c = proms->data[0x20 + i] & 15;
		hw.colors[0][i] = colors[c], hw.colors[1][i] = colors[16 + c];
	}
	for (unsigned i = 0; i < 64 * 4; i++) {
		hw.pens[i / 4][i % 4] = (uint16_t) i;
		hw.clear[i / 4][i % 4] = i % 4 ? (uint16_t) i : ARC_CLEAR, hw.bodyPens[i / 4][i % 4] = i % 4 ? (uint16_t) (256 + i) : ARC_CLEAR;
	}
	return true;
}

static bool tilesLoad(void) {
	const struct ArcMemory *const tiles = arcMemory("gfx8x8"), *const bodies = arcMemory("gfx16x16");
	if (!tiles || !bodies) {
		return false;
	}
	uint32_t const half = tiles->size / 2 * 8, large = bodies->size / 2 * 8;
	struct ArcLayout tile = { .width = 8, .height = 8, .planes = 2, .count = half / 64, .step = 64, .plane = { half, 0 } };
	struct ArcLayout body = { .width = 16, .height = 16, .planes = 2, .count = large / 256, .step = 256, .plane = { large, 0 } };
	for (unsigned i = 0; i < 16; i++) {
		tile.x[i] = 7 - (i & 7), tile.y[i] = (i & 7) * 8;
		body.x[i] = i / 8 * 128 + 7 - i % 8, body.y[i] = i * 8;
	}
	return arcTilesLoad(&hw.tiles, tiles, &tile) && arcTilesLoad(&hw.bodies, bodies, &body);
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = DOTS;
	board.soundClock.hertz = CPU_HERTZ, board.soundClock.base = DOTS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= DOTS, board.soundClock.rest %= DOTS;
	arcZ80Loaded(&board.cpu), arcZ80Loaded(&board.sound);
	psgLoaded(&board.psg);
	arcCvsdLoaded(&board.voice);
	arcStreamLoaded(&notes), arcStreamLoaded(&speech);
	board.voiceNext = board.voiceNext <= 0 || board.voiceNext > VOICE_HALF ? VOICE_HALF : board.voiceNext;
	board.voiceHigh &= 1, board.flip &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "DSW0", "DSW1", "DSW2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const voice = arcMemory("samples");
	memset(&hw, 0, sizeof(hw));
	if (strcmp(arcGame.set->machine, "olibochu") || !program || program->size < 0x8000 || !sound || sound->size < 0x2000 || !voice || voice->size < VOICE_ROM
			|| !colorsLoad() || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.voice = voice->data;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.colorSet = arcPort("CONF");

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x87FF, board.video, board.video);
	arcZ80Map(&bus, 0xF000, 0xFFFF, board.work, board.work);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.acknowledge = soundTaken;
	arcZ80Map(&soundBus, 0x0000, 0x1FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x6000, 0x63FF, board.soundRam, board.soundRam);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) DOTS / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0, arcOutput.soundRate = SOUND_RATE;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, 0xF000 };
	arcWatched[1] = (struct ArcWork) { board.video, VIDEO, 0x8000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes), arcStreamPart(&speech);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu), arcZ80Power(&board.sound);
	board.cpu.event = board.sound.event = INT64_MAX, board.sound.vector = 0xFF;
	psgPower(&board.psg);
	arcCvsdPower(&board.voice);
	board.voiceNext = VOICE_HALF;
	arcStreamSet(&notes, SOUND_RATE, SOUND_RATE, 0.25);
	arcStreamSet(&speech, (double) DOTS / VOICE_HALF * VOICE_SAMPLES, SOUND_RATE, 0.5);
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

static void interrupt(bool blank) {
	enum { RST_08 = 0xCF, RST_10 = 0xD7 };
	board.cpu.irq = board.sound.irq = 1;
	board.cpu.vector = blank ? RST_10 : RST_08;
}

// From one blank's start to the next
static void frame(void) {
	enum { HALF = (LINES - BLANK + MIDDLE) * LINE };
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		interrupt(true);
	}
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, HALF));
	soundTo(HALF);
	interrupt(false);
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	soundTo(TICKS_FRAME);
	psgTo(&board.psg, &wiring, TICKS_FRAME / PSG_TICKS, &notes);
	voiceTo(TICKS_FRAME);

	unsigned const n = notes.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n), arcStreamMix(&speech, sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	psgFrame(&board.psg, TICKS_FRAME / PSG_TICKS);
	board.voiceNext -= TICKS_FRAME;
}

static void mode(void) {
}

const struct ArcBoard olibochuBoard = { "Irem's M47", load, unload, power, frame, mode };
