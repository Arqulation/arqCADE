/* Copyright (c) Jarek Parchanski, Nicola Salmoria, Mirko Buffoni
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/system1.cpp and sega/system1_v.cpp (BSD-3-Clause). */

// Sega's System 1 and System 2: a Z80, encrypted on most, a second one with two SN76489As, a fixed and a scrolling map of characters and
// 32 objects. What touches what is found as the picture is made: two objects' dots at one place, or an object's and a map's, set a bit
// that the program reads. Time is counted in the 20 MHz crystal's cycles.

#include "system1.h"
#include "mc8123.h"
#include "segacrp2.h"
#include "segacrpt.h"

#include "../cpu8051.h"
#include "../ppi.h"
#include "../sn.h"
#include "../tiles.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	BASE_HERTZ = 20000000, LINE = 640 * 2, LINES = 260, TICKS_FRAME = LINE * LINES, WIDTH = 512, HEIGHT = 224, BLANK = (LINES - HEIGHT) * LINE,  // from the blank's start to line 0
	CPU_HERTZ = BASE_HERTZ / 5, SOUND_HERTZ = 4000000, MCU_HERTZ = 8000000,
	SLICE = 80,                              // the longest that a controller and the main Z80 run without looking at each other
	CALLS = 4, OBJECTS = 32, SIDE = 16, PANEL = 7,
	RAM = 0x1000, OBJECT_RAM = 0x800, COLORS = 0x800, PAGE = 0x800, PAGES = 8, SOUND_RAM = 0x800, WINDOW = 0x4000, TOUCHED = 1024,
};
enum Port { P1, P2, SYSTEM, SWA, SWB, SW12, GUN_X, GUN_Y, TRIGGER, KEYS, PORTS = KEYS + PANEL };
enum Has {                                  // what a machine has
	PIO = 1, NARROW = 2, SECOND = 4, ROWS = 8 | SECOND, MASTER = 16, GUN = 32, FEWER = 64, TWIN = 128, SWAPPED = 256, SLOW = 512, SLOWER = 1024, HALVED = 2048, OWN_CODE = 4096,
};
enum Scramble { NONE, OLDER, NEWER, KEYED };
struct Machine {
	const char* name;
	uint16_t has, chip;
	uint8_t scramble;
};
static const struct Machine machines[] = {
	// With an 8255
	{ "starjack", NARROW | SLOWER, 0, NONE }, { "upndown", SLOW, 5098, OLDER }, { "sys1ppi", 0, 0, NONE }, { "regulus", 0, 5033, OLDER },
	{ "mrviking", NARROW, 5041, OLDER }, { "swat", 0, 5048, OLDER }, { "flickyo", 0, 5051, OLDER }, { "wmatch", NARROW, 5064, OLDER },
	{ "bullfgt", 0, 5065, OLDER }, { "wboy2", 0, 5178, NEWER }, { "wboy6", 0, 5179, NEWER }, { "nob", SWAPPED | HALVED | TWIN, 0, NONE },
	{ "nobb", SWAPPED | HALVED, 0, NONE },
	// With a Z80 PIO
	{ "sys1pio", PIO, 0, NONE }, { "flicky", PIO, 5051, OLDER }, { "thetogyu", PIO, 5065, OLDER }, { "spatter", PIO | NARROW, 5096, OLDER },
	{ "spattera", PIO | NARROW, 5099, OLDER }, { "pitfall2", PIO, 5093, OLDER }, { "seganinj", PIO, 5102, OLDER }, { "seganinja", PIO, 5133, OLDER },
	{ "nprinceso", PIO, 5098, OLDER }, { "imsorry", PIO, 5110, OLDER }, { "teddybb", PIO, 5155, OLDER }, { "teddybboa", PIO, 5111, OLDER },
	{ "myheroj", PIO, 5132, OLDER }, { "_4dwarrio", PIO, 5162, NEWER }, { "wboy", PIO, 5177, NEWER }, { "wboyo", PIO, 5135, OLDER },
	{ "blockgal", PIO | FEWER, 0, KEYED }, { "gardia", PIO | HALVED, 6, NEWER },
	// System 2
	{ "sys2", SECOND, 0, NONE }, { "sys2x", SECOND, 0, KEYED }, { "sys2row", ROWS, 0, NONE }, { "choplift", ROWS | MASTER, 0, NONE },
	{ "shtngmst", SECOND | MASTER | GUN, 0, NONE }, { "gardiab", SECOND | HALVED, 7, NEWER }, { "gardiaj", SECOND | HALVED, 6, NEWER },
	{ "wboysys2", SECOND, 5177, NEWER }, { "wboysys2a", SECOND, 5176, NEWER }, { "wbmlb", SECOND | OWN_CODE, 0, NONE },
	{ "blockgalb", SECOND | OWN_CODE, 0, NONE }, { "ufosensi", ROWS, 0, KEYED }, { "ufosensib", ROWS | OWN_CODE, 0, NONE },
};

