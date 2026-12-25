/* Copyright (c) Mike Balfour, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's irem/vigilant.cpp and m72_a.cpp (BSD-3-Clause). */

// Irem's M75 and M77, 8-bit boards of 1988, and a game made for a copy of the first. A Z80 has a map of 64 by 32 tiles, sprites of 16 dots
// across and up to 128 down, and on the M75 a picture four screens wide out of ROMs behind them. The other Z80 has the M72's sound: a YM2151
// (the copy: two YM2203s) and a DAC for samples, for whose every byte an NMI asks it on every second line of the picture. captainx is a copy
// of that copy, with a 68705 that has to fill a RAM first through which the program is read; bowmen a later game on boards made after it.

#include "vigilant.h"
#include "../classic/blank.h"
#include "../cpu6805.h"
#include "../tiles.h"
#include "z80sound.h"

#include <stdio.h>
#include <string.h>

enum {
	LINES = 284, BLANK = 256, HEIGHT = 256, TOP = 48,  // the lines above TOP don't scroll, and have no sprites and nothing behind them
	MAP = 0x1000, COLORS = 0x800, WORK = 0x2000, SPRITES = 0x100, SOUND_RAM = 0x1000, BANK = 0x4000, BANKS = 8,
	REAR_WIDTH = 512, WIDEST = 384, HALF = 0x8000, TABLE = 0x800,
};
enum Port { IN0, IN1, IN2, SWITCHES1, SWITCHES2, PORTS };
enum Kind { M75, M77, COPY, LATER };
struct Machine {
	const char* name;
	uint32_t dots, main, sound;     // their hertz
	uint16_t line, left, width;     // dots in a line, those before the picture and in it
	uint8_t kind;
};
static const struct Machine machines[] = {
	{ "vigilant", 6144000, 3579545, 3579545, 384, 128, 256, M75 },
	{ "kikcubic", 8000000, 3579545, 3579545, 512, 64, 384, M77 },
	{ "buccanrs", 6144000, 5068800, 3072000, 384, 128, 256, COPY },
	{ "captainx", 6144000, 5000000, 3072000, 384, 128, 256, COPY },
	{ "bowmen", 6000000, 6000000, 6000000, 384, 128, 256, LATER },
};
enum { GUARD_HERTZ = 2500000 / 4 };     // (the 68705's crystal isn't known)
enum { GUARD_BSET = 7 };                // how long the instruction takes that lets the main processor go; its write is in the last of these cycles

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	uint16_t across, behind;           // how far the map and the picture behind it have moved
	uint8_t work[WORK], sprites[SPRITES], colors[COLORS], map[MAP], soundRam[SOUND_RAM];
	uint8_t bank;
	uint8_t shade;                     // the colors of the picture behind, and whether there is one
	uint8_t turned, late;
	uint8_t spare[2];
} board;
enum { NONE_BEHIND = 0x40 };
static struct {                            // captainx's 68705, with the RAM that it fills
	struct Arc6805 cpu;
	struct ArcClock clock;
	uint8_t pins[4];                       // what it drives its ports with
	uint8_t table[TABLE];
} guard;
enum { GO = 0x01, STORE = 0x02 };          // its port B: the main processor runs; the falling edge that stores a byte
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t* program;
	uint32_t frame;
	struct ArcTiles tiles, bodies, rear;
	bool guarded;
	uint8_t plain[HALF];                   // the program's first half, as the main processor sees it through that RAM
	uint16_t pens[16][16], solid[16][16], above[16][16], bodyPens[16][16];
} hw;
static struct ArcZ80Bus bus;
static struct Arc6805Bus guardBus;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static uint8_t switchesOf(unsigned port) {
	static const uint8_t ports[][PORTS] = { [M75] = { IN0, IN1, IN2, SWITCHES1, SWITCHES2 }, [M77] = { SWITCHES1, SWITCHES2, IN0, IN1, IN2 },
		[COPY] = { IN0, IN1, IN2, SWITCHES1, SWITCHES2 }, [LATER] = { IN0, IN1, IN2, SWITCHES2, SWITCHES1 } };
	return (uint8_t) *hw.port[ports[hw.machine->kind][port]];
}

