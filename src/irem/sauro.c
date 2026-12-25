/* Copyright (c) Zsolt Vasvari
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tecfri/sauro.cpp (BSD-3-Clause). */

// Tecfri's boards of 1987: a Z80 with a battery behind its RAM, a map that scrolls sideways, 255 sprites and a YM3812. sauro has a second map in
// front of it, more colors, and another Z80 that works the YM3812 and an SP0256 that speaks (the copy has left that out).

#include "sauro.h"
#include "../sp256.h"
#include "../tiles.h"
#include "../ym3812.h"
#include "promhue.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 20000000, CPU_HERTZ = 5000000, SOUND_HERTZ = 4000000, SPEECH_HERTZ = 4000000,
	TICKS_FRAME = 358938,                             // 55.72 Hz, as measured; how many dots and lines there are isn't known: 256 lines as in MAME
	LINES = 256, BLANK = 240,
	BEATS = 480,                                      // the sound processor's interrupts in a second: MAME's guess
	WIDTH = 240, HEIGHT = 224, LEFT = 8, TOP = 16,
	WORK = 0x800, MAP = 0x400, BODIES = 0x400, COLORS = 0x400,
};
enum Port { SWITCHES1, SWITCHES2, PLAYER1, PLAYER2, PORTS };
static const struct Machine {
	char name[12];
	bool large, speaks;                               // sauro's board; with its speech
	uint8_t turned, front;                            // which bit of its latch turns the picture; how many sets of 256 sprites
	uint32_t fmHertz;
} machines[] = {
	{ "sauro", true, true, 0x01, 4, 4000000 }, { "saurobl", true, false, 0x01, 4, 4000000 }, { "trckydoc", false, false, 0x02, 2, 2500000 },
};
enum { RESTS = 0x10, BANKS = 0x60 };                  // of the latch: no interrupts; which of four sets of colors

static struct {
	struct ArcZ80 cpu, sound;                         // the second's event: its interrupts, and the speech chip that has taken an address
	struct ArcClock clock, soundClock, beat, fmClock, speechClock;
	struct Ym3812 fm;
	struct Sp256 speech;
	int64_t beats;                                    // of the interrupts, in this frame
	int64_t asksAt;                                   // when the speech chip will ask for the next address, in the sound processor's cycles
	uint8_t work[WORK], bodies[BODIES], video[4 * MAP], soundWork[WORK];  // the rear map's codes and looks, then the front one's
	uint8_t latch, scroll[2];
	uint8_t command;
	uint8_t takes;                                    // interrupts are
	uint8_t asks;
	uint8_t late;
	uint8_t spare;
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t* speech;
	struct ArcTiles tiles[2], bodies;
	uint32_t colors[COLORS];
	uint16_t pens[64][16], clear[64][16];
} hw;
static struct ArcZ80Bus bus, soundBus;
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcStream notes, spoken;
static int drawn;                                     // the lines that are, since the last blank

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static uint64_t soundNow(void) {
	return arcTicks(&board.soundClock, arcZ80Now());
}

static unsigned bank(void) {
	return hw.machine->large ? (board.latch & BANKS) >> 1 : 0;
}

// --- Drawing ---

static struct ArcCell cell(unsigned map, unsigned column, unsigned row) {
	unsigned const at = column * 32 + row, look = board.video[(2 * map + 1) * MAP + at], color = look >> 4 | bank();
	return (struct ArcCell) { board.video[2 * map * MAP + at] | (look & 7) << 8, map ? hw.clear[color] : hw.pens[color], look & 8, false };
}

static struct ArcCell rearCell(unsigned column, unsigned row) {
	return cell(0, column, row);
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return cell(1, column, row);
}

static void bodiesDraw(struct ArcCanvas* c, bool turned) {
	bool const large = hw.machine->large;
	for (unsigned at = 3; at < BODIES - 1; at += 4) {  // (the list begins in the middle of an entry)
		const uint8_t* const s = board.bodies + at;
		unsigned const look = s[3];
		int x = s[2] - (large ? 0 : 2), y = 236 - s[0];
		// One bit says which end of the line the ones at its edges belong to
		bool const early = look & (large ? 8 : 2);
		if ((!early && x < 0x40) || (large && s[0] == 0xF8)) {
			continue;
		}
		x -= early && x > 0xC0 ? 256 : 0;
		if (turned) {
			x = (235 - x) & 0xFF, y = 240 - y;
		}
		arcDraw(c, &hw.bodies, s[1] | (look & (hw.machine->front - 1u)) << 8, hw.clear[look >> 4 | bank()], !(look & 4) == turned,
			large ? turned : !(look & 8) == turned, x - LEFT, y - TOP);
	}
}