struct PioPort {
	uint8_t mode, next, out, in, control, ready;  // next: what the next control word is; in: the lines that are inputs in mode 3
};
static struct {
	struct ArcZ80 cpu, sound;
	struct Arc8051 mcu;
	struct ArcClock clock, soundClock, mcuClock, noiseClock[2];
	struct Sn noise[2];
	struct ArcPpi ppi;
	struct PioPort pio[2];
	uint8_t ram[RAM], objects[OBJECT_RAM], palette[COLORS], pages[PAGES * PAGE], soundRam[SOUND_RAM];
	uint8_t touched[TOUCHED], mapTouched[64];     // object by object; and the maps, in two banks
	uint8_t anyTouched, anyMapTouched;
	uint8_t mode, pageBank, bank;                 // what the video latch and the sound latch's spare bits say
	uint8_t command, soundLine, muted;
	uint8_t calls;                                // how many of a frame's interrupts the sound's Z80 has had
	uint8_t drawn;                                // lines of this picture made so far
	uint8_t mcuControl, mcuLatch, mainLatch, mcuStatus;
	uint8_t step;                                 // of the copy's protection
	uint8_t key, keyClock;                        // the row of the panel that is read
	uint8_t gun, shot, trigger;
	uint8_t late;
	uint8_t spare[7];
	int64_t fetched;                              // when the program's first byte was last read
} board;
static struct {
	const uint32_t* port[PORTS];
	unsigned has;
	uint8_t* program;                             // decrypted in place
	const uint8_t* fixedCode;                     // opcodes for the first 32 KiB, and for the banks from there on
	const uint8_t* bankCode;
	const uint8_t* banks;
	uint8_t bankCount;
	uint8_t firstBit, secondBit;                  // the video latch's bits that choose the bank, the second one's worth two
	uint8_t* opcodes;
	const uint8_t* mcuRom;
	const uint8_t *objects, *mixing;
	uint8_t objectBanks;
	bool start, copy, panel, moved;               // the first jump goes elsewhere; the copy's protection; a mahjong panel; the collision bits' place
	struct ArcTiles characters;
	uint32_t shades[256];
	int left, right;                              // the dots that are seen
	unsigned soundHertz, noiseHertz[2], soundRate;
	unsigned steps[2];                            // of each PSG to a sample
	uint16_t held[2];                             // how long the sound's Z80 waits for each PSG
	bool mcuTime;                                 // the controller is what runs now
} hw;
static uint32_t colors[COLORS];
static uint16_t lines[HEIGHT][WIDTH];
static struct ArcZ80Bus bus, soundBus;
static struct Arc8051Bus mcuBus;
static struct ArcStream noises[2];

static uint8_t input(enum Port port) {
	return (uint8_t) *hw.port[port];
}

// The time, by the clock of whichever of the two is on the main bus
static uint64_t now(void) {
	return hw.mcuTime ? arcTicks(&board.mcuClock, board.mcu.clock) : arcTicks(&board.clock, arcZ80Now());
}

// --- The sound ---

static void noisesTo(uint64_t ticks) {
	for (unsigned n = 0; n < 2; n++) {
		uint32_t const from = noises[n].count;
		snTo(&board.noise[n], hw.steps[n], arcCycles(&board.noiseClock[n], ticks), &noises[n]);
		for (uint32_t i = from; board.muted && i < noises[n].count; i++) {
			noises[n].left[i] = noises[n].right[i] = 0;
		}
	}
}

// Its Z80 is called at lines 224, 32, 96 and 160
static void soundTo(uint64_t ticks) {
	static const uint32_t calls[CALLS] = { 0, BLANK + 32 * LINE, BLANK + 96 * LINE, BLANK + 160 * LINE };
	while (board.calls < CALLS && ticks >= calls[board.calls]) {
		arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, calls[board.calls]));
		board.calls++, board.sound.irq = 1;
	}
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static void soundCalls(bool line) {
	board.sound.nmi |= line && !board.soundLine, board.soundLine = line;
}

// The 8255's port C: the sound's switch, the pages that the program sees, and whether the last command has been taken
static void portC(uint64_t ticks) {
	uint8_t const pins = arcPpiPins(&board.ppi, 2, 0x80), muted = (uint8_t) ((pins ^ (hw.has & SECOND ? 1 : 0)) & 1);
	if (muted != board.muted) {
		noisesTo(ticks);
		board.muted = muted;
	}
	board.pageBank = pins;
	soundCalls(!(pins & 0x80));
}

static uint8_t soundRead(uint16_t at) {
	if (at < 0xE000) {
		return 0;
	} else if (hw.has & PIO) {
		if (board.pio[0].ready) {
			board.pio[0].ready = 0;
			soundCalls(false);
		}
	} else {
		arcPpiTaken(&board.ppi, 0);
		portC(arcTicks(&board.soundClock, arcZ80Now()));
	}
	return board.command;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at >= 0xA000 && at < 0xE000) {
		unsigned const n = at < 0xC000 ? 0 : 1;
		noisesTo(arcTicks(&board.soundClock, arcZ80Now()));
		snWrite(&board.noise[n], data);
		arcZ80Wait(hw.held[n]);
	}
}

static uint8_t nothing(uint16_t port) {
	(void) port;
	return 0;
}

