/* Copyright (c) Luca Elia, Hau
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's metro/hyprduel.cpp (BSD-3-Clause). */

// Technosoft's boards TEC442 and TEC5000: two 68000s that share all their RAM, and Imagetek's I4220. The first has the program's ROM and the pictures;
// it puts the second one's program into the shared RAM. The second one has the sound chips, and helps out with the game.

#include "hyprduel.h"
#include "i4100.h"
#include "metrosound.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 10000000, FRAMES = 60, WIDTH = 320, HEIGHT = 224, LINES = 262, MIX_RATE = 48000, SAMPLES = MIX_RATE / FRAMES,
	TICKS_FRAME = HEIGHT * LINES * 50, BASE = TICKS_FRAME * FRAMES, TURN = BASE / HERTZ * 64,
	BLIT_MICROS = 500, OUTSIDE_MICROS = 2500, TEMPO_HERTZ = 968,
	SHARED = 0x20000, SMALL = 0x4000, WORK = 0x1C000, SHADOW = 0x4000,
	BLANK_LEVEL = 2, CHIP_LEVEL = 3, SOUND_LEVEL = 1, CALL_LEVEL = 2,
};
#define NEVER UINT64_MAX

enum Waits { WAITS_NOT, WAITS_COMMAND, WAITS_START, WAITS_INTERRUPT };  // for what MAME holds the first 68000
struct Machine {
	const char* name;
	uint32_t shared;                // the bytes of the first of the RAMs
	uint32_t control, video;        // addresses that the first 68000 has
	uint32_t sound;                 // one of the second's
	uint8_t always;                 // the interrupts that can't be let through
	bool tempo;                     // the second has an interrupt at a rate of its own, not from the sound chip
	bool holds;                     // MAME holds the first 68000 at some places until the second has gone on
	struct MetroSoundBoard s;
};
static const struct Machine machines[] = {
	{ "hyprduel", 0x8000, 0x800000, 0x400000, 0x400000, 0xFD, false, true, { .kind = METRO_OPM_BUS, .okiHertz = 2062500, .fm = 0.80, .oki = 0.57 } },
	{ "magerror", 0x20000, 0x400000, 0x800000, 0x800000, 0xFE, true, false, { .kind = METRO_OPLL_BUS, .okiHertz = 2062500, .fm = 1.00, .oki = 0.57 } },
};

static struct {
	struct Arc68k cpu[2];
	struct ArcClock clock[2], tempoClock;
	struct I4100 video;
	uint16_t shared[SHARED / 2], small[SMALL / 2], work[WORK / 2];
	uint64_t blit;                  // when the packed map that was begun is done, or NEVER
	int64_t beats;                  // of the second 68000's own interrupt since the frame's start
	uint8_t blank;                  // the first 68000 hasn't taken the picture's interrupt yet
	uint8_t called, beat;           // the second hasn't taken the first one's, or its own
	uint8_t outside;                // the chip's number 5 is on
	uint8_t starts;                 // the second is let go
	uint8_t waits;                  // enum Waits
	uint8_t late;
	uint8_t spare[1];
} board;
static struct {
	const struct Machine* is;
	const uint32_t* port[4];
	struct I4100Wiring video;
	unsigned lines;                 // of a whole picture
	uint64_t ticksLine;
} hw;
static struct Arc68kBus bus[2];
static int seen;                    // the lines of this picture that are drawn
static unsigned running;            // which 68000 it is

static uint64_t now(void) {
	return arcTicks(&board.clock[running], arc68kNow());
}

// --- Interrupts ---

static void asks(void) {
	arc68kIrq(&board.cpu[0], i4100Level(&board.video, &hw.video) ? CHIP_LEVEL : board.blank ? BLANK_LEVEL : 0);
	if (board.waits == WAITS_INTERRUPT && board.cpu[0].irq) {
		board.waits = WAITS_NOT;
	}
}

static void asksSecond(uint64_t ticks) {
	bool const sound = hw.is->tempo ? board.beat : metroSoundIrq(ticks);
	arc68kIrq(&board.cpu[1], board.called ? CALL_LEVEL : sound ? SOUND_LEVEL : 0);
}

static void acknowledge(int level) {
	if (level == BLANK_LEVEL) {
		board.blank = 0;
		asks();
	}
}

