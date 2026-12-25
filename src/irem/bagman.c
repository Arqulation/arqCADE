/* Copyright (c) Nicola Salmoria, Jarek Burczynski
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's valadon/bagman.cpp and bagman_v.cpp (BSD-3-Clause) and bagman_m.cpp (GPL-2.0-or-later). */

// Valadon's boards of 1982 to 1984: a Z80, a map, eight sprites and an AY-3-8910. The first ones have a TMS5110A as well, which a PROM leads
// through two ROMs of speech, and a PAL that counts; the later ones a second AY-3-8910 instead, and squaitsa two dials.

#include "bagman.h"
#include "../psg.h"
#include "../tiles.h"
#include "../tms5110.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 6144000, CPU_HERTZ = HERTZ / 2,           // a tick is a dot
	LINE = 384, LINES = 264, TICKS_FRAME = LINE * LINES,
	SPEECH_HERTZ = 640000, PROM_HERTZ = SPEECH_HERTZ / 2,
	CHIPS = 2, STEPS = 4,                             // to a sample
	WIDTH = 256, HEIGHT = 224, TOP = 16,
	WORK = 0x800, MAP = 0x400, BODIES = 8, HALF = 0x1000, TILES = 512,
};
enum Port { PLAYER1, PLAYER2, SWITCHES, DIAL1, DIAL2, PORTS };
enum Latch { ASKS = 0x01, TURNED_X = 0x02, TURNED_Y = 0x04, SHOWN = 0x08, SILENT = 0x20 };  // 20 and 40: which of two AY-3-8910s isn't meant
enum Speech { STARTED = 3, FIRST_ROM, SECOND_ROM };   // the speech's latch: three bits for which of a ROM's outputs, and these
static const struct Machine {
	char name[12];
	bool later;                                       // two AY-3-8910s, other addresses, and no PAL
	bool speaks, alwaysShown;
} machines[] = {
	{ "bagman", false, true, true }, { "sbagman", false, true, false }, { "sbagmani", false, false, false },
	{ "pickin", true, false, false }, { "botanic", true, false, false },
};

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, stepClock, promClock, voiceClock;
	struct Psg psg[CHIPS];
	struct Tms5110 speech;
	struct TmsProm words;
	uint8_t work[WORK], video[MAP], looks[MAP];       // (the first row of the looks isn't seen: the sprites are there)
	uint8_t latch, speechLatch;
	uint8_t count;                                    // the PAL's
	uint8_t dial[2], way[2];                          // where squaitsa's dials were, and which way they went
	uint8_t late;
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	struct ArcTiles tiles, bodies;
	uint32_t colors[64];
	uint16_t pens[16][4], clear[16][4];
	int counts;                                       // what the PAL gives, or -1 where it counts
	bool dials;
} hw;
static struct ArcZ80Bus bus;
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcStream noises[CHIPS], voice;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- Drawing ---

static struct ArcCell cell(unsigned column, unsigned row) {
	unsigned const at = row * 32 + column, look = board.looks[at];
	return (struct ArcCell) { board.video[at] | (look & 0x20) << 3 | (look & 0x10) << 5, hw.pens[look & 15], false, false };
}

static void draw(void) {
	bool const turnX = board.latch & TURNED_X, turnY = board.latch & TURNED_Y;
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT, .right = WIDTH, .bottom = HEIGHT };
	if (!hw.machine->alwaysShown && !(board.latch & SHOWN)) {
		memset(dots, 0, sizeof(dots));
	} else {
		arcMap(&c, &hw.tiles, 32, 32, 0, TOP, turnX, turnY, cell);
		for (int i = BODIES - 1; i >= 0; i--) {       // (the first on top)
			const uint8_t* const s = board.looks + 4 * i;
			if (s[2] && s[3]) {
				arcDraw(&c, &hw.bodies, (s[0] & 0x3Fu) | (s[1] & 0x20u) << 1, hw.clear[s[1] & 15], !(s[0] & 0x40) == turnX, !(s[0] & 0x80) == turnY,
					turnX ? 241 - s[3] : s[3], (turnY ? s[2] : 240 - s[2]) - TOP);
			}
		}
	}
	arcCanvasShow(&c, 0, 0, hw.colors);
}

