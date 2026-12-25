/* Copyright (c) Quench
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's toaplan/twincobr.cpp, twincobr_m.cpp, twincobr_v.cpp and wardner.cpp (BSD-3-Clause). */

// Toaplan's boards of 1987 (TP-007, TP-009, TP-011): a 68000, or on one of them a Z80, with a TMS320C10 that does sums for it; three maps of tiles,
// 512 sprites, and a Z80 with a YM3812.

#include "twincobr.h"
#include "dots.h"
#include "dsp.h"
#include "scu.h"
#include "../tiles.h"
#include "../ym3526.h"
#include "../ym3812.h"

#include <stdio.h>
#include <string.h>

enum {
	DOT_HERTZ = 7000000, DOTS = 446, LINES = 286, WIDTH = 320, HEIGHT = 240, BESIDE = 8, TICKS_FRAME = DOTS * LINES, TICKS_BLANK = (LINES - HEIGHT) * DOTS,
	Z80_HERTZ = 3500000, FM_HERTZ = 3500000,
	COLORS = 0x800, SHARED = 0x800, OWN = 0x880,
};
enum Layer { TEXT, BACK, FRONT, LAYERS };
enum { INTERRUPTS = 1 << 2, TURNED = 1 << 3, BACK_BANK = 1 << 4, FRONT_BANK = 1 << 5, WARDNER_SHOWN = 1 << 6, SHOWN = 1 << 7 };  // the main latch
enum { LOCK_1 = 1 << 6, LOCK_2 = 1 << 7 };                                                                                  // the coins' latch
static const struct Machine {
	const char* name;
	uint32_t hertz;
	bool z80;            // the main processor is one
	bool coins;          // the coins' latch starts the TMS320C10, rather than the main one
	bool opl;            // a YM3526 instead of the YM3812
	struct ScuBoard sprites;
} machines[] = {
	{ "twincobr", 7000000, false, false, false, { 31, 15, { 0, 2, 3, 4 } } },
	{ "twincobrw", 10000000, false, false, false, { 31, 15, { 0, 2, 3, 4 } } },
	{ "fshark", 7000000, false, true, false, { 32, 14, { 0, 2, 3, 4 } } },
	{ "fsharkbt", 7000000, false, true, false, { 32, 14, { 0, 2, 3, 4 } } },
	{ "fnshark", 7000000, false, true, true, { 32, 14, { 0, 2, 3, 4 } } },
	{ "wardner", 6000000, true, true, false, { 32, 14, { 0, 2, 3, 4 } } },
};

static struct {
	const struct Machine* machine;
	const uint32_t *switches[2], *players[2], *others, *system;
	const uint8_t *program, *sound;
	uint32_t programSize;
	struct ToaplanDspBus dsp;
	struct ArcTiles tiles[LAYERS], sprites;
} hw;
static struct {
	struct Arc68k m68;
	struct ArcZ80 main, z80;
	struct ToaplanDsp dsp;
	struct ArcClock clock, z80Clock;
	uint16_t ram[0x2000];          // (the Z80's is its first 4 KiB, in bytes)
	uint16_t sprite[SCU_WORDS], taken[SCU_WORDS];
	uint16_t color[COLORS];
	uint16_t text[0x800], back[0x2000], front[0x1000];
	uint16_t scroll[LAYERS][2], at[LAYERS];
	uint8_t latch[2];              // the main one, and the coins'
	uint8_t bank;                  // what the Z80 sees from 8000 on
	uint8_t late;
	uint8_t shared[SHARED], own[OWN];
	uint8_t spare[2];
} board;
static struct Ym3812 opl2;
static struct Ym3526 opl;
static struct ArcStream notes;
static struct Arc68kBus bus;
static struct ArcZ80Bus mainBus, zbus;

// --- The picture ---

static uint16_t objects[HEIGHT][WIDTH];  // the sprites' pens, and what they are in front of above that
static int drawn;                        // how many of the frame's rows there are

