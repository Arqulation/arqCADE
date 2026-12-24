/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's irem/m63.cpp (BSD-3-Clause). */

// Irem's M63 of 1984: a Z80, a map whose columns scroll each by itself, 64 sprites, letters before them, and an 8039 with two AY-3-8910s, which takes
// its music from a ROM of its own. Another maker's board after it (fghtbskt) has one of them, and voices from ROMs.

#include "m63.h"
#include "../psg.h"
#include "../samples.h"
#include "../tiles.h"
#include "mcs48.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	CRYSTAL = 12000000, FRAMES = 60, TICKS_FRAME = CRYSTAL / FRAMES,  // a tick is one of the crystal's (how many lines the picture has isn't known)
	CPU_HERTZ = CRYSTAL / 4,
	VOICE_TICKS = 4 * 15,            // a machine cycle of the 8039
	PSG_TICKS = 8 * PSG_CLOCKS, PSGS = 2, PSG_STEPS = 4,  // to a sample
	SOUND_RATE = CRYSTAL / PSG_TICKS / PSG_STEPS,
	WIDTH = 256, HEIGHT = 224, TOP = 16,
	WORK = 0x1000, VIDEO = 0x1000,
	SPRITES = 0x200, SCROLL = 0x300, LETTERS = 0x400, MAP = 0x800, MAP_COLORS = 0xC00,  // in the second of them
	VOICE_HERTZ = 8000, VOICE_PART = 0x1000, VOICE_LENGTH = 0x2000,
	COLORS = 256 + 4,
};
enum Port { PLAYER1, PLAYER2, SWITCHES1, SWITCHES2, PORTS };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	struct Mcs48 sound;
	int64_t soundAt;                 // how far it has run
	struct Psg psg[PSGS];
	struct ArcSamples voices;
	uint8_t work[WORK], video[VIDEO];
	uint8_t command, status;         // what goes to the 8039, and what it says
	uint8_t called;                  // its interrupt
	uint8_t beat;                    // its T1: high in every other frame
	uint8_t nmi, flip, bank;
	uint8_t late;
} board;
static struct {
	bool copy;                       // fghtbskt's board
	const uint32_t* port[PORTS];
	const uint8_t *program, *sound, *music;
	uint32_t musicMask, voices;
	struct ArcTiles letters, tiles, bodies;
	uint32_t colors[COLORS];
	uint16_t pens[32][8], bodyPens[32][8], letterPens[8];
} hw;
static struct ArcZ80Bus bus;
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcStream notes[PSGS], voice;

// --- Drawing ---

static bool turnedNow;

static struct ArcCell mapCell(unsigned column, unsigned row) {
	unsigned const place = row * 32 + column, color = board.video[MAP_COLORS + place];
	return (struct ArcCell) { board.video[MAP + place] | (color & 0x30) << 4, hw.pens[(color & 15) | board.bank << 4], false, false };
}

static struct ArcCell letterCell(unsigned column, unsigned row) {
	return (struct ArcCell) { board.video[LETTERS + row * 32 + column], hw.letterPens, hw.copy && turnedNow, false };
}

static void draw(void) {
	bool const turned = turnedNow = board.flip;
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&c, 0);
	for (unsigned column = 0; column < 32; column++) {
		c.left = (int) (turned ? 31 - column : column) * 8, c.right = c.left + 8;
		arcMap(&c, &hw.tiles, 32, 32, 0, (TOP + board.video[SCROLL + column * 8]) & 255, turned, turned, mapCell);
	}
	c.left = 0, c.right = WIDTH;
	for (unsigned at = 0; at < 0x100; at += 4) {
		const uint8_t* const s = board.video + SPRITES + at;
		unsigned const code = s[1] | (s[2] & 0x10u) << 4;
		const uint16_t* const pens = hw.bodyPens[(s[2] & 15) | board.bank << 4];
		int const x = turned ? 240 - s[3] : s[3], y = (turned ? s[0] : (hw.copy ? 240 : 238) - s[0]) - TOP;
		bool const flipX = !(s[2] & 0x20) == turned;
		arcDraw(&c, &hw.bodies, code, pens, flipX, turned, x, y);
		if (x > 240) {
			arcDraw(&c, &hw.bodies, code, pens, flipX, turned, x - 256, y);
		}
	}
	arcMap(&c, &hw.letters, 32, 32, 0, TOP, turned, turned, letterCell);
	arcCanvasShow(&c, 0, 0, hw.colors);
}

// --- Sound ---

static const struct PsgWiring wiring = { .steps = PSG_STEPS };