// --- Speech ---

static struct TmsPromWiring wordsWiring = { .size = HALF, .strobe = 1, .lines = { 8, 2, 8, 2 }, .back = 6, .stop = 7 };

static unsigned speechBit(void) {
	return tmsPromBit(&board.words, &wordsWiring);
}

static struct Tms5110Wiring const speechWiring = { .kind = TI_5110A, .bit = speechBit };

static void speechOrder(int64_t clock, uint8_t lines, uint8_t strobe) {
	if (lines != board.speech.lines || strobe != board.speech.strobe) {
		tms5110To(&board.speech, &speechWiring, arcCycles(&board.voiceClock, arcTicks(&board.promClock, clock)), &voice);
		tms5110Write(&board.speech, &speechWiring, lines, strobe);
	}
}

static void speechTo(uint64_t ticks) {
	tmsPromTo(&board.words, &wordsWiring, arcCycles(&board.promClock, ticks), speechOrder);
	tms5110To(&board.speech, &speechWiring, arcCycles(&board.voiceClock, ticks), &voice);
}

static void speechWrite(unsigned line, bool on) {
	unsigned const now = (board.speechLatch & ~(1u << line)) | (unsigned) on << line;
	if (!hw.machine->speaks || now == board.speechLatch) {
		return;
	}
	speechTo(nowTicks());
	board.speechLatch = (uint8_t) now;
	if (line < STARTED) {
		board.words.bit = (uint8_t) (7 - ((now & 1) << 2 | (now & 2) | (now >> 2 & 1)));
	} else if (line == STARTED && on) {
		tmsPromStart(&board.words, &wordsWiring, board.words.base, board.words.bit);
	} else if (line == STARTED) {
		board.words.runs = 0, board.words.count &= 15;
	} else if (line == FIRST_ROM && !on) {
		board.words.base = 0;
	} else if (line == SECOND_ROM && !on && (now >> FIRST_ROM & 1)) {
		board.words.base = HALF;
	}
}

// --- The Z80's bus ---

// Six of the PAL16R6's registers count the reads, up to 35 and from there over 3F to 0, and their lines are crossed. Its seventh output finds
// the 35, and has no register, so that it acts at once. MAME has it one read later
static uint8_t counted(void) {
	if (hw.counts >= 0) {
		return (uint8_t) hw.counts;
	}
	board.count = board.count == (arcMameLike ? 0x36 : 0x35) ? 0x3F : (board.count + 1) & 0x3F;
	unsigned crossed = 0;
	for (unsigned i = 0; i < 6; i++) {
		crossed |= (board.count >> i & 1u) << (5 - i);
	}
	return (uint8_t) crossed;
}

static uint8_t readOther(uint16_t address) {
	if (address == (hw.machine->later ? 0xA800 : 0xB000)) {
		return (uint8_t) *hw.port[SWITCHES];
	}
	return address == 0xA000 && !hw.machine->later ? counted() : 0;
}

static void writeOther(uint16_t address, uint8_t data) {
	unsigned const line = address & 7;
	if ((address & ~7) == 0xA000) {
		board.latch = (uint8_t) ((board.latch & ~(1u << line)) | (data & 1u) << line);
		board.cpu.irq &= board.latch & ASKS;
	} else if ((address & ~7) == 0xA800 && !hw.machine->later) {
		speechWrite(line, data & 1);
	}
}

// Two lines tell which way a dial has gone since the read before, and rest for one read in between
static uint8_t dialed(unsigned player) {
	uint8_t const now = (uint8_t) *hw.port[DIAL1 + player];
	int const by = (int8_t) (now - board.dial[player]);
	board.way[player] = board.way[player] || !by ? 0 : by > 0 ? 0x20 : 0x40;
	board.dial[player] = now;
	return board.way[player];
}

static uint8_t playersIn(unsigned port) {
	uint8_t const lines = (uint8_t) *hw.port[port ? PLAYER2 : PLAYER1];
	return hw.dials ? (lines & ~0x60) | dialed(port & 1) : lines;
}

static const struct PsgWiring wiring[CHIPS] = { { .steps = STEPS, .in = playersIn }, { .steps = STEPS } };

