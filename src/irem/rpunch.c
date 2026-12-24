/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's vsystem/rpunch.cpp (BSD-3-Clause). */

// Video System's board of 1987 to 1989 for rpunch and svolley: a 68000, two maps that scroll, sprites of 16x32 dots, and on rpunch's a picture in
// RAM in front of all; a Z80 with a YM2151 and a µPD7759. The copy of svolley has the sound of vscopy.c.

#include "rpunch.h"
#include "../sega/upd7759.h"
#include "../tiles.h"
#include "../ym2151.h"
#include "vscopy.h"

#include <stdio.h>
#include <string.h>

enum {
	LINE = 304, LINES = 224, BLANK = 216, TICKS_FRAME = LINE * LINES, HERTZ = 60 * TICKS_FRAME,  // (the real ones aren't known: as in MAME)
	MAIN_HERTZ = 8000000, SOUND_HERTZ = 4000000,
	SPEECH_CLOCKS = 8,                                // of the µPD7759's to a sample of ours
	WIDTH = 288, HEIGHT = 216, LEFT = 8,
	PROGRAM = 0x40000, WORK = 0x2000, MAP = 0x1000, BODIES = 0x800, COLORS = 0x400, SOUND_WORK = 0x800, BANK = 0x20000,
	NOTHING = 15,                                     // the color that isn't drawn
	PICTURE_PENS = 512, TWICE = 0xC0,
};
enum Port { PLAYER1, PLAYER2, SERVICE, SWITCHES, PORTS };
static const struct Machine {
	char name[12];
	bool picture, copy;
	uint16_t bodyPens;
	int8_t bodyX, rearX;
} machines[] = { { "rpunch", true, false, 0x300, 0, 0 }, { "svolley", false, false, 0x080, -4, 8 }, { "svolleybl", false, true, 0x080, 0, 0 } };

static struct {
	struct Arc68k cpu;
	struct ArcZ80 sound;
	struct ArcClock clock, soundClock, speechClock;
	struct Ym2151 fm;
	struct Upd7759 speech;
	int64_t speechAt;                                 // how far it has got, in its clocks
	uint16_t work[WORK], video[2 * MAP], bodies[BODIES], palette[COLORS], picture[0x8000], more[0x800];
	uint16_t flags, scroll[4];                        // the rear map's lines and dots, then the front one's
	uint8_t soundWork[SOUND_WORK];
	uint8_t counted, front;                           // how many sprites, and from which on they are in front of the front map
	uint8_t chosen;                                   // the register of the chip that makes the screen's signals
	uint8_t asks, half;                               // interrupts in a frame; and whether the second one of this frame comes
	uint8_t latch, waits, bank;
	uint8_t late;
	uint8_t spare[5];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint16_t* program;
	const struct ArcMemory* speech;
	struct ArcTiles tiles[2], bodies;
	uint16_t rearPens[16][16], frontPens[16][16], bodyPens[16][16];
} hw;
static struct Arc68kBus bus;
static struct ArcZ80Bus soundBus;
static struct ArcStream music, spoken;
static uint16_t dots[LINES * LINE];
static int drawn;                                     // the lines that are, since the last blank

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static inline void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

// --- Drawing ---

static struct ArcCell cell(unsigned map, unsigned column, unsigned row) {
	unsigned const w = board.video[map * MAP + column * 64 + row];
	unsigned const tile = board.flags & 0x0400u << map ? (w & 0x0FFF) | 0x2000 : w & 0x1FFF, color = w >> 13 | (board.flags >> (4 + map) & 1u) << 3;
	return (struct ArcCell) { tile, map ? hw.frontPens[color] : hw.rearPens[color], false, false };
}

static struct ArcCell rearCell(unsigned column, unsigned row) {
	return cell(0, column, row);
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return cell(1, column, row);
}

static void bodiesDraw(struct ArcCanvas* c, unsigned from, unsigned to) {
	for (unsigned i = from; i < to; i++) {            // (a later one is in front)
		const uint16_t* const s = board.bodies + 4 * i;
		int x = (s[2] & 0x1FF) + 8, y = 513 - (s[0] & 0x1FF);
		x -= x > LEFT + WIDTH - 1 ? 512 : 0, y -= y > HEIGHT - 1 ? 512 : 0;
		unsigned const color = s[1] >> 13 | (board.flags & 0x40u) >> 3;
		arcDraw(c, &hw.bodies, s[1] & 0x7FF, hw.bodyPens[color], s[1] & 0x1000, s[1] & 0x800, x + hw.machine->bodyX, y);
	}
}