// --- The picture ---

static uint16_t dots[HEIGHT][WIDEST];
static int drawn;                          // the lines that are, since the last blank

// A switch turns the picture round, and the program's bit turns it once more, for the second player: the lines and dots are counted
// backwards then. What comes some dots late comes as much too early by that, and the programs make up for it with other places. So these are
// vigilant's, kikcubic's, buccanrs' and bowmen's numbers, each for its own board: by how many dots the map, the sprites and the picture behind are
// out of place, and by how many lines the sprites.
static const struct Late {
	uint8_t map, bodies, lines, rear;
} lates[] = { [M75] = { 3, 3, 2, 12 }, [M77] = { 0, 0, 2, 0 }, [COPY] = { 4, 2, 2, 10 }, [LATER] = { 0, 0, 0, 11 } };
static bool turned;                        // the picture that is being drawn

static bool turnedNow(void) {
	return !arcMameLike && ((board.turned ^ ~switchesOf(hw.machine->kind == M77 ? 1 : 4)) & 1);
}

static struct Late late(void) {
	return turned ? lates[hw.machine->kind] : (struct Late) { 0, 0, 0, 0 };
}

static void mapDraw(struct ArcCanvas* c, bool all, bool over) {
	bool const plain = hw.machine->kind == M77, later = hw.machine->kind == LATER;
	for (unsigned at = 0; at < MAP; at += 2) {
		unsigned const look = board.map[at + 1], color = plain ? look >> 4 : look & 15;
		unsigned const tile = board.map[at] | (plain ? look & 15 : look >> 4) << 8;
		int const y = (int) (at >> 7) * 8;
		bool const moves = !plain && !later && y >= TOP;
		if (y >= c->bottom || y + 8 <= c->top || (over && (!moves || color < 12))) {
			continue;
		}
		int const x = (int) (((at >> 1 & 63) * 8 - (moves ? board.across : 0u)) & 511) - hw.machine->left - late().map;
		const uint16_t* const pens = over ? hw.above[color] : all || (!later && (!moves || color >= 4)) ? hw.solid[color] : hw.pens[color];
		arcDraw(c, &hw.tiles, tile, pens, false, false, x, y);
	}
}

static void bodyDraw(struct ArcCanvas* c) {
	int const left = hw.machine->left + late().bodies, bottom = 384 - late().lines;
	for (const uint8_t* s = board.sprites; s < board.sprites + SPRITES; s += 8) {
		if (hw.machine->kind != M77 && (s < board.sprites + 0x20 || s >= board.sprites + 0xE0)) {
			continue;
		}
		int const h = 1 << (s[5] >> 4 & 3), x = (s[6] | (s[7] & 1) << 8) - left, y = bottom - (s[2] | (s[3] & 1) << 8) - 16 * h;
		unsigned const tile = (unsigned) (s[4] | (s[5] & 15) << 8) & ~(unsigned) (h - 1);
		bool const flipX = s[5] & 0x40, flipY = s[5] & 0x80;
		for (int i = 0; i < h; i++) {
			arcDraw(c, &hw.bodies, tile + (unsigned) (flipY ? h - 1 - i : i), hw.bodyPens[s[0] & 15], flipX, flipY, x, y + 16 * i);
		}
	}
}

static void rearDraw(int from, int to) {
	bool const later = hw.machine->kind == LATER;
	for (int y = from > TOP || later ? from : TOP; y < to; y++) {
		unsigned const color = 256 + 16 * (board.shade & 0x0F) + (y >= 128 && !later ? 32 : 0), pages = later ? 16 : 4;
		unsigned across = board.behind - (later ? 0x179u : 0x17Au) + hw.machine->left - 128 - late().rear;
		for (int x = 0; x < hw.machine->width; x++, across++) {
			unsigned const page = across / REAR_WIDTH % pages;
			dots[y][x] = (uint16_t) (color + hw.rear.dots[((page * 256 + (unsigned) y) * REAR_WIDTH + across % REAR_WIDTH) % (hw.rear.count * 32)]);
		}
	}
}