static void drawTo(int end) {
	// Within a tile the front map's scroll goes in an order of its own
	static const uint8_t ends[2][8] = { { 2, 1, 4, 3, 6, 5, 0, 7 }, { 0, 7, 2, 1, 4, 3, 6, 5 } };
	end = end < HEIGHT ? end : HEIGHT;
	if (end <= drawn) {
		return;
	}
	bool const turned = board.latch & hw.machine->turned;
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT, .top = turned ? HEIGHT - end : drawn, .right = WIDTH,
		.bottom = turned ? HEIGHT - drawn : end };
	drawn = end;
	arcMap(&c, &hw.tiles[0], 32, 32, board.scroll[0] + LEFT, TOP, turned, turned, rearCell);
	if (hw.machine->large) {
		arcMap(&c, &hw.tiles[1], 32, 32, ((board.scroll[1] & 0xF8) | ends[turned][board.scroll[1] & 7]) + LEFT, TOP, turned, turned, frontCell);
	}
	bodiesDraw(&c, turned);
}

static void changes(void) {
	if (!arcMameLike) {
		drawTo((int) (nowTicks() * LINES / TICKS_FRAME) - (LINES - BLANK) - TOP);
	}
}

// --- Sound ---

static void soundPlan(void) {
	int64_t const beat = arcCycles(&board.soundClock, arcTicks(&board.beat, board.beats + 1));
	board.sound.event = beat < board.asksAt ? beat : board.asksAt;
}

// The speech chip has an address: when will it take it, so that it asks for the next? At the end of this frame it may still be at the last
static void speechPlan(void) {
	board.asksAt = INT64_MAX;
	if (hw.machine->speaks && !board.asks && sp256Takes(&board.speech, hw.speech, arcCycles(&board.speechClock, TICKS_FRAME), &spoken)) {
		board.asksAt = arcCycles(&board.soundClock, arcTicks(&board.speechClock, board.speech.at)) + 1;
	}
	soundPlan();
}

static void soundEvent(int64_t now) {
	if (now >= board.asksAt) {
		board.asksAt = INT64_MAX;
		board.asks = 1, board.sound.nmi |= 1;
	}
	if (now >= arcCycles(&board.soundClock, arcTicks(&board.beat, board.beats + 1))) {
		board.sound.irq = 1;
		board.beats++;
	}
	soundPlan();
}

static void fmWrite(uint64_t ticks, unsigned port, uint8_t data) {
	ym3812To(&board.fm, arcCycles(&board.fmClock, ticks), &notes);
	ym3812Write(&board.fm, port & 1, data);
}

static uint8_t soundRead(uint16_t address) {
	uint8_t const data = address == 0xE000 ? board.command : 0;
	board.command = address == 0xE000 ? 0 : board.command;
	return data;
}

static void soundWrite(uint16_t address, uint8_t data) {
	if ((address & ~1) == 0xC000) {
		fmWrite(soundNow(), address, data);
	} else if (address == 0xA000 && board.asks) {
		sp256To(&board.speech, hw.speech, arcCycles(&board.speechClock, soundNow()), &spoken);
		sp256Address(&board.speech, data);
		board.asks = 0;
		speechPlan();
	}
}