// A row of a map over what is there. `to` has BESIDE dots more at both ends, and above each pen its layer's place among them
static void layerLine(enum Layer layer, int y, bool turned, uint16_t* to) {
	const uint16_t* const map = layer == TEXT ? board.text : layer == FRONT ? board.front : board.back + (board.latch[0] & BACK_BANK ? 0x1000 : 0);
	const struct ArcTiles* const tiles = &hw.tiles[layer];
	unsigned const down = board.scroll[layer][1] + (unsigned) y + (turned ? 243 : 30), row = down >> 3 & (layer == TEXT ? 31 : 63);
	unsigned const bank = layer == FRONT && board.latch[0] & FRONT_BANK ? 0x1000 : 0;
	unsigned across = board.scroll[layer][0] + (turned ? 134u : 55u);
	uint16_t* at = to + BESIDE - (across & 7);
	for (unsigned i = 0; i <= WIDTH / 8; i++, across += 8, at += 8) {
		uint16_t const cell = map[row << 6 | (across >> 3 & 63)];
		uint32_t const tile = (layer == TEXT ? cell & 0x7FFu : (cell & 0xFFFu) | bank) % tiles->count;
		Dots const dots = dotsWide(tiles->dots + (size_t) tile * 64 + (down & 7) * 8);
		if (layer == BACK) {
			dotsStore(at, dots | (uint16_t) (1 << 12 | (1024 + (cell >> 12 << 4))));
		} else {
			dotsStore(at, dotsOver(dots, (uint16_t) (layer == TEXT ? 3 << 12 | (1536 + (cell >> 11 << 3)) : 2 << 12 | (1280 + (cell >> 12 << 4))), dotsLoad(at)));
		}
	}
}

static uint32_t shown(uint16_t c) {
	static const uint8_t shifts[3] = { 0, 5, 10 };
	uint32_t rgb = 0;
	for (unsigned i = 0; i < 3; i++) {
		unsigned const x = c >> shifts[i] & 31;
		rgb = rgb << 8 | x << 3 | x >> 2;
	}
	return rgb;
}

// The rows as far as `end`, as the registers are now
static void drawTo(int end) {
	if (arcPictureSkipped) {
		return;
	}
	bool const turned = board.latch[0] & TURNED;
	uint32_t colors[COLORS];
	if (drawn >= end) {
		return;
	}
	for (unsigned i = 0; i < COLORS; i++) {
		colors[i] = shown(board.color[i]);
	}
	for (; drawn < end; drawn++) {
		uint32_t* const to = arcPicture + (size_t) drawn * WIDTH;
		uint16_t line[BESIDE + WIDTH + BESIDE];
		if (!(board.latch[0] & (hw.machine->z80 ? WARDNER_SHOWN : SHOWN))) {
			memset(to, 0, WIDTH * sizeof(*to));
			continue;
		}
		int const y = turned ? HEIGHT - 1 - drawn : drawn;
		layerLine(BACK, y, turned, line);
		layerLine(FRONT, y, turned, line);
		layerLine(TEXT, y, turned, line);
		for (int x = 0; x < WIDTH; x++) {
			unsigned const below = line[BESIDE + (turned ? WIDTH - 1 - x : x)], object = objects[drawn][x];
			to[x] = colors[(object >> 12 > below >> 12 ? object : below) & 0xFFF];
		}
	}
}

// Before a register changes that the picture is made from
static void drawToNow(uint64_t ticks) {
	if (!arcMameLike && ticks > TICKS_BLANK) {
		int const row = (int) ((ticks - TICKS_BLANK) / DOTS);
		drawTo(row < HEIGHT ? row : HEIGHT);
	}
}

// --- The sound ---

static void chipTo(int64_t clock) {
	if (hw.machine->opl) {
		ym3526To(&opl, clock, &notes);
	} else {
		ym3812To(&opl2, clock, &notes);
	}
}

static void timersSet(void) {
	board.z80.event = hw.machine->opl ? ym3526Next(&opl) : ym3812Next(&opl2);  // (the chip's clock is the Z80's)
	board.z80.irq = hw.machine->opl ? ym3526Irq(&opl) : ym3812Irq(&opl2);
}

static void event(int64_t now) {
	chipTo(now);
	timersSet();
}

static uint8_t zReadOther(uint16_t address) {
	if (address >= 0x8000 && address < 0x8080 && hw.machine->z80) {
		return board.own[0x800 + address - 0x8000];
	}
	return 0;
}

static void zWriteOther(uint16_t address, uint8_t data) {
	if (address >= 0x8000 && address < 0x8080 && hw.machine->z80) {
		board.own[0x800 + address - 0x8000] = data;
	}
}