static void paint(int from, int to) {
	if (arcPictureSkipped) {
		return;
	}
	uint32_t colors[512];
	for (unsigned i = 0; i < 512; i++) {
		const uint8_t* const c = board.colors + (i >> 8) * 0x400 + (i & 0xFF);
		uint32_t rgb = 0;
		for (unsigned n = 0; n < 3; n++) {
			unsigned const level = c[n * 0x100] & 31;
			rgb = rgb << 8 | level << 3 | (arcMameLike ? 0 : level >> 2);
		}
		colors[i] = rgb;
	}
	int const width = hw.machine->width;
	for (int y = from; y < to; y++) {
		uint32_t* const line = arcPicture + (turned ? HEIGHT - 1 - y : y) * width;
		for (int x = 0; x < width; x++) {
			line[turned ? width - 1 - x : x] = colors[dots[y][x]];
		}
	}
}

static void drawTo(int until) {
	until = until < HEIGHT ? until : HEIGHT;
	if (until <= drawn) {
		return;
	}
	turned = turnedNow();
	int const from = turned ? HEIGHT - until : drawn, end = turned ? HEIGHT - drawn : until;
	drawn = until;
	struct ArcCanvas c = { .dots = dots[0], .width = WIDEST, .height = HEIGHT, .left = 0, .top = from, .right = hw.machine->width, .bottom = end };
	bool const cut = hw.machine->kind == M75 || hw.machine->kind == COPY, alone = hw.machine->kind == M77 || board.shade & NONE_BEHIND;
	if (!alone) {
		rearDraw(from, end);
	}
	mapDraw(&c, alone, false);
	if (cut) {
		c.top = from > TOP ? from : TOP;
	}
	bodyDraw(&c);
	if (cut) {
		mapDraw(&c, false, true);
	}
	paint(from, end);
}

static void changes(void) {  // before something does that the picture is made of: what the screen has shown is drawn
	if (!arcMameLike) {
		uint64_t const now = nowTicks();
		drawTo((int) (now / hw.machine->line) - (LINES - BLANK) + (now % hw.machine->line >= hw.machine->left));
	}
}

// --- The main processor's bus ---

static uint8_t readOther(uint16_t address) {
	return address >= 0xC000 && address < 0xC100 ? board.sprites[address & 0xFF] : 0;
}

static void writeOther(uint16_t address, uint8_t data) {
	if (address >= 0xC800 && address < 0xD000) {
		if (hw.machine->kind != M77 || address < 0xCB00) {
			changes();
			board.colors[address - 0xC800] = data;
		}
	} else if (address >= 0xC000 && address < 0xC100 && (hw.machine->kind == M77 || (address >= 0xC020 && address < 0xC0E0))) {
		board.sprites[address & 0xFF] = data;
	}
}

static void bankSet(void) {
	arcZ80Map(&bus, 0x8000, 0xBFFF, hw.program + 0x10000 + board.bank * BANK, NULL);
}

static uint8_t portIn(uint16_t port) {
	port &= 0xFF;
	return port < PORTS ? switchesOf(port) : 0;
}

