/* Copyright (c) David Haywood, Pierpaolo Prazzoli
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sigma/r2dtank.cpp (BSD-3-Clause). */

// Sigma's board of 1980: a 6809 and a picture of one bit a dot with a color for each eight, laid out by a 6845, and a 6802 with two AY-3-8910s

#include "r2dtank.h"
#include "../cpu6801.h"
#include "../cpu6809.h"
#include "../crtc6845.h"
#include "../pia.h"
#include "../psg.h"

#include <stdio.h>
#include <string.h>

enum {                                                  // ticks: the 6809's cycles, which are the 6845's characters
	CPU_HERTZ = 700000, SOUND_HERTZ = 3579545, PSG_HERTZ = SOUND_HERTZ / 4, WIDTH = 256, HEIGHT = 224, COLUMNS = 45, LINES = 276, SLICE = 16,
	PULSE = 49,                                    // the 74LS123's 70 microseconds
	RAM = 0x8000, BITS = 0, SHADES = 0x4000, VIDEO = 0x2000, KEPT = 8, STEPS_SAMPLE = 2, CHIPS = 2,
};
enum Port { IN0, IN1, DSWA, DSWB, PORTS };
enum { MAIN, SOUND };                                  // the PIAs. Both ask the 6809 for interrupts

static struct {
	struct Arc6809 cpu;
	struct Arc6801 sound;
	struct ArcClock soundClock, stepClock;
	struct Pia pia[2];
	struct Crtc6845 crtc;
	struct Psg psg[CHIPS];
	int32_t length, blank;                         // a frame's, and how much of it is the blank and the first line that is seen
	int32_t unseen;                                // the blank alone
	int32_t falls;                                 // when the 74LS123's pulse ends; its next begins with the end of that line
	uint8_t ram[RAM];
	uint8_t command, answer;                       // the two processors' to each other
	uint8_t chosen;                                // what the 6802 is going to say to which AY-3-8910
	uint8_t pulse, flipped;
	uint8_t spare[3];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* program;
} hw;
static uint8_t kept[KEPT];
static struct Arc6809Bus bus;
static struct Arc6801Bus soundBus;
static struct ArcStream notes[CHIPS];

// --- The sound ---

static uint8_t switchRead(unsigned port) {
	return port ? 0xFF : (uint8_t) *hw.port[DSWB];
}

static uint8_t otherRead(unsigned port) {
	return (uint8_t) *hw.port[port ? DSWA : IN1];
}

static struct PsgWiring const wiring[CHIPS] = { { .steps = STEPS_SAMPLE, .in = switchRead }, { .steps = STEPS_SAMPLE, .in = otherRead } };

static void notesTo(unsigned n, uint64_t ticks) {
	psgTo(&board.psg[n], &wiring[n], arcCycles(&board.stepClock, ticks), &notes[n]);
}

static uint8_t soundIn(unsigned port) {
	uint8_t data = 0;
	for (unsigned n = 0; n < CHIPS && !port; n++) {
		data = board.chosen >> (3 + n) & 1 ? psgRead(&board.psg[n], &wiring[n]) : data;
	}
	return data;
}

static void soundOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	if (port) {
		board.chosen = data;
		return;
	}
	for (unsigned n = 0; n < CHIPS; n++) {
		if (!(board.chosen >> (3 + n) & 1)) {
			continue;
		} else if (board.chosen & 4) {
			psgAddress(&board.psg[n], data);
		} else {
			notesTo(n, arcTicks(&board.soundClock, board.sound.clock));
			psgWrite(&board.psg[n], &wiring[n], data);
		}
	}
}

static void asks(void) {
	bool const wanted = piaAsks(&board.pia[MAIN], 0) || piaAsks(&board.pia[MAIN], 1) || piaAsks(&board.pia[SOUND], 0) || piaAsks(&board.pia[SOUND], 1);
	board.cpu.irq = wanted ? board.cpu.irq | 1 : 0;
}

static struct PiaBus const soundPia = { .in = soundIn, .out = soundOut, .asks = asks };

