/* Copyright (c) Ernesto Corvi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/kingofb.cpp (BSD-3-Clause). */

// Woodplace's board of 1985, of which Data East had one made too with its memories elsewhere: four Z80s. One has the game, one the letters and
// the map behind them, one the sprites, and one the sound, an AY-3-8910 and a DAC. The first shares a memory with each of the next two.

#include "kingofb.h"

#include <stdio.h>
#include <string.h>

#include "../dac.h"
#include "../psg.h"
#include "../tiles.h"

enum {
	// Its crystal is one of 18 MHz, but how its clocks come from that isn't known: these are MAME's.
	BASE = 12000000, CPU_HERTZ = 4000000, PSG_HERTZ = 1500000, TICKS_FRAME = BASE / 60, BLANK = BASE / 400,
	BEAT = BASE / 6000, BEATS = TICKS_FRAME / BEAT,      // the sound's NMI, and how often the three others are brought together
	SOUND_RATE = PSG_HERTZ / PSG_CLOCKS / 4, DAC_STEPS = BASE / SOUND_RATE,
	SIDE = 256, TOP = 16, HEIGHT = 224, CELLS = 32, PLACES = 16, LETTERS = CELLS * CELLS, BACK = PLACES * PLACES, SPRITE_BYTES = 0x400,
	HUES = 256, FRONT_HUES = 8, SETS = 32,
};
enum { MAIN, BACK_CPU, SPRITE_CPU, SOUND, CPUS };
enum Port { DSW1, DSW2, P1, P2, SYSTEM, EXTRA, PORTS };

static struct {
	struct ArcZ80 cpu[CPUS];
	struct ArcClock clock, soundClock, stepClock;
	struct Psg psg;
	struct ArcDac dac;
	uint8_t ram[0x400], ownRam[2][0x800], shared[2][0x800], spare[0x800], soundRam[0x400], sprites[SPRITE_BYTES], more[0x100];
	uint8_t letters[LETTERS], letterColors[LETTERS], back[PLACES * PLACES], backColors[PLACES * PLACES];
	uint8_t control, scroll, latch, beat;
	uint8_t blank, asking;                   // and the line that all three have their NMI on
	uint8_t filler[6];
} board;
static struct {
	bool dataEast;                           // the board as that company had it made
	const uint32_t* port[PORTS];
	struct ArcTiles letters, sprites[2], back;
	uint32_t hues[HUES + FRONT_HUES];
} hw;
static struct ArcZ80Bus bus[CPUS];
static struct PsgWiring wiring;
static struct ArcStream notes, spoken;

enum { ASKS = 0x20, HUE_BANK = 0x18, TURNED = 0x80 };    // of the control register

// --- The sound ---

static uint64_t soundTicks(void) {
	return arcTicks(&board.soundClock, arcZ80Now());
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.cpu[SOUND], &bus[SOUND], arcCycles(&board.soundClock, ticks));
}

static uint8_t latchRead(unsigned port) {
	return port ? 0xFF : board.latch;
}

static uint8_t soundIn(uint16_t port) {
	return (port & 0xFF) == (hw.dataEast ? 2 : 8) ? psgRead(&board.psg, &wiring) : 0xFF;
}

static void soundOut(uint16_t port, uint8_t data) {
	unsigned const at = port & 0xFF;
	if (at == 0) {
		arcDacTo(&board.dac, DAC_STEPS, (int64_t) soundTicks(), &spoken);
		arcDacWrite(&board.dac, data);
	} else if (at == (hw.dataEast ? 2 : 8)) {
		psgTo(&board.psg, &wiring, arcCycles(&board.stepClock, soundTicks()), &notes);
		psgWrite(&board.psg, &wiring, data);
	} else if (at == (hw.dataEast ? 3 : 0xC)) {
		psgAddress(&board.psg, data);
	}
}

static int64_t beatAt(unsigned n) {
	return arcCycles(&board.soundClock, BEAT / 2 + n * BEAT);
}