static void acknowledgeSecond(int level) {
	if (level == CALL_LEVEL) {
		board.called = 0;
	} else if (hw.is->tempo) {
		board.beat = 0;
	}
	asksSecond(now());
}

// --- The first 68000's bus ---

static void drawTo(int line) {
	int const to = line < HEIGHT ? line : HEIGHT;
	if (to > seen) {
		i4100Draw(&board.video, &hw.video, seen, to, NULL);
		seen = to;
	}
}

// 0 lets the second 68000 go, 1, 13 and 15 stop it, 12 and 128 ask it for something
static void control(uint16_t data) {
	if (data == 1 || data == 13 || data == 15) {
		board.cpu[1].held = 1;
		board.starts = 0;
	} else if (!data) {
		board.starts = board.cpu[1].held;
		board.waits = arcMameLike ? WAITS_INTERRUPT : WAITS_NOT;
		arc68kStop();
	} else if (data == 12 || data == 128) {
		board.called = 1;
		asksSecond(now());
	}
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0xFFFFFE;
	if (at - hw.is->video < I4100_SPACE) {
		return i4100Read(&board.video, &hw.video, at - hw.is->video);
	} else if (at - 0xE00000 < 8) {
		return (uint16_t) *hw.port[at >> 1 & 3];
	}
	return 0;
}

static void videoWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (at == 0x788A4) {
		data |= hw.is->always;
	}
	if (!arcMameLike && i4100Changes(&board.video, &hw.video, at, data, mask)) {
		drawTo((int) (now() / hw.ticksLine) + 1 - (int) (hw.lines - HEIGHT));  // (the line that is being shown stays as it is)
	}
	unsigned const did = i4100Write(&board.video, &hw.video, at, data, mask);
	if (did & I4100_BLITS) {
		board.blit = now() + (uint64_t) BASE * BLIT_MICROS / 1000000;
	}
	if (did & I4100_ASKS) {
		asks();
	}
}

// Two places that MAME watches in the RAM, so that its first 68000 doesn't run ahead of the second
static bool watched(uint32_t at, uint16_t data, uint16_t mask) {
	if (!arcMameLike || !hw.is->holds || at - 0xC00408 > 9 || at == 0xC0040A || at == 0xC0040C) {
		return false;
	}
	uint16_t* const place = &board.shared[(at & 0x7FFF) / 2];
	*place = (uint16_t) ((*place & ~mask) | (data & mask));
	bool const holds = at == 0xC00408 ? mask & 0xFF00 : board.shared[0x40E / 2] || board.shared[0x410 / 2];
	if (holds && !board.waits && !board.cpu[1].held) {
		board.waits = at == 0xC00408 ? WAITS_START : WAITS_COMMAND;
		arc68kStop();
	}
	return true;
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE;
	if (at - hw.is->video < I4100_SPACE) {
		videoWrite(at - hw.is->video, data, mask);
	} else if (at == hw.is->control) {
		control(data);
	} else if (at - 0xC00000 < hw.is->shared && !watched(at, data, mask)) {
		uint16_t* const place = &board.shared[(at - 0xC00000) / 2];
		*place = (uint16_t) ((*place & ~mask) | (data & mask));
	}
}

// --- The second's ---

static uint16_t readSecond(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0xFFFFFE;
	if (at - hw.is->sound < 4) {
		return metroSoundRead(METRO_FM + (at >> 1 & 1), now());
	} else if (at == hw.is->sound + 4) {
		return metroSoundRead(METRO_VOICE, now());
	} else if (at - 0xC00000 < hw.is->shared) {
		board.waits = at == 0xC00408 && board.waits == WAITS_COMMAND ? WAITS_NOT : board.waits;
		return board.shared[(at - 0xC00000) / 2];
	} else if (at >= 0xFE4000) {
		board.waits = at == 0xFFF34C && board.waits == WAITS_START ? WAITS_NOT : board.waits;
		return board.work[(at - 0xFE4000) / 2];
	}
	return 0;
}

static void writeSecond(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE;
	if (at - hw.is->sound < 6 && mask & 0xFF) {
		metroSoundWrite(at - hw.is->sound < 4 ? METRO_FM + (at >> 1 & 1) : METRO_VOICE, (uint8_t) data, now());
		asksSecond(now());
		arc68kStop();
	}
}