static bool meant(unsigned chip) {
	return hw.machine->later ? !(board.latch & SILENT << chip) : !chip;
}

static uint8_t portIn(uint16_t port) {
	uint8_t data = 0xFF;
	if ((port & 0xFF) != 0x0C) {
		return 0;
	}
	for (unsigned i = 0; i < CHIPS; i++) {
		data &= meant(i) ? psgRead(&board.psg[i], &wiring[i]) : 0xFF;
	}
	return data;
}

static void portOut(uint16_t port, uint8_t data) {
	for (unsigned i = 0; i < CHIPS && (port & 0xFE) == 0x08; i++) {
		if (meant(i) && !(port & 1)) {
			psgAddress(&board.psg[i], data);
		} else if (meant(i)) {
			psgTo(&board.psg[i], &wiring[i], arcCycles(&board.stepClock, nowTicks()), &noises[i]);
			psgWrite(&board.psg[i], &wiring[i], data);
		}
	}
}

static void taken(void) {
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.stepClock.hertz = hw.machine->later ? 1500000 : CPU_HERTZ / 2, board.stepClock.base = (uint64_t) HERTZ * PSG_CLOCKS;
	board.promClock.hertz = PROM_HERTZ, board.promClock.base = HERTZ;
	board.voiceClock.hertz = SPEECH_HERTZ, board.voiceClock.base = (uint64_t) HERTZ * TMS5110_CLOCKS;
}

