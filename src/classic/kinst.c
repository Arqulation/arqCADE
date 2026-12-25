/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's rare/kinst.cpp (BSD-3-Clause). */

// Rare's boards of 1994 and 1996: an R4600 that draws every dot of the picture itself into one of two pages of its memory, a hard disk that it plays its
// films and loads its fighters from, and Midway's sound board. The programs in the ROM are packed. The second board has its ports in other places, and
// the kit that makes a second one out of a first proves itself by a counter behind the disk's register for a second drive.

#include "kinst.h"

#include "../ata.h"
#include "../r4600.h"
#include "midwaydcs.h"
#include "turns.h"

#include <stdio.h>
#include <string.h>

enum { SECOND = 100000000, WIDTH = 320, HEIGHT = 240, DOT = 16, DOTS = 406, LINES = 261, LINE = DOTS * DOT, FRAME = LINE * LINES, BLANK = LINE * (LINES - HEIGHT) };
enum { RAM = 0x80000, WORK = 0x800000, ROM = 0x80000, ROM_WAIT = 128, FIRST_PAGE = 0x30000, SECOND_PAGE = 0x58000, SOUND_RATE = 48000 };
enum { BLANK_LINE, DISK_LINE };                        // the processor's interrupts
enum Place { NOWHERE, PICTURE, SOUND_RESET, SOUND_CONTROL, SOUND_DATA, PLACES };

static struct {
	struct R4600 cpu;
	struct Ata disk;
	struct ArcClock soundClock;
	uint32_t written[PLACES];
	uint8_t late;                                      // the first frame begins in a blank that nobody is told of
	uint8_t chosen, counter, a, b;                     // the kit's: what it answers with, if anything
	uint8_t spare[3];
} board;
static uint32_t ram[RAM / 4], work[WORK / 4];
static struct AtaKept kept;
static int64_t cpuAt;                                  // in units
static struct {
	const uint8_t* rom;
	const uint32_t* ports[8];                          // by the place of a register, eight bytes apart
	enum Place places[8];
	uint32_t soundLine;                                // the bit that says that the sound board has taken the last command
	const uint32_t* soundPort;
	bool isKit;
	struct R4600Bus bus;
	struct Turns turns;
} hw;

static int64_t paced(int64_t clock) {
	return arcCpuPercent == 100 ? clock : clock * 100 / arcCpuPercent;
}

static int64_t timeNow(void) {
	int64_t const at = paced(r4600Now());
	return at > 0 ? at : 0;
}

// --- The disk ---

static void diskAsks(bool on) {
	r4600Irq(&board.cpu, DISK_LINE, on);
}

static uint16_t diskRead(unsigned reg) {
	int64_t const due = board.disk.due;
	uint16_t const data = ataRead(&board.disk, &kept, reg, timeNow());
	if (board.disk.due < due) {
		r4600Stop();
	}
	return data;
}

static void diskWrite(unsigned reg, uint16_t data) {
	ataWrite(&board.disk, &kept, reg, data, timeNow());
	r4600Stop();
}

static uint16_t headRead(void) {
	return hw.isKit && board.chosen ? (uint16_t) (board.chosen << 4 | (board.counter ^ board.a ^ board.b)) : diskRead(ATA_HEAD);
}

static void headWrite(uint16_t data) {
	if (hw.isKit) {
		if (!(data & 0x10)) {
			board.chosen = 0;
		} else if (data & 0x40) {
			board.chosen = 5, board.a = data & 15;
		} else {
			board.chosen = 1, board.b = data & 15;
			board.counter = (board.counter + 1) & 15;
		}
	}
	diskWrite(ATA_HEAD, data);
}

// --- Its registers ---

