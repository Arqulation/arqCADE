/* Copyright (c) Aaron Giles, Paul Leaman
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cinematronics/leland.cpp, leland_m.cpp, leland_v.cpp and leland_a.cpp (BSD-3-Clause). */

// Cinematronics' and Leland's boards of 1985 to 1991: a master Z80 for the game and a slave Z80 that draws into a picture of 16 colors, which both of
// them reach by ports alone, over a map of tiles that stands in ROM (ataxx and later: in RAM). Two converters play the first two bytes behind each
// of the picture's lines. From redlin2p on there is a sound board too (lelandsound.h).

#include "leland.h"
#include "lelandsound.h"
#include "../dac.h"
#include "../eeprom.h"
#include "../psg.h"
#include "../simd.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 14318181, Z80_HERTZ = 6000000, PSG_HERTZ = 10000000, PSG_PART = 6,
	WIDTH = 320, HEIGHT = 240, LINES = 256, LINE = 848, FRAME = LINES * LINE, FIRST_IRQ = 8, IRQ_LINES = 16,
	SAMPLES = 728, PSG_STEPS = 4, DAC_TICKS = LINE / 4,  // to a frame, and to a sample of theirs
	RAM = 0x1000, MORE_RAM = 0x1800, LAST_RAM = 0x800, SLAVE_RAM = 0x2000, VIDEO = 0x10000, MAPS = 0x10000, BATTERY = 0x4000, COLORS = 1024, PALETTE = 2 * COLORS,
	BANKS = 0x10000, BANK = 0x8000, TOP_ROM = 0x2000,   // where the banks are in a program, how large they are, and the part of each that the board has at its end
	EAST = 0xA0,                                        // in a line of the picture: what the two converters play
};
enum Kind { FIRST_BOARD, LARGE_BOARD, LAST_BOARD };      // leland; redline, quarterb and lelandi; ataxx, wsf and asylum
enum Banks { CERBERUS, MAYHEM, DANGERZ, BASEBAL2, REDLINE, VIPER, OFFROAD, ATAXX };
enum Extra { PLAIN, DIALS, HALF_STICK, STICK, STICK_HIGH, PEDALS, WHEELS, PORTS_7C, PORTS_7F, TRACKBALLS, THREE, DRIVING };
enum Port { IN0, IN1, IN2, IN3, IN4, IN5, PARTS_1, PARTS_2, PARTS_3, PORTS };
enum { ANALOG = 6 };

static const struct Wiring {
	const char* init;
	uint8_t banks, extra;
	uint8_t video[2], io[2];                            // where the picture and the inputs are among the master's ports; some have both twice
	uint8_t slaveTurns;                                 // how often the slave's banks are turned round
} wirings[] = {
	{ "cerberus", CERBERUS, DIALS, { 0x40, 0x40 }, { 0x80, 0x80 }, 0 },
	{ "mayhem", MAYHEM, PLAIN, { 0x00, 0x00 }, { 0xC0, 0xC0 }, 0 },
	{ "powrplay", MAYHEM, PLAIN, { 0x40, 0x40 }, { 0x80, 0x80 }, 0 },
	{ "wseries", MAYHEM, PLAIN, { 0x40, 0x40 }, { 0x80, 0x80 }, 0 },
	{ "alleymas", MAYHEM, HALF_STICK, { 0x00, 0x00 }, { 0xC0, 0xC0 }, 0 },
	{ "upyoural", MAYHEM, PLAIN, { 0x00, 0x00 }, { 0xC0, 0xC0 }, 0 },
	{ "dangerz", DANGERZ, STICK, { 0x40, 0x40 }, { 0x80, 0x80 }, 0 },
	{ "basebal2", BASEBAL2, PLAIN, { 0x00, 0x00 }, { 0xC0, 0xC0 }, 0 },
	{ "dblplay", BASEBAL2, PLAIN, { 0x80, 0x80 }, { 0x40, 0x40 }, 0 },
	{ "strkzone", BASEBAL2, PLAIN, { 0x00, 0x00 }, { 0x40, 0x40 }, 0 },
	{ "redlin2p", REDLINE, PEDALS, { 0x00, 0x00 }, { 0xC0, 0xC0 }, 0 },
	{ "quarterb", VIPER, PLAIN, { 0x40, 0x40 }, { 0x80, 0x80 }, 0 },
	{ "viper", VIPER, STICK_HIGH, { 0x00, 0x00 }, { 0xC0, 0xC0 }, 2 },
	{ "teamqb", VIPER, PORTS_7C, { 0x40, 0x40 }, { 0x80, 0x80 }, 2 },
	{ "aafb", VIPER, PORTS_7C, { 0x00, 0x00 }, { 0xC0, 0xC0 }, 2 },
	{ "aafbb", VIPER, PORTS_7C, { 0x80, 0x80 }, { 0x40, 0x40 }, 2 },
	{ "aafbd2p", VIPER, PORTS_7C, { 0x00, 0x00 }, { 0x40, 0x40 }, 2 },
	{ "offroad", OFFROAD, WHEELS, { 0x00, 0x40 }, { 0xC0, 0x80 }, 2 },
	{ "offroadt", OFFROAD, WHEELS, { 0x80, 0x80 }, { 0x40, 0x40 }, 2 },
	{ "pigout", OFFROAD, PORTS_7F, { 0x00, 0x00 }, { 0x40, 0x40 }, 2 },
	{ "ataxx", ATAXX, TRACKBALLS, { 0 }, { 0 }, 1 },
	{ "wsf", ATAXX, THREE, { 0 }, { 0 }, 1 },
	{ "indyheat", ATAXX, DRIVING, { 0 }, { 0 }, 1 },
	{ "brutforc", ATAXX, THREE, { 0 }, { 0 }, 1 },
	{ "asylum", ATAXX, THREE, { 0 }, { 0 }, 1 },
};

