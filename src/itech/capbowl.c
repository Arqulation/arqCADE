/* Copyright (c) Zsolt Vasvari
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's itech/capbowl.cpp (BSD-3-Clause). */

#include "capbowl.h"
#include "itech.h"
#include "../ticket.h"
#include "../konami/small.h"

#include <string.h>

// Two 6809s, and a picture of 16 colors a line out of 64 KB that a TMS34061 looks after. The first 32 bytes of each line are its colors.
// The picture's shape is what the program gives that chip: 253 of its clocks a line, 263 lines. Its clock is a guess: half of the board's crystal of
// 8 MHz, two dots each, which makes 60.1 pictures a second. (MAME has 57, and 256 lines.)
enum { CRYSTAL = 8000000, CPU_HERTZ = CRYSTAL / 4, DOTS = 506, LINES = 263, WIDTH = 360, SEEN = 245, SEEN_BOWLRAMA = 240 };
enum { MAME_LINES = 256, MAME_HERTZ = 57 * MAME_LINES * WIDTH, MAME_STRIP = 32, MAME_LAST = 224 };  // MAME's picture is made in strips
enum { MAIN, AUDIO };                                        // the processors
enum { IN0, IN1, TRACK_Y, TRACK_X, SERVICE };                // ports
enum { ROW, BANK, COMMAND, WAS_Y, WAS_X };                   // small.registers: what 4000, 4800 and 6000 hold, and the ball when it was last looked after
enum { KEPT = 0, KEPT_SIZE = 0x800, OTHER = 0x800, OTHER_SIZE = 0x800, RAM_ALL = 0x1000 };  // small.ram
enum { BANKS = 0x10000, BANK_SIZE = 0x4000, BANKS_COUNT = 6 };  // of the program's region: pictures
enum { VIDEO_SIZE = 0x10000, COLORS = 16, COLORS_SIZE = 2 * COLORS };
enum { MOVES = 0 };                                          // alarms: the TMS34061's interrupt
enum { TICKETS = CRYSTAL / 10 };                             // the dispenser's switch stays for a tenth of a second
enum { WATCHDOG = (int) (CRYSTAL * 0.32231) };               // sixteen turns of a 555, but for the first half

static struct {
	struct Tms34061 tms;
	struct ArcTicket ticket;
	uint32_t blit;                                           // where bowlrama's pictures are read
	uint8_t spare[4];
	uint8_t video[VIDEO_SIZE];
} board;
static struct {
	const uint8_t* pictures;                                 // bowlrama's, or NULL
	uint32_t size;
} hw;

static int64_t tenth(void) {                                 // of a second, in the picture's dots
	return (int64_t) TICKETS * smallHw.hertz / CRYSTAL;
}

static void videoAsks(bool on) {
	smallFirq(MAIN, on);
}

static const struct ItechVideo video = { &board.tms, { board.video, NULL, VIDEO_SIZE }, MOVES, 2, COLORS_SIZE, videoAsks };

static void videoMeets(void) {
	itechVideoMet(&video);
}

// --- The processors ---

// bowlrama has its pictures behind a counter: a byte at a time, and which halves of it are clear
static uint8_t blitRead(unsigned at) {
	uint8_t const data = hw.pictures[board.blit % hw.size];
	switch (at) {
	case 0: return (uint8_t) ((data & 0xF0 ? 0 : 0xF0) | (data & 0x0F ? 0 : 0x0F));
	case 4:
		board.blit = (board.blit + 1) & 0x3FFFF;
		return data;
	default: return 0;
	}
}

static void blitWrite(unsigned at, uint8_t data) {
	switch (at) {
	case 0x08: board.blit = (board.blit & 0x00FFFF) | (uint32_t) data << 16; break;
	case 0x17: board.blit = (board.blit & 0xFF00FF) | (uint32_t) data << 8; break;
	case 0x18: board.blit = (board.blit & 0xFFFF00) | data; break;
	default: break;
	}
}