static unsigned psgs(void) {             // (the copy has one)
	return hw.copy ? 1 : PSGS;
}

static void psgsTo(int64_t ticks) {
	for (unsigned i = 0; i < psgs(); i++) {
		psgTo(&board.psg[i], &wiring, ticks / PSG_TICKS, &notes[i]);
	}
}

// Port 2's upper half and port 1's highest three bits say what is on the 8039's bus. The first PSG, the ROM and what goes out have their data on the
// lines that the address comes out on.
enum { TAKE_CALL = 0x50, COMMAND = 0x60, OUTSIDE = 0x70, FIRST_DATA = 0xA0, FIRST_ADDRESS = 0xE0, SECOND_DATA = 0x40, SECOND_ADDRESS = 0x60 };

static uint8_t soundRead(uint8_t at) {
	switch (board.sound.p2 & 0xF0) {
	case COMMAND: return board.command;
	case OUTSIDE: return hw.music[((board.sound.p1 & 0x1Fu) << 8 | at) & hw.musicMask];
	default: return 0xFF;
	}
}

static void soundWrite(uint8_t at) {
	unsigned const two = board.sound.p2 & 0xF0, one = board.sound.p1 & 0xE0;
	if (two == FIRST_ADDRESS) {
		psgAddress(&board.psg[0], at);
	} else if (two == FIRST_DATA) {
		psgsTo(board.soundAt);
		psgWrite(&board.psg[0], &wiring, at);
	} else if (!hw.copy && one == SECOND_ADDRESS) {
		psgAddress(&board.psg[1], at);
	} else if (!hw.copy && one == SECOND_DATA) {
		psgsTo(board.soundAt);
		psgWrite(&board.psg[1], &wiring, at);
	} else if (two == OUTSIDE) {
		board.status = at;
	}
}

static void soundPort(unsigned port, uint8_t data) {
	if (port == 2 && (data & 0xF0) == TAKE_CALL) {
		board.called = 0;
	}
}

#define MCS48_NAME(x) m63Sound##x
#define MCS48_BUS void
#define MCS48_ROM(m, a) ((void) (m), hw.sound[(a) & 0xFFF])
#define MCS48_XRD(m, a) soundRead(a)
#define MCS48_XWR(m, a, v) ((void) (v), soundWrite(a))
#define MCS48_IN(m, p) 0xFF
#define MCS48_OUT(m, p, v) ((void) (m), soundPort(p, v))
#define MCS48_T0(m) 0
#define MCS48_T1(m) board.beat
#define MCS48_INT(m) (!board.called)
#define MCS48_EXPANDER(m, op, p, v) ((void) (op), (void) (p), (void) (v), 15)
#define MCS48_RAM_MASK 0x7F
#include "mcs48.inc"

static void soundTo(int64_t ticks) {
	while (board.soundAt < ticks) {
		board.soundAt += (int64_t) m63SoundStep(NULL, &board.sound) * VOICE_TICKS;
	}
}

static int64_t now(void) {
	return (int64_t) arcTicks(&board.clock, arcZ80Now());
}

static void voicesTo(int64_t ticks) {
	psgsTo(ticks);
	arcSamplesTo(&board.voices, notes[0].count - voice.count, SOUND_RATE, &voice);
}

static void voiceStart(uint8_t data) {
	uint32_t const from = (uint32_t) (data >> 4) * VOICE_PART;
	if (data & 1 && from < hw.voices) {
		voicesTo(now());
		arcSamplePart(&board.voices, 0, 0, from, hw.voices - from < VOICE_LENGTH ? hw.voices - from : VOICE_LENGTH, false);
	}
}

// --- The Z80's bus ---

static void soundCall(void) {
	soundTo(now());
	board.called = 1;
}

static void commandWrite(uint8_t data) {
	soundTo(now());
	board.command = data;
}

// An LS259: the lowest bit of what is written, to the output that the address says
static void latchWrite(unsigned output, bool on) {
	if (output == (hw.copy ? 1 : 0)) {
		board.nmi = on;
	} else if (output == 2) {
		board.flip = on == hw.copy;  // (the others' screen is built in upside down)
	} else if (output == 3 && !hw.copy) {
		board.bank = on;
	}
}

static uint8_t readOther(uint16_t address) {
	switch (address) {
	case 0xF800: return (uint8_t) *hw.port[PLAYER1];
	case 0xF801: return (uint8_t) *hw.port[PLAYER2];
	case 0xF802: return (uint8_t) *hw.port[SWITCHES1];
	case 0xF806: return (uint8_t) *hw.port[SWITCHES2];
	default: return 0;
	}
}

