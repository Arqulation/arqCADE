/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nichibutsu/clshroad.cpp (BSD-3-Clause). */

// Wood Place's board of 1984 to 1986, which looks like Nichibutsu's of wiping (wiping.c): two Z80s that share RAM and the latch of the board's switches,
// two maps that move together from side to side, 64 sprites, a map of 36 letters by 28 over all, and the same custom sound chip

#include "clshroad.h"
#include "wipingsound.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 6144000, CPU_HERTZ = 3072000,                          // a tick is a dot, a third of the crystal's
	LINE = 384, LINES = 264, BLANKED = 40, TICKS_FRAME = LINE * LINES,  // (the first lines are the blank)
	WIDTH = 288, HEIGHT = 224, SCREEN = 256, TOP = 16, COLUMNS = 36, ROWS = 32, BODIES = 64,
	MAP = 0x800, WORK = 0x2000, SHARED = 0x1600, LIST = 0x1E00,    // (the work RAM has the part that both see, and the sprites)
	COLORS = 256, LETTER_COLORS = 64, GROUPS = 4,
	Q_SOUND_RUNS = 1, Q_IRQ = 2, Q_SOUND_IRQ = 8, Q_TURNED = 16,   // the latch
};
struct Machine {
	const char* name;
	uint32_t timer;                    // ticks from one of the second Z80's interrupts to the next
	uint32_t step;                     // and to a sample
	bool halves;                       // only every other blank interrupts
	bool resets;                       // the latch holds the second Z80 in reset
	uint8_t clear;                     // the front map's dot that is none
	uint16_t across, acrossTurned;     // where the maps begin
	uint8_t downTurned;
};
static const struct Machine machines[] = {
	{ "firebatl", HERTZ / 120, 128, false, true, 0, 0x2A, 0xB3, 1 },
	{ "clshroad", 74248, 256, true, false, 15, 0x30, 0xB5, 0 },    // (82.75 a second: MAME's by ear, the board's isn't known)
};

static struct {
	struct ArcZ80 cpu, second;
	struct ArcClock clock, secondClock;
	struct WipingSound chip;
	uint8_t work[WORK], rear[MAP], letters[MAP];
	int32_t timer;                     // ticks to the second Z80's next interrupt
	uint16_t across;
	uint8_t shade;                     // the maps' colors
	uint8_t latch;
	uint8_t odd;                       // this blank is one of those that don't interrupt
	uint8_t late;
	uint8_t spare[6];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[4];
	const struct ArcMemory* samples;
	struct ArcTiles letters, tiles, bodies;
	uint32_t colors[COLORS];
	uint16_t opaque[16][16], front[16][16], bodyPens[16][16], letterPens[LETTER_COLORS][16];
	uint8_t program[0x8000];
	bool deep;                         // the letters have four planes, and more than 256 kinds
} hw;
static struct ArcZ80Bus bus, secondBus;
static struct ArcStream noise;
static uint16_t dots[SCREEN][WIDTH];
static int drawn;                      // the lines that are, since the last blank: of those shown

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- Drawing ---