static void soundEvent(int64_t now) {
	(void) now;
	board.cpu[SOUND].nmi = 1;
	board.beat++;
	board.cpu[SOUND].event = beatAt(board.beat);
}

// --- The three others ---

static void taken0(void) {
	board.cpu[MAIN].irq = 0;
}

static void taken1(void) {
	board.cpu[BACK_CPU].irq = 0;
}

static void taken2(void) {
	board.cpu[SPRITE_CPU].irq = 0;
}

static void taken3(void) {
	board.cpu[SOUND].irq = 0;
}

static void nmiLook(void) {
	bool const now = board.blank && board.control & ASKS;
	for (unsigned i = MAIN; i < SOUND; i++) {
		board.cpu[i].nmi |= now && !board.asking;
	}
	board.asking = now;
}

static uint8_t mainRead(uint16_t a) {
	unsigned const at = a - (hw.dataEast ? 0xE000u : 0xFC00u);
	return at < PORTS ? (uint8_t) *hw.port[at] : 0;
}

static void mainWrite(uint16_t a, uint8_t data) {
	enum Does { NOTHING, CONTROL, SCROLL, SCROLL_ASKS, SPRITES_ASK, BACK_ASKS, TELL };
	enum Does does = NOTHING;
	if (hw.dataEast) {
		static const uint8_t what[4] = { CONTROL, SPRITES_ASK, BACK_ASKS, TELL };
		does = a >= 0xD800 && a < 0xD804 ? (enum Does) what[a & 3] : a == 0xE800 ? SCROLL : NOTHING;
	} else {
		static const uint8_t what[8] = { CONTROL, NOTHING, SCROLL, SCROLL_ASKS, BACK_ASKS, NOTHING, NOTHING, TELL };
		does = a >= 0xF800 && a < 0xF808 ? (enum Does) what[a & 7] : NOTHING;
	}
	switch (does) {
	case NOTHING: break;
	case CONTROL:
		board.control = data;
		nmiLook();
		break;
	case SCROLL: board.scroll = data; break;
	case SCROLL_ASKS: board.scroll = data, board.cpu[SPRITE_CPU].irq = 1; break;
	case SPRITES_ASK: board.cpu[SPRITE_CPU].irq = 1; break;
	case BACK_ASKS: board.cpu[BACK_CPU].irq = 1; break;
	case TELL:
		soundTo(arcTicks(&board.clock, arcZ80Now()));
		board.latch = data, board.cpu[SOUND].irq = 1;
		break;
	}
}

static uint8_t nobodyRead(uint16_t address) {
	(void) address;
	return 0;
}