static uint8_t zIn(uint16_t port) {
	switch (port & 0xFF) {
	case 0x00: case 0x01: {
		chipTo(arcZ80Now());
		uint8_t const data = hw.machine->opl ? ym3526Read(&opl, port & 1) : ym3812Read(&opl2, port & 1);
		timersSet();
		return data;
	}
	case 0x10:
		return hw.machine->z80 ? 0 : (uint8_t) *hw.system;
	case 0x40: case 0x50:
		return hw.machine->z80 ? 0 : (uint8_t) *hw.switches[port >> 4 & 1];
	default:
		return 0;
	}
}

static void latchWrite(unsigned n, uint8_t data, uint64_t ticks, bool main);

static void zOut(uint16_t port, uint8_t data) {
	if ((port & 0xFF) < 2) {
		chipTo(arcZ80Now());
		if (hw.machine->opl) {
			ym3526Write(&opl, port & 1, data);
		} else {
			ym3812Write(&opl2, port & 1, data);
		}
		timersSet();
	} else if ((port & 0xFF) == 0x20 && !hw.machine->z80) {
		latchWrite(1, data, arcTicks(&board.z80Clock, arcZ80Now()), false);
	}
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.z80, &zbus, arcCycles(&board.z80Clock, ticks));
}

// --- The TMS320C10 ---

// Which of the main processor's memories an address of its stands for
enum { TO_RAM = 3, TO_SPRITES, TO_COLORS };
static uint8_t* ownRam(void) {
	return (uint8_t*) board.ram;
}

static uint16_t dspRead(uint16_t address) {
	unsigned const at = address & (hw.machine->z80 ? 0x7FF : 0x1FFF);
	switch (address >> 13) {
	case TO_RAM:
		return hw.machine->z80 ? (uint16_t) (ownRam()[2 * at] | ownRam()[2 * at + 1] << 8) : board.ram[at];
	case TO_SPRITES:
		return at < SCU_WORDS ? board.sprite[at] : 0;
	case TO_COLORS:
		return at < COLORS ? board.color[at] : 0;
	default:
		return 0;
	}
}

static bool dspWrite(uint16_t address, uint16_t data) {
	unsigned const at = address & (hw.machine->z80 ? 0x7FF : 0x1FFF), to = address >> 13;
	if (to == TO_RAM && hw.machine->z80) {
		ownRam()[2 * at] = (uint8_t) data, ownRam()[2 * at + 1] = (uint8_t) (data >> 8);
	} else if (to == TO_RAM) {
		board.ram[at] = data;
	} else if (to == TO_SPRITES && at < SCU_WORDS) {
		board.sprite[at] = data;
	} else if (to == TO_COLORS && at < COLORS) {
		board.color[at] = data;
	}
	return to == TO_RAM && at < 2 && !data;
}

// Its /INT, from the main processor's latch
static void dspLine(bool high) {
	int64_t const waits = toaplanDspLine(high, hw.machine->z80 ? arcZ80Now() : arc68kNow());
	if (hw.machine->z80) {
		board.main.event = board.dsp.wants;
		arcZ80Wait((int) waits);
	} else {
		arc68kWait((unsigned) waits);
		arc68kStop();  // (mainTo sees when it wants the bus)
	}
}

// --- The main processor's bus ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, hw.machine->z80 ? arcZ80Now() : arc68kNow());
}

// One of the eight outputs of a latch (0: the main one, 1: the coins') changes
static void latchWrite(unsigned n, uint8_t data, uint64_t ticks, bool main) {
	uint8_t const bit = (uint8_t) (1u << (data >> 1 & 7)), to = data & 1 ? board.latch[n] | bit : board.latch[n] & (uint8_t) ~bit;
	if (to == board.latch[n]) {
		return;
	}
	if (!n && bit != INTERRUPTS) {
		drawToNow(ticks);
	}
	board.latch[n] = to;
	if (!n && bit == INTERRUPTS && !(data & 1)) {
		if (hw.machine->z80) {
			board.main.irq = 0;
		} else {
			arc68kIrq(&board.m68, 0);
		}
	} else if (main && n == hw.machine->coins && bit == (n ? 1 : 1 << 6)) {
		dspLine(data & 1);
	} else if (n && bit >= LOCK_1 && !arcMameLike) {  // (MAME has them as counters)
		unsigned const slot = bit == LOCK_1 ? 1 : 2;
		arcCoinLocks(slot, data & 1 ? 0 : slot);
	}
}