static uint8_t ball(unsigned port, unsigned track, unsigned was) {
	return (uint8_t) ((smallPort(port) & 0xF0) | ((smallPort(track) - small.registers[was]) & 0x0F));
}

static uint8_t mainRead(uint16_t at) {
	if (at < 0x20 && hw.pictures) {
		return blitRead(at);
	}
	if (at >= 0x5800 && at < 0x6000) {
		return itechVideoRead(&video, at >> 8 & 3, small.registers[ROW], at & 0xFF);
	}
	return at == 0x7000 ? ball(IN0, TRACK_Y, WAS_Y) : at == 0x7800 ? ball(IN1, TRACK_X, WAS_X) : 0;
}

static void mapSet(void);

static void mainWrite(uint16_t at, uint8_t data) {
	if (at < 0x20 && hw.pictures) {
		blitWrite(at, data);
	} else if (at >= 0x5800 && at < 0x6000) {
		itechVideoWrite(&video, at >> 8 & 3, small.registers[ROW], at & 0xFF, data);
	}
	switch (at) {
	case 0x4000: small.registers[ROW] = data; break;
	case 0x4800:
		small.registers[BANK] = (uint8_t) ((data & 0x0C) >> 1 | (data & 1));
		mapSet();
		break;
	case 0x6000:
		smallTo(AUDIO);
		small.registers[COMMAND] = data;
		smallIrq(AUDIO, true);
		break;
	case 0x6800:
		small.registers[WAS_Y] = smallPort(TRACK_Y), small.registers[WAS_X] = smallPort(TRACK_X);
		smallWatchdog();
		break;
	default: break;
	}
}

static uint8_t audioRead(uint16_t at) {
	if (at == 0x1000 || at == 0x1001) {
		return smallSoundRead(0, at & 1);
	}
	if (at == 0x7000) {
		smallIrq(AUDIO, false);
		return small.registers[COMMAND];
	}
	return 0;
}

static void audioWrite(uint16_t at, uint8_t data) {
	if (at == 0x1000 || at == 0x1001) {
		smallSoundWrite(0, at & 1, data);
	} else if (at == 0x6000) {
		smallSoundWrite(1, 0, data);
	}
}

static uint8_t pins(unsigned port) {
	return port ? 0xFF : arcTicketOut(&board.ticket, (int64_t) smallNow(), tenth()) ? 0x00 : 0x80;
}

static void pinsSet(unsigned port, uint8_t data) {
	if (port) {
		arcTicketMotor(&board.ticket, (int64_t) smallNow(), tenth(), data & 0x80);
	}
}

static void musicAsks(bool on) {
	smallFirq(AUDIO, on);
}

static void line(unsigned n) {
	if (n == smallHw.blank && (smallPort(SERVICE) & 1)) {     // the button in the cabinet
		smallNmi(MAIN, true);
		smallNmi(MAIN, false);
	}
	if (n < smallHw.blank && !arcMameLike) {
		smallDrawTo(n + 1);                                  // (a line's memory is read in the blank before it)
	} else if (n < smallHw.blank && n % MAME_STRIP == 0 && n <= MAME_LAST) {
		smallDrawTo(n);
	}
}

// --- The picture ---

static void show(struct KonamiPicture* p) {
	struct KonamiClip const c = konamiClip(p);
	if (tms34061Blank(&board.tms)) {
		konamiPictureFill(p, SEEN * COLORS);
		return;
	}
	konamiPictureUnmark(p);
	for (int y = c.top; y < c.bottom; y++) {
		const uint8_t* const row = board.video + y * TMS34061_ROW;
		uint16_t* const dots = p->dots + (y - p->top) * p->width;
		for (unsigned i = 0; i < COLORS; i++) {
			smallHw.colors[(unsigned) y * COLORS + i] = (row[2 * i] & 15u) * 0x110000 | (row[2 * i + 1] >> 4) * 0x1100u | (row[2 * i + 1] & 15u) * 0x11u;
		}
		for (unsigned x = 0; x < WIDTH; x++) {
			unsigned const two = row[COLORS_SIZE + x / 2];
			dots[x] = (uint16_t) ((unsigned) y * COLORS + (x & 1 ? two & 15 : two >> 4));
		}
	}
}