// --- Loading ---

static void clocksSet(void) {
	for (unsigned i = 0; i < 2; i++) {
		arcClockRate(&board.clock[i], (uint64_t) HERTZ * arcCpuPercent / 100, BASE);
	}
	arcClockRate(&board.tempoClock, TEMPO_HERTZ, BASE);
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu[0]);
	arc68kLoaded(&board.cpu[1]);
	board.blank &= 1, board.called &= 1, board.beat &= 1, board.outside &= 1, board.starts &= 1, board.late &= 1, board.waits &= 3;
	board.beats = board.beats < 0 || board.beats > 1000 ? 0 : board.beats;
}

static void unload(void) {
	metroSoundUnload();
	memset(&hw, 0, sizeof(hw));
}

// A page of RAM that MAME watches goes through readOther and writeOther in the mode that does as it does
static void sharedMap(void) {
	uint32_t const watchedPage = arcMameLike && hw.is->holds ? 0x1000 : 0;
	arc68kMap(&bus[0], 0xC00000 + watchedPage, 0xC00000 + hw.is->shared - 1, (uint8_t*) board.shared + watchedPage, (uint8_t*) board.shared + watchedPage);
	if (watchedPage) {
		arc68kMap(&bus[0], 0xC00000, 0xC00FFF, board.shared, NULL);
	}
	arc68kMap(&bus[1], 0xC00000, 0xC00000 + hw.is->shared - 1, board.shared, board.shared);
	arc68kMap(&bus[1], 0x000000, SHADOW - 1, board.shared, board.shared);
	arc68kMap(&bus[1], SHADOW, 2 * SHADOW - 1, board.work, NULL);
	for (unsigned i = 0; i < 2; i++) {
		arc68kMap(&bus[i], 0xFE0000, 0xFE3FFF, board.small, board.small);
		arc68kMap(&bus[i], 0xFE4000, 0xFFFFFF, board.work, board.work);
	}
	if (watchedPage) {
		arc68kMap(&bus[1], 0xC00000, 0xC00FFF, NULL, board.shared);
		arc68kMap(&bus[1], 0xFFF000, 0xFFFFFF, NULL, (uint8_t*) board.work + WORK - 0x1000);
	}
}

