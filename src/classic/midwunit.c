/* Copyright (c) Alex Pasadyn, Zsolt Vasvari, Ernesto Corvi, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's williams/midwunit.cpp, midwunit_m.cpp, midwayic.cpp and midtunit_v.cpp (BSD-3-Clause). */

// The W unit of 1994 to 1997: the T unit's picture with more ROM behind it, an ADSP-2105 for the sound (DCS), and a PIC16C57 that proves the board by its
// serial number. Where the PIC's program has been read out it runs; for the other sets its numbers are made up, as MAME does it. One game's board can
// change the places of its switches.

#include "../pic16c5x.h"
#include "midtvideo.h"
#include "midwaydcs.h"

#include <stdio.h>
#include <string.h>

enum { VIDEO = 0x80000, RAM = 0x40000, KEPT = 0x6000, PIC_CYCLE = 1200, UPPER = 528, SWITCHES = 8 };
enum { HASTE = 4444, RING = 100 };                     // cycles that MAME takes from the processor: for an answer that isn't there, and for a color of umk3's ring

static struct {
	uint16_t kept[KEPT];
	struct Pic16c5x pic;
	int64_t picEarly;                                  // units by which its first cycle comes before the frame
	struct Later later;                                // what the game tells the PIC
	uint16_t io[SWITCHES];
	uint8_t secret[16];                                // what the PIC without a program tells, one after the other
	uint8_t at;                                        // in it
	uint8_t told, status;                              // on its pins
	uint8_t command, clocked;                          // on the ones that the game drives
	uint8_t places;                                    // of the switches
	uint8_t canWrite;                                  // the next word stays without power
	uint8_t spare;
} board;
static struct {
	const uint16_t* program;
	const uint32_t* ports[4];
	struct Pic16c5xBus pic;                            // without a program: not there
	int64_t picAt;
	bool movesSwitches, hasRing;
} hw;
enum { COMMAND, HELD };                                // what comes later

// --- The PIC ---

static uint8_t picIn(unsigned port) {
	return port == 0 ? board.command : port == 2 ? (uint8_t) (board.clocked << 7) : 0xFF;
}

static void picOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	if (port == 1) {
		board.told = data;
	} else if (port == 2) {
		board.status = data >> 6 & 1;
	}
}

static void picRun(int64_t until) {
	pic16c5xRun(&board.pic, &hw.pic, until);
	hw.picAt = board.pic.clock;
}

static unsigned cpus(struct TurnsCpu* cpus) {
	cpus[0] = (struct TurnsCpu) { picRun, &hw.picAt, PIC_CYCLE, &board.pic.held, (int32_t) board.picEarly };
	return hw.pic.program ? 1 : 0;
}

static void picTold(unsigned what, unsigned data) {
	if (what == COMMAND) {
		board.command = data & 15, board.clocked = data >> 4 & 1;
	} else if (arcMameLike) {                          // (MAME's only starts it anew)
		if (data) {
			pic16c5xReset(&board.pic, &hw.pic);
		}
	} else {
		if (data && !board.pic.held) {
			pic16c5xReset(&board.pic, &hw.pic);
		}
		board.pic.held = (uint8_t) data;
	}
}

static int64_t next(void) {
	return laterNext(&board.later);
}

static void happen(int64_t now) {
	struct LaterOne one;
	while (laterTake(&board.later, now, &one)) {
		picTold(one.what, one.data);
	}
}

static void tell(unsigned what, unsigned data) {       // (in MAME it knows at once, whatever its own time is)
	if (arcMameLike) {
		picTold(what, data);
	} else {
		laterAdd(&board.later, midNow(), what, (uint8_t) data);
		midStop();
	}
}

static void secretsMake(void) {
	unsigned const digits = 1000000 * UPPER + 123456;
	unsigned digit[9], rest = digits;
	for (unsigned i = 9; i--; rest /= 10) {
		digit[i] = rest % 10;
	}
	uint8_t* const s = board.secret;
	memset(s, 0, sizeof(board.secret));
	s[12] = midChance() & 0xFF, s[13] = midChance() & 0xFF;
	unsigned const day = 0x174 * ((unsigned) arcGame.wiredAs->year - 1980) + 0x1F * 11 + 11;
	s[10] = day >> 8 & 0xFF, s[11] = day & 0xFF;
	uint32_t const third = (digit[4] + digit[7] * 10 + digit[1] * 100 + 5 * s[13]) * 0x1BCD + 0x1F3F0;
	uint32_t const second = (digit[6] + digit[8] * 10 + digit[0] * 100 + digit[2] * 10000 + 2 * s[13] + s[12]) * 0x107F + 0x71E259;
	uint32_t const first = (digit[5] * 10 + digit[3] * 100 + s[12]) * 0x245 + 0x3D74;
	for (unsigned i = 0; i < 4; i++) {
		s[3 + i] = second >> 8 * i & 0xFF;
		if (i < 3) {
			s[i] = first >> 8 * i & 0xFF, s[7 + i] = third >> 8 * i & 0xFF;
		}
	}
}