static struct {
	struct ArcZ80 master, slave;
	struct ArcClock clock, stepClock;
	struct Psg psg;
	struct ArcDac dac;
	struct Window { uint16_t at; uint8_t latch[2]; } window[2];  // how each Z80 sees the picture's memory
	uint16_t scroll[2];
	uint16_t stick[2];                                  // dangerz's and viper's, across and down: where it is in 0 to 1023
	uint16_t chosen[2];                                 // what the master reads next of its data ROMs
	uint8_t ram[MORE_RAM], lastRam[LAST_RAM], slaveRam[SLAVE_RAM];
	uint8_t video[VIDEO], maps[MAPS], palette[PALETTE];
	uint8_t top, bySound, other;                        // the three registers that the master's bank comes from
	uint8_t slaveBank;
	uint8_t shows;                                      // the sound chip's port A: the map's bank, and which converter plays
	uint8_t showsColors, showsBattery;
	uint8_t analog;
	uint8_t turnWas[ANALOG], turn[ANALOG];
	uint8_t cardState, cardClock, cardBit, cardShift;
	uint8_t nmi[2];                                     // the lines to both Z80s
	uint8_t irqLine;                                    // ataxx: where the master is interrupted
	uint8_t late;
	uint8_t level[2];                                   // of the two converters
} board;
static struct {                                         // what stays without power
	struct Eeprom66 chip;
	uint8_t battery[BATTERY];
} kept;
static struct {
	enum Kind kind;
	const struct Wiring* is;
	bool moreRam;                                       // asylum's slave has more
	const uint8_t *program, *slave, *prom, *data;
	size_t programSize, slaveSize, promSize, dataSize;
	struct ArcTiles tiles;
	const uint32_t* port[PORTS];
	const uint32_t* wheel[ANALOG];
	uint32_t colors[COLORS];
	uint16_t dots[HEIGHT][WIDTH + 16];
	// Not in the state, as they are only there while a frame runs
	unsigned drawn, row;                                // the picture's lines made; the line that the beam is in
	int64_t rowEnd;                                     // the Z80s' cycle at which that ends
} hw;
static struct ArcZ80Bus masterBus, slaveBus;
static struct ArcStream tones, speaker;
static uint8_t soundPortRead(unsigned port);
static void soundPortWrite(unsigned port, uint8_t data);
static const struct PsgWiring wiring = { .tied = true, .steps = PSG_STEPS, .in = soundPortRead, .out = soundPortWrite };