// --- Loading ---

static void loaded(void) {
	arcTicketLoaded(&board.ticket);
	board.blit &= 0xFFFFFF;
}

static bool boardLoad(void) {
	const struct ArcMemory* const pictures = arcMemory("blitter");
	hw.pictures = pictures ? pictures->data : NULL, hw.size = pictures ? (uint32_t) pictures->size : 0;
	if (!smallRom(MAIN, 0, pictures ? 0x10000 : BANKS + BANKS_COUNT * BANK_SIZE) || !smallRom(AUDIO, 0, 0x10000) || (pictures && !hw.size)) {
		return false;
	}
	memset(small.ram + KEPT, pictures ? 0 : 0xFF, KEPT_SIZE);
	arcKept = (struct ArcKept) { small.ram + KEPT, KEPT_SIZE };
	arcWatched[0] = (struct ArcWork) { small.ram + KEPT, KEPT_SIZE, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + OTHER, OTHER_SIZE, 0 };
	arcWatched[2] = (struct ArcWork) { board.video, VIDEO_SIZE, 0 };
	arcWork = (struct ArcWork) { small.ram + KEPT, KEPT_SIZE, 0x5000 };
	arcStatePart(&board, sizeof(board), NULL);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	tms34061Power(&board.tms);
}

static void mapSet(void) {
	uint8_t* const kept = small.ram + KEPT;
	uint8_t* const other = small.ram + OTHER;
	unsigned const bank = small.registers[BANK];
	if (!hw.pictures) {
		smallMap(MAIN, 0x0000, 0x3FFF, bank < BANKS_COUNT ? smallRom(MAIN, BANKS + bank * BANK_SIZE, BANK_SIZE) : NULL, NULL);
	}
	smallMap(MAIN, 0x5000, 0x57FF, kept, kept);
	smallMap(MAIN, 0x8000, 0xFFFF, smallRom(MAIN, 0x8000, 0x8000), NULL);
	smallMap(AUDIO, 0x0000, 0x07FF, other, other);
	smallMap(AUDIO, 0x8000, 0xFFFF, smallRom(AUDIO, 0x8000, 0x8000), NULL);
}

static const struct SmallChip chips[] = {
	{ .kind = SMALL_S_OPN, .hertz = CRYSTAL / 2, .gain = 0.07, .music = 0.75, .in = pins, .out = pinsSet, .asks = musicAsks },
	{ .kind = SMALL_S_DAC, .hertz = 32 * 48000, .gain = 0.5 }, { .kind = SMALL_S_END },
};
#define MACHINE .hertz = CRYSTAL, .dots = DOTS, .lines = LINES, .mameHertz = MAME_HERTZ, .mameLines = MAME_LINES, .mameLine = WIDTH, .left = 0, \
	.width = WIDTH, .first = 0, .ram = RAM_ALL, .dog = WATCHDOG, .load = boardLoad, .power = power, .map = mapSet, .loaded = loaded, \
	.line = line, .alarms = { videoMeets }, \
	.show = show, .soundRate = 48000, .chips = chips, .ports = { "IN0", "IN1", "TRACKY", "TRACKX", "SERVICE" }, \
	.cpus = { { SMALL_6809, CPU_HERTZ, "maincpu", mainRead, mainWrite, NULL, NULL, false }, \
		{ SMALL_6809, CPU_HERTZ, "audiocpu", audioRead, audioWrite, NULL, NULL, false } }
static const struct SmallMachine machines[] = {
	{ MACHINE, .name = "capbowl", .seen = SEEN },
	{ MACHINE, .name = "bowlrama", .seen = SEEN_BOWLRAMA },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

static void frame(void) {
	smallFrame();
	arcTicketFrame(&board.ticket, (int64_t) smallHw.dots * smallHw.lines);
}

const struct ArcBoard capbowlBoard = { "Incredible Technologies capbowl", load, smallUnload, smallPower, frame, smallMode };