static uint8_t soundRead(uint16_t at) {
	return at >= 0xD000 && at < 0xD004 ? piaRead(&board.pia[SOUND], &soundPia, at & 3) : at == 0xF000 ? board.command : 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at >= 0xD000 && at < 0xD004) {
		piaWrite(&board.pia[SOUND], &soundPia, at & 3, data);
	} else if (at == 0xF000) {
		// (When a tune has ended it says FF here. MAME takes that for 0, without which it saw the game stop.)
		board.answer = arcMameLike && board.sound.pc == 0xFB12 ? 0 : data;
		arc6809Ask(&board.cpu, 2, 0);
	}
}

// --- The main bus ---

static uint8_t mainIn(unsigned port) {
	return port ? (uint8_t) *hw.port[IN1] : (uint8_t) ((*hw.port[IN0] & 0x7F) | board.pulse << 7);
}

static void mainLine(unsigned port, bool high) {
	board.flipped = port ? !high : board.flipped;
}

static struct PiaBus const mainPia = { .in = mainIn, .line = mainLine, .asks = asks };

static uint8_t readOther(uint16_t at) {
	return at >= 0x8000 && at < 0x8004 ? piaRead(&board.pia[MAIN], &mainPia, at & 3) : at == 0x8004 ? board.answer : at >= 0xC000 && at < 0xC000 + KEPT ? kept[at & 7]
		: at >= 0xC800 && at < 0xC900 ? hw.program[at] : 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0x8000 && at < 0x8004) {
		piaWrite(&board.pia[MAIN], &mainPia, at & 3, (uint8_t) ~data);
	} else if (at == 0x8004) {
		board.command = (uint8_t) ~data;
		arc6801Once(&board.sound);
	} else if (at == 0xB000 || at == 0xB001) {
		struct Crtc6845Picture picture;
		crtc6845To(&board.crtc, (int32_t) board.cpu.clock, 1, board.unseen);
		crtc6845Write(&board.crtc, at & 1, data);
		if (at & 1 && crtc6845Picture(&board.crtc, &picture)) {
			board.length = (int32_t) (picture.columns * picture.lines);
			board.unseen = (int32_t) (picture.columns * (picture.lines - picture.height)), board.blank = board.unseen + (int32_t) picture.width;
			board.falls = PULSE - (int32_t) (picture.columns - picture.width);
			crtc6845To(&board.crtc, (int32_t) board.cpu.clock, 1, board.unseen);
		}
	} else if (at >= 0xC000 && at < 0xC000 + KEPT) {
		kept[at & 7] = data;
	}
}

// --- The picture ---

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	struct Crtc6845Picture p;
	bool const fine = crtc6845Picture(&board.crtc, &p), turned = board.flipped && arcMameLike;  // (it isn't turned round for the second player here)
	for (unsigned y = 0; y < HEIGHT; y++) {
		uint32_t* const to = arcPicture + y * arcOutput.width;
		for (unsigned x = 0; x < WIDTH; x++) {
			unsigned const row = fine ? y / p.tall : 0, at = fine ? p.start + row * p.width + x / 8 : 0;
			unsigned const byte = ((at << 3 & 0x1F00) | (fine ? y % p.tall << 5 & 0xE0 : 0) | (at & 0x1F)) ^ (turned ? VIDEO - 1 : 0);
			bool const lit = fine && y < p.height && x < p.width * 8 && board.ram[BITS + byte] >> (turned ? x & 7 : 7 - (x & 7)) & 1;
			unsigned const color = lit ? board.ram[SHADES + byte] >> 5 : 0;
			to[x] = (color & 4 ? 0xFF0000 : 0) | (color & 2 ? 0x00FF00 : 0) | (color & 1 ? 0x0000FF : 0);
		}
	}
}

// --- Loading ---

static void clocksSet(uint64_t rest, uint64_t stepRest) {
	arcClockSet(&board.soundClock, SOUND_HERTZ, 4 * CPU_HERTZ);
	arcClockSet(&board.stepClock, PSG_HERTZ, PSG_CLOCKS * CPU_HERTZ);
	board.soundClock.rest = rest % board.soundClock.base, board.stepClock.rest = stepRest % board.stepClock.base;
}