static void drawTo(int end) {
	end = end < HEIGHT ? end : HEIGHT;
	if (end <= drawn) {
		return;
	}
	struct ArcCanvas c = { dots, LINE, LINES, LEFT, drawn, LEFT + WIDTH, end };
	unsigned const counted = board.counted, front = board.front < counted ? board.front : counted;
	arcMap(&c, &hw.tiles[0], 64, 64, board.scroll[1] - (unsigned) hw.machine->rearX, board.scroll[0], false, false, rearCell);
	bodiesDraw(&c, 0, front);
	arcMap(&c, &hw.tiles[1], 64, 64, board.scroll[3], board.scroll[2], false, false, frontCell);
	bodiesDraw(&c, front, counted);
	for (int y = drawn; y < end && hw.machine->picture; y++) {
		const uint16_t* const from = board.picture + y * 128;
		for (int x = LEFT; x < LEFT + WIDTH; x++) {
			unsigned const at = (unsigned) x + 4, dot = from[at >> 2 & 127] >> (3 - at % 4) * 4 & 15;
			if (dot != NOTHING) {
				dots[y * LINE + x] = (uint16_t) (PICTURE_PENS + (board.flags & 15u) * 16 + dot);
			}
		}
	}
	drawn = end;
}

static void changes(void) {
	if (!arcMameLike) {
		drawTo((int) (nowTicks() / LINE) - (LINES - BLANK));
	}
}