static uint64_t ticksNow(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static int32_t microseconds(void) {
	return (int32_t) (ticksNow() * 1000000 / BASE_HERTZ);
}

static unsigned beam(void) {                            // the line that it is in for whoever runs
	return arcZ80Now() < hw.rowEnd ? hw.row : (hw.row + 1) % LINES;
}

static void slaveTo(int64_t cycle) {
	arcZ80Run(&board.slave, &slaveBus, cycle);
}

// --- The picture ---

static void paletteSet(unsigned i) {
	if (hw.kind == LAST_BOARD) {
		unsigned const c = board.palette[2 * i] | board.palette[2 * i + 1] << 8;
		hw.colors[i] = (c >> 8 & 15) * 0x110000u | (c >> 4 & 15) * 0x1100u | (c & 15) * 0x11u;
	} else {
		unsigned const c = board.palette[i], red = c & 7, green = c >> 3 & 7, blue = c >> 6;
		hw.colors[i] = (red << 5 | red << 2 | red >> 1) << 16 | (green << 5 | green << 2 | green >> 1) << 8 | blue * 0x55u;
	}
}

static void show(unsigned y) {
	uint32_t* const to = arcPicture + y * WIDTH;
	const uint16_t* const dots = hw.dots[y];
	for (unsigned x = 0; x < WIDTH; x++) {
		to[x] = hw.colors[dots[x]];
	}
}

static uint32_t tileAt(unsigned column, unsigned row, uint8_t* color) {
	if (hw.kind == LAST_BOARD) {
		unsigned const at = column | (row & 0x3F) << 8 | (row & 0x40) << 9;
		*color = 0;
		return board.maps[at] | (board.maps[0x4000 | at] & 0x7Fu) << 8;
	}
	unsigned const at = column | (row & 0x1F) << 8 | (row & 0xE0) << 9;
	uint8_t const code = hw.prom[((board.shows & 8u) << 10 | at) % hw.promSize];
	*color = code >> 5;
	return code | (at >> 7 & 0x300) | (board.shows & 0x30u) << 6;
}

static void drawLine(unsigned y) {
	unsigned const down = y + board.scroll[1], across = board.scroll[0];
	uint8_t behind[WIDTH + 16];
	for (unsigned i = 0; i <= WIDTH / 8; i++) {
		uint8_t color;
		uint32_t const tile = tileAt((across / 8 + i) & 0xFF, down >> 3 & 0xFF, &color) % hw.tiles.count;
		uint64_t eight;
		memcpy(&eight, hw.tiles.dots + tile * 64 + (down & 7) * 8, sizeof(eight));
		eight |= color * UINT64_C(0x0808080808080808);
		memcpy(behind + 8 * i, &eight, sizeof(eight));
	}
	const uint8_t* const front = board.video + (y << 8);
	for (unsigned x = 0; x < WIDTH; x += 8) {
		dotsStore(hw.dots[y] + x, dotsWide(behind + x + (across & 7)) | dotsOf(dotsInOrder(front + x / 2), false) << 6);
	}
	if (!arcMameLike) {
		show(y);
	}
}

static void drawTo(unsigned line) {                     // those above it
	if (hw.row < HEIGHT) {
		for (; hw.drawn < line && hw.drawn < HEIGHT; hw.drawn++) {
			drawLine(hw.drawn);
		}
	}
}

static void changes(void) {                             // something of the picture is about to: what was before shows down to here
	unsigned const line = beam();
	if (hw.drawn < line) {
		drawTo(line);
	}
}

static void scrollWrite(unsigned at, uint8_t data) {
	changes();
	uint16_t* const to = &board.scroll[at >> 1 & 1];
	*to = (uint16_t) (at & 1 ? (*to & 0xFF) | data << 8 : (*to & 0xFF00) | data);
}

static void windowSet(unsigned who, unsigned at, uint8_t data) {
	uint16_t* const to = &board.window[who].at;
	*to = (uint16_t) (at & 1 ? (data << 9 & 0xFE00) | (*to & 0x01FE) : (*to & 0xFE00) | (data << 1 & 0x01FE));
}

static uint8_t videoRead(unsigned who, unsigned port) {
	struct Window* const w = &board.window[who];
	uint16_t const at = w->at;
	unsigned const by = port >> 2 & 2;
	switch (port & 7) {
	case 3:
		w->at = (uint16_t) ((at + (by & at << 1)) ^ 1);
		return board.video[at];
	case 5: w->at = (uint16_t) (at + by); return board.video[at | 1];
	case 6: w->at = (uint16_t) (at + by); return board.video[at & ~1];
	default: return 0;
	}
}

static void dotsPut(uint8_t* to, uint8_t data, bool over) {  // over: dots of color 0 leave what is there
	if (over) {
		data |= (uint8_t) ((data & 0xF0 ? 0 : *to & 0xF0) | (data & 0x0F ? 0 : *to & 0x0F));
	}
	*to = data;
}

static void videoWrite(unsigned who, unsigned port, uint8_t data) {
	struct Window* const w = &board.window[who];
	uint16_t const at = w->at;
	uint8_t* const pair = &board.video[at & ~1];
	unsigned const by = port >> 2 & 2;
	bool const over = port >> 4 & who;
	changes();
	switch (port & 7) {
	case 1:
		pair[0] = w->latch[0], pair[1] = data;
		w->at = (uint16_t) (at + by);
		break;
	case 2:
		pair[0] = data, pair[1] = w->latch[1];
		w->at = (uint16_t) (at + by);
		break;
	case 3:
		dotsPut(&board.video[at], data, over);
		w->at = (uint16_t) ((at + (by & at << 1)) ^ 1);
		break;
	case 5:
		w->latch[1] = data;
		dotsPut(&pair[1], data, over);
		w->at = (uint16_t) (at + by);
		break;
	case 6:
		w->latch[0] = data;
		dotsPut(&pair[0], data, over);
		w->at = (uint16_t) (at + by);
		break;
	}
}

static unsigned lastPort(unsigned at) {                 // ataxx's board has the picture's address lines in another order
	return (at >> 1 & 7) | (at << 3 & 8) | (at & 0x10);
}

// --- The master's memory ---

static void romMap(struct ArcZ80Bus* b, unsigned from, unsigned to, const uint8_t* rom, size_t size, size_t at) {
	static uint8_t const nothing[0x100];
	for (unsigned page = from; page < to; page += 0x100, at += 0x100) {
		arcZ80Map(b, (uint16_t) page, (uint16_t) (page + 0xFF), at < size ? rom + at : nothing, NULL);
	}
}

static void masterMap(void) {
	static uint32_t const redline[4] = { 0x10000, 0x18000, 0x02000, 0x02000 }, viper[4] = { 0x02000, 0x10000, 0x18000, 0x02000 };
	static uint32_t const offroad[8] = { 0x02000, 0x02000, 0x10000, 0x18000, 0x20000, 0x28000, 0x30000, 0x38000 };
	size_t at = 0x2000;
	bool battery = false;
	switch ((enum Banks) hw.is->banks) {
	case CERBERUS: break;
	case MAYHEM: battery = !(board.bySound & 0x24), at = board.bySound & 4 ? 0x1C000 : 0x10000; break;
	case DANGERZ: battery = board.top & 0x80, at = board.other & 1 ? 0x12000 : 0x02000; break;
	case BASEBAL2:
		battery = board.top & 0x80;
		at = battery ? board.top & 0x40 ? 0x30000 : 0x28000 : board.bySound & 4 ? 0x1C000 : 0x10000;
		break;
	case REDLINE: battery = (board.other & 3) == 1, at = redline[board.other & 3]; break;
	case VIPER: battery = board.other & 4, at = viper[board.other & 3]; break;
	case OFFROAD: battery = (board.other & 7) == 1, at = offroad[board.other & 7]; break;
	case ATAXX: battery = (board.other & 0x30) == 0x10, at = board.other & 15 ? 0x10000 + 0x8000u * (board.other & 15) : 0x2000; break;
	}
	board.showsBattery = battery;
	if (hw.kind == FIRST_BOARD) {
		romMap(&masterBus, 0x2000, 0xE000, hw.program, hw.programSize, at);
	} else {
		romMap(&masterBus, 0x2000, 0xA000, hw.program, hw.programSize, at < hw.programSize ? at : 0x2000);
		romMap(&masterBus, 0xA000, 0xE000, hw.program, hw.programSize, 0xA000);
	}
	if (battery) {
		arcZ80Map(&masterBus, 0xA000, 0xDFFF, kept.battery, kept.battery);
	} else if (hw.kind == LAST_BOARD && (board.other & 0x30) == 0x20) {
		uint8_t* const maps = board.maps + ((board.other & 0xC0) << 8);
		arcZ80Map(&masterBus, 0xA000, 0xDFFF, maps, NULL);
	}
	if (hw.kind == LAST_BOARD) {
		board.showsColors = (board.other & 0x30) == 0x30;
	}
}

static void slaveMap(void) {
	size_t at;
	uint8_t const data = board.slaveBank;
	if (hw.kind == LAST_BOARD) {
		at = !(data & 15) ? 0x2000 : 0x10000u * (data & 15) + (data & 16 ? 0x8000 : 0) + (hw.slaveSize > 0x100000 && data & 32 ? 0x100000 : 0);
		at = at < hw.slaveSize ? at : 0x2000;
		romMap(&slaveBus, 0x2000, 0xA000, hw.slave, hw.slaveSize, at);
	} else if (hw.is->slaveTurns) {
		at = BANKS + BANK * (data & 15u);
		romMap(&slaveBus, 0x4000, 0xC000, hw.slave, hw.slaveSize, at < hw.slaveSize ? at : BANKS);
	} else if (hw.slaveSize > BANKS) {
		at = BANKS + (data & 1 ? 0xC000 : 0);
		romMap(&slaveBus, 0x2000, 0xE000, hw.slave, hw.slaveSize, at < hw.slaveSize ? at : BANKS);
	} else {
		romMap(&slaveBus, 0x2000, 0xE000, hw.slave, hw.slaveSize, 0x2000);
	}
}

// --- The sound chip, whose port is a register of the picture ---

static uint8_t soundPortRead(unsigned port) {
	return port ? 0xFF : board.shows;
}

static void soundPortSet(uint8_t data) {
	if (board.shows != data) {
		changes();
		board.shows = data;
	}
	board.bySound = data & 0x24;
	masterMap();
}

static void soundPortWrite(unsigned port, uint8_t data) {
	if (!port && board.psg.chip.regs[7] & 0x40) {       // (otherwise it is an input)
		soundPortSet(data);
	}
}

static void tonesTo(uint64_t ticks) {
	psgTo(&board.psg, &wiring, arcCycles(&board.stepClock, ticks), &tones);
}

// --- Inputs ---

static uint8_t turned(unsigned port, unsigned i) {      // a counter of five bits with the way it went last in the highest
	uint8_t const at = (uint8_t) *hw.wheel[port];
	int by = (int8_t) (at - board.turnWas[i]);
	uint8_t way = board.turn[i] & 0x80;
	board.turnWas[i] = at;
	way = by < 0 ? 0x80 : by > 0 ? 0 : way;
	by = by < 0 ? -by : by;
	board.turn[i] = (uint8_t) (way | ((board.turn[i] + (by > 0x1F ? 0x1F : by)) & 0x1F));
	return board.turn[i];
}

static void stickMoves(void) {
	for (unsigned i = 0; i < 2; i++) {
		uint8_t const at = (uint8_t) *hw.wheel[i];
		int const to = board.stick[i] + (int8_t) (at - board.turnWas[i]);
		board.turnWas[i] = at;
		board.stick[i] = (uint16_t) (to < 0 ? 0 : to > 1023 ? 1023 : to);
	}
}

static uint8_t stickRead(unsigned what) {
	stickMoves();
	return (uint8_t) (what < 2 ? board.stick[what] : (board.stick[0] >> 2 & 0xC0) | (board.stick[1] >> 8 & 3));
}

static uint8_t pedal(unsigned port) {
	static uint8_t const codes[8] = { 0xF0, 0xE0, 0xC0, 0xD0, 0x90, 0xB0, 0x30, 0x70 };
	return codes[*hw.port[port] >> 5 & 7] | 0x0F;
}

static uint8_t port(unsigned n) {                       // those that have bits that the board answers
	uint8_t data = (uint8_t) *hw.port[n];
	unsigned const blank = hw.kind == LAST_BOARD ? IN1 : IN3, chip = hw.kind == LAST_BOARD ? IN2 : IN3;
	if (n == blank) {
		unsigned const line = beam();
		data = (uint8_t) ((data & ~2) | (line >= HEIGHT ? 0 : 2));
	}
	if (n == chip) {
		data = (uint8_t) ((data & ~1) | eepromOut(&kept.chip.chip, microseconds()));
	}
	if (n == IN1) {
		if (!arcMameLike) {
			slaveTo(arcZ80Now());
		}
		data ^= board.slave.cpu.halt ? 1 : 0;
	}
	return data;
}

// Whether a set's own inputs are at this port
static bool extraRead(unsigned at, uint8_t* data) {
	switch ((enum Extra) hw.is->extra) {
	case DIALS:
		if (at == 0x80 || at == 0x90) {
			uint8_t const turn = turned(at >> 4 & 1, at >> 4 & 1);
			*data = (uint8_t) ((*hw.port[at & 0x10 ? IN2 : IN0] & 0xC0) | (turn & 0x80) >> 2 | (turn & 0x1F));
			return true;
		}
		return false;
	case STICK: case STICK_HIGH: {
		unsigned const first = hw.is->extra == STICK ? 0xF0 : 0xB0;
		if (at == first + 8 || at == first + 12) {
			*data = stickRead(at >> 2 & 1);
			return true;
		} else if (at == (hw.is->extra == STICK ? 0xF4u : 0xA4u)) {
			*data = stickRead(2);
			return true;
		}
		return false;
	}
	case PEDALS:
		if (at == 0xC0 || at == 0xD0) {
			*data = pedal(at & 0x10 ? IN2 : IN0);
			return true;
		} else if (at == 0xF8 || at == 0xFB) {
			*data = turned(at == 0xF8, at == 0xF8);
			return true;
		}
		return false;
	case WHEELS:
		if (at == 0xF8 || at == 0xF9 || at == 0xFB) {
			unsigned const i = at == 0xF9 ? 0 : at == 0xFB ? 1 : 2;
			*data = turned(3 + i, i);
			return true;
		}
		return false;
	case PORTS_7C:
		if (at == 0x7C || at == 0x7F) {
			*data = (uint8_t) *hw.port[at == 0x7C ? IN4 : IN5];
			return true;
		}
		return false;
	case PORTS_7F:
		if (at == 0x7F) {
			*data = (uint8_t) *hw.port[IN4];
			return true;
		}
		return false;
	case TRACKBALLS: case DRIVING:
		if (at < (hw.is->extra == DRIVING ? 3 : 4)) {
			*data = turned(at, at);
			return true;
		} else if (hw.is->extra == TRACKBALLS) {
			return false;
		} else if (at >= 8 && at < 12) {
			*data = at == 9 ? board.analog : at == 11 ? 0xFF : 0;
			return true;
		}
		// fall through
	case THREE:
		if (at >= 0x0D && at < 0x10) {
			*data = (uint8_t) *hw.port[PARTS_1 + at - 0x0D];
			return true;
		}
		return false;
	default: return false;
	}
}

static uint8_t cardRead(void) {                         // a card with a memory for a player's figures, which nobody has put in
	if (!(board.cardState & 0x80)) {
		return 0;
	}
	board.cardShift = board.cardBit == 1 ? 0xFF : board.cardShift;
	return (uint8_t) ((~board.cardShift & 1) << (board.cardState >> 4 & 3)) & 0x7F;
}

static void cardWrite(uint8_t data) {
	uint8_t const state = data & 0xB0, clock = data >> 6 & 1;
	if (board.cardState == state && state && !clock) {
		if (board.cardClock) {
			board.cardShift >>= 1;
			board.cardBit = (board.cardBit + 1) & 7;
		} else if (!(data & 0x80)) {
			board.cardShift = (uint8_t) ((board.cardShift & 0x7F) | (data >> (state >> 4 & 3) & 1) << 7);
		}
	}
	board.cardState = state, board.cardClock = clock;
}

// --- The master's ports ---

static void eepromWrite(uint8_t data) {
	eepromSet(&kept.chip.chip, data & 0x40, data & 0x20, data & 0x10, microseconds());
}

static void slaveSet(bool runs, bool nmi, bool irq) {
	slaveTo(arcZ80Now());
	if (!runs) {
		arcZ80Reset(&board.slave);
	}
	board.slave.held = !runs;
	board.slave.nmi |= nmi && !board.nmi[1];
	board.nmi[1] = nmi;
	board.slave.irq = irq;
}

static uint8_t inputRead(unsigned at) {
	switch (at) {
	case 0x00: return port(IN0);
	case 0x01: return port(IN1);
	case 0x02: case 0x12: board.nmi[0] = 0; return 0xFF;
	case 0x03: case 0x13: return psgRead(&board.psg, &wiring);
	case 0x10: return port(IN2);
	case 0x11: return port(IN3);
	default: return 0xFF;
	}
}

static void outputWrite(unsigned at, uint8_t data) {
	switch (at) {
	case 0x09:
		slaveSet(data & 1, !(data & 4), !(data & 8));
		board.showsColors = data >> 1 & 1;
		eepromWrite(data);
		break;
	case 0x0A: psgAddress(&board.psg, data); break;
	case 0x0B: {
		tonesTo(ticksNow());
		uint8_t const was = board.psg.chip.regs[7];
		psgWrite(&board.psg, &wiring, data);
		if ((was ^ board.psg.chip.regs[7]) & 0x40) {    // the port turns round: as an input it is high
			soundPortSet(was & 0x40 ? 0xFF : board.psg.chip.regs[14]);
		}
		break;
	}
	case 0x0C: case 0x0D: case 0x0E: case 0x0F: scrollWrite(at, data); break;
	}
}

static uint8_t answerRead(void) {
	lelandSoundTo(ticksNow());
	return lelandSoundAnswer();
}

static uint8_t masterIn(uint16_t address) {
	unsigned const at = address & 0xFF;
	uint8_t data;
	if (extraRead(at, &data)) {
		return data;
	}
	for (unsigned i = 0; i < 2; i++) {
		if (at - hw.is->io[i] < 0x20) {
			return inputRead(at - hw.is->io[i]);
		} else if (at - hw.is->video[i] < 0x20) {
			if (!arcMameLike) {
				slaveTo(arcZ80Now());
			}
			return videoRead(0, at - hw.is->video[i]);
		}
	}
	switch (at) {
	case 0xF2: return hw.kind == LARGE_BOARD ? answerRead() : 0;
	case 0xFD: return board.analog;
	case 0xFF: return cardRead();
	default: return 0;
	}
}

static void masterOut(uint16_t address, uint8_t data) {
	unsigned const at = address & 0xFF;
	for (unsigned i = 0; i < 2; i++) {
		if (at - hw.is->io[i] < 0x10) {
			outputWrite(at - hw.is->io[i], data);
			return;
		} else if (at - hw.is->video[i] < 0x20) {
			slaveTo(arcZ80Now());
			videoWrite(0, at - hw.is->video[i], data);
			return;
		}
	}
	switch (at) {
	case 0xF0:
		board.other = data & 15;
		masterMap();
		if (hw.kind == LARGE_BOARD) {
			lelandSoundTo(ticksNow());
			lelandSoundControl(data);
		}
		break;
	case 0xF2: case 0xF4:
		if (hw.kind == LARGE_BOARD) {
			lelandSoundTo(ticksNow());
			lelandSoundCommand(at == 0xF4, data);
		}
		break;
	case 0xFE:
		board.analog = (data & 15) < ANALOG ? (uint8_t) *hw.wheel[data & 15] : 0xFF;
		board.top = data & 0xC0;
		masterMap();
		break;
	case 0xFF: cardWrite(data); break;
	}
}

static uint8_t lastIn(uint16_t address) {
	unsigned const at = address & 0xFF;
	uint8_t data;
	if (extraRead(at, &data)) {
		return data;
	} else if (at >= 0xD0 && at < 0xF0) {
		if (!arcMameLike) {
			slaveTo(arcZ80Now());
		}
		return videoRead(0, lastPort(at - 0xD0));
	}
	switch (at) {
	case 0x04: return answerRead();
	case 0x20: return port(IN2);
	case 0xF6: return port(IN0);
	case 0xF7: return port(IN1);
	default: return at > 0xEF ? 0xFF : 0;
	}
}

static void lastOut(uint16_t address, uint8_t data) {
	unsigned const at = address & 0xFF;
	if (at >= 0xD0 && at < 0xF0) {
		slaveTo(arcZ80Now());
		videoWrite(0, lastPort(at - 0xD0), data);
		return;
	}
	switch (at) {
	case 0x05: case 0x06:
		lelandSoundTo(ticksNow());
		lelandSoundCommand(at == 0x05, data);
		break;
	case 0x0B:
		if (hw.is->extra == DRIVING) {
			board.analog = 3u + data < ANALOG ? (uint8_t) *hw.wheel[3 + data] : 0xFF;
		}
		break;
	case 0x0C:
		lelandSoundTo(ticksNow());
		lelandSoundControl((uint8_t) ((data & 1) << 7 | (data & 2) << 5 | (data & 4) << 3 | (data & 8) << 1));
		break;
	case 0x20: eepromWrite(data); break;
	case 0xF0: case 0xF1: case 0xF2: case 0xF3: scrollWrite(at, data); break;
	case 0xF4:
		board.other = data;
		masterMap();
		break;
	case 0xF5: slaveSet(data & 16, !(data & 4), !(data & 1)); break;
	case 0xF8: board.irqLine = (uint8_t) (data + 1); break;
	}
}

// --- The rest of the master's memory ---

static uint8_t masterRead(uint16_t at) {
	unsigned const colors = hw.kind == LAST_BOARD ? 0xF800 : 0xF000;
	if (at >= 0xE000 && at < 0xE100) {
		return board.ram[at - 0xE000];
	} else if (at >= colors && board.showsColors && at < colors + (hw.kind == LAST_BOARD ? PALETTE : COLORS)) {
		return board.palette[at - colors];
	} else if (hw.kind != LAST_BOARD || at < 0xF800) {
		return 0;
	} else if (at < 0xFFFC) {
		return board.lastRam[at - 0xF800];
	}
	uint32_t const word = (uint32_t) (at >> 1 & 1) << 16 | board.chosen[at >> 1 & 1];
	return 2 * word + (at & 1) < hw.dataSize ? hw.data[2 * word + (at & 1)] : 0xFF;
}

static void masterWrite(uint16_t at, uint8_t data) {
	unsigned const colors = hw.kind == LAST_BOARD ? 0xF800 : 0xF000;
	if (at < 0xE000) {
		if (at >= 0xA000 && hw.kind == LAST_BOARD && (board.other & 0x30) == 0x20) {
			changes();
			board.maps[(board.other & 0xC0) << 8 | (at - 0xA000)] = data;
		}
	} else if (at < 0xE100) {                           // (only alleymas has this page here)
		// The program clears the byte that says whether there are joysticks, and nothing that is known sets it: without it they are never read. And a
		// name in the battery's RAM that is empty stops it.
		if (at == 0xE0CA) {
			unsigned const from = arcZ80Pc();
			data = from > 0x1827 && from <= 0x182B ? 1 : data;
			if (!kept.battery[0]) {
				memcpy(kept.battery, "CIN", 3);
			}
		}
		board.ram[at - 0xE000] = data;
	} else if (at >= colors && board.showsColors && at < colors + (hw.kind == LAST_BOARD ? PALETTE : COLORS)) {
		if (!arcMameLike) {
			changes();
		}
		board.palette[at - colors] = data;
		paletteSet(hw.kind == LAST_BOARD ? (at - colors) / 2u : at - colors);
	} else if (hw.kind != LAST_BOARD) {
		if (at == 0xF800 || at == 0xF801) {
			windowSet(0, at, data);
		}
	} else if (at == 0xFFF8 || at == 0xFFF9) {
		windowSet(0, at, data);
	} else if (at >= 0xFFFC) {
		uint16_t* const to = &board.chosen[at >> 1 & 1];
		*to = (uint16_t) (at & 1 ? (*to & 0xFF) | data << 8 : (*to & 0xFF00) | data);
	} else if (at >= 0xF800) {
		board.lastRam[at - 0xF800] = data;
	}
}

static void masterTaken(void) {
	board.master.irq = 0;
}

// --- The slave ---

static uint8_t slaveRead(uint16_t at) {
	if (at == (hw.kind == LAST_BOARD ? 0xFFFE : 0xF802)) {
		return (uint8_t) beam();
	}
	return hw.moreRam && at >= 0xF000 && at < 0xFFFC ? board.slaveRam[at - 0xE000] : 0;
}

static void slaveWrite(uint16_t at, uint8_t data) {
	if (hw.moreRam && at >= 0xF000 && at < 0xFFFC) {
		board.slaveRam[at - 0xE000] = data;
	} else if (hw.kind == LAST_BOARD ? at == 0xFFFC || at == 0xFFFD : at == 0xF800 || at == 0xF801) {
		windowSet(1, at, data);
	} else if (at == (hw.kind == LAST_BOARD ? 0xFFFF : hw.is->slaveTurns ? 0xC000 : 0xF803)) {
		board.slaveBank = data;
		slaveMap();
	}
}

static uint8_t slaveIn(uint16_t at) {
	if (hw.kind == LAST_BOARD) {
		return (at & 0xE0) == 0x60 ? videoRead(1, lastPort(at & 0x1F)) : 0;
	}
	return (at & 0xA0) == 0 ? videoRead(1, at & 0x1F) : 0;
}

static void slaveOut(uint16_t at, uint8_t data) {
	if (hw.kind == LAST_BOARD ? (at & 0xE0) == 0x60 : (at & 0xA0) == 0) {
		videoWrite(1, hw.kind == LAST_BOARD ? lastPort(at & 0x1F) : at & 0x1F, data);
	}
}

// --- Loading ---

static void turnRound(const struct ArcMemory* m) {      // each bank's first part is where the board has its last
	uint8_t first[TOP_ROM];
	for (size_t at = BANKS; at + BANK <= m->size; at += BANK) {
		memcpy(first, m->data + at, TOP_ROM);
		memmove(m->data + at, m->data + at + TOP_ROM, BANK - TOP_ROM);
		memcpy(m->data + at + BANK - TOP_ROM, first, TOP_ROM);
	}
}

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) Z80_HERTZ * arcCpuPercent / 100, BASE_HERTZ);
	arcClockRate(&board.stepClock, PSG_HERTZ, (uint64_t) BASE_HERTZ * PSG_PART * PSG_CLOCKS);
}

