/* Copyright (c) Angelo Salese, hap, AJR
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/flipjack.cpp (BSD-3-Clause). */

// Jackson's pinball board of about 1983: two Z80s, an HD6845, a map of letters in one color each, a playfield out of ROMs behind it and a picture of bits
// in front, and two AY-3-8910s. A coin interrupts the first Z80 itself.

#include "flipjack.h"
#include "../crtc6845.h"
#include "../ppi.h"
#include "../psg.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 48000000, TICKS_CYCLE = 12, TICKS_DOT = 8, TICKS_CHARACTER = 8 * TICKS_DOT, TICKS_STEP = 192, STEPS_SAMPLE = 4,
	WIDTH = 256, HEIGHT = 192, LINE = 392 * TICKS_DOT, FRAME = 256 * LINE, BLANK = (256 - HEIGHT) * LINE,  // as the program sets it up
	PICTURE = 0x2000, WORK = 0x2000, MORE = 0x800, SOUND_RAM = 0x800, WHITE = 0xFFFFFF,
	SLICE = 64 * TICKS_CYCLE,
};
enum Port { P1, P2, P3, DSW, COIN, PORTS };
enum Layer { UPRIGHT = 1, FIELD = 2, BITS = 4 };

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, stepClock;
	struct Psg psg[2];
	struct Crtc6845 crtc;
	struct ArcPpi ppi;
	int32_t length;                      // of a frame
	int32_t sync;                        // when the vertical sync comes, in ticks from the frame's start; INT32_MAX once it has
	uint8_t ram[WORK], more[MORE], codes[PICTURE], looks[PICTURE], bits[PICTURE], soundRam[SOUND_RAM];
	uint8_t latch, bank, layers;
	uint8_t asked;                       // the sound's NMI line is on
	uint8_t coin;                        // one is in its slot
	uint8_t spare[3];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *program, *shapes, *field;
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct ArcStream notes[2];

// --- The sound ---

static uint8_t command(unsigned port) {
	return port ? 0xFF : board.latch;
}
static const struct PsgWiring wirings[2] = { { .steps = STEPS_SAMPLE, .in = command }, { .steps = STEPS_SAMPLE } };

static void psgToTicks(unsigned n, uint64_t ticks) {
	psgTo(&board.psg[n], &wirings[n], arcCycles(&board.stepClock, ticks), &notes[n]);
}

static uint64_t soundNow(void) {
	return arcTicks(&board.soundClock, arcZ80Now());
}

static uint8_t soundRead(uint16_t at) {
	unsigned const n = at == 0x8000 ? 0 : 1;
	if (at == 0x8000 || at == 0x4000) {
		psgToTicks(n, soundNow());
		return psgRead(&board.psg[n], &wirings[n]);
	}
	return 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	unsigned const n = at & 0x8000 ? 0 : 1;
	if (at == 0x8000 || at == 0x4000) {
		psgToTicks(n, soundNow());
		psgWrite(&board.psg[n], &wirings[n], data);
	} else if (at == 0xA000 || at == 0x6000) {
		psgToTicks(n, soundNow());
		psgAddress(&board.psg[n], data);
	}
}

static void soundOut(uint16_t port, uint8_t data) {
	(void) data;
	if ((port & 0xFF) == 0) {
		board.sound.irq = 0, board.asked = 0;
	}
}

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

// --- The main Z80's bus ---