static void nobodyWrite(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

// --- The picture ---

static uint16_t dots[SIDE * SIDE], pens[SETS][8], seen[SETS][8], front[FRONT_HUES][2];
static struct ArcCanvas canvas = { .dots = dots, .width = SIDE, .height = SIDE };

static struct ArcCell backCell(unsigned column, unsigned row) {
	unsigned const at = column * PLACES + (PLACES - 1 - row);
	uint8_t const how = board.backColors[at];
	uint32_t const code = !column ? 0 : board.back[at] | (hw.dataEast ? 0 : (how & 3u) << 8);
	return (struct ArcCell) { code, pens[(how >> 4 & 7) | (board.control & HUE_BANK)], false, false };
}

static void backDraw(void) {
	if (hw.dataEast) {
		arcMap(&canvas, &hw.back, PLACES, PLACES, 0, (unsigned) (SIDE - board.scroll) % SIDE, false, false, backCell);
		return;
	}
	// (Each place says which of two memories it is out of.)
	for (unsigned column = 0; column < PLACES; column++) {
		for (unsigned row = 0; row < PLACES; row++) {
			struct ArcCell const cell = backCell(column, row);
			const struct ArcTiles* const from = board.backColors[column * PLACES + (PLACES - 1 - row)] & 4 ? &hw.back : &hw.sprites[0];
			int const y = (int) ((row * PLACES + board.scroll) % SIDE);
			arcDraw(&canvas, from, cell.tile, cell.pens, false, false, (int) (column * PLACES), y);
			arcDraw(&canvas, from, cell.tile, cell.pens, false, false, (int) (column * PLACES), y - SIDE);
		}
	}
}

static void spritesDraw(void) {
	for (unsigned i = 0; i < SPRITE_BYTES; i += 4) {
		unsigned from = i;
		if (!hw.dataEast) {      // its addresses are scrambled
			from = ((i & 0x0F) | (i >> 4 & 0x30) | (i & 0xE0) << 1 | (i & 0x10) << 5) ^ 0x3C;
			from ^= from & 0x200 ? 0x1C0 : 0;
		}
		const uint8_t* const s = board.sprites + from;
		uint8_t const how = s[hw.dataEast ? 1 : 3], code = s[hw.dataEast ? 3 : 2], x = s[hw.dataEast ? 2 : 1];
		arcDraw(&canvas, how & 4 ? hw.dataEast ? &hw.sprites[1] : &hw.back : &hw.sprites[0], code | (how & 3u) << 8, seen[(how >> 4 & 7) | (board.control & HUE_BANK)],
			false, !(how & 0x80) == hw.dataEast, x, s[0]);
	}
}

static void lettersDraw(void) {
	for (unsigned i = 0; i < LETTERS; i++) {
		uint8_t const how = board.letterColors[i];
		arcDraw(&canvas, &hw.letters, board.letters[i] | (how & 3u) << 8, front[how >> 3 & 7], false, false, (int) (i / CELLS * 8), (int) ((CELLS - 1 - i % CELLS) * 8));
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	arcCanvasStart(&canvas, 0);
	backDraw();
	spritesDraw();
	lettersDraw();
	unsigned const turn = board.control & TURNED ? SIDE - 1 : 0;
	uint32_t* to = arcPicture;
	for (unsigned y = TOP; y < TOP + HEIGHT; y++) {
		for (unsigned x = 0; x < SIDE; x++) {
			*to++ = hw.hues[dots[(y ^ turn) * SIDE + (x ^ turn)]];
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100;
	board.soundClock.hertz = CPU_HERTZ, board.stepClock.hertz = PSG_HERTZ / PSG_CLOCKS;
	board.clock.base = board.soundClock.base = board.stepClock.base = BASE;
}

static void stateLoaded(void) {
	for (unsigned i = 0; i < CPUS; i++) {
		arcZ80Loaded(&board.cpu[i]);
		board.cpu[i].event = INT64_MAX;
	}
	clocksSet();
	board.clock.rest %= BASE, board.soundClock.rest %= BASE, board.stepClock.rest %= BASE;
	board.beat = 0;
	psgLoaded(&board.psg);
	arcDacLoaded(&board.dac, DAC_STEPS);
	arcStreamLoaded(&notes);
	arcStreamLoaded(&spoken);
}

static void unload(void) {
	arcTilesFree(&hw.letters);
	arcTilesFree(&hw.sprites[0]);
	arcTilesFree(&hw.sprites[1]);
	arcTilesFree(&hw.back);
	memset(&hw, 0, sizeof(hw));
}

// 16 by 16 dots of three planes in six ROMs, a half of each tile in three of them
static bool tilesSplit(struct ArcTiles* t, const char* tag, uint32_t rom) {
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 3, .count = rom / 16, .step = 128, .plane = { 2 * rom * 8, rom * 8, 0 } };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i < 8 ? 3 * rom * 8 + i : i - 8, l.y[i] = i * 8;
	}
	return arcTilesLoad(t, arcMemory(tag), &l);
}

static bool tilesWhole(struct ArcTiles* t, const char* tag, uint32_t rom) {  // or in three, both halves in each, the other way round
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 3, .count = rom / 32, .step = 256, .plane = { 0, rom * 8, 2 * rom * 8 } };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i < 8 ? 7 - i : 128 + 15 - i, l.y[i] = i * 8;
	}
	return arcTilesLoad(t, arcMemory(tag), &l);
}