static void portOut(uint16_t port, uint8_t data) {
	bool const m77 = hw.machine->kind == M77, later = hw.machine->kind == LATER;
	unsigned const scrolls = later ? 0x10 : 0x80;
	port &= 0xFF;
	if (port == (m77 ? 6 : 0)) {
		z80SoundSend(nowTicks(), data);
	} else if (port == 4) {
		board.bank = data & 7;
		bankSet();
	} else if (port == (m77 ? 0 : 1)) {
		changes();
		board.turned = data & 1;
	} else if (!m77 && port >= scrolls && port < scrolls + 5) {
		changes();
		switch (port - scrolls) {
		case 0: board.across = (uint16_t) ((board.across & 0x100) | data); break;  // (bowmen writes there too; its map stands still all the same)
		case 1: board.across = (uint16_t) ((board.across & 0x0FF) | (data & 1) << 8); break;
		case 2: board.behind = (uint16_t) ((board.behind & 0x1F00) | data); break;
		case 3: board.behind = (uint16_t) ((board.behind & 0x00FF) | (data & (later ? 0x1F : 7)) << 8); break;
		default: board.shade = data & (NONE_BEHIND | (later ? 0x0F : 0x0D)); break;
		}
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- captainx's 68705 ---

static void plainMake(void) {
	for (unsigned i = 0; i < HALF; i++) {
		hw.plain[i] = (uint8_t) ~guard.table[(i & 1) << 8 | hw.program[i]];
	}
}

static uint8_t guardIn(unsigned port) {
	(void) port;
	return 0xFF;
}

static void guardOut(unsigned port, uint8_t data, uint8_t driven) {
	data &= port ? driven : 0xFF;  // (port A pulls up what it doesn't hold down, and `data` has that already)
	if (port == 1 && (guard.pins[1] & STORE) && !(data & STORE)) {
		guard.table[(data & 0x70) << 4 | guard.pins[0]] = guard.pins[2];
	}
	if (port == 1 && ((data ^ guard.pins[1]) & GO)) {
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, arcTicks(&guard.clock, guard.cpu.clock + GUARD_BSET)));
		board.cpu.held = !(data & GO);
		if (board.cpu.held) {
			arcZ80Reset(&board.cpu);
		} else {
			plainMake();  // (the program never writes to the RAM while the main processor runs)
		}
	}
	guard.pins[port] = data;
}

static void guardLoaded(void) {
	guard.clock.hertz = GUARD_HERTZ, guard.clock.base = hw.machine->dots;
	guard.clock.rest %= guard.clock.base;
	arc6805Loaded(&guard.cpu);
	plainMake();
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->main * arcCpuPercent / 100, board.clock.base = hw.machine->dots;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base;
	arcZ80Loaded(&board.cpu);
	board.bank &= BANKS - 1, board.across &= 0x1FF, board.behind &= 0x1FFF, board.turned &= 1, board.late &= 1;
	bankSet();
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies), arcTilesFree(&hw.rear);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(struct ArcTiles* to, const char* tag, bool body, bool mirrored) {
	const struct ArcMemory* const from = arcMemory(tag);
	if (!from) {
		return false;
	}
	uint32_t const half = from->size / 2 * 8;
	struct ArcLayout l = { .width = body ? 16 : 8, .height = body ? 16 : 8, .planes = 4, .count = half / (body ? 512 : 128), .step = body ? 512 : 128,
		.plane = { half, half + 4, 0, 4 } };
	for (unsigned i = 0; i < l.width; i++) {
		l.x[i] = i / 4 * (body ? 128 : 64) + (mirrored ? 3 - i % 4 : i % 4), l.y[i] = i * 8;
	}
	return arcTilesLoad(to, from, &l);
}

static bool rearLoad(bool mirrored) {
	const struct ArcMemory* const from = arcMemory("bgtiles");
	if (!from) {
		return false;
	}
	struct ArcLayout l = { .width = 32, .height = 1, .planes = 4, .count = from->size / 16, .step = 128 };
	for (unsigned i = 0; i < 4; i++) {
		l.plane[i] = 2 * (mirrored ? 3 - i : i);
	}
	for (unsigned i = 0; i < 32; i++) {
		l.x[i] = i / 2 * 8 + (~i & 1);
	}
	return arcTilesLoad(&hw.rear, from, &l);
}