static uint64_t now(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static void bankMap(void) {
	arcZ80Map(&bus, 0x2000, 0x3FFF, hw.program + 0x10000 + (board.bank & 4 ? 0x2000 : 0), NULL);
}

static void syncSet(void) {
	const uint8_t* const r = board.crtc.reg;
	int32_t const row = (r[9] + 1) * (r[0] + 1) * TICKS_CHARACTER;
	board.sync = board.crtc.counts ? board.crtc.blank + (BLANK + r[7] * row) % board.length : INT32_MAX;
}

// A picture of no rows, with which the program darkens the screen, has its sync too
static void crtcWrite(unsigned port, uint8_t data) {
	struct Crtc6845Picture picture;
	crtc6845To(&board.crtc, (int32_t) now(), TICKS_CHARACTER, BLANK);
	crtc6845Write(&board.crtc, port, data);
	if (!port) {
		return;
	}
	if (crtc6845Picture(&board.crtc, &picture)) {
		board.length = (int32_t) (picture.columns * picture.lines * TICKS_CHARACTER);
		crtc6845To(&board.crtc, (int32_t) now(), TICKS_CHARACTER, BLANK);
	}
	syncSet();
	board.sync = board.sync <= (int32_t) now() ? INT32_MAX : board.sync;
}

static uint8_t mainRead(uint16_t at) {
	return at >= 0x6800 && at < 0x6804 ? arcPpiRead(&board.ppi, at & 3, at == 0x6803 ? 0xFF : (uint8_t) *hw.port[at & 3]) : at == 0x7020 ? (uint8_t) *hw.port[DSW] : 0;
}

static void mainWrite(uint16_t at, uint8_t data) {
	if (at >= 0x6800 && at < 0x6804) {
		arcPpiWrite(&board.ppi, at & 3, data);
	} else if (at == 0x7000) {
		board.latch = data;
		board.sound.irq |= data >> 7;
	} else if (at == 0x7010 || at == 0x7011) {
		crtcWrite(at & 1, data);
	} else if (at == 0x7800) {
		board.layers = data;
	}
}

static void mainOut(uint16_t port, uint8_t data) {
	if ((port & 0xFF) == 0xFF) {
		board.bank = data;
		bankMap();
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static uint32_t hue(unsigned bits) {
	return (bits & 2 ? 0xFF0000 : 0) | (bits & 4 ? 0xFF00 : 0) | (bits & 1 ? 0xFF : 0);
}

static void show(void) {
	struct Crtc6845Picture picture;
	memset(arcPicture, 0, WIDTH * HEIGHT * sizeof(*arcPicture));
	if (!crtc6845Picture(&board.crtc, &picture)) {
		return;
	}
	bool const turned = !(board.layers & UPRIGHT);
	unsigned const height = picture.height < HEIGHT ? picture.height : HEIGHT, width = picture.width < WIDTH / 8 ? picture.width : WIDTH / 8;
	const uint8_t* const shapes = hw.shapes + (board.bank & 3) * 0x800u;
	for (unsigned y = 0; y < height; y++) {
		unsigned const line = y % picture.tall, first = (((picture.start + y / picture.tall * picture.width) & 0x3E0) << 3 | (line & 7) << 5) ^ (turned ? 0x1FFF : 0);
		uint32_t* to = arcPicture + y * WIDTH;
		for (unsigned x = 0; x < width; x++) {
			unsigned const at = (turned ? first - x : first + x) & 0x1FFF, cell = at & 0x1F1F;
			unsigned const shape = shapes[board.codes[cell] << 3 | ((turned ? ~line : line) & 7)], bits = board.layers & BITS ? board.bits[at] : 0;
			for (unsigned i = 0; i < 8; i++) {
				unsigned const bit = turned ? i : 7 - i;
				unsigned const field = board.layers & FIELD ? (hw.field[at] >> bit & 1) | (hw.field[at + PICTURE] >> bit & 1) << 1 | (hw.field[at + 2 * PICTURE] >> bit & 1) << 2 : 0;
				*to++ = bits >> bit & 1 ? WHITE : hue(shape >> bit & 1 ? board.looks[cell] : field);
			}
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) arcCpuPercent, TICKS_CYCLE * 100);
	arcClockRate(&board.soundClock, 1, TICKS_CYCLE);
	arcClockRate(&board.stepClock, 1, TICKS_STEP);
}

static void stateLoaded(void) {
	clocksSet();
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	for (unsigned i = 0; i < 2; i++) {
		psgLoaded(&board.psg[i]);
		arcStreamLoaded(&notes[i]);
	}
	crtc6845Loaded(&board.crtc);
	board.length = board.length < TICKS_CHARACTER || board.length > 2 * FRAME ? FRAME : board.length;
	board.asked &= 1, board.coin &= 1;
	bankMap();
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "P3", "DSW", "COIN" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const shapes = arcMemory("tiles"), *const field = arcMemory("playfield");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x14000 || !sound || sound->size < 0x2000 || !shapes || shapes->size < 0x2000 || !field || field->size < 3 * PICTURE) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.program = program->data, hw.shapes = shapes->data, hw.field = field->data;

	memset(&bus, 0, sizeof(bus));
	bus.readOther = mainRead, bus.writeOther = mainWrite, bus.in = nothing, bus.out = mainOut, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0x1FFF, program->data, NULL);
	arcZ80Map(&bus, 0x4000, 0x5FFF, board.ram, board.ram);
	arcZ80Map(&bus, 0x6000, 0x67FF, board.more, board.more);
	arcZ80Map(&bus, 0x8000, 0x9FFF, program->data + 0x8000, NULL);
	arcZ80Map(&bus, 0xA000, 0xBFFF, board.looks, board.looks);
	arcZ80Map(&bus, 0xC000, 0xDFFF, board.codes, board.codes);
	arcZ80Map(&bus, 0xE000, 0xFFFF, board.bits, board.bits);
	bankMap();
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = nothing, soundBus.out = soundOut;
	arcZ80Map(&soundBus, 0x0000, 0x1FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x2000, 0x27FF, board.soundRam, board.soundRam);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / FRAME;
	arcOutput.soundRate = (double) HERTZ / TICKS_STEP / STEPS_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, WORK, 0x4000 };
	arcWatched[1] = (struct ArcWork) { board.more, MORE, 0x6000 };
	arcWatched[2] = (struct ArcWork) { board.looks, PICTURE, 0xA000 };
	arcWatched[3] = (struct ArcWork) { board.codes, PICTURE, 0xC000 };
	arcWatched[4] = (struct ArcWork) { board.bits, PICTURE, 0xE000 };
	arcWatched[5] = (struct ArcWork) { board.soundRam, SOUND_RAM, 0x2000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	board.cpu.vector = board.sound.vector = 0xFF;
	crtc6845Power(&board.crtc);
	arcPpiReset(&board.ppi);
	for (unsigned i = 0; i < 2; i++) {
		psgPower(&board.psg[i]);
		arcStreamSet(&notes[i], arcOutput.soundRate, arcOutput.soundRate, 0.50 * 0.5);
	}
	board.length = FRAME, board.sync = INT32_MAX;
	bankMap();
}

static int32_t sooner(int32_t a, int32_t b) {
	return a < b ? a : b;
}

// From one blank's start to the next. A program that makes the picture shorter than what has gone by of it has ended it.
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	int32_t end = 0;
	bool const coin = !(*hw.port[COIN] & 1);
	clocksSet();
	board.cpu.nmi |= coin && !board.coin;
	board.coin = coin;
	while (end < board.crtc.blank + board.length) {
		int32_t next = sooner(sooner(end + SLICE, board.crtc.blank + board.length), sooner(board.sync, crtc6845Next(&board.crtc, TICKS_CHARACTER)));
		next = next < end ? end : next;
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, (uint64_t) next));
		arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, (uint64_t) next));
		end = next;
		crtc6845To(&board.crtc, end, TICKS_CHARACTER, BLANK);
		if (end >= board.sync) {
			board.cpu.irq = 1;
			board.sound.nmi |= !board.asked;
			board.asked = 1, board.sync = INT32_MAX;
		}
	}
	show();
	psgToTicks(0, (uint64_t) end);
	psgToTicks(1, (uint64_t) end);
	unsigned const n = notes[0].count ? notes[0].count - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes[0], sums, n);
	arcStreamMix(&notes[1], sums, n);
	arcSoundFinish(sums, n);
	int64_t const steps = arcClockFrame(&board.stepClock, (uint64_t) end);
	psgFrame(&board.psg[0], steps);
	psgFrame(&board.psg[1], steps);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, (uint64_t) end));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, (uint64_t) end));
	crtc6845Frame(&board.crtc, end);
	syncSet();
}

static void mode(void) {
}

const struct ArcBoard flipjackBoard = { "Jackson's pinball board", load, unload, power, frame, mode };
