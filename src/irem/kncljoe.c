/* Copyright (c) Ernesto Corvi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seibu/kncljoe.cpp (BSD-3-Clause). */

// Seibu Kaihatsu's board of 1985, which looks like one of Irem's: a Z80, a map whose first eight rows stand still, four lists of 32 sprites that each belong
// to a quarter of the picture, everything upside down, and Irem's small sound board (m52sound.c) with an AY-3-8910 but no MSM5205. The Z80 has two SN76489s
// more to itself.

#include "kncljoe.h"
#include "../cpu6801.h"
#include "../psg.h"
#include "../sn.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 18432000 / 3, CPU_HERTZ = 6000000, SOUND_HERTZ = 3579545,  // a tick is a dot; the Z80; what the 6803 and the chips divide
	LINE = 384, LINES = 282, SHOWN = 256, TICKS_FRAME = LINE * LINES,
	NMI = 4 * LINE,                                                    // ticks from one of the 6803's to the next
	WIDTH = 240, HEIGHT = 256, LEFT = 8,
	WORK = 0x1000, MAP = 0x1000, LIST = 0x800, PROGRAM = 0xC000, COLORS = 0x90, LOOKUP = 0x320,
	STEPS = 4, CHIPS = 2,                                              // the SN76489s' steps to a sample, which is half as many of the AY-3-8910's
};
enum Port { SYSTEM, PLAYER1, PLAYER2, SWITCHES1, SWITCHES2, PORTS };
enum Control { TURNED = 0x01, BODIES_BANK = 0x04, TILES_BANK = 0x10 };
enum Wires { STROBE = 0x01, IS_NUMBER = 0x04, TO_CHIP = 0x08 };        // the 6803's port 2

static struct {
	struct ArcZ80 cpu;
	struct Arc6801 sub;
	struct ArcClock clock, subClock, noiseClock, toneClock;
	struct Psg psg;
	struct Sn chip[CHIPS];
	uint8_t work[WORK], map[MAP], list[LIST];
	int32_t beat;                      // when the 6803's next NMI comes
	uint16_t across;
	uint8_t control;
	uint8_t latch;                     // what the Z80 said
	uint8_t data, wires;               // what the 6803 drives its ports with
	uint8_t upright;                   // nothing has said yet which way round the map is: not as the picture wants it
	uint8_t late;
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles tiles, bodies[2];
	uint32_t colors[COLORS];
	uint16_t pens[16][8], bodyPens[16][8];
} hw;
static struct ArcZ80Bus bus;
static struct Arc6801Bus subBus;
static struct ArcStream noise, tones[CHIPS];
static uint16_t dots[SHOWN][SHOWN];
static int drawn;                      // the lines that are, since the picture began

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- Drawing ---

static struct ArcCell cell(unsigned column, unsigned row) {
	const uint8_t* const c = &board.map[(row * 64 + column) * 2];
	return (struct ArcCell) { c[0] | (c[1] & 0xC0u) << 2 | (board.control & TILES_BANK) << 6, hw.pens[c[1] & 15], c[1] & 0x20, c[1] & 0x10 };
}

// The map without what the switch for a turned picture does to all
static void mapDraw(struct ArcCanvas* c) {
	enum { STILL = 64 };                                               // the lines of the rows that do
	struct ArcCanvas part = *c;
	part.bottom = part.bottom < STILL ? part.bottom : STILL;
	if (part.top < part.bottom) {
		arcMap(&part, &hw.tiles, 64, 32, board.upright ? board.across : 0, 0, false, !board.upright, cell);
	}
	part = *c, part.top = part.top > STILL ? part.top : STILL;
	if (part.top < part.bottom) {
		arcMap(&part, &hw.tiles, 64, 32, board.across, 0, false, !board.upright, cell);
	}
}