static uint16_t guardRead(void) {
	if (!hw.pic.program) {
		board.status = 1;
	} else if (!arcMameLike) {
		midStop();
	}
	return board.told;
}

static void guardWrite(uint8_t data) {
	if (hw.pic.program) {
		tell(COMMAND, data & 31);
		return;
	}
	board.status = data >> 4 & 1;                      // its clock; the next number comes when that falls
	if (!board.status) {
		board.told = data & 15 ? data & 15 : board.secret[board.at++ & 15];
	}
}

// --- Memory ---

static unsigned placeOf(unsigned n) {                  // of a switch port, as wwfmania's program has chosen them
	static const uint8_t moved[5][5] = {               // which address has port 0, 1, …
		{ 0 }, { 4, 8, 1, 9, 2 }, { 8, 2, 4, 6, 1 }, { 1, 8, 2, 10, 5 }, { 2, 4, 1, 7, 8 },
	};
	n &= 15;
	for (unsigned i = 0; board.places && i < 5; i++) {
		if (moved[board.places][i] == n) {
			return i;
		}
	}
	return n % SWITCHES;
}

static uint16_t ioRead(unsigned n) {
	n = placeOf(n);
	if (n == 4 && hw.pic.program && !arcMameLike) {
		midStop();                                     // (the PIC comes to this time)
	}
	return n < 4 ? (uint16_t) *hw.ports[n] : n == 4 ? (uint16_t) (board.status << 12 | dcsControl()) : 0xFFFF;
}

static void ioWrite(unsigned n, uint16_t data) {
	if (n == 0 && hw.movesSwitches) {
		board.places = data < 5 ? (uint8_t) data : 0;
		return;
	}
	n = placeOf(n) % SWITCHES;
	board.io[n] = data;
	if (n == 1) {
		dcsHold(data & 0x10, midNow());
		midStop();
		if (hw.pic.program) {
			tell(HELD, !(data & 0x20));
		} else if (data & 0x20) {
			board.at = board.status = board.told = 0;
		}
	}
}

static uint16_t memoryRead(uint32_t at) {
	if (at < 0x00400000) {
		return midTVideoRead(at);
	}
	if (at >= 0x02000000 && at < 0x07000000) {
		return midTRomRead(((at - 0x02000000) >> 3) + 0x800000 * midTVideo.bank);
	}
	switch (at >> 19) {
	case 0x01600000 >> 19: return at < 0x01600020 ? guardRead() : 0;
	case 0x01680000 >> 19:
		if (at >= 0x01680020) {
			return 0;
		}
		if (arcMameLike && dcsControl() & DCS_OUTPUT_EMPTY) {
			mid.main.clock += HASTE;
			midStop();
		}
		return dcsRead() & 0xFF;
	case 0x01800000 >> 19: return ioRead(at >> 4);
	case 0x01A00000 >> 19: case 0x01A80000 >> 19: return (at & 0x7FFFF) < 0x100 ? midTBlitRead(at >> 4 & 15) : 0;
	case 0x01B00000 >> 19: return at < 0x01B00020 ? midTVideo.control : 0;
	default: return at >= 0xFF800000 ? hw.program[(at - 0xFF800000) >> 4] : 0;
	}
}

static void memoryWrite(uint32_t at, uint16_t data) {
	if (at < 0x00400000) {
		midTVideoWrite(at, data);
		return;
	}
	if (at >= 0x01000000 && at < 0x01400000) {         // (umk3's ring of colors to come)
		midRam[(at - 0x01000000) >> 4] = data;
		if (at >= 0x0106A060 && at < 0x0106A0A0) {
			mid.main.clock += RING;
		}
		return;
	}
	switch (at >> 19) {
	case 0x01400000 >> 19:
		if (at < 0x01460000 && board.canWrite) {
			board.kept[(at - 0x01400000) >> 4] = data;
			board.canWrite = 0;
		}
		break;
	case 0x01480000 >> 19: board.canWrite = 1; break;
	case 0x01600000 >> 19:
		if (at < 0x01600010) {
			guardWrite((uint8_t) data);
		}
		break;
	case 0x01680000 >> 19:
		if (at < 0x01680010) {
			dcsWrite(data & 0xFF, midNow());
			midStop();
		}
		break;
	case 0x01800000 >> 19: ioWrite(at >> 4 & 0x7FFF, data); break;
	case 0x01A00000 >> 19: case 0x01A80000 >> 19:
		if ((at & 0x7FFFF) < 0x100) {
			midTBlitWrite(at >> 4 & 15, data);
		}
		break;
	case 0x01B00000 >> 19:
		if (at < 0x01B00020) {
			midTVideo.control = data;
			midTVideo.bank = data >> 8 & 3, midTVideo.upper = !(data >> 11 & 1);
		}
		break;
	default: break;
	}
}