static void stateLoaded(void) {
	clocksSet();
	arcZ80Loaded(&board.master);
	arcZ80Loaded(&board.slave);
	psgLoaded(&board.psg);
	arcDacLoaded(&board.dac, DAC_TICKS);
	arcStreamLoaded(&tones);
	arcStreamLoaded(&speaker);
	eepromLoaded(&kept.chip.chip);
	board.nmi[0] &= 1, board.nmi[1] &= 1, board.showsColors &= 1, board.showsBattery &= 1;
	for (unsigned i = 0; i < COLORS; i++) {
		paletteSet(i);
	}
	masterMap();
	slaveMap();
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS - 3] = { "IN0", "IN1", "IN2", "IN3", "IN4", "IN5" };
	static const char* const wheels[ANALOG] = { "AN0", "AN1", "AN2", "AN3", "AN4", "AN5" };
	const char *const machine = arcGame.set->machine, *const init = arcGame.set->init;
	const struct ArcMemory *const program = arcMemory("master"), *const slave = arcMemory("slave"), *const gfx = arcMemory("bg_gfx");
	const struct ArcMemory *const prom = arcMemory("bg_prom"), *const sound = arcMemory("custom:audiocpu"), *const ext = arcMemory("custom:ext");
	const struct ArcMemory *const chip = arcMemory("eeprom"), *const data = arcMemory("xrom");
	memset(&hw, 0, sizeof(hw));
	hw.kind = !strcmp(machine, "leland") ? FIRST_BOARD : !strcmp(machine, "ataxx") || !strcmp(machine, "wsf") || !strcmp(machine, "asylum") ? LAST_BOARD : LARGE_BOARD;
	hw.moreRam = !strcmp(machine, "asylum");
	for (size_t i = 0; i < sizeof(wirings) / sizeof(wirings[0]); i++) {
		hw.is = !strcmp(wirings[i].init, init) ? &wirings[i] : hw.is;
	}
	bool const last = hw.kind == LAST_BOARD;
	size_t const chipSize = last ? EEPROM56_SIZE : sizeof(kept.chip.chip.data);
	if (!hw.is || !program || program->size < 0x10000 || !slave || slave->size < 0x10000 || !gfx || (last ? !data : !prom || prom->size < 0x20000)
			|| (hw.kind != FIRST_BOARD && (!sound || sound->size < LELAND_PROGRAM)) || !chip || chip->size < chipSize) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS - 3; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	static const char* const parts[][3] = { { "P1_P2", "P3_P4", "BUTTONS" }, { "P1", "P2", "P3" }, { "P2", "P1", "P3" } };
	unsigned const order = !strcmp(init, "wsf") ? 0 : hw.is->extra == DRIVING ? 1 : 2;
	for (unsigned i = 0; i < 3; i++) {
		hw.port[PARTS_1 + i] = arcPort(parts[order][i]);
	}
	for (unsigned i = 0; i < ANALOG; i++) {
		hw.wheel[i] = arcPort(wheels[i]);
	}
	if (hw.kind != FIRST_BOARD) {
		turnRound(program);
	}
	for (unsigned i = 0; i < hw.is->slaveTurns; i++) {
		turnRound(slave);
	}
	unsigned const planes = last ? 6 : 3;
	struct ArcLayout layout = { .width = 8, .height = 8, .planes = (uint8_t) planes, .count = gfx->size / (8 * planes), .step = 64 };
	for (unsigned i = 0; i < 8; i++) {
		layout.x[i] = i, layout.y[i] = 8 * i;
		if (i < planes) {
			layout.plane[i] = (last ? planes - 1 - i : i) * (gfx->size / planes) * 8;
		}
	}
	if (!arcTilesLoad(&hw.tiles, gfx, &layout)) {
		snprintf(problem, size, "Not enough memory for %s", arcGame.set->name);
		return false;
	}
	hw.program = program->data, hw.programSize = program->size, hw.slave = slave->data, hw.slaveSize = slave->size;
	hw.prom = prom ? prom->data : NULL, hw.promSize = prom ? prom->size : 1;
	hw.data = data ? data->data : NULL, hw.dataSize = data ? data->size : 0;

	memset(&masterBus, 0, sizeof(masterBus));
	masterBus.readOther = masterRead, masterBus.writeOther = masterWrite, masterBus.acknowledge = masterTaken;
	masterBus.in = last ? lastIn : masterIn, masterBus.out = last ? lastOut : masterOut;
	arcZ80Map(&masterBus, 0x0000, 0x1FFF, hw.program, NULL);
	arcZ80Map(&masterBus, 0xE000, (uint16_t) (0xE000 + (last ? MORE_RAM : RAM) - 1), board.ram, board.ram);
	if (hw.is->extra == HALF_STICK) {
		arcZ80Map(&masterBus, 0xE000, 0xE0FF, board.ram, NULL);
	}
	memset(&slaveBus, 0, sizeof(slaveBus));
	slaveBus.readOther = slaveRead, slaveBus.writeOther = slaveWrite, slaveBus.in = slaveIn, slaveBus.out = slaveOut;
	arcZ80Map(&slaveBus, 0x0000, 0x1FFF, hw.slave, NULL);
	if (last) {
		romMap(&slaveBus, 0xA000, 0xE000, hw.slave, hw.slaveSize, 0xA000);
	}
	arcZ80Map(&slaveBus, 0xE000, 0xEFFF, board.slaveRam, board.slaveRam);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / FRAME;
	arcOutput.soundRate = arcOutput.frameRate * SAMPLES;
	arcOutput.aspect = 4.0 / 3.0;
	arcWatched[0] = (struct ArcWork) { board.ram, MORE_RAM, 0xE000 };
	arcWork = (struct ArcWork) { board.ram, last ? MORE_RAM : RAM, 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.video, VIDEO, 0 };
	arcWatched[2] = (struct ArcWork) { board.palette, PALETTE, 0 };
	arcWatched[3] = (struct ArcWork) { board.maps, MAPS, 0 };
	arcWatched[4] = (struct ArcWork) { board.slaveRam, RAM, 0xE000 };
	arcWatched[5] = (struct ArcWork) { lelandSoundRam, LELAND_SOUND_RAM, 0 };
	memset(&kept, 0, sizeof(kept));
	memcpy((uint8_t*) &kept.chip + offsetof(struct Eeprom, data), chip->data, chipSize);
	arcKept = (struct ArcKept) { (uint8_t*) &kept.chip + offsetof(struct Eeprom, data), EEPROM66_SIZE + BATTERY };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(&kept, sizeof(kept), NULL);
	arcStreamPart(&tones);
	arcStreamPart(&speaker);
	if (hw.kind != FIRST_BOARD) {
		enum LelandSound const sounds = !strcmp(machine, "redline") ? LELAND_REDLINE : !last ? LELAND_THIRD : !strcmp(machine, "ataxx") ? LELAND_ATAXX : LELAND_WSF;
		lelandSoundLoad(sounds, sound->data, ext ? ext->data : NULL, ext ? ext->size : 0, BASE_HERTZ);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcClockSet(&board.clock, (uint64_t) Z80_HERTZ * arcCpuPercent / 100, BASE_HERTZ);
	arcClockSet(&board.stepClock, PSG_HERTZ, (uint64_t) BASE_HERTZ * PSG_PART * PSG_CLOCKS);
	arcZ80Power(&board.master);
	arcZ80Power(&board.slave);
	board.master.vector = board.slave.vector = 0xFF;
	psgPower(&board.psg);
	arcDacPower(&board.dac);
	arcStreamSet(&tones, (double) PSG_HERTZ / PSG_PART / PSG_CLOCKS / PSG_STEPS, arcOutput.soundRate, 0.25);
	arcStreamSet(&speaker, (double) BASE_HERTZ / DAC_TICKS, arcOutput.soundRate, 2 * 0.0625);
	eepromPower(&kept.chip.chip, hw.kind == LAST_BOARD ? EEPROM_56_WORDS : EEPROM_WORDS);
	board.stick[0] = board.stick[1] = 512;
	board.analog = 0xFF, board.irqLine = FIRST_IRQ, board.late = arcMameLike;
	board.level[0] = board.level[1] = 128;
	for (unsigned i = 0; i < COLORS; i++) {
		paletteSet(i);
	}
	masterMap();
	slaveMap();
	if (hw.kind != FIRST_BOARD) {
		lelandSoundPower(arcOutput.soundRate);
	}
}