static uint32_t memoryRead(uint32_t at, uint32_t mask) {
	(void) mask;
	if (at >= 0x1FC00000 && at < 0x1FC00000 + ROM) {
		uint32_t data;
		memcpy(&data, hw.rom + (at - 0x1FC00000), 4);
		r4600Wait(ROM_WAIT);
		return data;
	} else if (at >= 0x10000100 && at < 0x10000140) {
		unsigned const reg = at >> 3 & 7;
		return reg == ATA_HEAD ? headRead() : diskRead(reg);
	} else if (at == 0x10000170) {
		return ataState(&board.disk, timeNow());
	}
	const uint32_t* const port = at >= 0x10000080 && at < 0x100000C0 && !(at & 4) ? hw.ports[at >> 3 & 7] : NULL;
	if (!port) {
		return 0xFFFFFFFF;
	} else if (port != hw.soundPort) {
		return *port;
	}
	if (!arcMameLike) {
		r4600Stop();                                   // (the sound board comes to this time)
	}
	return (*port & ~hw.soundLine) | (dcsControl() & DCS_INPUT_EMPTY ? hw.soundLine : 0);
}

static void memoryWrite(uint32_t at, uint32_t data, uint32_t mask) {
	if (at >= 0x10000100 && at < 0x10000140) {
		unsigned const reg = at >> 3 & 7;
		(reg == ATA_HEAD ? headWrite((uint16_t) data) : diskWrite(reg, (uint16_t) data));
		return;
	} else if (at == 0x10000170) {
		ataControl(&board.disk, (uint8_t) data, timeNow());
		r4600Stop();
		return;
	}
	enum Place const place = at >= 0x10000080 && at < 0x100000C0 && !(at & 4) ? hw.places[at >> 3 & 7] : NOWHERE;
	uint32_t const before = board.written[place], now = (before & ~mask) | (data & mask);
	if (place == NOWHERE) {
		return;
	}
	board.written[place] = now;
	if (place == SOUND_RESET) {
		dcsHold(!(now & 1), timeNow());
		r4600Stop();
	} else if (place == SOUND_CONTROL && now & ~before & 2) {
		dcsWrite((uint16_t) board.written[SOUND_DATA], timeNow());
		r4600Stop();
	}
}

// --- Turns ---

static void run(int64_t until) {
	r4600Run(&board.cpu, &hw.bus, (until * arcCpuPercent + 99) / 100);
	cpuAt = paced(board.cpu.clock);
}

static int64_t next(void) {
	int64_t const sound = dcsNext();
	return sound < board.disk.due ? sound : board.disk.due;
}

static void happen(int64_t now) {
	ataHappen(&board.disk, &kept, now);
	dcsHappen(now);
}

// --- The board ---

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	const uint16_t* from = (const uint16_t*) (const void*) &ram[(board.written[PICTURE] & 4 ? SECOND_PAGE : FIRST_PAGE) / 4];
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		uint32_t const r = *from & 31, g = *from >> 5 & 31, b = *from >> 10 & 31;
		from++;
		arcPicture[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
}

static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	hw.turns.count = 1 + dcsCpus(&hw.turns.cpus[1]);
	r4600Irq(&board.cpu, BLANK_LINE, !board.late);
	board.late = 0;
	turnsRun(&hw.turns, 0, BLANK);
	r4600Irq(&board.cpu, BLANK_LINE, false);
	turnsRun(&hw.turns, BLANK, FRAME);
	show();

	board.soundClock.hertz = SOUND_RATE, board.soundClock.base = SECOND;
	int64_t const samples = arcClockFrame(&board.soundClock, FRAME);
	unsigned const n = samples < ARC_SOUND_MAX ? (unsigned) samples : ARC_SOUND_MAX;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	dcsMix(FRAME, sums, n);
	arcSoundFinish(sums, n);

	r4600Frame(&board.cpu, (int64_t) FRAME * arcCpuPercent / 100);
	cpuAt = paced(board.cpu.clock);
	ataFrame(&board.disk, FRAME);
	dcsFrame(FRAME);
}