static void stateLoaded(void) {
	clocksSet(board.soundClock.rest, board.stepClock.rest);
	arc6809Loaded(&board.cpu);
	arc6801Loaded(&board.sound);
	piaLoaded(&board.pia[MAIN]);
	piaLoaded(&board.pia[SOUND]);
	for (unsigned n = 0; n < CHIPS; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
	board.length = board.length < COLUMNS || board.length > 2 * COLUMNS * LINES ? COLUMNS * LINES : board.length;
	board.pulse &= 1, board.flipped &= 1;
	crtc6845Loaded(&board.crtc);
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "DSWA", "DSWB" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x10000 || !sound || sound->size < 0x10000) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.program = program->data;
	memset(kept, 0, sizeof(kept));
	arcKept.data = kept, arcKept.size = sizeof(kept);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc6809Map(&bus, 0x0000, 0x7FFF, board.ram, board.ram);
	arc6809Map(&bus, 0xC800, 0xFFFF, program->data + 0xC800, NULL);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.kind = ARC_6802, soundBus.read = soundRead, soundBus.write = soundWrite;
	for (unsigned i = 0xF8; i < 0x100; i++) {
		soundBus.pages[i] = sound->data + i * 0x100;
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) CPU_HERTZ / (COLUMNS * LINES);
	arcOutput.soundRate = (double) PSG_HERTZ / PSG_CLOCKS / STEPS_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram + 0x6000, VIDEO, 0x6000 };
	arcWatched[1] = (struct ArcWork) { board.ram + 0x2000, VIDEO, 0x2000 };
	arcWatched[2] = (struct ArcWork) { board.ram + BITS, VIDEO, BITS };
	arcWatched[3] = (struct ArcWork) { board.ram + SHADES, VIDEO, SHADES };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet(0, 0);
	arc6809Power(&board.cpu, &bus);
	arc6801Power(&board.sound, &soundBus);
	for (unsigned n = 0; n < CHIPS; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], arcOutput.soundRate, arcOutput.soundRate, 0.25 * 0.5);
	}
	piaPower(&board.pia[MAIN]);
	piaPower(&board.pia[SOUND]);
	piaReset(&board.pia[MAIN], &mainPia);
	piaReset(&board.pia[SOUND], &soundPia);
	crtc6845Power(&board.crtc);
	board.length = COLUMNS * LINES, board.blank = board.length + 1, board.unseen = COLUMNS * (LINES - HEIGHT), board.falls = PULSE;
	board.pulse = 1;                               // (the 6845's reset starts one)
	piaFirst(&board.pia[MAIN], &mainPia, 0, true);
}

static void pulseSet(bool high) {
	board.pulse = high;
	piaFirst(&board.pia[MAIN], &mainPia, 0, high);
}

static int32_t sooner(int32_t a, int32_t b) {
	return a < b ? a : b;
}

// From one blank's start to the next. The end of every line starts the 74LS123's pulse anew, so that it only ends in the blank.
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	int32_t at = 0, rises = INT32_MAX;
	while (at < board.crtc.blank + board.length) {
		if (board.pulse && at >= board.falls && rises == INT32_MAX) {
			pulseSet(false);
		} else if (!board.pulse && at >= rises) {
			pulseSet(true);
		}
		int32_t next = sooner(sooner(at + SLICE, board.crtc.blank + board.length), crtc6845Next(&board.crtc, 1));
		next = board.pulse && at < board.falls ? sooner(next, board.falls) : board.pulse ? next : sooner(next, rises);
		arc6809Run(&board.cpu, &bus, next);
		arc6801Run(&board.sound, &soundBus, arcCycles(&board.soundClock, (uint64_t) next));
		at = next;
		rises = crtc6845To(&board.crtc, at, 1, board.unseen) ? board.crtc.blank + board.blank : rises;
	}
	show();
	notesTo(0, (uint64_t) at);
	notesTo(1, (uint64_t) at);
	unsigned const n = notes[0].count ? notes[0].count - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes[0], sums, n);
	arcStreamMix(&notes[1], sums, n);
	arcSoundFinish(sums, n);
	board.cpu.clock -= at;
	crtc6845Frame(&board.crtc, at);
	arc6801Frame(&board.sound, arcClockFrame(&board.soundClock, (uint64_t) at));
	int64_t const steps = arcClockFrame(&board.stepClock, (uint64_t) at);
	psgFrame(&board.psg[0], steps);
	psgFrame(&board.psg[1], steps);
}

static void mode(void) {
}

const struct ArcBoard r2dtankBoard = { "Sigma's board of 1980", load, unload, power, frame, mode };