static void writeOther(uint16_t address, uint8_t data) {
	if (address >= 0xF000 && address <= 0xF007) {
		latchWrite(address & 7, data & 1);
	} else if (address == 0xF800) {
		commandWrite(data);
	} else if (address == 0xF803) {
		soundCall();
	}
}

static uint8_t copyRead(uint16_t address) {
	switch (address) {
	case 0xF000: soundTo(now()); return board.status;
	case 0xF001: return (uint8_t) *hw.port[PLAYER1];
	case 0xF002: return (uint8_t) *hw.port[PLAYER2];
	case 0xF003: return (uint8_t) *hw.port[SWITCHES1];
	default: return 0;
	}
}

static void copyWrite(uint16_t address, uint8_t data) {
	if (address == 0xF000) {
		soundCall();
	} else if (address == 0xF002) {
		commandWrite(data);
	} else if (address == 0xF807) {
		voiceStart(data);
	} else if (address >= 0xF800 && address < 0xF807) {
		latchWrite(address & 7, data & 1);
	}
}

// --- Loading ---

static bool colorsLoad(void) {
	const struct ArcMemory* const proms = arcMemory("proms");
	if (!proms || proms->size < (hw.copy ? 0x300u : 0x304u)) {
		return false;
	}
	for (unsigned i = 0; i < 256; i++) {
		uint32_t c = 0;
		for (unsigned part = 0; part < 3; part++) {
			unsigned const v = proms->data[part * 256 + i];
			c = c << 8 | ((v & 1) * 0x0E + (v >> 1 & 1) * 0x1F + (v >> 2 & 1) * 0x43 + (v >> 3 & 1) * 0x8F);
		}
		hw.colors[i] = c;
	}
	for (unsigned i = 0; i < 4 && !hw.copy; i++) {
		unsigned const v = proms->data[0x300 + i];
		unsigned const r = (v & 1) * 0x21 + (v >> 1 & 1) * 0x47 + (v >> 2 & 1) * 0x97, g = (v >> 3 & 1) * 0x21 + (v >> 4 & 1) * 0x47 + (v >> 5 & 1) * 0x97;
		hw.colors[256 + i] = r << 16 | g << 8 | ((v >> 6 & 1) * 0x52 + (v >> 7) * 0xAD);
	}
	for (unsigned i = 0; i < 32 * 8; i++) {
		hw.pens[i / 8][i % 8] = (uint16_t) i, hw.bodyPens[i / 8][i % 8] = i % 8 ? (uint16_t) i : ARC_CLEAR;
	}
	for (unsigned i = 0; i < 8; i++) {
		hw.letterPens[i] = i & 3 ? (uint16_t) ((hw.copy ? 16 : 256) + (i & 3)) : ARC_CLEAR;
	}
	return true;
}

static bool tilesLoad(void) {
	const struct ArcMemory *const letters = arcMemory("gfx1"), *const tiles = arcMemory("gfx2"), *const bodies = arcMemory("gfx3");
	if (!letters || !tiles || !bodies) {
		return false;
	}
	uint32_t const half = letters->size / 2 * 8, third = tiles->size / 3 * 8, large = bodies->size / 3 * 8;
	struct ArcLayout letter = { .width = 8, .height = 8, .planes = 2, .count = half / 64, .step = 64, .plane = { half, 0 } };
	struct ArcLayout tile = { .width = 8, .height = 8, .planes = 3, .count = third / 64, .step = 64, .plane = { 2 * third, third, 0 } };
	struct ArcLayout body = { .width = 16, .height = 16, .planes = 3, .count = large / 256, .step = 128, .plane = { 2 * large, large, 0 } };
	for (unsigned i = 0; i < 16; i++) {
		letter.x[i] = tile.x[i] = i & 7, letter.y[i] = tile.y[i] = (i & 7) * 8;
		body.x[i] = i / 8 * (large / 2) + i % 8, body.y[i] = i * 8;
	}
	return arcTilesLoad(&hw.letters, letters, &letter) && arcTilesLoad(&hw.tiles, tiles, &tile) && arcTilesLoad(&hw.bodies, bodies, &body);
}

// Eight bits a sample, 80 in the middle
static bool voicesLoad(void) {
	const struct ArcMemory* const from = arcMemory("samples");
	int16_t* const data = from && hw.copy ? malloc(from->size * sizeof(*data)) : NULL;
	if (!data) {
		return !hw.copy;
	}
	for (uint32_t i = 0; i < from->size; i++) {
		data[i] = (int16_t) ((from->data[i] - 0x80) * 256);
	}
	arcSamplesOwn(0, data, from->size, VOICE_HERTZ);
	hw.voices = from->size;
	return true;
}