static void lineStarts(uint64_t ticks) {                // the beam comes to one
	if (hw.kind == LAST_BOARD) {
		board.master.irq |= hw.row == board.irqLine;
		return;
	}
	board.master.irq |= hw.row % IRQ_LINES == FIRST_IRQ;
	const uint8_t* const levels = board.video + ((hw.row + LINES - 1) % LINES << 8) + EAST;
	arcDacTo(&board.dac, DAC_TICKS, (int64_t) ticks, &speaker);
	for (unsigned i = 0; i < 2; i++) {
		board.level[i] = board.shows >> i & 1 ? board.level[i] : levels[i];
	}
	int16_t const level = (int16_t) ((board.level[0] + board.level[1] - 256) * 128);
	arcDacLevels(&board.dac, level, level);
}

static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	bool const withSound = hw.kind != FIRST_BOARD;
	clocksSet();
	hw.drawn = 0;
	if (hw.kind != LAST_BOARD && !board.late && (*hw.port[IN1] & 0x0E) != 0x0E) {
		board.master.nmi |= !board.nmi[0];
		board.nmi[0] = 1;
	}
	for (unsigned i = 0; i < LINES; i++) {
		uint64_t const ticks = (uint64_t) i * LINE;
		hw.row = (HEIGHT + i) % LINES;
		hw.rowEnd = arcCycles(&board.clock, ticks + LINE);
		if (!board.late || hw.row < HEIGHT) {
			lineStarts(ticks);
		}
		arcZ80Run(&board.master, &masterBus, hw.rowEnd);
		slaveTo(hw.rowEnd);
		if (withSound) {
			lelandSoundTo(ticks + LINE);
		}
	}
	board.late = 0;
	drawTo(HEIGHT);
	for (unsigned y = 0; y < HEIGHT && arcMameLike; y++) {
		show(y);
	}

	memset(sums, 0, 2 * SAMPLES * sizeof(sums[0]));
	if (hw.kind != LAST_BOARD) {
		tonesTo(FRAME);
		arcStreamMix(&tones, sums, SAMPLES);
		arcDacTo(&board.dac, DAC_TICKS, FRAME, &speaker);
		arcStreamMix(&speaker, sums, SAMPLES);
		psgFrame(&board.psg, arcClockFrame(&board.stepClock, FRAME));
		arcDacFrame(&board.dac, FRAME);
	}
	if (withSound) {
		lelandSoundFrame(FRAME, sums, SAMPLES);
	}
	arcSoundFinish(sums, SAMPLES);
	int64_t const cycles = arcClockFrame(&board.clock, FRAME);
	arcZ80Frame(&board.master, cycles);
	arcZ80Frame(&board.slave, cycles);
	eepromFrame(&kept.chip.chip, (int32_t) ((int64_t) FRAME * 1000000 / BASE_HERTZ));
}

static void mode(void) {
}

const struct ArcBoard lelandBoard = { "Leland's Cinemat boards", load, unload, power, frame, mode };