// The two maps are in one RAM: a row of the front one's 32 tiles, one of the rear one's, and so on
static struct ArcCell rearCell(unsigned column, unsigned row) {
	return (struct ArcCell) { board.rear[row * 128 + 64 + column * 2], hw.opaque[board.shade], false, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return (struct ArcCell) { board.rear[row * 128 + column * 2], hw.front[board.shade], false, false };
}

static void lettersDraw(struct ArcCanvas* c, bool turned) {
	for (int row = c->top / 8; row * 8 < c->bottom; row++) {
		for (int column = 0; column < COLUMNS; column++) {
			unsigned const at = wideCell((unsigned) (turned ? COLUMNS - 1 - column : column), (unsigned) (turned ? ROWS - 1 - row : row));
			unsigned const look = board.letters[at + MAP / 2], tile = board.letters[at] | (hw.deep ? (look & 0xF0u) << 4 : 0);
			arcDraw(c, &hw.letters, tile, hw.letterPens[look & (hw.deep ? 15 : LETTER_COLORS - 1)], turned, turned, column * 8, row * 8);
		}
	}
}

// (In a turned picture they are upside down, but the program puts them where they belong from left to right)
static void bodiesDraw(struct ArcCanvas* c, bool turned) {
	for (const uint8_t* s = board.work + LIST; s < board.work + LIST + BODIES * 8; s += 8) {
		int const x = s[5] + s[6] * 256 - 0x25, y = 240 - s[1];
		arcDraw(c, &hw.bodies, (s[3] & 0x3Fu) + (unsigned) s[2] * 64, hw.bodyPens[s[7] & 15], turned, turned, x, turned ? 240 - y : y);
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
	bool const turned = board.latch & Q_TURNED;
	unsigned const x = (unsigned) board.across + (turned ? hw.machine->acrossTurned : hw.machine->across), y = turned ? -(unsigned) hw.machine->downTurned : 0;
	struct ArcCanvas c = { .dots = dots[0], .width = WIDTH, .height = SCREEN, .left = 0, .top = TOP + drawn, .right = WIDTH, .bottom = TOP + end };
	arcMap(&c, &hw.tiles, 32, 16, x, y, turned, turned, rearCell);
	arcMap(&c, &hw.tiles, 32, 16, x, y, turned, turned, frontCell);
	bodiesDraw(&c, turned);
	lettersDraw(&c, turned);
	for (int line = drawn; line < end; line++) {
		for (int i = 0; i < WIDTH; i++) {
			arcPicture[line * WIDTH + i] = hw.colors[dots[TOP + line][i]];
		}
	}
	drawn = end;
}

// Before something changes that the picture is made of: what the screen has shown is drawn.
static void changes(void) {
	if (!arcMameLike) {
		drawTo((int) (nowTicks() / LINE) - BLANKED);
	}
}

// --- The buses ---

// The latch, which both can write to: a switch to an address
static void latchWrite(uint16_t at, uint8_t data) {
	uint8_t const bit = (uint8_t) (1 << (at & 7)), latch = data & 1 ? board.latch | bit : board.latch & (uint8_t) ~bit;
	bool const held = hw.machine->resets && !(latch & Q_SOUND_RUNS);
	board.latch = latch;
	if (held && !board.second.held) {
		arcZ80Reset(&board.second);
	}
	board.second.held = held;
}

static uint8_t readOther(uint16_t at) {
	unsigned value = 0;
	for (unsigned i = 0; i < 4 && at >= 0xA100 && at < 0xA108; i++) {
		value |= (~*hw.port[i] >> (at & 7) & 1) << i;                 // (a bit of each of the switches' groups)
	}
	return (uint8_t) value;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0x9E00 && at < 0xA000 && board.work[at & (WORK - 1)] != data) {
		changes();
		board.work[at & (WORK - 1)] = data;
	} else if (at >= 0x9C00 && at < 0xA000) {
		board.work[at & (WORK - 1)] = data;
	} else if (at >= 0xA000 && at < 0xA008) {
		if ((at & 7) == 4) {
			changes();
		}
		latchWrite(at, data);
	} else if (at >= 0xA800 && at < 0xB000 && board.letters[at & (MAP - 1)] != data) {
		changes();
		board.letters[at & (MAP - 1)] = data;
	} else if (at >= 0xB000 && at < 0xB003) {                         // (and B003, where the programs write something unknown)
		changes();
		board.across = at == 0xB000 ? (uint16_t) ((board.across & 0xFF00) | data) : at == 0xB001 ? (uint16_t) ((board.across & 0xFF) | data << 8) : board.across;
		board.shade = at == 0xB002 ? data & 15 : board.shade;
	} else if (at >= 0xC000 && at < 0xC800 && board.rear[at & (MAP - 1)] != data) {
		changes();
		board.rear[at & (MAP - 1)] = data;
	}
}

static uint8_t secondRead(uint16_t at) {
	return at >= 0x9600 && at < 0x9800 ? board.work[at & (WORK - 1)] : 0;
}

static void secondWrite(uint16_t at, uint8_t data) {
	if (at >= 0x4000 && at < 0x8000) {
		wipingSoundTo(&board.chip, (int64_t) (arcTicks(&board.secondClock, arcZ80Now()) / hw.machine->step), hw.samples, &noise);
		wipingSoundWrite(&board.chip, at & 0x3FFF, data);
	} else if (at >= 0x9600 && at < 0x9800) {
		board.work[at & (WORK - 1)] = data;
	} else if (at >= 0xA000 && at < 0xA008) {
		latchWrite(at, data);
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

static void secondTaken(void) {
	board.second.irq = 0;
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.secondClock.hertz = CPU_HERTZ, board.secondClock.base = HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= HERTZ, board.secondClock.rest %= HERTZ;
	arcZ80Loaded(&board.cpu), arcZ80Loaded(&board.second);
	wipingSoundLoaded(&board.chip), arcStreamLoaded(&noise);
	board.timer = board.timer > 0 && board.timer <= (int32_t) hw.machine->timer ? board.timer : (int32_t) hw.machine->timer;
	board.shade &= 15, board.odd &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

// Tiles of 16 dots by 16 in four planes: half of the ROMs has two of these, half the others
static bool bigLoad(struct ArcTiles* tiles, const struct ArcMemory* from) {
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 4, .count = from->size / 128, .step = 512 };
	uint32_t const half = from->size * 4;
	for (unsigned i = 0; i < 4; i++) {
		l.plane[i] = (i & 2 ? 0 : half) + (i & 1) * 4;
	}
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = (i & 3) + (i & 4) * 2 + (i & 8) * 16, l.y[i] = (i & 7) * 16 + (i & 8) * 32;
	}
	return arcTilesLoad(tiles, from, &l);
}

static bool smallLoad(struct ArcTiles* tiles, const struct ArcMemory* from) {
	struct ArcLayout l = { .width = 8, .height = 8, .planes = hw.deep ? 4 : 2, .count = from->size / (hw.deep ? 32 : 16), .step = 128 };
	uint32_t const half = from->size * 4;
	for (unsigned i = 0; i < 4; i++) {
		l.plane[i] = (hw.deep && !(i & 2) ? half : 0) + (i & 1) * 4;
	}
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = (i & 3) + (i & 4) * 2, l.y[i] = i * 16;
	}
	return arcTilesLoad(tiles, from, &l);
}

static uint32_t four(uint8_t bits) {
	return (bits & 15u) * 0x11;
}

static void colorsLoad(const uint8_t* proms) {
	for (unsigned i = 0; i < COLORS; i++) {
		hw.colors[i] = four(proms[i]) << 16 | four(proms[i + 0x100]) << 8 | four(proms[i + 0x200]);
		uint16_t const pen = (uint16_t) i;
		hw.opaque[i >> 4][i & 15] = pen;
		hw.front[i >> 4][i & 15] = (i & 15) == hw.machine->clear ? (uint16_t) ARC_CLEAR : pen;
		hw.bodyPens[i >> 4][i & 15] = (i & 15) == 15 ? (uint16_t) ARC_CLEAR : pen;
	}
	for (unsigned i = 0; i < LETTER_COLORS * GROUPS && !hw.deep; i++) {  // (its letters choose their colors through two PROMs more: 0F is none)
		uint8_t const pen = (uint8_t) (proms[i + 0x300] << 4 | (proms[i + 0x400] & 15));
		hw.letterPens[i / GROUPS][i % GROUPS] = pen == 0x0F ? (uint16_t) ARC_CLEAR : pen;
	}
	if (hw.deep) {
		memcpy(hw.letterPens, hw.bodyPens, sizeof(hw.bodyPens));
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[4] = { "P1", "P2", "DSW1", "DSW2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const second = arcMemory("audiocpu"), *const proms = arcMemory("proms");
	const struct ArcMemory *const bodies = arcMemory("sprites"), *const tiles = arcMemory("layer0"), *const letters = arcMemory("layer1");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, arcGame.set->machine) ? &machines[i] : hw.machine;
	}
	hw.samples = arcMemory("custom:samples"), hw.deep = hw.machine == &machines[1];
	bool const good = hw.machine && program && program->size >= sizeof(hw.program) && second && second->size >= 0x2000 && proms && proms->size >= 0x500
		&& bodies && tiles && letters && hw.samples;
	if (!good || !bigLoad(&hw.bodies, bodies) || !bigLoad(&hw.tiles, tiles) || !smallLoad(&hw.letters, letters)) {
		unload();
		snprintf(problem, size, "%s's ROMs aren't what its board needs", arcGame.set->name);
		return false;
	}
	memcpy(hw.program, program->data, sizeof(hw.program));
	if (!hw.deep) {
		hw.program[0x6124] = 2;            // (what firebatl has at 6000 hasn't been seen: this is what its program wants to find there)
	}
	colorsLoad(proms->data);
	for (unsigned i = 0; i < 4; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	memset(&bus, 0, sizeof(bus)), memset(&secondBus, 0, sizeof(secondBus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothingIn, bus.out = nothingOut, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0x7FFF, hw.program, NULL);
	arcZ80Map(&bus, 0x8000, 0x9BFF, board.work, board.work);
	arcZ80Map(&bus, 0x9C00, 0x9FFF, board.work + 0x1C00, NULL);
	arcZ80Map(&bus, 0xA800, 0xAFFF, board.letters, NULL);
	arcZ80Map(&bus, 0xC000, 0xC7FF, board.rear, NULL);
	secondBus.readOther = secondRead, secondBus.writeOther = secondWrite, secondBus.in = nothingIn, secondBus.out = nothingOut, secondBus.acknowledge = secondTaken;
	arcZ80Map(&secondBus, 0x0000, 0x1FFF, second->data, NULL);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.soundRate = (double) HERTZ / hw.machine->step;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, 0x8000 };
	arcWatched[1] = (struct ArcWork) { board.rear, MAP, 0xC000 };
	arcWatched[2] = (struct ArcWork) { board.letters, MAP, 0xA800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noise);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(board.rear, 0xF0, sizeof(board.rear));  // (which nobody clears, and the first picture is as if this were there)
	clocksSet();
	arcZ80Power(&board.cpu), arcZ80Power(&board.second);
	board.cpu.event = board.second.event = INT64_MAX, board.cpu.vector = board.second.vector = 0xFF;
	board.second.held = hw.machine->resets;
	board.timer = (int32_t) hw.machine->timer;
	wipingSoundPower(&board.chip);
	arcStreamSet(&noise, arcOutput.soundRate, arcOutput.soundRate, 1.0);
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next. The two Z80s take turns of a line, which is often enough for how they speak through the RAM they share.
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	drawn = 0;
	board.cpu.irq |= (board.latch & Q_IRQ) && !board.late && !(hw.machine->halves && board.odd);
	board.late = 0, board.odd ^= 1;
	for (int ticks = LINE; ticks <= TICKS_FRAME; ticks += LINE) {
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, (uint64_t) ticks));
		for (; board.timer <= ticks; board.timer += (int32_t) hw.machine->timer) {
			arcZ80Run(&board.second, &secondBus, arcCycles(&board.secondClock, (uint64_t) board.timer));
			board.second.irq |= (board.latch & Q_SOUND_IRQ) != 0;
		}
		arcZ80Run(&board.second, &secondBus, arcCycles(&board.secondClock, (uint64_t) ticks));
	}
	drawTo(HEIGHT);

	int64_t const samples = TICKS_FRAME / hw.machine->step;
	wipingSoundTo(&board.chip, samples, hw.samples, &noise);
	unsigned const n = noise.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&noise, sums, n);
	arcSoundFinish(sums, n);
	wipingSoundFrame(&board.chip, samples);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.second, arcClockFrame(&board.secondClock, TICKS_FRAME));
	board.timer -= TICKS_FRAME;
}

static void mode(void) {
}

const struct ArcBoard clshroadBoard = { "Wood Place's clshroad and firebatl", load, unload, power, frame, mode };