static void soundTaken(void) {
	board.sound.irq = 0;
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The Z80's bus ---

static void latchWrite(unsigned line, bool on) {
	unsigned const now = (board.latch & ~(1u << line)) | (unsigned) on << line, changed = now ^ board.latch;
	if (changed) {
		changes();
		board.latch = (uint8_t) now;
	}
	if (changed & RESTS) {
		board.takes = !on;
		board.cpu.irq &= on;
	}
}

static uint8_t readOther(uint16_t address) {
	return !hw.machine->large && address >= 0xF800 && !(address & 7) && address < 0xF820 ? (uint8_t) *hw.port[address >> 3 & 3] : 0;
}

static void writeOther(uint16_t address, uint8_t data) {
	if (hw.machine->large) {
		return;
	}
	if ((address & ~1) == 0xF820) {
		fmWrite(nowTicks(), address, data);
	} else if (address == 0xF830) {
		changes();
		board.scroll[0] = data;
	} else if ((address & ~7) == 0xF838) {
		latchWrite(address & 7, data & 1);
	}
}

static uint8_t portIn(uint16_t port) {
	return hw.machine->large && !(port & 0x9F) ? (uint8_t) *hw.port[port >> 5 & 3] : 0;
}

static void portOut(uint16_t port, uint8_t data) {
	unsigned const at = port & 0xFF;
	if (!hw.machine->large) {
		return;
	}
	if (at == 0x80) {
		soundTo(nowTicks());
		board.command = data | 0x80;
	} else if ((at & ~1u) == 0xA0) {
		changes();
		board.scroll[at & 1] = data;
	} else if ((at & 0xF0) == 0xC0) {
		latchWrite(at >> 1 & 7, at & 1);
	}
}

static void taken(void) {  // (its latch takes the interrupt back)
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.soundClock.hertz = SOUND_HERTZ, board.soundClock.base = HERTZ;
	board.beat.hertz = BEATS, board.beat.base = HERTZ;
	board.fmClock.hertz = hw.machine->fmHertz, board.fmClock.base = HERTZ;
	board.speechClock.hertz = SPEECH_HERTZ, board.speechClock.base = (uint64_t) HERTZ * SP0256_CLOCKS_PER_SAMPLE;
}

static void stateLoaded(void) {
	clocksSet();
	struct ArcClock* const clocks[] = { &board.clock, &board.soundClock, &board.beat, &board.fmClock, &board.speechClock };
	for (unsigned i = 0; i < sizeof(clocks) / sizeof(clocks[0]); i++) {
		clocks[i]->rest %= clocks[i]->base;
	}
	arcZ80Loaded(&board.cpu);
	ym3812Loaded(&board.fm), arcStreamLoaded(&notes);
	board.asks &= 1, board.late &= 1, board.takes &= 1, board.beats = board.beats < 0 ? -1 : 0;  // (one that was due in a frame's last cycle)
	if (hw.machine->speaks) {
		sp256Loaded(&board.speech), arcStreamLoaded(&spoken);
	}
	if (hw.machine->large) {
		arcZ80Loaded(&board.sound);
		board.asksAt = !hw.machine->speaks ? INT64_MAX : board.asksAt < -64 ? -64 : board.asksAt;
		soundPlan();
	}
}

static void unload(void) {
	arcTilesFree(&hw.tiles[0]), arcTilesFree(&hw.tiles[1]), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	const struct ArcMemory *const rear = arcMemory("bgtiles"), *const front = arcMemory("fgtiles"), *const bodies = arcMemory("sprites");
	unsigned const count = hw.machine->front * 256u;
	if (!rear || rear->size < 0x10000 || !bodies || bodies->size < count * 128 || (hw.machine->large && (!front || front->size < 0x10000))) {
		return false;
	}
	struct ArcLayout tile = { .width = 8, .height = 8, .planes = 4, .count = 2048, .step = 256, .plane = { 0, 1, 2, 3 } };
	struct ArcLayout body = { .width = 16, .height = 16, .planes = 4, .count = count, .step = 256, .plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < 16; i++) {
		tile.x[i] = i * 4, tile.y[i] = i * 32;
		body.x[i] = (i ^ 1) * 4, body.y[i] = (3 - i % 4) * count * 256 + i / 4 * 64;  // (a line in four out of each of its four ROMs)
	}
	return arcTilesLoad(&hw.tiles[0], rear, &tile) && (!hw.machine->large || arcTilesLoad(&hw.tiles[1], front, &tile)) && arcTilesLoad(&hw.bodies, bodies, &body);
}

static void busesSet(const uint8_t* program, const uint8_t* sound) {
	bool const large = hw.machine->large;
	memset(&bus, 0, sizeof(bus)), memset(&soundBus, 0, sizeof(soundBus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0xDFFF, program, NULL);
	arcZ80Map(&bus, 0xE000, 0xE7FF, board.work, board.work);
	arcZ80Map(&bus, 0xE800, 0xEBFF, board.bodies, board.bodies);
	if (!large) {
		arcZ80Map(&bus, 0xEC00, 0xEFFF, board.bodies, board.bodies);
	}
	arcZ80Map(&bus, 0xF000, large ? 0xFFFF : 0xF7FF, board.video, board.video);
	if (large) {
		soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = portIn, soundBus.out = portOut;
		soundBus.acknowledge = soundTaken, soundBus.event = soundEvent;
		arcZ80Map(&soundBus, 0x0000, 0x7FFF, sound, NULL);
		arcZ80Map(&soundBus, 0x8000, 0x87FF, board.soundWork, board.soundWork);
	}
}

static uint8_t nowhereIn(uint16_t port) {
	(void) port;
	return 0;
}

static void nowhereOut(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSW1", "DSW2", "P1", "P2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const proms = arcMemory("proms"),
		*const speech = arcMemory("speech");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(arcGame.set->machine, machines[i].name) ? hw.machine : &machines[i];
	}
	if (!hw.machine || !program || program->size < 0xE000 || !proms || proms->size < 3 * COLORS || (hw.machine->large && (!sound || sound->size < 0x8000))
			|| (hw.machine->speaks && (!speech || speech->size < 0x10000)) || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.speech = hw.machine->speaks ? speech->data : NULL;
	for (unsigned i = 0; i < COLORS; i++) {
		hw.colors[i] = promHue(proms->data, COLORS, i);
		hw.pens[i >> 4][i & 15] = (uint16_t) i, hw.clear[i >> 4][i & 15] = i & 15 ? (uint16_t) i : ARC_CLEAR;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	busesSet(program->data, hw.machine->large ? sound->data : NULL);
	soundBus.in = nowhereIn, soundBus.out = nowhereOut;
	memset(board.work, 0xFF, WORK);  // (until what its battery held comes)
	arcKept = (struct ArcKept) { board.work, WORK };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0, arcOutput.soundRate = (double) hw.machine->fmHertz / YM3812_SAMPLE;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.bodies, BODIES, 0xE800 };
	arcWatched[2] = (struct ArcWork) { board.video, 2 * MAP, 0xF000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	if (hw.machine->speaks) {
		arcStreamPart(&spoken);
	}
	return true;
}

// --- Running ---

static void power(void) {
	uint8_t kept[WORK];
	memcpy(kept, board.work, WORK);
	memset(&board, 0, sizeof(board));
	memcpy(board.work, kept, WORK);
	clocksSet();
	arcZ80Power(&board.cpu), arcZ80Power(&board.sound);
	board.cpu.event = board.sound.event = board.asksAt = INT64_MAX, board.cpu.vector = board.sound.vector = 0xFF;
	ym3812Power(&board.fm), sp256Power(&board.speech);
	arcStreamSet(&notes, arcOutput.soundRate, arcOutput.soundRate, 1.0);
	arcStreamSet(&spoken, (double) SPEECH_HERTZ / SP0256_CLOCKS_PER_SAMPLE, arcOutput.soundRate, 1.0);
	board.asks = hw.machine->speaks, board.sound.nmi = board.asks;  // it asks for its first address at once
	if (hw.machine->large) {
		soundPlan();
	}
	board.takes = 1;                 // (the latch is cleared, so nothing holds the interrupts back)
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	bool const large = hw.machine->large, speaks = hw.machine->speaks;
	clocksSet();
	drawn = 0;
	board.cpu.irq |= !board.late && board.takes;
	board.late = 0;
	if (speaks && board.asksAt == INT64_MAX) {
		speechPlan();
	}
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	if (large) {
		soundTo(TICKS_FRAME);
	}
	drawTo(HEIGHT);
	struct ArcCanvas const whole = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasShow(&whole, 0, 0, hw.colors);

	ym3812To(&board.fm, arcCycles(&board.fmClock, TICKS_FRAME), &notes);
	unsigned const n = notes.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	ym3812Frame(&board.fm, arcClockFrame(&board.fmClock, TICKS_FRAME));
	if (speaks) {
		sp256To(&board.speech, hw.speech, arcCycles(&board.speechClock, TICKS_FRAME), &spoken);
		arcStreamMix(&spoken, sums, n);
		sp256Frame(&board.speech, arcClockFrame(&board.speechClock, TICKS_FRAME));
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	if (large) {
		int64_t const cycles = arcClockFrame(&board.soundClock, TICKS_FRAME);
		arcZ80Frame(&board.sound, cycles);
		board.asksAt -= board.asksAt == INT64_MAX ? 0 : cycles;
		board.beats -= arcClockFrame(&board.beat, TICKS_FRAME);
		soundPlan();
	}
}

static void mode(void) {
}

const struct ArcBoard sauroBoard = { "Tecfri's sauro and trckydoc", load, unload, power, frame, mode };