static void loaded(void) {
	r4600Loaded(&board.cpu);
	ataLoaded(&board.disk);
	ataKeptLoaded(&kept);
	cpuAt = paced(board.cpu.clock);
	board.written[NOWHERE] = 0;
	board.late &= 1, board.chosen &= 5, board.counter &= 15, board.a &= 15, board.b &= 15;
	memset(board.spare, 0, sizeof(board.spare));
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(ram, 0, sizeof(ram));
	memset(work, 0, sizeof(work));
	r4600Power(&board.cpu);
	ataPower(&board.disk);
	board.late = arcMameLike;
	cpuAt = 0;
	dcsPower();
}

static void mode(void) {
}

static void unload(void) {
	ataClose();
}

static bool load(char* problem, size_t size) {
	static const struct { const char* port; enum Place place; } layouts[2][8] = {
		{ { "P1", PICTURE }, { "P2", SOUND_RESET }, { "VOLUME", SOUND_CONTROL }, { "UNUSED", SOUND_DATA }, { "DSW", NOWHERE } },
		{ { "VOLUME", SOUND_CONTROL }, { "DSW", NOWHERE }, { "P2", SOUND_RESET }, { "P1", PICTURE }, { "UNUSED", SOUND_DATA } },
	};
	static const struct DcsWiring dcs = { DCS_2K, SECOND, 1.0, NULL };
	static const char model[] = "ST9150AG";            // the disk that the games ask for
	const char* const machine = arcGame.set->machine;
	const struct ArcMemory* const program = arcMemory("user1");
	bool const isSecond = !strcmp(machine, "kinst2");
	memset(&hw, 0, sizeof(hw));
	hw.isKit = !strcmp(machine, "kinst2uk");
	if ((!isSecond && !hw.isKit && strcmp(machine, "kinst")) || !program || program->size < ROM) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	hw.rom = program->data;
	for (unsigned i = 0; i < 8; i++) {
		hw.ports[i] = layouts[isSecond][i].port ? arcPort(layouts[isSecond][i].port) : NULL;
		hw.places[i] = layouts[isSecond][i].place;
	}
	struct ArcPortLine line = { 0 };
	hw.soundPort = arcPort("VOLUME");
	hw.soundLine = arcPortLines("VOLUME", &line, 1) ? line.mask : 2;
	hw.bus.readOther = memoryRead, hw.bus.writeOther = memoryWrite;
	r4600Map(&hw.bus, 0, RAM - 1, ram, ram, ram);
	r4600Map(&hw.bus, 0x08000000, 0x08000000 + WORK - 1, work, work, work);
	r4600Map(&hw.bus, 0x1FC00000, 0x1FC00000 + ROM - 1, hw.rom, NULL, NULL);
	hw.turns.cpus[0] = (struct TurnsCpu) { run, &cpuAt, 1, NULL, 0 };
	hw.turns.longest = SECOND / 60, hw.turns.fine = SECOND / 2000000, hw.turns.fineUntil = &dcsFineUntil;
	hw.turns.next = next, hw.turns.happen = happen;

	arcStatePart(&board, sizeof(board), loaded);
	arcStatePart(ram, sizeof(ram), NULL);
	arcStatePart(work, sizeof(work), NULL);
	arcStatePart(&kept, sizeof(kept), NULL);
	memset(&kept, 0, sizeof(kept));
	if (!ataOpen(arcGame.disc, SECOND, diskAsks, problem, size) || !dcsLoad(&dcs, problem, size)) {
		return false;
	}
	uint16_t* const identity = ataIdentity();
	for (unsigned i = 0; i < 20; i++) {
		identity[27 + i] = ' ' << 8 | ' ';
	}
	for (unsigned i = 0; i < 4; i++) {
		identity[(strcmp(arcGame.set->init, "kinst") ? 11 : 27) + i] = (uint16_t) (model[2 * i] << 8 | model[2 * i + 1]);
	}
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) SECOND / FRAME, arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcKept = (struct ArcKept) { (uint8_t*) &kept, sizeof(kept) };
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) ram, sizeof(ram), 0 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) work, sizeof(ram), 0x08000000 };
	return true;
}

const struct ArcBoard kinstBoard = { "Rare's boards with a hard disk", load, unload, power, frame, mode };