// --- The boards ---

static void loaded(void) {
	board.at &= 15, board.status &= 1, board.command &= 15, board.clocked &= 1, board.canWrite &= 1;
	board.places = board.places < 5 ? board.places : 0;
	board.picEarly = board.picEarly < 0 || board.picEarly >= PIC_CYCLE ? 0 : board.picEarly;
	laterLoaded(&board.later);
	if (hw.pic.program) {
		pic16c5xLoaded(&board.pic);
	}
	hw.picAt = board.pic.clock;
}

static void power(void) {
	memset((char*) &board + sizeof(board.kept), 0, sizeof(board) - sizeof(board.kept));
	midTVideoPower();
	if (hw.pic.program) {
		pic16c5xPower(&board.pic, &hw.pic);
	} else {
		secretsMake();
	}
	hw.picAt = 0;
}

static void reset(void) {
	board.places = 0;
}

static void frame(int64_t units) {
	laterFrame(&board.later, units);
	if (hw.pic.program) {
		int64_t const whole = units + board.picEarly;
		board.picEarly = whole % PIC_CYCLE;
		board.pic.clock -= whole / PIC_CYCLE;
		hw.picAt = board.pic.clock;
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[4] = { "IN0", "IN1", "DSW", "IN2" };
	static const struct DcsWiring dcs = { DCS_8K, MID_SECOND, 1.0, NULL };
	const char* const init = arcGame.set->init;
	const struct ArcMemory* const pic = arcMemory("serial_security:pic");
	memset(&hw, 0, sizeof(hw));
	bool const runs = !strcmp(arcGame.set->machine, "wunit_picemu");
	if (runs && pic->size < 0x1000) {
		snprintf(problem, size, "The program of its PIC isn't there.");
		return false;
	}
	hw.movesSwitches = !strcmp(init, "wwfmania");
	hw.hasRing = !strncmp(init, "umk3", 4);
	hw.program = (const uint16_t*) (const void*) arcMemory("maincpu")->data;
	hw.pic = (struct Pic16c5xBus) { .program = runs ? (const uint16_t*) (const void*) pic->data : NULL, .mask = 0x7FF, .banked = true, .three = true, .in = picIn, .out = picOut };
	for (unsigned i = 0; i < 4; i++) {
		hw.ports[i] = arcPort(tags[i]);
	}
	arc34010Map(&midBus, 0x01000000, 0x013FFFFF, midRam, midRam);
	if (hw.hasRing) {
		midBus.write[0x0106A060 >> ARC_34010_PAGE] = NULL;
	}
	arc34010Map(&midBus, 0x01400000, 0x0145FFFF, board.kept, NULL);
	arc34010Map(&midBus, 0x01880000, 0x018FFFFF, mid.colors, mid.colors);
	if (!midTVideoLoad(true, problem, size) || !dcsLoad(&dcs, problem, size)) {
		return false;
	}
	arcStatePart(&board, sizeof(board), NULL);
	arcKept.data = (uint8_t*) board.kept, arcKept.size = sizeof(board.kept);
	arcWatched[1] = (struct ArcWork) { (uint8_t*) mid.colors, sizeof(mid.colors), 0 };
	return true;
}

static const struct MidSound dcs = { dcsPower, dcsReset, dcsCpus, dcsNext, dcsHappen, dcsMix, dcsFrame, &dcsFineUntil };
#define MACHINE(name_) { .name = name_, .program = "maincpu", .cycle = 192, .dot = 150, .clockDots = 1, .dots = 506, .left = 101, .right = 501, \
	.lines = 289, .top = 20, .bottom = 274, .video = VIDEO, .ram = RAM, .command = MID_T_COMMAND, .sound = &dcs, .read = memoryRead, .write = memoryWrite, \
	.line = midTLineDraw, .load = load, .power = power, .reset = reset, .loaded = loaded, .cpus = cpus, .next = next, .happen = happen, .frame = frame }
const struct MidMachine midWunitMadeUp = MACHINE("wunit_picsim"), midWunit = MACHINE("wunit_picemu");