static void nowhere(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void soundAcknowledge(void) {
	board.sound.irq = 0;
}

// --- The picture ---

// One line of a page, as color numbers
static void pageLine(unsigned page, unsigned y, uint16_t* to) {
	bool const turned = board.mode & 0x80;
	y = turned ? 255 - y : y;
	const uint8_t* cell = board.pages + page * PAGE + (y >> 3) * 64;
	for (unsigned column = 0; column < 32; column++, cell += 2) {
		unsigned const what = cell[0] | (unsigned) cell[1] << 8, code = ((what >> 4 & 0x800) | (what & 0x7FF)) % hw.characters.count, color = (what >> 5 & 0xFF) << 3;
		const uint8_t* const dots = hw.characters.dots + code * 64 + (y & 7) * 8;
		uint16_t* const at = to + (turned ? 31 - column : column) * 8;
		for (unsigned i = 0; i < 8; i++) {
			at[turned ? 7 - i : i] = (uint16_t) (color | dots[i]);
		}
	}
}

// One line of the objects, from the first on, each over those before it
static void objectsLine(int y, uint16_t* to) {
	bool const turned = board.mode & 0x80;
	int const aside = hw.has & SECOND ? (turned ? -14 : 14) : 0;
	for (unsigned n = 0; n < OBJECTS && board.objects[n * 16] != 0xFF; n++) {
		const uint8_t* const o = board.objects + n * 16;
		int const top = turned ? 255 - o[1] : o[0] + 1, bottom = turned ? 255 - o[0] : o[1] + 1;
		if (y < top || y >= bottom) {
			continue;
		}
		uint16_t at = (uint16_t) ((o[6] | o[7] << 8) + (y - top + 1) * (o[4] | o[5] << 8));
		const uint8_t* const rom = hw.objects + ((o[3] >> 7 | (o[3] >> 5 & 2) | (o[3] >> 3 & 4)) % hw.objectBanks) * 0x8000u;
		// (An address with its highest bit set goes backwards.)
		bool const back = at & 0x8000;
		for (int x = ((o[2] | o[3] << 8) & 0x1FF) + aside; x < WIDTH; x += 4, at = (uint16_t) (at + (back ? -1 : 1))) {
			uint8_t const pair = rom[at & 0x7FFF];
			for (unsigned half = 0; half < 2; half++) {
				uint8_t const dot = !half == !(at & 0x8000) ? pair >> 4 : pair & 15;
				if (dot == 15) {
					x = WIDTH;
					break;
				}
				for (int i = 0; dot && i < 2; i++) {
					int const place = turned ? 0x1FE - (x + (int) half * 2 + i) : x + (int) half * 2 + i;
					if (place >= hw.left && place < hw.right) {
						if (to[place] & 15) {
							board.touched[(to[place] >> 4 & 31) + 32 * n] = board.anyTouched = 1;
						}
						to[place] = (uint16_t) (n * 16 | dot);
					}
				}
			}
		}
	}
}

static void drawLine(unsigned y) {
	uint16_t* const to = lines[y];
	if (board.mode & 0x10) {
		memset(to, 0, sizeof(lines[y]));
	} else {
		const uint8_t* const r = board.pages;
		bool const turned = board.mode & 0x80, second = hw.has & SECOND;
		int across, down;
		if (!second) {
			across = (int16_t) ((r[0xFFC] | r[0xFFD] << 8) + 28), down = r[0xFBD];
			across = turned ? 640 - (across & 0x1FF) : across, down = turned ? 764 - down : down;
		} else {
			unsigned const row = (hw.has & ROWS) == ROWS ? y >> 3 : 0, at = turned ? ((hw.has & ROWS) == ROWS ? 0x7FE - row * 2 : 0x7F6) : 0x7C0 + row * 2;
			across = ((r[at] | r[at + 1] << 8) & 0x1FF) - 502, down = turned ? 1024 - r[0x784] : r[0x7BA];
			across = turned ? 1034 - across : across;
		}
		uint16_t front[256], back[2][256], objects[WIDTH] = { 0 };
		unsigned const from = (y + (unsigned) down) & 0x1FF;
		pageLine(second ? 0 : 1, y, front);
		pageLine(second ? r[0x740 + (from >> 8) * 4] & 7 : 0, from & 255, back[0]);
		pageLine(second ? r[0x742 + (from >> 8) * 4] & 7 : 0, from & 255, back[1]);
		objectsLine((int) y, objects);
		for (int x = hw.left; x < hw.right; x++) {
			int const away = x - across;
			unsigned const behind = (unsigned) (arcMameLike ? away / 2 : away >> 1) & 0x1FF;
			unsigned const f = front[x >> 1], b = back[behind >> 8][behind & 255], o = objects[x];
			unsigned const what = hw.mixing[(o & 15 ? 0 : 0x01) | (f & 7 ? 0 : 0x02) | (f >> 9 & 3) << 2 | (b & 7 ? 0 : 0x10) | (b >> 9 & 3) << 5];
			if (!(what & 4)) {
				board.mapTouched[(what & 8) << 2 | o >> 4] = board.anyMapTouched = 1;
			}
			to[x] = (uint16_t) ((what & 3) == 0 ? o : (what & 3) == 1 ? 0x200 | (f & 0x1FF) : 0x400 | (b & 0x1FF));
		}
	}
	if (!arcMameLike) {  // (MAME has the colors of the frame's end on all of it)
		uint32_t* const seen = arcPicture + y * (unsigned) arcOutput.width;
		for (int x = 0; x < arcOutput.width; x++) {
			seen[x] = colors[to[hw.left + x]];
		}
	}
}

static void drawTo(unsigned line) {
	for (; board.drawn < line && board.drawn < HEIGHT; board.drawn++) {
		drawLine(board.drawn);
	}
}

// Before what has been touched is looked at, or what is drawn changes. MAME makes the line that it is in then too.
static void drawNow(void) {
	if (arcMameLike) {
		uint64_t const ticks = now() - (hw.mcuTime ? 0 : 3 * 5) + 1;
		drawTo(ticks < BLANK ? 0 : (unsigned) (ticks - BLANK) / LINE + 1);
	}
}

// --- The bus ---

// The program waits for the maps' RAM until its turn comes, every 3.2 cycles
static void mapsWait(void) {
	if (!hw.mcuTime) {
		unsigned const since = (unsigned) ((arcZ80Now() - 3) * 10 - 16 + 320) % 32;
		arcZ80Wait((32 - since + 5) / 10);
	}
}

static uint32_t mapsAt(uint16_t at) {
	return (at & 0xFFFu) | (hw.has & SECOND ? (board.pageBank >> 1 & 3u) * 0x1000 : 0);
}

static uint8_t readOther(uint16_t at) {
	if (at < 0x100) {  // (only with a program whose first jump goes elsewhere than it says)
		int64_t const then = board.fetched;
		if (!at) {
			board.fetched = arcZ80Now();
		}
		return at == 1 && arcZ80Now() - then < 8 ? 0x80 : hw.program[at];
	} else if (at >= 0xE000 && at < 0xF000) {
		mapsWait();
		return board.pages[mapsAt(at)];
	} else if (at < 0xC000 || (at >= 0xD000 && !(at >= 0xF000 && !hw.moved)) || (at < 0xD000 && !hw.moved)) {
		return 0;
	}
	drawNow();
	switch (at >> 10 & 3) {
	case 0: return (uint8_t) (board.mapTouched[at & 0x3F] | 0x7E | board.anyMapTouched << 7);
	case 2: return (uint8_t) (board.touched[at & 0x3FF] | 0x7E | board.anyTouched << 7);
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0xE000 && at < 0xF000) {
		mapsWait();
		uint32_t const place = mapsAt(at);
		if (hw.has & SECOND && place >= 0x740 && place < 0x748 && !(place & 1)) {
			drawNow();
		}
		board.pages[place] = data;
	} else if (at >= 0xD800 && at < 0xE000) {
		board.palette[at & 0x7FF] = data;
		colors[at & 0x7FF] = hw.shades[data];
	} else if (at >> 12 == (hw.moved ? 12 : 15)) {
		drawNow();
		switch (at >> 10 & 3) {
		case 0: board.mapTouched[at & 0x3F] = 0; break;
		case 1: board.anyMapTouched = 0; break;
		case 2: board.touched[at & 0x3FF] = 0; break;
		default: board.anyTouched = 0; break;
		}
	}
}

static void bankSet(void) {
	const uint8_t* const from = hw.banks + (board.bank % hw.bankCount) * WINDOW;
	const uint8_t* const code = hw.bankCode ? hw.bankCode + (board.bank % hw.bankCount) * WINDOW : from;
	arcZ80Map(&bus, 0x8000, 0xBFFF, from, NULL);
	for (unsigned page = 0; page < WINDOW >> 8; page++) {
		bus.fetch[0x80 + page] = code + (page << 8);
	}
}

static void latchWrite(uint8_t data) {  // (bits 0 and 1: the coin counters)
	if (hw.panel) {
		board.key = data & 2 && !board.keyClock ? (uint8_t) ((board.key + 1) % PANEL) : board.key;
		board.keyClock = data & 2;
	}
	if (hw.has & (MASTER | TWIN)) {
		board.mcu.int1 = !(data & 0x40);
	}
	if (hw.firstBit) {
		board.bank = (uint8_t) ((data & hw.firstBit ? 1 : 0) | (data & hw.secondBit ? 2 : 0));
		bankSet();
	}
	board.mode = data;
}

static void commandWrite(uint8_t data) {
	soundTo(now());
	board.command = data;
}

static void ppiWrite(unsigned n, uint8_t data) {
	bool const all = n == 3 && data & 0x80;
	soundTo(now());
	arcPpiWrite(&board.ppi, n, data);
	if (n == 0 || all) {
		board.command = arcPpiPins(&board.ppi, 0, 0);
	}
	if (n == 1 || all) {
		latchWrite(arcPpiPins(&board.ppi, 1, 0x40));
	}
	if (n != 1) {
		portC(now());
	}
}

static uint8_t pioRead(unsigned n) {
	const struct PioPort* const p = &board.pio[n & 1];
	if (n & 2) {
		return (uint8_t) ((board.pio[0].control & 0xC0) | board.pio[1].control >> 4);
	}
	return p->mode == 3 ? p->out & (uint8_t) ~p->in : p->mode == 0 ? p->out : 0;
}

static void pioOut(unsigned n) {
	const struct PioPort* const p = &board.pio[n];
	uint8_t const pins = p->mode == 3 ? p->in | p->out : p->out;
	if (n) {
		latchWrite(pins);
	} else {
		commandWrite(pins);
	}
}

static void pioReady(unsigned n, bool ready) {
	board.pio[n].ready = ready;
	if (!n) {
		soundCalls(ready);
	}
}

static void pioWrite(unsigned n, uint8_t data) {
	enum { ANY, DIRECTION, MASK };
	struct PioPort* const p = &board.pio[n & 1];
	soundTo(now());
	if (!(n & 2)) {
		p->out = data;
		if (p->mode == 0) {
			pioReady(n, false);
			pioOut(n);
			pioReady(n, true);
		} else if (p->mode == 3) {
			pioOut(n);
		}
	} else if (p->next != ANY) {
		p->in = p->next == DIRECTION ? data : p->in;
		p->next = ANY;
	} else if ((data & 15) == 15) {
		p->mode = data >> 6;
		if (p->mode == 0) {
			pioOut(n & 1);
			pioReady(n & 1, true);
		} else if (p->mode == 3) {
			pioReady(n & 1, false);
			p->next = DIRECTION;
		}
	} else if ((data & 15) == 7) {
		p->control = data;
		p->next = data & 0x10 ? MASK : ANY;
	} else if ((data & 15) == 3) {
		p->control = (data & 0x80) | (p->control & 0x7F);
	}
}

static uint8_t in(uint16_t at) {
	unsigned const port = at & 0x1F;
	if (hw.copy) {
		switch (port) {
		case 0x02: return 0;
		case 0x03: return board.step;
		case 0x1C: return 0x80;
		default: break;
		}
	} else if (hw.has & TWIN && (port == 0x18 || port == 0x1C)) {
		return port == 0x18 ? board.mainLatch : board.mcuStatus;
	} else if (hw.has & GUN && port >= 0x10) {
		switch (port) {
		case 0x10: case 0x11: return board.gun;
		case 0x12: case 0x13: return (uint8_t) ~(board.shot << 6);
		case 0x18: case 0x19: case 0x1A: case 0x1B: return input(SW12);
		case 0x1C: case 0x1E: return input(GUN_X);
		case 0x1D: case 0x1F: return input(GUN_Y);
		default: break;
		}
	}
	switch (port >> 2) {
	case 0: return input(hw.panel ? KEYS + board.key : P1);
	case 1: return hw.panel ? (uint8_t) ~(1u << board.key) : input(P2);
	case 2: return input(SYSTEM);
	case 3: return hw.has & FEWER ? (port & 1 ? input(SWA) : 0) : input(port & 1 ? SWB : SWA);
	case 4: return input(SWB);
	case 5:
		if (!(hw.has & PIO)) {
			soundTo(now());
			return arcPpiRead(&board.ppi, port & 3, 0);
		}
		return 0;
	case 6:
		if (hw.has & PIO) {
			soundTo(now());
			return pioRead(port & 3);
		}
		return 0;
	default: return 0;
	}
}

static void out(uint16_t at, uint8_t data) {
	unsigned const port = at & 0x1F;
	if (hw.copy && port == 0x04) {
		board.step = data;
	} else if (hw.has & TWIN && port == 0x18) {
		board.mainLatch = data, board.mcu.int0 = 1;
	} else if (hw.has & GUN && (port & 0x1E) == 0x10) {
		board.shot = data & 1 ? board.shot : 0, board.gun = data;  // (bit 2: the gun's kick)
	} else if (hw.has & PIO && port >> 2 == 6) {
		pioWrite(port & 3, data);
	} else if (!(hw.has & PIO) && port >> 2 == 5) {
		ppiWrite(port & 3, data);
	}
}

static void acknowledge(void) {
	if (hw.has & MASTER) {
		arc8051Pulse(&board.mcu, 0);
	} else {
		board.cpu.irq = 0;
	}
}

// --- The controllers ---

// One that has the program's Z80 in its hands: it takes the bus from it, and calls it. The other is on two latches.
static uint8_t mcuRead(uint16_t at) {
	switch (board.mcuControl >> 3 & 3) {
	case 0: return bus.read[at >> 8] ? bus.read[at >> 8][at & 255] : readOther(at);
	case 1: return hw.banks[at];
	case 2: return in(at);
	default: return 0xFF;
	}
}

static void mcuWrite(uint16_t at, uint8_t data) {
	switch (board.mcuControl >> 3 & 3) {
	case 0:
		if (bus.write[at >> 8]) {
			bus.write[at >> 8][at & 255] = data;
		} else {
			writeOther(at, data);
		}
		break;
	case 2: out(at, data); break;
	default: break;
	}
}

static uint8_t mcuIn(unsigned port) {
	return hw.has & TWIN && !port ? board.mcuLatch : 0xFF;
}

static void mcuOut(unsigned port, uint8_t data) {
	if (hw.has & MASTER) {
		if (port == 1) {
			board.mcuControl = data;
			board.cpu.held = data >> 6 & 1, board.cpu.irq = !(data & 1);
		}
	} else if (!port) {
		board.mcuLatch = data;
	} else if (port == 1) {
		board.mcuStatus = data;
	} else if (port == 2) {
		uint8_t const down = board.mcuControl & (uint8_t) ~data;
		board.mcuLatch = down & 1 ? board.mainLatch : board.mcuLatch;
		board.mainLatch = down & 2 ? board.mcuLatch : board.mainLatch;
		board.mcu.int0 = down & 4 ? 0 : board.mcu.int0;
		board.mcuControl = data;
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.soundClock.hertz = hw.soundHertz, board.mcuClock.hertz = MCU_HERTZ;
	board.noiseClock[0].hertz = hw.noiseHertz[0] / SN_CLOCKS, board.noiseClock[1].hertz = hw.noiseHertz[1] / SN_CLOCKS;
	board.clock.base = board.soundClock.base = board.noiseClock[0].base = board.noiseClock[1].base = BASE_HERTZ;
	board.mcuClock.base = (uint64_t) BASE_HERTZ * ARC_8051_DIVIDER;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	if (mcuBus.rom) {
		arc8051Loaded(&board.mcu);
	}
	struct ArcClock* const clocks[] = { &board.clock, &board.soundClock, &board.mcuClock, &board.noiseClock[0], &board.noiseClock[1] };
	for (unsigned i = 0; i < sizeof(clocks) / sizeof(clocks[0]); i++) {
		clocks[i]->rest %= clocks[i] == &board.mcuClock ? (uint64_t) BASE_HERTZ * ARC_8051_DIVIDER : BASE_HERTZ;
	}
	clocksSet();
	for (unsigned n = 0; n < 2; n++) {
		snLoaded(&board.noise[n]);
		arcStreamLoaded(&noises[n]);
		board.pio[n].mode &= 3, board.pio[n].next %= 3, board.pio[n].ready &= 1;
	}
	board.anyTouched &= 1, board.anyMapTouched &= 1, board.soundLine &= 1, board.muted &= 1, board.late &= 1, board.shot &= 1, board.trigger &= 1;
	board.bank &= 3, board.key %= PANEL, board.calls %= CALLS + 1, board.drawn = board.drawn > HEIGHT ? HEIGHT : board.drawn;
	bankSet();
	for (unsigned i = 0; i < COLORS; i++) {
		colors[i] = hw.shades[board.palette[i]];
	}
}

static void unload(void) {
	arcTilesFree(&hw.characters);
	free(hw.opcodes);
	memset(&hw, 0, sizeof(hw));
	memset(&mcuBus, 0, sizeof(mcuBus));
}

static void colorsLoad(const struct ArcMemory* proms) {
	uint8_t levels[3][256];
	static const struct ArcWire wires[3] = { { 3, { 995, 495, 250 }, 0, 0 }, { 3, { 995, 495, 250 }, 0, 0 }, { 2, { 495, 250 }, 0, 0 } };
	arcWires(wires, 3, levels);
	for (unsigned i = 0; i < 256; i++) {
		unsigned part[3] = { levels[0][i & 7], levels[1][i >> 3 & 7], levels[2][i >> 6] };
		for (unsigned c = 0; proms && c < 3; c++) {
			unsigned const bits = proms->data[c * 256 + i];
			part[c] = (bits & 1) * 0x0E + (bits >> 1 & 1) * 0x1F + (bits >> 2 & 1) * 0x43 + (bits >> 3 & 1) * 0x8F;
		}
		hw.shades[i] = part[0] << 16 | part[1] << 8 | part[2];
	}
}

// One set's ROMs are scrambled again before the usual way: data lines, and the characters' address lines, change places in pairs
static void swapLines(uint8_t* data, uint32_t size, unsigned a, unsigned b) {
	for (uint32_t i = 0; i < size; i++) {
		unsigned const apart = (data[i] >> a ^ data[i] >> b) & 1u;
		data[i] ^= (uint8_t) (apart << a | apart << b);
	}
}

static void extraScramble(uint8_t* program, uint8_t* tiles) {
	swapLines(program, 0xC000, 0, 1);
	swapLines(tiles, 0x4000, 0, 6);
	swapLines(tiles + 0x4000, 0x4000, 1, 5);
	swapLines(tiles + 0x8000, 0x4000, 0, 6);
	for (unsigned a = 0; a < 0xC000; a++) {
		if ((a & 0x30) == 0x10) {
			uint8_t const was = tiles[a];
			tiles[a] = tiles[a + 0x10], tiles[a + 0x10] = was;
		}
	}
}

// Where the opcodes come from; false when a memory is missing
static bool decrypt(const struct Machine* m, const struct ArcMemory* program) {
	const char* const init = arcGame.set->init;
	uint8_t* const rom = program->data;
	if (m->scramble == NONE) {
		if (!(m->has & OWN_CODE)) {
			return true;
		} else if (!strcmp(init, "bootleg")) {
			hw.fixedCode = rom + 0x10000;
			return program->size >= 0x18000;
		} else if (!strcmp(init, "bootsys2")) {
			hw.fixedCode = rom + 0x20000, hw.bankCode = rom + 0x30000;
			return program->size >= 0x40000;
		}
		return true;
	}
	uint32_t const size = m->scramble == KEYED ? program->size : 0x8000;
	hw.opcodes = malloc(size);
	if (!hw.opcodes) {
		return false;
	}
	hw.fixedCode = hw.opcodes;
	if (m->scramble == OLDER) {
		return segacrptDecrypt(m->chip, rom, hw.opcodes, 0x8000);
	} else if (m->scramble == NEWER) {
		return segacrp2Decrypt(m->chip, rom, hw.opcodes);
	}
	const struct ArcMemory* const key = arcMemory("maincpu:key");
	if (!key || key->size < 0x2000) {
		return false;
	}
	bool const whole = !strcmp(init, "wbml");
	mc8123Decrypt(key->data, rom, hw.opcodes, whole ? size : 0x8000);
	hw.bankCode = whole && size > 0x10000 ? hw.opcodes + 0x10000 : NULL;
	return true;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SYSTEM", "SWA", "SWB", "SW12", "GUNX", "GUNY", "TRIGGER", "KEY0", "KEY1", "KEY2", "KEY3", "KEY4", "KEY5", "KEY6" };
	const char *const name = arcGame.set->machine, *const init = arcGame.set->init;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("soundcpu"), *const tiles = arcMemory("tiles"), *const objects = arcMemory("sprites");
	const struct ArcMemory *const mixing = arcMemory("lookup_proms"), *const proms = arcMemory("color_proms"), *const mcu = arcMemory("mcu");
	const struct Machine* m = NULL;
	memset(&hw, 0, sizeof(hw));
	memset(&mcuBus, 0, sizeof(mcuBus));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		m = strcmp(machines[i].name, name) ? m : &machines[i];
	}
	bool fine = m && program && program->size >= 0x10000 && sound && sound->size >= 0x8000 && tiles && tiles->size >= 0xC000 && objects && objects->size >= 0x8000
		&& mixing && mixing->size >= 0x80 && (!proms || proms->size >= 0x300) && (!(m->has & (MASTER | TWIN)) || (mcu && mcu->size >= 0x1000));
	if (fine) {
		hw.has = m->has, hw.program = program->data, hw.objects = objects->data, hw.objectBanks = (uint8_t) (objects->size / 0x8000), hw.mixing = mixing->data;
		if (!strcmp(init, "myherok")) {
			extraScramble(program->data, tiles->data);
		}
		uint32_t const plane = tiles->size / 3 * 8;
		struct ArcLayout const characters = { 8, 8, 3, plane / 64, 64, { 0, plane, 2 * plane }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
		fine = arcTilesLoad(&hw.characters, tiles, &characters) && decrypt(m, program);
	}
	if (!fine) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", name);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	colorsLoad(proms);
	hw.moved = m->has & SWAPPED, hw.start = !strcmp(init, "nob"), hw.copy = !strcmp(init, "nobb"), hw.panel = !strcmp(arcGame.wiredAs->name, "dakkochn");
	hw.bankCount = program->size > 0x10000 && strcmp(init, "bootleg") ? (uint8_t) ((program->size > 0x20000 ? 0x10000 : program->size - 0x10000) / WINDOW) : 1;
	hw.banks = hw.bankCount > 1 ? hw.program + 0x10000 : hw.program + 0x8000;
	if (!strcmp(init, "bank44") || hw.start || hw.copy) {
		hw.firstBit = 0x04, hw.secondBit = 0x40;
	} else if (!strcmp(init, "bank0c") || !strcmp(init, "wbml") || !strncmp(init, "bootsys2", 8)) {
		hw.firstBit = 0x04, hw.secondBit = 0x08;
	}
	hw.left = m->has & NARROW ? SIDE : 0, hw.right = m->has & NARROW ? WIDTH - SIDE - arcMameLike : WIDTH;
	hw.soundHertz = m->has & (SLOW | SLOWER) ? BASE_HERTZ / 8 : SOUND_HERTZ;
	hw.noiseHertz[0] = m->has & (SLOW | SLOWER) ? BASE_HERTZ / 8 : 2000000;
	hw.noiseHertz[1] = m->has & SLOWER ? BASE_HERTZ / 16 : m->has & SLOW ? BASE_HERTZ / 8 : m->has & HALVED ? 2000000 : 4000000;
	hw.soundRate = m->has & (SLOW | SLOWER) ? 78125 : 62500;
	for (unsigned n = 0; n < 2; n++) {  // (each takes 32 of its clocks for a byte, and the Z80 is three cycles into its own when it is told so)
		hw.held[n] = (uint16_t) (32ull * hw.soundHertz / hw.noiseHertz[n] - 3);
		hw.steps[n] = hw.noiseHertz[n] / SN_CLOCKS / hw.soundRate;
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.acknowledge = acknowledge;
	bus.longer = 2, bus.longerOf = 5;  // (the crystal is divided by 6 while an opcode is fetched, and by 5 otherwise)
	unsigned const ram = hw.moved ? 0xF000 : 0xC000;
	const uint8_t* const code = hw.fixedCode ? hw.fixedCode : hw.program;
	arcZ80Map(&bus, 0x0000, 0x7FFF, hw.program, NULL);
	arcZ80Map(&bus, (uint16_t) ram, (uint16_t) (ram + 0xFFF), board.ram, board.ram);
	arcZ80Map(&bus, 0xD000, 0xD7FF, board.objects, board.objects);
	arcZ80Map(&bus, 0xD800, 0xDFFF, board.palette, NULL);
	for (unsigned page = 0; page < 0x80; page++) {
		bus.fetch[page] = code + (page << 8);
	}
	for (unsigned page = 0; page < 16; page++) {
		bus.fetch[(ram >> 8) + page] = board.ram + (page << 8);
		bus.fetch[0xD0 + page] = page < 8 ? board.objects + (page << 8) : board.palette + ((page - 8) << 8);
	}
	if (hw.start) {
		bus.read[0] = bus.fetch[0] = NULL;
	}
	bankSet();
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = nothing, soundBus.out = nowhere, soundBus.acknowledge = soundAcknowledge;
	arcZ80Map(&soundBus, 0x0000, 0x7FFF, sound->data, NULL);
	for (unsigned at = 0x8000; at < 0xA000; at += SOUND_RAM) {
		arcZ80Map(&soundBus, (uint16_t) at, (uint16_t) (at + SOUND_RAM - 1), board.soundRam, board.soundRam);
	}
	if (m->has & (MASTER | TWIN)) {
		mcuBus = (struct Arc8051Bus) { .rom = mcu->data, .mask = 0xFFF, .read = mcuRead, .write = mcuWrite, .in = mcuIn, .out = mcuOut };
	}

	arcOutput.width = hw.right - hw.left, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = hw.soundRate;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), ram };
	arcWatched[1] = (struct ArcWork) { board.objects, sizeof(board.objects), 0xD000 };
	arcWatched[2] = (struct ArcWork) { board.palette, sizeof(board.palette), 0xD800 };
	arcWatched[3] = (struct ArcWork) { board.pages, PAGES * PAGE, 0xE000 };
	arcWatched[4] = (struct ArcWork) { board.mapTouched, sizeof(board.mapTouched), 0xF000 };
	arcWatched[5] = (struct ArcWork) { board.touched, sizeof(board.touched), 0xF800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noises[0]);
	arcStreamPart(&noises[1]);
	return true;
}

// --- Running ---

static void power(void) {
	static const double loud[2] = { 0.40, 0.60 };
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	for (unsigned n = 0; n < 2; n++) {
		snPower(&board.noise[n]);
		arcStreamSet(&noises[n], hw.soundRate, hw.soundRate, loud[n]);
		board.pio[n].mode = 1;
	}
	for (unsigned i = 0; i < COLORS; i++) {
		colors[i] = hw.shades[0];
	}
	bankSet();
	arcPpiReset(&board.ppi);
	if (!(hw.has & PIO)) {
		latchWrite(arcPpiPins(&board.ppi, 1, 0x40));
		portC(0);
	}
	board.fetched = -1000;
	board.drawn = HEIGHT, board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
	if (mcuBus.rom) {
		arc8051Reset(&board.mcu);
		mcuOut(1, 0xFF);
	}
	if (hw.has & TWIN) {
		board.mcuControl = 0xFF;
	}
}

static void mainTo(uint64_t ticks) {
	if (!mcuBus.rom) {
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, ticks));
		return;
	}
	uint64_t at = arcTicks(&board.mcuClock, board.mcu.clock);
	do {
		at = at + SLICE < ticks ? at + SLICE : ticks;
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, at));
		hw.mcuTime = true;
		arc8051Run(&board.mcu, &mcuBus, arcCycles(&board.mcuClock, at));
		hw.mcuTime = false;
	} while (at < ticks);
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	board.calls = board.late;
	if (hw.has & GUN) {
		uint8_t const pulled = input(TRIGGER) & 1;
		board.shot |= pulled && !board.trigger && board.gun & 1, board.trigger = pulled;
	}
	if (hw.has & MASTER) {
		board.mcu.int0 = !board.late;
	} else if (!board.late) {
		board.cpu.irq = 1;
	}
	board.late = 0;
	mainTo(BLANK);
	if (hw.has & MASTER) {
		board.mcu.int0 = 0;
	} else {
		board.cpu.irq = 0;
	}
	board.drawn = 0;
	for (unsigned y = 0; !arcMameLike && y < HEIGHT; y++) {
		drawTo(y + 1);
		mainTo(BLANK + (y + 1) * LINE);
	}
	mainTo(TICKS_FRAME);
	drawTo(HEIGHT);
	soundTo(TICKS_FRAME);
	noisesTo(TICKS_FRAME);
	for (unsigned i = 0; arcMameLike && i < HEIGHT * (unsigned) arcOutput.width; i++) {
		arcPicture[i] = colors[lines[i / (unsigned) arcOutput.width][(unsigned) hw.left + i % (unsigned) arcOutput.width]];
	}

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const n = noises[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&noises[0], sums, n);
	arcStreamMix(&noises[1], sums, n);
	arcSoundFinish(sums, n);
	board.fetched -= (int64_t) arcCycles(&board.clock, TICKS_FRAME);
	board.fetched = board.fetched < -1000 ? -1000 : board.fetched;
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	board.mcu.clock -= arcClockFrame(&board.mcuClock, TICKS_FRAME);
	for (unsigned i = 0; i < 2; i++) {
		snFrame(&board.noise[i], arcClockFrame(&board.noiseClock[i], TICKS_FRAME));
	}
}

static void mode(void) {
}

const struct ArcBoard system1Board = { "Sega's System 1 and System 2", load, unload, power, frame, mode };