static void unscramble(struct ArcMemory* program) {  // bowmen's data lines
	static const uint8_t from[8] = { 3, 4, 1, 6, 7, 0, 5, 2 };
	for (size_t i = 0; i < program->size; i++) {
		unsigned data = 0;
		for (unsigned bit = 0; bit < 8; bit++) {
			data |= (program->data[i] >> from[bit] & 1u) << bit;
		}
		program->data[i] = (uint8_t) data;
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "DSW1", "DSW2" };
	struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("soundcpu"), *const samples = arcMemory("m72");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, arcGame.set->machine) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	bool const copy = m && (m->kind == COPY || m->kind == LATER);
	hw.guarded = m && !strcmp(m->name, "captainx");
	const struct ArcMemory* const mcu = hw.guarded ? arcMemory("mcu") : NULL;
	bool good = m && program && program->size >= 0x10000 + BANKS * BANK && sound && sound->size >= 0xF000 && samples && !(samples->size & (samples->size - 1));
	good = good && tilesLoad(&hw.tiles, "chars", false, false) && tilesLoad(&hw.bodies, "sprites", true, copy) && (m->kind == M77 || rearLoad(copy));
	good = good && (!hw.guarded || (mcu && mcu->size == 0x1000));
	if (!good) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	if (m->kind == LATER) {
		unscramble(program);
	}
	hw.program = program->data, hw.frame = (uint32_t) m->line * LINES;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < 256; i++) {
		unsigned const dot = i & 15, number = (m->kind == M77 ? 0 : 256) + i;
		hw.solid[i >> 4][dot] = (uint16_t) number;
		hw.pens[i >> 4][dot] = (uint16_t) (dot ? number : ARC_CLEAR);
		hw.above[i >> 4][dot] = (uint16_t) (dot >= 8 ? number : ARC_CLEAR);
		hw.bodyPens[i >> 4][dot] = (uint16_t) (dot ? i : ARC_CLEAR);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, HALF - 1, hw.guarded ? hw.plain : hw.program, NULL);
	arcZ80Map(&bus, 0xC800, m->kind == M77 ? 0xCAFF : 0xCFFF, board.colors, NULL);
	arcZ80Map(&bus, 0xD000, 0xDFFF, board.map, board.map);
	arcZ80Map(&bus, 0xE000, m->kind == M77 ? 0xFFFF : 0xEFFF, board.work, board.work);
	bankSet();
	arcOutput.width = m->width, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) m->dots / hw.frame;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.sprites, SPRITES, 0xC000 };
	arcWatched[2] = (struct ArcWork) { board.colors, COLORS, 0xC800 };
	arcWatched[3] = (struct ArcWork) { board.map, MAP, 0xD000 };
	arcStatePart(&board, sizeof(board), stateLoaded);

	z80SoundLoad(&(struct Z80SoundWires) { .chip = 0x00, .latch = 0x80, .heard = 0x83, .place = 0x80, .shift = 0, .sample = 0x84, .dac = 0x82, .pair = copy,
		.fm = copy ? 0.5 : 0.28, .psg = 0.35, .voice = copy ? 0.35 : 0.5, .hertz = m->sound, .halved = m->kind == LATER }, samples, m->dots, 2u * m->line);
	arcZ80Map(&z80SoundBus, 0x0000, 0xEFFF, sound->data, NULL);
	arcZ80Map(&z80SoundBus, 0xF000, 0xFFFF, board.soundRam, board.soundRam);
	if (hw.guarded) {
		guardBus = (struct Arc6805Bus) { .program = mcu->data, .wide = true, .in = guardIn, .out = guardOut };
		arcStatePart(&guard, sizeof(guard), guardLoaded);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	board.cpu.vector = 0xFF, board.cpu.event = INT64_MAX;
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
	board.shade = NONE_BEHIND;
	z80SoundPower(hw.machine->line * (arcMameLike ? LINES - BLANK + 1u : 1u));
	bankSet();
	if (hw.guarded) {
		memset(&guard, 0, sizeof(guard));
		guard.clock.hertz = GUARD_HERTZ, guard.clock.base = hw.machine->dots;
		board.cpu.held = 1;
		arc6805Power(&guard.cpu, &guardBus);
	}
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	drawn = 0;
	board.cpu.irq |= !board.late;
	board.late = 0;
	if (hw.guarded) {  // (it asks nobody anything, so it can go first)
		arc6805Run(&guard.cpu, &guardBus, arcCycles(&guard.clock, hw.frame));
	}
	arcZ80Run(&board.cpu, &bus, blankCycles(&board.clock, hw.frame, hw.machine->dots));
	drawTo(HEIGHT);
	z80SoundFrame(hw.frame);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, hw.frame));
	if (hw.guarded) {
		guard.cpu.clock -= arcClockFrame(&guard.clock, hw.frame);
	}
}

static void mode(void) {
}

const struct ArcBoard vigilantBoard = { "Irem's M75 and M77", load, unload, power, frame, mode };