static void bodiesDraw(const struct ArcCanvas* c) {
	static const uint16_t lists[4] = { 0x180, 0x080, 0x100, 0x000 };
	for (int i = 0; i < 4; i++) {
		struct ArcCanvas part = *c;
		int const first = i * 64 + 1;
		part.top = part.top > first ? part.top : first, part.bottom = part.bottom < first + 64 ? part.bottom : first + 64;
		for (int at = 0x7C; at >= 0 && part.top < part.bottom; at -= 4) {
			const uint8_t* const s = &board.list[lists[i] + at];
			int const x = s[3] >= 248 ? s[3] - 256 : s[3];
			unsigned const code = s[2] | (s[1] & 0x10u) << 5 | (s[1] & 0x20u) << 3;
			arcDraw(&part, &hw.bodies[(board.control & BODIES_BANK) != 0], code, hw.bodyPens[s[1] & 15], s[1] & 0x40, !(s[1] & 0x80), x, s[0] + 1);
		}
	}
}

static void drawTo(int end) {
	if (arcPictureSkipped) {
		return;
	}
	end = end < HEIGHT ? end : HEIGHT;
	if (end <= drawn) {
		return;
	}
	bool const turned = board.control & TURNED;
	struct ArcCanvas c = { .dots = dots[0], .width = SHOWN, .height = SHOWN, .left = 0, .right = SHOWN };
	c.top = turned ? SHOWN - end : drawn, c.bottom = turned ? SHOWN - drawn : end;
	mapDraw(&c);
	bodiesDraw(&c);
	for (int y = drawn; y < end; y++) {
		const uint16_t* const from = dots[turned ? SHOWN - 1 - y : y];
		for (int x = 0; x < WIDTH; x++) {
			arcPicture[y * WIDTH + x] = hw.colors[from[turned ? SHOWN - 1 - LEFT - x : LEFT + x]];
		}
	}
	drawn = end;
}

// Before something changes that the picture is made of: what the screen has shown is drawn.
static void changes(void) {
	if (!arcMameLike) {
		drawTo((int) (nowTicks() / LINE));
	}
}

// --- Sound ---

static uint8_t command(unsigned port) {
	return port ? 0xFF : board.latch;
}

static const struct PsgWiring wiring = { .steps = STEPS / 2, .in = command };

static void noiseTo(uint64_t ticks) {
	psgTo(&board.psg, &wiring, arcCycles(&board.noiseClock, ticks), &noise);
}

static void soundTo(uint64_t ticks) {
	for (; board.beat <= (int64_t) ticks; board.beat += NMI) {
		arc6801Run(&board.sub, &subBus, arcCycles(&board.subClock, (uint64_t) board.beat));
		arc6801Nmi(&board.sub);
	}
	arc6801Run(&board.sub, &subBus, arcCycles(&board.subClock, ticks));
}

static uint8_t subRead(uint16_t address) {
	(void) address;
	return 0;
}

static void subWrite(uint16_t address, uint8_t data) {
	(void) data;
	if ((address & 0x7000) == 0x1000) {
		arc6801Line(&board.sub, false);
	}
}

static uint8_t subIn(unsigned port) {
	if (port || !(board.wires & TO_CHIP)) {
		return port ? 0 : 0xFF;
	}
	return board.psg.chip.address == 14 ? command(0) : psgRead(&board.psg, &wiring);  // (the command's latch wins even if port A drives its pins too)
}

static void subOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	if (!port) {
		board.data = data;
		return;
	}
	if (board.wires & ~data & STROBE && board.wires & TO_CHIP) {
		if (board.wires & IS_NUMBER) {
			psgAddress(&board.psg, board.data);
		} else {
			noiseTo(arcTicks(&board.subClock, board.sub.clock));
			psgWrite(&board.psg, &wiring, board.data);
		}
	}
	board.wires = data;
}

// --- The Z80's bus ---

static uint8_t readOther(uint16_t at) {
	return at >= 0xD800 && at < 0xD800 + PORTS ? (uint8_t) *hw.port[at & 7] : 0;
}