static void show(void) {
	static uint32_t colors[COLORS];
	struct ArcCanvas const whole = { dots, LINE, LINES, 0, 0, LINE, LINES };
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.palette[i], red = c >> 10 & 31, green = c >> 5 & 31, blue = c & 31;
		colors[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
	arcCanvasShow(&whole, LEFT, 0, colors);
}

// --- Sound ---

static void fmTo(int64_t cycles) {
	ym2151ToOne(&board.fm, cycles, &music);
}

static void soundPins(void) {
	board.sound.irq = board.waits || ym2151Irq(&board.fm, board.fm.at);
	board.sound.event = ym2151Next(&board.fm);
}

static void soundEvent(int64_t now) {
	fmTo(now);
	soundPins();
	board.sound.event = board.sound.event <= now ? now + 1 : board.sound.event;
}

static void speechTo(uint64_t ticks) {
	struct Upd7759Rom const own = { hw.speech->data, hw.speech->size, board.bank };
	struct Upd7759* const u = &board.speech;
	for (int64_t const clock = arcCycles(&board.speechClock, ticks); board.speechAt + SPEECH_CLOCKS <= clock; board.speechAt += SPEECH_CLOCKS) {
		int32_t left = SPEECH_CLOCKS;
		while (upd7759Busy(u) && u->left <= left) {
			left -= u->left > 0 ? u->left : 0;
			upd7759StepAlone(u, &own);
		}
		u->left -= upd7759Busy(u) ? left : 0;
		int32_t const level = upd7759Busy(u) ? u->sample * 128 : 0;
		arcStreamAdd(&spoken, level, level);
	}
}

static uint8_t soundRead(uint16_t address) {
	if ((address & ~1) == 0xF000) {
		fmTo(arcZ80Now());
		return ym2151Read(&board.fm, address & 1, arcZ80Now());
	}
	if (address == 0xF200) {
		board.waits = 0;
		soundPins();
		return board.latch;
	}
	return 0;
}

static void soundWrite(uint16_t address, uint8_t data) {
	switch (address) {
	case 0xF000: case 0xF001:
		fmTo(arcZ80Now());
		ym2151Write(&board.fm, address & 1, data);
		soundPins();
		break;
	case 0xF400:
		speechTo(arcTicks(&board.soundClock, arcZ80Now()));
		board.bank = data & 1;
		upd7759Reset(&board.speech, data & 0x80);
		break;
	case 0xF600:
		speechTo(arcTicks(&board.soundClock, arcZ80Now()));
		board.speech.fifo = data;
		upd7759Start(&board.speech, false);
		upd7759Start(&board.speech, true);
		break;
	default: break;
	}
}

static uint8_t nothingIn(uint16_t port) {
	(void) port;
	return 0;
}

static void nowhere(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static void soundSend(uint8_t data) {
	if (hw.machine->copy) {
		vsCopySend(nowTicks(), data);
		return;
	}
	soundTo(nowTicks());
	board.latch = data, board.waits = 1;
	soundPins();
}

// --- The 68000's bus ---

static void taken(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	address &= 0xFFFFF;
	if (address >= 0xA0000 && address < 0xA0800) {
		return board.palette[address >> 1 & (COLORS - 1)];
	}
	unsigned const upper = (*hw.port[SERVICE] & 0xFF) << 8;
	switch (address) {
	case 0xC0018: return (uint16_t) (upper | (*hw.port[PLAYER1] & 0xFF));
	case 0xC001A: return (uint16_t) (upper | (*hw.port[PLAYER2] & 0xFF));
	case 0xC001C: return (uint16_t) *hw.port[SWITCHES];
	case 0xC001E:
		if (hw.machine->copy) {
			return 0;
		}
		soundTo(nowTicks());
		return board.waits;
	default: return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	address &= 0xFFFFF;
	uint8_t const low = (uint8_t) data;
	if (address >= 0xA0000 && address < 0xA0800) {
		put(&board.palette[address >> 1 & (COLORS - 1)], data, mask);
	} else if (address == 0xC000C) {
		changes();
		put(&board.flags, data, mask);
	} else if (address >= 0xC0000 && address < 0xC0008 && mask == 0xFFFF) {
		changes();
		board.scroll[address >> 1 & 3] = data & 0x1FF;
	} else if (!(mask & 0xFF)) {
		return;
	} else if (address == 0xC0008) {
		board.chosen = low & 15;
	} else if (address == 0xC0028 && board.chosen == 0x0B) {
		board.asks = low == TWICE ? 2 : 1, board.half = 0;  // (from the next blank on)
	} else if (address == (hw.machine->copy ? 0xB0000 : 0xC000E)) {
		soundSend(low);
	} else if (address == 0xC0010) {
		changes();
		board.counted = low & 63;
	} else if (address == 0xC0012) {
		changes();
		board.front = low & 63;
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.soundClock.hertz = SOUND_HERTZ, board.soundClock.base = HERTZ;
	board.speechClock.hertz = UPD7759_CLOCK, board.speechClock.base = HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= HERTZ, board.soundClock.rest %= HERTZ, board.speechClock.rest %= HERTZ;
	arc68kLoaded(&board.cpu);
	board.counted &= 63, board.front &= 63, board.chosen &= 15, board.asks = board.asks > 2 ? 2 : board.asks;
	board.half = 0, board.waits &= 1, board.bank &= 1, board.late &= 1;
	if (!hw.machine->copy) {
		arcZ80Loaded(&board.sound), ym2151Loaded(&board.fm), upd7759Loaded(&board.speech);
		arcStreamLoaded(&music), arcStreamLoaded(&spoken);
		board.speechAt = board.speechAt > -SPEECH_CLOCKS && board.speechAt <= 0 ? board.speechAt : 0;
		soundPins();
	}
}

static void unload(void) {
	arcTilesFree(&hw.tiles[0]), arcTilesFree(&hw.tiles[1]), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	static const char* const tags[2] = { "tiles1", "tiles2" };
	bool const copy = hw.machine->copy;
	struct ArcLayout tile = { .width = 8, .height = 8, .planes = 4, .count = 0x4000, .step = 256 };
	struct ArcLayout body = { .width = 16, .height = 32, .planes = 4, .count = 0x800, .step = 2048 };
	for (unsigned i = 0; i < 4; i++) {
		tile.plane[i] = body.plane[i] = copy ? i * 8 : i;
	}
	for (unsigned i = 0; i < 32; i++) {
		tile.x[i] = copy ? i : (i ^ 1) * 4, tile.y[i] = i * 32;
		body.x[i] = copy ? i / 8 * 1024 + i % 8 : (i ^ 3) * 4, body.y[i] = copy ? i * 32 : i * 64;
	}
	for (unsigned i = 0; i < 2; i++) {
		const struct ArcMemory* const rom = arcMemory(tags[i]);
		if (!rom || rom->size < 0x80000 || !arcTilesLoad(&hw.tiles[i], rom, &tile)) {
			return false;
		}
	}
	const struct ArcMemory* const rom = arcMemory("sprites");
	return rom && rom->size >= 0x80000 && arcTilesLoad(&hw.bodies, rom, &body);
}

static void busSet(void) {
	memset(&bus, 0, sizeof(bus)), memset(&soundBus, 0, sizeof(soundBus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	for (uint32_t high = 0; high < 0x1000000; high += 0x100000) {  // (the four highest lines go nowhere)
		arc68kMap(&bus, high, high + PROGRAM - 1, hw.program, NULL);
		if (hw.machine->picture) {
			arc68kMap(&bus, high + 0x40000, high + 0x4FFFF, board.picture, board.picture);
		}
		arc68kMap(&bus, high + 0x60000, high + 0x60FFF, board.bodies, board.bodies);
		arc68kMap(&bus, high + 0x80000, high + 0x83FFF, board.video, board.video);
		if (hw.machine->copy) {
			arc68kMap(&bus, high + 0x90000, high + 0x90FFF, board.more, board.more);
		}
		arc68kMap(&bus, high + 0xFC000, high + 0xFFFFF, board.work, board.work);
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SERVICE", "DSW" };
	static const struct VsCopyWires copied = { .kind = VS_COPY_2151, .hertz = SOUND_HERTZ, .gain = 0.50 };
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const sound = arcMemory("audiocpu"), *const speech = arcMemory("upd");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(arcGame.set->machine, machines[i].name) ? hw.machine : &machines[i];
	}
	if (!hw.machine || !program || program->size < PROGRAM || !sound || sound->size < 0x10000 || (!hw.machine->copy && (!speech || speech->size < BANK))
			|| !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.program = (uint16_t*) (void*) program->data, hw.speech = speech;
	arcWordsToHost(program->data, program->size);
	for (unsigned i = 0; i < 256; i++) {
		bool const seen = i % 16 != NOTHING;
		hw.rearPens[i >> 4][i & 15] = (uint16_t) i, hw.frontPens[i >> 4][i & 15] = seen ? (uint16_t) (256 + i) : ARC_CLEAR;
		hw.bodyPens[i >> 4][i & 15] = seen ? (uint16_t) (hw.machine->bodyPens + i) : ARC_CLEAR;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	busSet();

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.frameRate = 60, arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.work, sizeof(board.work), 0xFC000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.video, sizeof(board.video), 0x80000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.bodies, sizeof(board.bodies), 0x60000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.palette, sizeof(board.palette), 0xA0000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	if (hw.machine->copy) {
		vsCopyLoad(&copied, sound->data, NULL, HERTZ);
		return true;
	}
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = nothingIn, soundBus.out = nowhere, soundBus.event = soundEvent;
	arcZ80Map(&soundBus, 0x0000, 0xEFFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0xF800, 0xFFFF, board.soundWork, board.soundWork);
	arcOutput.soundRate = (double) SOUND_HERTZ / YM2151_SAMPLE;
	arcStreamPart(&music), arcStreamPart(&spoken);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(board.picture, 0xFF, sizeof(board.picture));
	clocksSet();
	if (hw.machine->copy) {
		vsCopyPower();
	}
	arcZ80Power(&board.sound);
	board.sound.vector = 0xFF, board.sound.event = INT64_MAX;
	ym2151Power(&board.fm), upd7759Power(&board.speech);
	arcStreamSet(&music, arcOutput.soundRate, arcOutput.soundRate, 0.50);
	arcStreamSet(&spoken, (double) UPD7759_CLOCK / SPEECH_CLOCKS, arcOutput.soundRate, 0.50);
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

static void soundFrame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	soundTo(TICKS_FRAME);
	fmTo(arcCycles(&board.soundClock, TICKS_FRAME));
	speechTo(TICKS_FRAME);
	unsigned const n = music.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&music, sums, n), arcStreamMix(&spoken, sums, n);
	arcSoundFinish(sums, n);
	int64_t const cycles = arcClockFrame(&board.soundClock, TICKS_FRAME);
	arcZ80Frame(&board.sound, cycles), ym2151Frame(&board.fm, cycles);
	board.speechAt -= arcClockFrame(&board.speechClock, TICKS_FRAME);
	soundPins();
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	drawn = 0;
	if (board.asks && !board.late) {
		arc68kIrq(&board.cpu, 1);
	}
	board.half = board.asks == 2 && !board.late, board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME / 2));
	if (board.half) {
		arc68kIrq(&board.cpu, 1);
	}
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	drawTo(HEIGHT);
	show();
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	if (hw.machine->copy) {
		vsCopyFrame(TICKS_FRAME);
	} else {
		soundFrame();
	}
}

static void mode(void) {
}

const struct ArcBoard rpunchBoard = { "Video System's board of rpunch and svolley", load, unload, power, frame, mode };