static void stateLoaded(void) {
	clocksSet();
	struct ArcClock* const clocks[] = { &board.clock, &board.stepClock, &board.promClock, &board.voiceClock };
	for (unsigned i = 0; i < sizeof(clocks) / sizeof(clocks[0]); i++) {
		clocks[i]->rest %= clocks[i]->base;
	}
	arcZ80Loaded(&board.cpu);
	for (unsigned i = 0; i < CHIPS; i++) {
		psgLoaded(&board.psg[i]), arcStreamLoaded(&noises[i]);
	}
	if (hw.machine->speaks) {
		tms5110Loaded(&board.speech, &speechWiring), tmsPromLoaded(&board.words, &wordsWiring), arcStreamLoaded(&voice);
		board.words.base &= HALF;
	}
	board.count &= 0x3F, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

// Two sets of tiles, or on pickin's board the same one twice
static bool tilesLoad(void) {
	static uint8_t joined[4 * HALF];
	const struct ArcMemory *const first = arcMemory("gfx1"), *second = arcMemory("gfx2");
	second = second ? second : first;
	if (!first || first->size < 2 * HALF || second->size < 2 * HALF) {
		return false;
	}
	struct ArcLayout tile = { .width = 8, .height = 8, .planes = 2, .count = 2 * TILES, .step = 64, .plane = { 0, 2 * HALF * 8 } };
	struct ArcLayout body = { .width = 16, .height = 16, .planes = 2, .count = 128, .step = 256, .plane = { 0, HALF * 8 } };
	for (unsigned i = 0; i < 16; i++) {
		tile.x[i] = i, tile.y[i] = i * 8;
		body.x[i] = i / 8 * 64 + i % 8, body.y[i] = i / 8 * 128 + i % 8 * 8;
	}
	for (unsigned plane = 0; plane < 2; plane++) {
		memcpy(joined + 2 * plane * HALF, first->data + plane * HALF, HALF);
		memcpy(joined + (2 * plane + 1) * HALF, second->data + plane * HALF, HALF);
	}
	struct ArcMemory const both = { .data = joined, .size = sizeof(joined) };
	return arcTilesLoad(&hw.tiles, &both, &tile) && arcTilesLoad(&hw.bodies, first, &body);
}

static void colorsLoad(const uint8_t* proms) {
	// (1 kOhm, 470 and 220 Ohm for red and green, 470 and 220 Ohm for blue, each against 470 Ohm to ground)
	static const uint8_t level[8] = { 0, 33, 71, 104, 151, 184, 222, 255 }, blue[4] = { 0, 79, 168, 247 };
	for (unsigned i = 0; i < 64; i++) {
		hw.colors[i] = (uint32_t) level[proms[i] & 7] << 16 | (uint32_t) level[proms[i] >> 3 & 7] << 8 | blue[proms[i] >> 6];
		hw.pens[i >> 2][i & 3] = (uint16_t) i, hw.clear[i >> 2][i & 3] = i & 3 ? (uint16_t) i : ARC_CLEAR;
	}
}

static void busSet(uint8_t* program) {
	bool const later = hw.machine->later;
	uint16_t const work = later ? 0x7000 : 0x6000, video = later ? 0x8800 : 0x9000;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0x5FFF, program, NULL);
	arcZ80Map(&bus, work, (uint16_t) (work + WORK - 1), board.work, board.work);
	arcZ80Map(&bus, video, (uint16_t) (video + MAP - 1), board.video, board.video);
	arcZ80Map(&bus, 0x9800, 0x9BFF, board.looks, board.looks);
	if (!later) {
		arcZ80Map(&bus, 0xC000, 0xFFFF, program + 0xC000, NULL);
	}
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, work };
	arcWatched[1] = (struct ArcWork) { board.video, MAP, video };
	arcWatched[2] = (struct ArcWork) { board.looks, MAP, 0x9800 };
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "DSW", "DIAL_P1", "DIAL_P2" };
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const proms = arcMemory("proms"), *const orders = arcMemory("5110ctrl"), *const words = arcMemory("tmsprom");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(arcGame.set->machine, machines[i].name) ? hw.machine : &machines[i];
	}
	if (!hw.machine || !program || program->size < 0x10000 || !proms || proms->size < 64 || !tilesLoad()
			|| (hw.machine->speaks && (!orders || orders->size < 32 || !words || words->size < 2 * HALF))) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	colorsLoad(proms->data);
	wordsWiring.prom = hw.machine->speaks ? orders->data : NULL, wordsWiring.rom = hw.machine->speaks ? words->data : NULL;
	// What two boards' programs want to read isn't known better than this: botanic2's PAL isn't dumped, and bagmans3's asks for something where
	// there is a ROM on others
	hw.counts = strcmp(arcGame.set->init, "botanic2") ? -1 : 0x0B;
	if (!strcmp(arcGame.set->init, "bagmans3")) {
		program->data[0xED01] = 1;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.dials = hw.port[DIAL1] != arcPort("");
	busSet(program->data);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.soundRate = (hw.machine->later ? 1500000.0 : CPU_HERTZ / 2.0) / PSG_CLOCKS / STEPS;
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noises[0]), arcStreamPart(&noises[1]);
	if (hw.machine->speaks) {
		arcStreamPart(&voice);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	board.cpu.event = INT64_MAX, board.cpu.vector = 0xFF;
	for (unsigned i = 0; i < CHIPS; i++) {
		psgPower(&board.psg[i]);
		arcStreamSet(&noises[i], arcOutput.soundRate, arcOutput.soundRate, 0.40 * 0.5);
	}
	tms5110Power(&board.speech);
	board.words.bit = arcMameLike ? 0 : 7;
	arcStreamSet(&voice, (double) SPEECH_HERTZ / TMS5110_CLOCKS, arcOutput.soundRate, 1.0);
	board.count = 0x3F;
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	board.cpu.irq |= !board.late && (board.latch & ASKS);
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();

	int64_t const end = arcCycles(&board.stepClock, TICKS_FRAME);
	for (unsigned i = 0; i < CHIPS; i++) {
		psgTo(&board.psg[i], &wiring[i], end, &noises[i]);
	}
	unsigned const n = noises[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	for (unsigned i = 0; i < CHIPS; i++) {
		arcStreamMix(&noises[i], sums, n);
		psgFrame(&board.psg[i], steps);
	}
	if (hw.machine->speaks) {
		speechTo(TICKS_FRAME);
		arcStreamMix(&voice, sums, n);
		tmsPromFrame(&board.words, arcClockFrame(&board.promClock, TICKS_FRAME));
		tms5110Frame(&board.speech, arcClockFrame(&board.voiceClock, TICKS_FRAME));
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard bagmanBoard = { "Valadon's bagman, pickin, botanic and squaitsa", load, unload, power, frame, mode };