static bool nibblesLoad(void) {
	enum { UPPER = 0x1000 * 8, FAR = 0x2000 * 8, PLANE = 0x4000 * 8 };
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 3, .count = 256, .step = 256, .plane = { PLANE + 4, 0, 4 } };
	static const uint32_t from[4] = { 128, FAR, 0, FAR + 128 };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = from[i / 4] + 3 - i % 4, l.y[i] = (15 - i) * 8;
	}
	if (!arcTilesLoad(&hw.back, arcMemory("bgtiles"), &l)) {
		return false;
	}
	// The letters: a nibble of a dot's row in each of two ROMs. The second half of them has the upper ones.
	static struct ArcMemory both;
	const struct ArcMemory* const from8 = arcMemory("chars");
	static uint8_t rows[0x2000];
	if (!from8 || from8->size < 0x2000) {
		return false;
	}
	for (unsigned i = 0; i < 0x1000; i++) {
		uint8_t const a = from8->data[i], b = from8->data[UPPER / 8 + i];
		rows[i] = (uint8_t) (a << 4 | (b & 15)), rows[0x1000 + i] = (uint8_t) ((a & 0xF0) | b >> 4);
	}
	both = *from8;
	both.data = rows, both.size = sizeof(rows);
	struct ArcLayout s = { .width = 8, .height = 8, .planes = 1, .count = 1024, .step = 64 };
	for (unsigned i = 0; i < 8; i++) {
		s.x[i] = i < 4 ? 3 - i : 7 - (i - 4), s.y[i] = (7 - i) * 8;
	}
	return arcTilesLoad(&hw.letters, &both, &s);
}

static bool lettersLoad(void) {
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 1, .count = 1024, .step = 64 };
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = i, l.y[i] = i * 8;
	}
	return arcTilesLoad(&hw.letters, arcMemory("chars"), &l);
}

static void huesMake(const uint8_t* proms) {
	static const struct ArcWire wires[2] = { { 4, { 1500, 750, 360, 180 }, 470, 0 }, { 1, { 51 }, 0, 0 } };
	static uint8_t levels[2][256];
	arcWires(wires, 2, levels);
	for (unsigned i = 0; i < HUES; i++) {
		unsigned const red = hw.dataEast ? proms[i] >> 4 : proms[i] & 15, green = hw.dataEast ? proms[i] & 15 : proms[HUES + i] & 15;
		unsigned const blue = proms[(hw.dataEast ? 1 : 2) * HUES + i] & 15;
		hw.hues[i] = (uint32_t) levels[0][red] << 16 | (uint32_t) levels[0][green] << 8 | levels[0][blue];
		pens[i / 8][i % 8] = (uint16_t) i, seen[i / 8][i % 8] = i % 8 ? (uint16_t) i : ARC_CLEAR;
	}
	for (unsigned i = 0; i < FRONT_HUES; i++) {
		hw.hues[HUES + i] = (uint32_t) levels[1][i >> 2] << 16 | (uint32_t) levels[1][i >> 1 & 1] << 8 | levels[1][i & 1];
		front[i][0] = ARC_CLEAR, front[i][1] = (uint16_t) (HUES + i);
	}
}

// Two sets have their colors in other PROMs, and are the first board otherwise
static bool promsPrepare(struct ArcMemory* proms) {
	const char* const name = arcGame.wiredAs->name;
	const struct ArcMemory* const user = arcMemory("user1");
	if (!strcmp(name, "ringking3")) {
		for (unsigned i = 0; i < HUES; i++) {
			proms->data[i] = proms->data[HUES + i] >> 4;
		}
	} else if (!strcmp(name, "ringkingw")) {
		if (!user || user->size < 0xC00) {
			return false;
		}
		for (unsigned i = 0, j = 0; j < 0x40; i++, j++) {
			i += (i & 15) == 8 ? 8 : 0;
			for (unsigned k = 0; k < 4; k++) {
				for (unsigned hue = 0; hue < 3; hue++) {
					proms->data[j + 0x100 * hue + 0x40 * k] = user->data[i + 0x400 * hue + 0x100 * k];
				}
			}
		}
	}
	return true;
}