static bool load(char* problem, size_t size) {
	static const char* const ports[] = { "SERVICE", "DSW", "P1_P2", "SYSTEM" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const pictures = arcMemory("vdp");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]) && !hw.is; i++) {
		hw.is = strcmp(machines[i].name, arcGame.set->machine) ? NULL : &machines[i];
	}
	if (!hw.is || !program || program->size < 0x80000 || !pictures || !pictures->size || !metroSoundLoad(&hw.is->s, BASE, MIX_RATE)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < 4; i++) {
		hw.port[i] = arcPort(ports[i]);
	}
	hw.lines = arcMameLike ? HEIGHT : LINES, hw.ticksLine = TICKS_FRAME / hw.lines;
	hw.video = (struct I4100Wiring) { .kind = I4220, .rom = pictures->data, .size = (uint32_t) pictures->size, .width = WIDTH, .height = HEIGHT,
		.turnedWidth = WIDTH, .turnedHeight = HEIGHT, .late = true };

	memset(bus, 0, sizeof(bus));
	bus[0].readOther = readOther, bus[0].writeOther = writeOther, bus[0].acknowledge = acknowledge;
	bus[1].readOther = readSecond, bus[1].writeOther = writeSecond, bus[1].acknowledge = acknowledgeSecond;
	arcWordsToHost(program->data, program->size);
	arc68kMap(&bus[0], 0, 0x7FFFF, program->data, NULL);
	i4100Map(&board.video, &bus[0], hw.is->video);
	sharedMap();

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = MIX_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.work, sizeof(board.work), 0xFE4000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.shared, sizeof(board.shared), 0xC00000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.video.map[0], sizeof(board.video.map[0]), hw.is->video };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.video.map[1], sizeof(board.video.map[1]), hw.is->video + 0x20000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.video.map[2], sizeof(board.video.map[2]), hw.is->video + 0x40000 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.video.sprites, sizeof(board.video.sprites), hw.is->video + 0x74000 };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) board.video.colors, sizeof(board.video.colors), hw.is->video + 0x72000 };
	arcWatched[7] = (struct ArcWork) { (uint8_t*) board.video.scroll, sizeof(board.video.scroll), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	i4100Power(&board.video);
	arc68kPower(&board.cpu[0], &bus[0]);
	arc68kPower(&board.cpu[1], &bus[1]);
	board.cpu[1].held = 1;
	metroSoundPower();
	board.blit = NEVER;
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static uint64_t earlier(uint64_t a, uint64_t b) {
	return a < b ? a : b;
}

// Both processors up to there, the first one before the second
static void run(uint64_t until) {
	running = 0;
	int64_t const cycles = arcCycles(&board.clock[0], until);
	while (board.cpu[0].clock < cycles) {
		if (board.waits) {
			board.cpu[0].clock = cycles;
		} else {
			arc68kRun(&board.cpu[0], &bus[0], cycles);
		}
	}
	running = 1;
	if (board.starts) {
		board.starts = 0, board.cpu[1].held = 0;
		arc68kReset(&board.cpu[1], &bus[1]);
	}
	int64_t const second = arcCycles(&board.clock[1], until);
	while (board.cpu[1].clock < second) {
		if (board.cpu[1].held) {
			board.cpu[1].clock = second;
		} else {
			arc68kRun(&board.cpu[1], &bus[1], second);
		}
	}
}

static void lineStarts(unsigned line) {
	int const shown = (int) line - (int) (hw.lines - HEIGHT);
	if (arcMameLike) {
		drawTo(shown + 1);
	}
	if (!line) {
		if (!board.late) {
			i4100Blank(&board.video);
			i4100Ask(&board.video, 0);
			i4100Ask(&board.video, 5);
			board.blank = 1, board.outside = 1;
		}
		board.late = 0;
	} else if (shown > 0 || arcMameLike) {
		i4100Ask(&board.video, 1);
		i4100Ask(&board.video, 4);
	}
	asks();
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * SAMPLES];
	uint64_t const outsideEnd = (uint64_t) BASE * OUTSIDE_MICROS / 1000000;
	clocksSet();
	seen = 0;
	uint64_t at = 0;
	for (unsigned line = 0; line < hw.lines; line++) {
		uint64_t const end = (line + 1) * hw.ticksLine;
		lineStarts(line);
		while (at < end) {
			uint64_t const beat = hw.is->tempo ? arcTicks(&board.tempoClock, board.beats + 1) : NEVER, sound = metroSoundNext();
			uint64_t next = earlier(earlier(at + TURN, end), earlier(beat, board.blit));
			next = earlier(next, board.outside ? outsideEnd : NEVER);
			next = earlier(next, sound == NEVER ? NEVER : sound + 1);
			next = next > at ? next : at + 1;
			run(next);
			at = next;
			if (at >= beat) {
				board.beats++, board.beat = 1;
			}
			if (at >= board.blit) {
				board.blit = NEVER;
				i4100Ask(&board.video, 2);
			}
			if (board.outside && at >= outsideEnd) {
				board.outside = 0;
				i4100Quiet(&board.video, 5);
			}
			asks();
			asksSecond(at);
		}
	}
	drawTo(HEIGHT);
	metroSoundTo(TICKS_FRAME);
	memset(sums, 0, sizeof(sums));
	metroSoundMix(sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);
	metroSoundFrame(TICKS_FRAME);
	arc68kFrame(&board.cpu[0], arcClockFrame(&board.clock[0], TICKS_FRAME));
	arc68kFrame(&board.cpu[1], arcClockFrame(&board.clock[1], TICKS_FRAME));
	int64_t const beats = (int64_t) arcClockFrame(&board.tempoClock, TICKS_FRAME);
	board.beats -= hw.is->tempo ? beats : 0;
	board.blit = board.blit == NEVER ? NEVER : board.blit > TICKS_FRAME ? board.blit - TICKS_FRAME : 0;
}

static void mode(void) {
}

const struct ArcBoard hyprduelBoard = { "Technosoft's board with two 68000s and Imagetek's I4220", load, unload, power, frame, mode };