static void command80(uint8_t data) {
	soundTo(nowTicks());
	if (data & 0x80) {
		arc6801Line(&board.sub, true);
	} else {
		board.latch = data;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	uint8_t* const to = at >= 0xC000 && at < 0xD000 ? &board.map[at & (MAP - 1)] : at >= 0xE800 && at < 0xF000 ? &board.list[at & (LIST - 1)] : NULL;
	if (to) {
		if (*to != data) {
			changes();
			*to = data;
		}
		return;
	}
	switch (at) {
	case 0xD000: changes(), board.across = (uint16_t) ((board.across & 0xFF00) | data); break;
	case 0xD001: changes(), board.across = (uint16_t) ((board.across & 0xFF) | data << 8); break;
	case 0xD800: command80(data); break;
	case 0xD801: changes(), board.control = data, board.upright = 0; break;
	case 0xD802: case 0xD803:
		snTo(&board.chip[at & 1], STEPS, arcCycles(&board.toneClock, nowTicks()), &tones[at & 1]);
		snWrite(&board.chip[at & 1], data);
		break;
	default: break;
	}
}

static uint8_t nothingIn(uint16_t port) {
	(void) port;
	return 0;
}

static void nothingOut(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.subClock.hertz = SOUND_HERTZ, board.subClock.base = (uint64_t) HERTZ * 4;
	board.noiseClock.hertz = SOUND_HERTZ, board.noiseClock.base = (uint64_t) HERTZ * 4 * PSG_CLOCKS;
	board.toneClock.hertz = SOUND_HERTZ, board.toneClock.base = (uint64_t) HERTZ * SN_CLOCKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= HERTZ, board.subClock.rest %= board.subClock.base;
	board.noiseClock.rest %= board.noiseClock.base, board.toneClock.rest %= board.toneClock.base;
	arcZ80Loaded(&board.cpu), arc6801Loaded(&board.sub);
	psgLoaded(&board.psg), arcStreamLoaded(&noise);
	for (unsigned i = 0; i < CHIPS; i++) {
		snLoaded(&board.chip[i]), arcStreamLoaded(&tones[i]);
	}
	board.beat = board.beat > 0 && board.beat <= NMI ? board.beat : NMI;
	board.upright &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies[0]), arcTilesFree(&hw.bodies[1]);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(struct ArcTiles* tiles, const char* tag, unsigned size) {
	const struct ArcMemory* const from = arcMemory(tag);
	if (!from) {
		return false;
	}
	unsigned const bytes = size * size / 8, plane = from->size / 3;
	struct ArcLayout l = { .width = (uint8_t) size, .height = (uint8_t) size, .planes = 3, .count = plane / bytes, .step = bytes * 8 };
	for (unsigned i = 0; i < 3; i++) {
		l.plane[i] = (2 - i) * plane * 8;
	}
	for (unsigned i = 0; i < size; i++) {
		l.x[i] = (i & 7) + (i >> 3) * 64, l.y[i] = (i & 7) * 8 + (i >> 3) * 128;
	}
	return arcTilesLoad(tiles, from, &l);
}

static uint32_t four(uint8_t bits) {
	return (bits & 15u) * 0x11;
}

static void colorsLoad(const uint8_t* proms) {
	static const uint8_t three[8] = { 0x00, 0x21, 0x47, 0x68, 0x97, 0xB8, 0xDE, 0xFF }, two[4] = { 0x00, 0x52, 0xAD, 0xFF };  // (1 K, 470 and 220 ohms)
	for (unsigned i = 0; i < 0x80; i++) {
		uint16_t const pen = (proms[LOOKUP + i] & 15) | 0x80;
		hw.colors[i] = four(proms[i]) << 16 | four(proms[i + 0x100]) << 8 | four(proms[i + 0x200]);
		hw.pens[i >> 3][i & 7] = (uint16_t) i, hw.bodyPens[i >> 3][i & 7] = i & 7 ? pen : (uint16_t) ARC_CLEAR;
	}
	for (unsigned i = 0; i < 16; i++) {
		unsigned const c = proms[0x300 + i];
		hw.colors[0x80 + i] = (uint32_t) two[c >> 6] << 16 | (uint32_t) three[c >> 3 & 7] << 8 | three[c & 7];
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "SYSTEM", "P1", "P2", "DSWA", "DSWB" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("soundcpu"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	bool const good = program && program->size >= PROGRAM && sound && sound->size >= 0x8000 && proms && proms->size >= LOOKUP + 0x80;
	if (!good || !tilesLoad(&hw.tiles, "tiles", 8) || !tilesLoad(&hw.bodies[0], "sprites1", 16) || !tilesLoad(&hw.bodies[1], "sprites2", 16)) {
		unload();
		snprintf(problem, size, "%s's ROMs aren't what its board needs", arcGame.set->name);
		return false;
	}
	colorsLoad(proms->data);
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothingIn, bus.out = nothingOut, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, PROGRAM - 1, program->data, NULL);
	arcZ80Map(&bus, 0xC000, 0xCFFF, board.map, NULL);
	arcZ80Map(&bus, 0xE800, 0xEFFF, board.list, NULL);
	arcZ80Map(&bus, 0xF000, 0xFFFF, board.work, board.work);
	subBus = (struct Arc6801Bus) { .kind = ARC_6803, .read = subRead, .write = subWrite, .in = subIn, .out = subOut };
	for (unsigned i = 0; i < 0x100; i++) {  // (its highest address line goes nowhere)
		subBus.pages[i] = (i & 0x7F) >= 0x20 ? sound->data + (i & 0x7F) * 0x100 : NULL;
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.soundRate = (double) SOUND_HERTZ / SN_CLOCKS / STEPS;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, 0xF000 };
	arcWatched[1] = (struct ArcWork) { board.map, MAP, 0xC000 };
	arcWatched[2] = (struct ArcWork) { board.list, LIST, 0xE800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noise), arcStreamPart(&tones[0]), arcStreamPart(&tones[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	board.cpu.event = INT64_MAX, board.cpu.vector = 0xFF;
	arc6801Power(&board.sub, &subBus);
	board.beat = NMI, board.upright = 1;
	psgPower(&board.psg);
	arcStreamSet(&noise, arcOutput.soundRate, arcOutput.soundRate, 0.30 * 0.5);
	for (unsigned i = 0; i < CHIPS; i++) {
		snPower(&board.chip[i]);
		arcStreamSet(&tones[i], arcOutput.soundRate, arcOutput.soundRate, 0.30);
	}
	if (arcMameLike) {                 // (MAME's screens start at a blank that nobody is told of)
		enum { FIRST = SHOWN * LINE };
		board.cpu.clock = arcCycles(&board.clock, FIRST), board.sub.clock = arcCycles(&board.subClock, FIRST), board.beat += FIRST;
		board.psg.at = arcCycles(&board.noiseClock, FIRST);
		board.chip[0].at = board.chip[1].at = arcCycles(&board.toneClock, FIRST);
		board.late = 1;
	}
}

// From one picture's start to the next: MAME draws it, all at once, when the blank ends.
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	drawn = 0;
	if (!board.late) {
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, SHOWN * LINE));
		board.cpu.irq = 1;
	}
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	board.late = 0;
	soundTo(TICKS_FRAME);
	drawTo(HEIGHT);

	int64_t const end = arcCycles(&board.toneClock, TICKS_FRAME);
	noiseTo(TICKS_FRAME);
	snTo(&board.chip[0], STEPS, end, &tones[0]), snTo(&board.chip[1], STEPS, end, &tones[1]);
	unsigned n = noise.count < tones[0].count ? noise.count : tones[0].count;
	n = (n < tones[1].count ? n : tones[1].count) - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&noise, sums, n), arcStreamMix(&tones[0], sums, n), arcStreamMix(&tones[1], sums, n);
	arcSoundFinish(sums, n);
	int64_t const steps = arcClockFrame(&board.toneClock, TICKS_FRAME);
	snFrame(&board.chip[0], steps), snFrame(&board.chip[1], steps);
	psgFrame(&board.psg, arcClockFrame(&board.noiseClock, TICKS_FRAME));
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arc6801Frame(&board.sub, arcClockFrame(&board.subClock, TICKS_FRAME));
	board.beat -= TICKS_FRAME;
}

static void mode(void) {
}

const struct ArcBoard kncljoeBoard = { "Seibu's kncljoe", load, unload, power, frame, mode };