static void busesMake(struct ArcMemory* const programs[CPUS]) {
	memset(bus, 0, sizeof(bus));
	for (unsigned i = 0; i < CPUS; i++) {
		static const uint16_t ends[CPUS] = { 0xBFFF, 0x3FFF, 0x1FFF, 0xBFFF };
		bus[i].readOther = nobodyRead, bus[i].writeOther = nobodyWrite;
		arcZ80Map(&bus[i], 0x0000, ends[i], programs[i]->data, NULL);
	}
	struct ArcZ80Bus *const m = &bus[MAIN], *const b = &bus[BACK_CPU], *const s = &bus[SPRITE_CPU];
	bool const other = hw.dataEast;
	bus[MAIN].readOther = mainRead, bus[MAIN].writeOther = mainWrite;
	bus[MAIN].acknowledge = taken0, bus[BACK_CPU].acknowledge = taken1, bus[SPRITE_CPU].acknowledge = taken2, bus[SOUND].acknowledge = taken3;
	bus[SOUND].in = soundIn, bus[SOUND].out = soundOut, bus[SOUND].event = soundEvent;

	arcZ80Map(m, 0xC000, 0xC3FF, board.ram, board.ram);
	arcZ80Map(m, other ? 0xC800 : 0xE000, other ? 0xCFFF : 0xE7FF, board.shared[1], board.shared[1]);
	arcZ80Map(m, other ? 0xD000 : 0xE800, other ? 0xD7FF : 0xEFFF, board.shared[0], board.shared[0]);
	arcZ80Map(m, 0xF000, 0xF7FF, board.spare, board.spare);
	arcZ80Map(b, 0x8000, 0x87FF, board.ownRam[0], board.ownRam[0]);
	arcZ80Map(b, other ? 0xC000 : 0xA000, other ? 0xC7FF : 0xA7FF, board.shared[0], board.shared[0]);
	arcZ80Map(b, other ? 0xA000 : 0xC800, other ? 0xA3FF : 0xCBFF, board.letters, board.letters);
	arcZ80Map(b, other ? 0xA400 : 0xCC00, other ? 0xA7FF : 0xCFFF, board.letterColors, board.letterColors);
	arcZ80Map(b, other ? 0xA800 : 0xC000, other ? 0xA8FF : 0xC0FF, board.back, board.back);
	arcZ80Map(b, other ? 0xAC00 : 0xC400, other ? 0xACFF : 0xC4FF, board.backColors, board.backColors);
	arcZ80Map(s, 0x8000, 0x87FF, board.ownRam[1], board.ownRam[1]);
	arcZ80Map(s, other ? 0xC800 : 0xA000, other ? 0xCFFF : 0xA7FF, board.shared[1], board.shared[1]);
	arcZ80Map(s, other ? 0xA000 : 0xC000, other ? 0xA3FF : 0xC3FF, board.sprites, board.sprites);
	arcZ80Map(s, other ? 0xA400 : 0xC400, other ? 0xA4FF : 0xC4FF, board.more, board.more);
	arcZ80Map(&bus[SOUND], 0xC000, 0xC3FF, board.soundRam, board.soundRam);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSW1", "DSW2", "P1", "P2", "SYSTEM", "EXTRA" };
	static const char* const memories[CPUS] = { "maincpu", "video", "sprite", "audiocpu" };
	memset(&hw, 0, sizeof(hw));
	const char* const machine = arcGame.set->machine;
	hw.dataEast = !strcmp(machine, "ringking");
	struct ArcMemory* const proms = arcMemory("proms");
	struct ArcMemory* programs[CPUS];
	bool good = (hw.dataEast || !strcmp(machine, "kingofb")) && proms && proms->size >= (hw.dataEast ? 2 : 3) * HUES && promsPrepare(proms);
	for (unsigned i = 0; i < CPUS; i++) {
		programs[i] = arcMemory(memories[i]);
		good = good && programs[i] && programs[i]->size >= 0x10000;
	}
	good = good && (hw.dataEast ? tilesWhole(&hw.sprites[0], "sprites", 0x8000) && tilesWhole(&hw.sprites[1], "sprites2", 0x4000) && nibblesLoad()
		: tilesSplit(&hw.sprites[0], "sprites", 0x4000) && tilesSplit(&hw.back, "bgtiles", 0x2000) && lettersLoad());
	if (!good) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	huesMake(proms->data);
	busesMake(programs);
	wiring = (struct PsgWiring) { .steps = 4, .in = latchRead };

	arcOutput.width = SIDE, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE / TICKS_FRAME;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xC000 };
	arcWatched[1] = (struct ArcWork) { board.shared[1], sizeof(board.shared[1]), 0 };
	arcWatched[2] = (struct ArcWork) { board.shared[0], sizeof(board.shared[0]), 0 };
	arcWatched[3] = (struct ArcWork) { board.letters, sizeof(board.letters), 0 };
	arcWatched[4] = (struct ArcWork) { board.letterColors, sizeof(board.letterColors), 0 };
	arcWatched[5] = (struct ArcWork) { board.back, sizeof(board.back), 0 };
	arcWatched[6] = (struct ArcWork) { board.backColors, sizeof(board.backColors), 0 };
	arcWatched[7] = (struct ArcWork) { board.sprites, sizeof(board.sprites), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	arcStreamPart(&spoken);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	for (unsigned i = 0; i < CPUS; i++) {
		arcZ80Power(&board.cpu[i]);
	}
	psgPower(&board.psg);
	arcDacPower(&board.dac);
	arcStreamSet(&notes, SOUND_RATE, SOUND_RATE, 0.25 * 0.5);
	arcStreamSet(&spoken, SOUND_RATE, SOUND_RATE, 0.125);
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	board.blank = 1;
	nmiLook();
	board.cpu[SOUND].event = beatAt(0);
	for (unsigned beat = 0; beat < BEATS; beat++) {
		uint64_t const end = (beat + 1) * BEAT;
		if (beat * BEAT >= BLANK && board.blank) {
			board.blank = 0;
			nmiLook();
		}
		for (unsigned i = MAIN; i < SOUND; i++) {
			arcZ80Run(&board.cpu[i], &bus[i], arcCycles(&board.clock, end));
		}
	}
	soundTo(TICKS_FRAME);
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	psgTo(&board.psg, &wiring, arcCycles(&board.stepClock, TICKS_FRAME), &notes);
	arcDacTo(&board.dac, DAC_STEPS, TICKS_FRAME, &spoken);
	unsigned const n = (notes.count < spoken.count ? notes.count : spoken.count) - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcStreamMix(&spoken, sums, n);
	arcSoundFinish(sums, n);
	int64_t const cycles = arcClockFrame(&board.clock, TICKS_FRAME);
	for (unsigned i = MAIN; i < SOUND; i++) {
		arcZ80Frame(&board.cpu[i], cycles);
	}
	board.cpu[SOUND].event = INT64_MAX, board.beat = 0;
	arcZ80Frame(&board.cpu[SOUND], arcClockFrame(&board.soundClock, TICKS_FRAME));
	psgFrame(&board.psg, arcClockFrame(&board.stepClock, TICKS_FRAME));
	arcDacFrame(&board.dac, TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard kingofbBoard = { "Woodplace's board of 1985 with four Z80s", load, unload, power, frame, mode };