static uint16_t* cellOf(enum Layer layer) {
	return layer == TEXT ? &board.text[board.at[TEXT] & 0x7FF] : layer == FRONT ? &board.front[board.at[FRONT] & 0xFFF] :
		&board.back[(board.at[BACK] & 0xFFF) + (board.latch[0] & BACK_BANK ? 0x1000 : 0)];
}

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

// A map's registers: where it is seen from, across and down; and the cell that is read and written next
static void layerWrite(enum Layer layer, unsigned n, uint16_t data, uint16_t mask) {
	if (n < 2) {
		drawToNow(nowTicks());
		put(&board.scroll[layer][n], data, mask);
	} else if (n == 2) {
		put(&board.at[layer], data, mask);
	}
}

static uint8_t vblank(void) {
	return nowTicks() < TICKS_BLANK ? 0x80 : 0;
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	unsigned const at = address & 0xFFE;
	(void) mask;
	switch (address >> 12) {
	case 0x78:
		return (uint16_t) (at < 4 ? *hw.switches[at >> 1] : at < 8 ? *hw.players[at >> 1 & 1] : at == 8 ? *hw.others ^ vblank() : 0);
	case 0x7A:
		soundTo(nowTicks());
		return board.shared[at >> 1];
	case 0x7E:
		return at < 6 ? *cellOf((enum Layer) (at >> 1)) : 0;
	default:
		return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	unsigned const at = address & 0xFFE;
	switch (address >> 12) {
	case 0x70: case 0x72: case 0x74:
		if (at < 6) {
			layerWrite((enum Layer) (address >> 13 & 3), at >> 1, data, mask);
		}
		break;
	case 0x78:
		if ((at == 0xA || at == 0xC) && mask & 0xFF) {
			latchWrite(at == 0xA, (uint8_t) data, nowTicks(), true);
		}
		break;
	case 0x7A:
		if (mask & 0xFF) {
			soundTo(nowTicks());
			board.shared[at >> 1] = (uint8_t) data;
		}
		break;
	case 0x7E:
		if (at < 6) {
			put(cellOf((enum Layer) (at >> 1)), data, mask);
		}
		break;
	default:
		break;
	}
}

// A Z80 as the main processor: the lower byte of each word is at the even address
static uint8_t half(uint16_t word, unsigned at) {
	return (uint8_t) (at & 1 ? word >> 8 : word);
}

static void putHalf(uint16_t* to, unsigned at, uint8_t data) {
	put(to, (uint16_t) (at & 1 ? data << 8 : data), at & 1 ? 0xFF00 : 0x00FF);
}

static uint8_t mainReadOther(uint16_t address) {
	unsigned const at = address & 0xFFF;
	switch (address >> 12) {
	case 0x8:
		return half(board.sprite[at >> 1], at);
	case 0xA:
		return half(board.color[at >> 1], at);
	case 0xC:
		if (at < SHARED) {
			soundTo(nowTicks());
			return board.shared[at];
		}
		return 0;
	default:
		return 0;
	}
}

static void mainWriteOther(uint16_t address, uint8_t data) {
	unsigned const at = address & 0xFFF;
	switch (address >> 12) {
	case 0x8:
		putHalf(&board.sprite[at >> 1], at, data);
		break;
	case 0xA:
		putHalf(&board.color[at >> 1], at, data);
		break;
	case 0xC:
		if (at < SHARED) {
			soundTo(nowTicks());
			board.shared[at] = data;
		}
		break;
	default:
		break;
	}
}

static uint8_t mainIn(uint16_t port) {
	unsigned const at = port & 0xFF;
	switch (at) {
	case 0x50: case 0x52:
		return (uint8_t) *hw.switches[at >> 1 & 1];
	case 0x54: case 0x56:
		return (uint8_t) *hw.players[at >> 1 & 1];
	case 0x58:
		return (uint8_t) (*hw.system ^ vblank());
	case 0x60: case 0x61: case 0x62: case 0x63: case 0x64: case 0x65:
		return half(*cellOf((enum Layer) (at >> 1 & 3)), at);
	default:
		return 0;
	}
}

static void bankSet(void) {
	arcZ80Map(&mainBus, 0x8000, 0xFFFF, board.bank ? hw.program + (board.bank & 7) * 0x8000 : NULL, NULL);
}

static void mainOut(uint16_t port, uint8_t data) {
	unsigned const at = port & 0xFF;
	if (at >= 0x10 && at < 0x40 && (at & 15) < 6) {
		layerWrite((enum Layer) ((at >> 4) - 1), at >> 1 & 7, (uint16_t) (at & 1 ? data << 8 : data), at & 1 ? 0xFF00 : 0x00FF);
	} else if (at >= 0x60 && at < 0x66) {
		putHalf(cellOf((enum Layer) (at >> 1 & 3)), at, data);
	} else if (at == 0x5A || at == 0x5C) {
		latchWrite(at == 0x5A, data, nowTicks(), true);
	} else if (at == 0x70) {
		board.bank = data;
		bankSet();
	}
}

static void mainEvent(int64_t now) {  // the TMS320C10 wants the bus
	arcZ80Wait((int) toaplanDspGiven(now));
	board.main.event = board.dsp.wants;
}

static void mainTo(uint64_t until) {
	int64_t const end = arcCycles(&board.clock, until);
	if (hw.machine->z80) {
		arcZ80Run(&board.main, &mainBus, end);
		return;
	}
	while (board.m68.clock < end) {
		arc68kRun(&board.m68, &bus, board.dsp.wants < end ? board.dsp.wants : end);
		if (board.m68.clock >= board.dsp.wants) {
			board.m68.clock += toaplanDspGiven(board.m68.clock);
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.z80Clock.hertz = Z80_HERTZ;
	board.clock.base = board.z80Clock.base = DOT_HERTZ;
}

static void stateLoaded(void) {
	arc68kLoaded(&board.m68);
	arcZ80Loaded(&board.main);
	arcZ80Loaded(&board.z80);
	board.m68.held = board.main.held = board.z80.held = 0;
	board.clock.rest %= DOT_HERTZ, board.z80Clock.rest %= DOT_HERTZ, board.dsp.clock.rest %= DOT_HERTZ;
	board.dsp.clock.base = DOT_HERTZ;
	clocksSet();
	toaplanDspSet(&board.dsp, &hw.dsp);
	board.late &= 1;
	if (hw.machine->z80) {
		bankSet();
	}
	if (hw.machine->opl) {
		ym3526Loaded(&opl);
	} else {
		ym3812Loaded(&opl2);
	}
	arcStreamLoaded(&notes);
}

static bool tilesLoad(void) {
	static const char* const tags[LAYERS] = { "chars", "bg_tiles", "fg_tiles" };
	for (unsigned n = 0; n < LAYERS; n++) {
		const struct ArcMemory* const from = arcMemory(tags[n]);
		if (!from) {
			return false;
		}
		unsigned const planes = n == TEXT ? 3 : 4;
		struct ArcLayout layout = { .width = 8, .height = 8, .planes = (uint8_t) planes, .count = (uint32_t) (from->size / planes / 8), .step = 64 };
		for (unsigned i = 0; i < 8; i++) {
			layout.plane[i] = i < planes ? (uint32_t) (from->size / planes * i * 8) : 0;
			layout.x[i] = i, layout.y[i] = 8 * i;
		}
		if (!layout.count || !arcTilesLoad(&hw.tiles[n], from, &layout)) {
			return false;
		}
	}
	return scuLoad(&hw.sprites);
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu");
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine || !program || program->size < 0x30000 || !sound || sound->size < 0x8000 || !toaplanDspLoad(&hw.dsp) || !tilesLoad()) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	bool const z80 = hw.machine->z80;
	hw.program = program->data, hw.programSize = (uint32_t) program->size, hw.sound = sound->data;
	if (z80 && program->size < 0x40000) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	hw.dsp.read = dspRead, hw.dsp.write = dspWrite, hw.dsp.main = &board.clock, hw.dsp.asks = !strcmp(set->machine, "fsharkbt");
	hw.switches[0] = arcPort("DSWA"), hw.switches[1] = arcPort("DSWB"), hw.players[0] = arcPort("P1"), hw.players[1] = arcPort("P2");
	hw.system = arcPort("SYSTEM"), hw.others = arcPort("VBLANK");

	if (z80) {
		memset(&mainBus, 0, sizeof(mainBus));
		mainBus.readOther = mainReadOther, mainBus.writeOther = mainWriteOther, mainBus.in = mainIn, mainBus.out = mainOut, mainBus.event = mainEvent;
		arcZ80Map(&mainBus, 0x0000, 0x6FFF, hw.program, NULL);
		arcZ80Map(&mainBus, 0x7000, 0x7FFF, board.ram, board.ram);
	} else {
		arcWordsToHost(program->data, program->size);
		memset(&bus, 0, sizeof(bus));
		bus.readOther = readOther, bus.writeOther = writeOther;
		arc68kMap(&bus, 0x000000, 0x02FFFF, program->data, NULL);
		arc68kMap(&bus, 0x030000, 0x033FFF, board.ram, board.ram);
		arc68kMap(&bus, 0x040000, 0x040FFF, board.sprite, board.sprite);
		arc68kMap(&bus, 0x050000, 0x050FFF, board.color, board.color);
	}
	memset(&zbus, 0, sizeof(zbus));
	zbus.readOther = zReadOther, zbus.writeOther = zWriteOther, zbus.in = zIn, zbus.out = zOut, zbus.event = event;
	arcZ80Map(&zbus, 0x0000, 0x7FFF, hw.sound, NULL);
	arcZ80Map(&zbus, z80 ? 0xC000 : 0x8000, z80 ? 0xC7FF : 0x87FF, board.shared, board.shared);
	if (z80) {
		arcZ80Map(&zbus, 0xC800, 0xCFFF, board.own, board.own);
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) DOT_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = (double) FM_HERTZ / YM3812_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { ARC_BIG(board.ram), z80 ? 0x1000 : sizeof(board.ram), z80 ? 0x7000 : 0x30000 };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), 0x30000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.sprite, sizeof(board.sprite), 0x40000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0x50000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.text, sizeof(board.text), 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.back, sizeof(board.back), 0 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.front, sizeof(board.front), 0 };
	arcWatched[6] = (struct ArcWork) { board.shared, sizeof(board.shared), 0 };
	if (hw.machine->opl) {
		arcStatePart(&opl, sizeof(opl), NULL);
	} else {
		arcStatePart(&opl2, sizeof(opl2), NULL);
	}
	arcStreamPart(&notes);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void unload(void) {
	for (unsigned n = 0; n < LAYERS; n++) {
		arcTilesFree(&hw.tiles[n]);
	}
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	toaplanDspPower(&board.dsp, &hw.dsp, DOT_HERTZ);
	ym3812Power(&opl2);
	ym3526Power(&opl);
	arcStreamSet(&notes, arcOutput.soundRate, arcOutput.soundRate, 1.0);
	arcZ80Power(&board.z80);
	timersSet();
	arcZ80Power(&board.main);
	if (hw.machine->z80) {
		bankSet();
	} else {
		arc68kPower(&board.m68, &bus);
	}
	board.late = arcMameLike;  // (its screens start at a blank that nobody is told of)
	// The TMS320C10's /INT is high until the first sum: fshark's program never sets it before that, and needs the fall that the sum begins with
	board.latch[1] = hw.machine->coins && !arcMameLike;
}

// From one blank to the next. The sprites' memory is copied at each, and that copy is in the picture that follows.
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		memcpy(board.taken, board.sprite, sizeof(board.taken));
		if (board.latch[0] & INTERRUPTS) {
			board.main.irq = 1;
			arc68kIrq(&board.m68, 4);
		}
	}
	board.late = 0;
	scuDraw(objects, board.taken, &hw.sprites, &hw.machine->sprites);
	drawn = 0;
	mainTo(TICKS_FRAME);
	soundTo(TICKS_FRAME);
	drawTo(HEIGHT);

	// (the TMS320C10 first: it reckons with the main processor's clock)
	toaplanDspFrame(TICKS_FRAME, arcCycles(&board.clock, TICKS_FRAME));
	int64_t const z80 = arcClockFrame(&board.z80Clock, TICKS_FRAME), main = arcClockFrame(&board.clock, TICKS_FRAME);
	chipTo(z80);
	unsigned const n = notes.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcSoundFinish(sums, n);
	if (hw.machine->opl) {
		ym3526Frame(&opl, z80);
	} else {
		ym3812Frame(&opl2, z80);
	}
	arcZ80Frame(&board.z80, z80);
	if (hw.machine->z80) {
		board.main.event = INT64_MAX;
		arcZ80Frame(&board.main, main);
		board.main.event = board.dsp.wants;
	} else {
		arc68kFrame(&board.m68, main);
	}
}

static void mode(void) {
}

const struct ArcBoard twincobrBoard = { "Toaplan's boards of 1987 with a TMS320C10", load, unload, power, frame, mode };