static void clockSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = CRYSTAL;
}

static void stateLoaded(void) {
	clockSet();
	board.clock.rest %= CRYSTAL;
	arcZ80Loaded(&board.cpu);
	m63SoundLoaded(&board.sound);
	board.soundAt = board.soundAt < 0 || board.soundAt > 2 * VOICE_TICKS ? 0 : board.soundAt;
	for (unsigned i = 0; i < PSGS; i++) {
		psgLoaded(&board.psg[i]);
		arcStreamLoaded(&notes[i]);
	}
	arcStreamLoaded(&voice);
	board.called &= 1, board.beat &= 1, board.nmi &= 1, board.flip &= 1, board.bank &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	arcSamplesFree();
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("soundcpu"), *const music = arcMemory("user1");
	memset(&hw, 0, sizeof(hw));
	hw.copy = !strcmp(arcGame.set->machine, "fghtbskt");
	bool const known = hw.copy || !strcmp(arcGame.set->machine, "m63") || !strcmp(arcGame.set->machine, "atomboy");
	if (!known || !program || program->size < 0xC000 || !sound || sound->size < 0x1000 || !music || music->size < 0x1000 || !colorsLoad() || !tilesLoad()
			|| !voicesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.program = program->data, hw.sound = sound->data, hw.music = music->data, hw.musicMask = music->size >= 0x2000 ? 0x1FFF : 0x0FFF;
	hw.port[PLAYER1] = arcPort("P1"), hw.port[PLAYER2] = arcPort("P2");
	hw.port[SWITCHES1] = arcPort(hw.copy ? "DSW" : "DSW1"), hw.port[SWITCHES2] = arcPort("DSW2");

	memset(&bus, 0, sizeof(bus));
	if (hw.copy) {
		bus.readOther = copyRead, bus.writeOther = copyWrite;
		arcZ80Map(&bus, 0x0000, 0x5FFF, hw.program, NULL);
		arcZ80Map(&bus, 0x8000, 0xBFFF, hw.program + 0x8000, NULL);
		arcZ80Map(&bus, 0xC000, 0xC7FF, board.work, board.work);
		arcZ80Map(&bus, 0xD000, 0xDFFF, board.video, board.video);
	} else {
		bus.readOther = readOther, bus.writeOther = writeOther;
		arcZ80Map(&bus, 0x0000, 0xBFFF, hw.program, NULL);
		arcZ80Map(&bus, 0xD000, 0xDFFF, board.work, board.work);
		arcZ80Map(&bus, 0xE000, 0xEFFF, board.video, board.video);
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES, arcOutput.aspect = 4.0 / 3.0, arcOutput.soundRate = SOUND_RATE;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, hw.copy ? 0xC000 : 0xD000 };
	arcWatched[1] = (struct ArcWork) { board.video, VIDEO, hw.copy ? 0xD000 : 0xE000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned i = 0; i < PSGS; i++) {
		arcStreamPart(&notes[i]);
	}
	arcStreamPart(&voice);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clockSet();
	arcZ80Power(&board.cpu);
	board.cpu.vector = 0xFF, board.cpu.event = INT64_MAX;
	m63SoundReset(&board.sound);
	board.flip = !hw.copy;
	for (unsigned i = 0; i < PSGS; i++) {
		psgPower(&board.psg[i]);
		arcStreamSet(&notes[i], SOUND_RATE, SOUND_RATE, hw.copy || i ? 0.5 : 0.125);
	}
	arcSamplesPower(&board.voices);
	arcStreamSet(&voice, SOUND_RATE, SOUND_RATE, 0.5);
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
	board.beat = 1;
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clockSet();
	board.cpu.nmi |= board.nmi && !board.late;
	board.late = 0;
	board.beat ^= 1;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	soundTo(TICKS_FRAME);
	voicesTo(TICKS_FRAME);

	unsigned const n = notes[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	for (unsigned i = 0; i < psgs(); i++) {
		arcStreamMix(&notes[i], sums, n);
	}
	arcStreamMix(&voice, sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	board.soundAt -= TICKS_FRAME;
	for (unsigned i = 0; i < psgs(); i++) {
		psgFrame(&board.psg[i], TICKS_FRAME / PSG_TICKS);
	}
}

static void mode(void) {
}

const struct ArcBoard m63Board = { "Irem's M63", load, unload, power, frame, mode };
