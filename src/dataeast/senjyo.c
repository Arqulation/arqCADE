/* Copyright (c) Mirko Buffoni
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tecmo/senjyo.cpp and, for the PIO, machine/z80pio.cpp (Curt Coder; BSD-3-Clause). */

// Tehkan's board of 1983: a Z80, three maps that move under one of letters, each letter column with a height of its own, sprites before or behind any of
// them, stripes behind all, and dots for a radar. A second Z80 has three SN76489As, a CTC, and a DAC that the CTC feeds from a PROM with a wave of 16 steps;
// a PIO takes what the first one has to say.

#include "senjyo.h"

#include <stdio.h>
#include <string.h>

#include "../dac.h"
#include "../sega/segacrpt.h"
#include "../sn.h"
#include "../tiles.h"
#include "../z80ctc.h"
#include "../slices.h"

enum {
	CRYSTAL = 12000000, DOTS_HERTZ = CRYSTAL / 2, HERTZ = 4000000, SOUND_HERTZ = 2000000, LINES = 264, TICKS_LINE = 768, TICKS_FRAME = LINES * TICKS_LINE, BLANK = (LINES - 224) * TICKS_LINE,
	WIDTH = 256, HEIGHT = 224, TOP = 16, SIDE = 256, MAPS = 3, CHIPS = 3, COLUMNS = 32,
	RAM = 0x1000, LETTERS = 0x400, MAP = 0x800, OBJECTS = 0x80, PALETTE = 0x200, REGISTERS = 0x40, RADAR = 0x400, SOUND_RAM = 0x400, MORE_RAM = 0x1000, ENCRYPTED = 0x8000,
	SAMPLE_CLOCKS = 32,         // of the sound's Z80, to a sample
	WAVE = 16, STRIPES = 384, RADAR_HUES = PALETTE, GROUPS = 8, PENS = 8,
};
enum Port { P1, P2, SYSTEM, SWITCHES_1, SWITCHES_2, PORTS };

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock;
	struct Z80Ctc ctc;
	struct Sn chips[CHIPS];
	struct ArcDac dac;
	uint8_t ram[RAM], letters[LETTERS], looks[LETTERS], maps[MAPS][MAP], objects[OBJECTS], palette[PALETTE], registers[REGISTERS], radar[RADAR];
	uint8_t soundRam[SOUND_RAM], moreRam[MORE_RAM];
	struct {                    // the PIO's port A, which takes the latch
		uint8_t data, vector, allows, asks, mask;
		uint8_t served;         // its interrupt has been taken, and the program hasn't returned from it
	} pio;
	uint8_t latch, volume, silent, step;  // the DAC's, and where in the wave it is
	uint8_t turned, late;
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* wave;
	struct ArcTiles letters, maps[MAPS], sprites, large;
	bool first;                 // senjyo itself: longer maps, letters that hide what is under them at the right, and other large sprites
	bool together;              // the two nearest maps move as one
	bool copy;                  // starforcb: the registers are elsewhere
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct ArcStream notes[CHIPS], voice;
static uint8_t opcodes[ENCRYPTED];
static uint16_t dots[SIDE * SIDE], pens[MAPS + 3][GROUPS][PENS];  // the letters', those that hide what is under them, the maps', the sprites'
enum { LETTER_PENS, HIDING_PENS, MAP_PENS, SPRITE_PENS = MAP_PENS + MAPS };

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- The picture ---

static struct ArcCell letterCell(unsigned column, unsigned row) {
	enum { HIDING = 24 };
	unsigned const at = row * COLUMNS + column;
	uint8_t const look = board.looks[at];
	return (struct ArcCell) { .tile = board.letters[at] | (look & 0x10u) << 4, .pens = pens[hw.first && column >= HIDING ? HIDING_PENS : LETTER_PENS][look & 7], .flipY = look & 0x80 };
}

static struct ArcCell mapCell(unsigned layer, unsigned at) {
	uint8_t const tile = board.maps[layer][at];
	unsigned const high = tile >> 5;
	unsigned const color = layer ? high : hw.first ? tile >> 4 & 7u : (high & 3) << 1 | high >> 2;
	return (struct ArcCell) { .tile = tile, .pens = pens[MAP_PENS + layer][color] };
}
static struct ArcCell nearCell(unsigned column, unsigned row) {
	return mapCell(0, row * 16 + column);
}
static struct ArcCell middleCell(unsigned column, unsigned row) {
	return mapCell(1, row * 16 + column);
}
static struct ArcCell farCell(unsigned column, unsigned row) {
	return mapCell(2, row * 16 + column);
}

static void mapDraw(struct ArcCanvas* c, unsigned layer) {
	static struct ArcCell (*const cells[MAPS])(unsigned, unsigned) = { nearCell, middleCell, farCell };
	static const uint8_t places[MAPS] = { 0x30, 0x28, 0x20 }, rows[MAPS] = { 32, 48, 56 };
	const uint8_t* const r = board.registers + places[hw.together || hw.copy ? layer & 2 : layer];
	unsigned const across = board.turned ? 0u - r[5] : r[5];
	arcMap(c, &hw.maps[layer], 16, hw.first ? rows[layer] : 32, across, r[0] | r[1] << 8, false, false, cells[layer]);
}

static void spritesDraw(struct ArcCanvas* c, unsigned level) {
	int const lower = board.turned ? -2 : 0;  // (turned round, they aren't quite where a mirror would have them)
	for (const uint8_t* s = board.objects + OBJECTS - 4; s >= board.objects; s -= 4) {
		uint8_t const look = s[1];
		bool const large = hw.first ? s[0] & 0x80 : s[0] >= 0xC0;
		if ((look >> 4 & 3u) == level) {
			arcDraw(c, large ? &hw.large : &hw.sprites, s[0], pens[SPRITE_PENS][look & 7], look & 0x40, look & 0x80, s[3], (large ? 224 : 240) - s[2] + lower);
		}
	}
}

static void stripesDraw(void) {
	enum { ONE = 0x10, WIDTH_AT = 0x27 };
	uint8_t const set = (uint8_t) ((hw.copy ? 0 : board.registers[WIDTH_AT]) + 1);
	int const wide = board.turned ? set ^ 0xFF : set;
	int count = 0;
	unsigned pen = 0;
	for (unsigned x = 0; x < SIDE; x++) {
		uint16_t const dot = (uint16_t) (set ? STRIPES + pen : 0);
		for (unsigned y = TOP; y < TOP + HEIGHT; y++) {
			dots[y * SIDE + x] = dot;
		}
		count += ONE;
		if (count >= wide) {
			pen = (pen + 1) & 15, count -= wide;
		}
	}
}

static void lettersDraw(struct ArcCanvas* c) {
	for (unsigned i = 0; i < COLUMNS; i++) {
		c->left = (int) (8 * i), c->right = c->left + 8;
		arcMap(c, &hw.letters, COLUMNS, 32, 0, hw.copy ? 0 : board.registers[i], false, false, letterCell);
	}
}

static void radarDraw(void) {
	enum { X = 192, Y = 96 };
	for (unsigned i = 0; i < RADAR; i++) {
		for (unsigned bit = 0; bit < 8 && board.radar[i]; bit++) {
			if (board.radar[i] >> bit & 1) {
				dots[((i & 0x1FF) / 8 + Y) * SIDE + i % 8 * 8 + bit + X] = (uint16_t) (RADAR_HUES + (i >= RADAR / 2));
			}
		}
	}
}

static uint32_t hueOf(uint8_t color) {     // two bits of light that all three share, and two of each
	uint32_t hue = 0;
	for (unsigned i = 0; i < 3; i++) {
		unsigned const own = (color >> 2 * i & 3u) << 2;
		hue |= (own ? own | color >> 6 : 0) * 17u << (16 - 8 * i);
	}
	return hue;
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint32_t hues[PALETTE + 2] = { [RADAR_HUES] = 0xFF0000, [RADAR_HUES + 1] = 0xFFFF00 };
	struct ArcCanvas canvas = { .dots = dots, .width = SIDE, .height = SIDE, .right = SIDE, .top = TOP, .bottom = TOP + HEIGHT };
	stripesDraw();
	for (unsigned level = 0; level < 4; level++) {
		spritesDraw(&canvas, level);
		if (level < MAPS) {
			mapDraw(&canvas, MAPS - 1 - level);
		}
	}
	lettersDraw(&canvas);
	radarDraw();
	for (unsigned i = 0; i < PALETTE; i++) {
		hues[i] = hueOf(board.palette[i]);
	}
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		unsigned const at = TOP * SIDE + i;
		arcPicture[i] = hues[dots[board.turned ? SIDE * SIDE - 1 - at : at]];
	}
}

// --- The sound ---

static void dacSet(void) {
	enum { LOUDEST = 15, ONE = 128 };
	int16_t const level = (int16_t) (board.silent ? 0 : hw.wave[board.step] * ONE * board.volume / LOUDEST);
	arcDacLevels(&board.dac, level, level);
}

static void dacTo(int64_t clock) {
	arcDacTo(&board.dac, SAMPLE_CLOCKS, clock, &voice);
}

static void counted(unsigned channel, bool high, int64_t at) {  // an output of the CTC: the first counter feeds the second, the third one moves the wave on
	if (channel == 0) {
		z80CtcLine(&board.ctc, 1, high, at, counted);
	} else if (channel == 2 && high) {
		dacTo(at);
		dacSet();
		board.step = (board.step + 1) & (WAVE - 1);
	}
}

static bool counterServed(void) {
	bool served = false;
	for (unsigned i = 0; i < Z80CTC_CHANNELS; i++) {
		served |= board.ctc.channels[i].served;
	}
	return served;
}

static void askSet(void) {              // the CTC comes first in the chain, and holds the PIO back while it is served
	int const counters = z80CtcAsks(&board.ctc);
	bool const latch = board.pio.asks && board.pio.allows && !board.pio.served && !counterServed();
	board.sound.irq = counters >= 0 || latch;
	board.sound.vector = counters >= 0 ? (uint8_t) counters : board.pio.vector;
	board.sound.event = z80CtcNext(&board.ctc);
}

static void soundEvent(int64_t now) {
	z80CtcTo(&board.ctc, now, counted);
	askSet();
}

static void soundTaken(void) {
	if (z80CtcAsks(&board.ctc) >= 0) {
		z80CtcTaken(&board.ctc);
	} else {
		board.pio.asks = 0, board.pio.served = 1;
	}
	askSet();
}

static void soundReturned(void) {
	if (counterServed()) {
		z80CtcReturned(&board.ctc);
	} else {
		board.pio.served = 0;
	}
	askSet();
}

static uint8_t soundRead(uint16_t a) {
	(void) a;
	return 0;
}

static void soundWrite(uint16_t a, uint8_t data) {
	int64_t const now = arcZ80Now();
	switch (a) {
	case 0x8000: case 0x9000: case 0xA000: {
		unsigned const n = (a - 0x8000) >> 12;
		snTo(&board.chips[n], SAMPLE_CLOCKS / SN_CLOCKS, now / SN_CLOCKS, &notes[n]);
		snWrite(&board.chips[n], data);
		break;
	}
	case 0xD000: dacTo(now), board.volume = data & 15, dacSet(); break;
	case 0xE000: dacTo(now), board.silent = !(data & 1), dacSet(); break;
	default: break;
	}
}

static void pioControl(uint8_t data) {
	enum { INTERRUPTS = 7, ALLOW = 3, MASK_FOLLOWS = 0x10 };
	if (board.pio.mask) {
		board.pio.mask = 0;
	} else if (!(data & 1)) {
		board.pio.vector = data, board.pio.allows = 1;
	} else if ((data & 15) == INTERRUPTS) {
		board.pio.mask = data & MASK_FOLLOWS;
		board.pio.allows = data >> 7 && !board.pio.mask, board.pio.asks = board.pio.asks && !board.pio.mask;
	} else if ((data & 15) == ALLOW) {
		board.pio.allows = data >> 7;
	}
}

static uint8_t soundIn(uint16_t port) {
	port &= 0xFF;
	return port == 0 ? board.pio.data : port >= 8 && port < 12 ? z80CtcRead(&board.ctc, port & 3, arcZ80Now()) : 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port == 1) {
		pioControl(data);
	} else if (port >= 8 && port < 12) {
		z80CtcTo(&board.ctc, arcZ80Now(), counted);
		z80CtcWrite(&board.ctc, port & 3, data, arcZ80Now());
	}
	askSet();
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The main processor's bus ---

static uint8_t readOther(uint16_t a) {
	static const uint8_t which[6] = { P1, P2, SYSTEM, PORTS, SWITCHES_1, SWITCHES_2 };
	if (a >= 0x9E00 && a < 0x9E00 + REGISTERS) {
		return board.registers[a & (REGISTERS - 1)];
	}
	if (a >= 0x9800 && a < 0x9800 + OBJECTS) {
		return board.objects[a & (OBJECTS - 1)];
	}
	return a >= 0xD000 && a < 0xD006 && which[a - 0xD000] < PORTS ? (uint8_t) *hw.port[which[a - 0xD000]] : 0;
}

static void writeOther(uint16_t a, uint8_t data) {
	if (a >= 0x9E00 && a < 0x9E00 + REGISTERS) {
		board.registers[a & (REGISTERS - 1)] = data;
		return;
	}
	if (a >= 0x9800 && a < 0x9800 + OBJECTS) {
		board.objects[a & (OBJECTS - 1)] = data;
		return;
	}
	switch (a) {
	case 0xD000: board.turned = data != 0; break;
	case 0xD002: board.cpu.irq = 0; break;
	case 0xD004:
		soundTo(nowTicks());
		board.pio.data = data, board.pio.asks = 1;
		askSet();
		break;
	default: break;
	}
}

// --- Loading ---

static struct ArcLayout layoutOf(const struct ArcMemory* m, unsigned side) {  // three planes, each a third of the ROMs
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = 3, .step = side * side };
	uint32_t const part = (uint32_t) (m->size / 3) * 8;
	l.count = part / l.step, l.plane[1] = part, l.plane[2] = 2 * part;
	for (unsigned i = 0; i < side; i++) {
		l.x[i] = i % 8 + (i / 8 & 1) * 64 + i / 16 * 256, l.y[i] = i % 8 * 8 + (i / 8 & 1) * 128 + i / 16 * 512;
	}
	return l;
}

static bool tilesLoad(void) {
	static const char* const tags[MAPS] = { "bgtiles1", "bgtiles2", "bgtiles3" };
	const struct ArcMemory *const letters = arcMemory("fgtiles"), *const sprites = arcMemory("sprites");
	if (!letters || !sprites) {
		return false;
	}
	struct ArcLayout const letter = layoutOf(letters, 8), sprite = layoutOf(sprites, 16), large = layoutOf(sprites, 32);
	bool good = arcTilesLoad(&hw.letters, letters, &letter) && arcTilesLoad(&hw.sprites, sprites, &sprite) && arcTilesLoad(&hw.large, sprites, &large);
	for (unsigned i = 0; i < MAPS && good; i++) {
		const struct ArcMemory* const m = arcMemory(tags[i]);
		if (!m) {
			return false;
		}
		struct ArcLayout const tile = layoutOf(m, 16);
		good = arcTilesLoad(&hw.maps[i], m, &tile);
	}
	return good;
}

static void pensMake(void) {
	static const uint16_t from[MAPS + 3] = { 0, 0, 64, 128, 192, 320 };
	for (unsigned set = 0; set < MAPS + 3; set++) {
		for (unsigned i = 0; i < GROUPS * PENS; i++) {
			pens[set][i / PENS][i % PENS] = i % PENS || set == HIDING_PENS ? (uint16_t) (from[set] + i) : ARC_CLEAR;
		}
	}
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = CRYSTAL;
	board.soundClock.hertz = SOUND_HERTZ, board.soundClock.base = CRYSTAL;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	z80CtcLoaded(&board.ctc);
	arcDacLoaded(&board.dac, SAMPLE_CLOCKS);
	clocksSet();
	board.clock.rest %= CRYSTAL, board.soundClock.rest %= CRYSTAL;
	board.turned &= 1, board.volume &= 15, board.step &= WAVE - 1;
	for (unsigned i = 0; i < CHIPS; i++) {
		snLoaded(&board.chips[i]);
		arcStreamLoaded(&notes[i]);
	}
	arcStreamLoaded(&voice);
}

static void unload(void) {
	arcTilesFree(&hw.letters);
	arcTilesFree(&hw.sprites);
	arcTilesFree(&hw.large);
	for (unsigned i = 0; i < MAPS; i++) {
		arcTilesFree(&hw.maps[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SYSTEM", "DSW1", "DSW2" };
	static const struct {
		const char* machine;
		unsigned chip;          // Sega's, whose cipher the program is in
	} ciphers[] = { { "senjyox_e", 5015 }, { "senjyox_a", 5018 }, { "starforb", 5015 } };
	memset(&hw, 0, sizeof(hw));
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const sound = arcMemory("sub"), *const wave = arcMemory("dac");
	if (!program || program->size < ENCRYPTED || !sound || sound->size < 0x2000 || !wave || wave->size < WAVE || !tilesLoad()) {
		unload();
		snprintf(problem, size, "the set lacks a ROM");
		return false;
	}
	hw.wave = wave->data;
	hw.first = !strcmp(arcGame.set->init, "senjyo"), hw.copy = !strcmp(arcGame.set->machine, "starforb");
	hw.together = !strcmp(arcGame.set->init, "starforc") || !strcmp(arcGame.set->init, "starfora");
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	pensMake();

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	const struct {
		uint16_t at;
		uint32_t size;
		uint8_t* data;
	} ram[] = { { 0x8000, RAM, board.ram }, { 0x9000, LETTERS, board.letters }, { 0x9400, LETTERS, board.looks }, { 0x9C00, PALETTE, board.palette },
		{ 0xA000, MAP, board.maps[2] }, { 0xA800, MAP, board.maps[1] }, { 0xB000, MAP, board.maps[0] } };
	for (unsigned i = 0; i < sizeof(ram) / sizeof(ram[0]); i++) {
		arcZ80Map(&bus, ram[i].at, (uint16_t) (ram[i].at + ram[i].size - 1), ram[i].data, ram[i].data);
		arcWatched[i] = (struct ArcWork) { ram[i].data, ram[i].size, ram[i].at };
	}
	arcWork = arcWatched[0];
	arcZ80Map(&bus, 0xB800, 0xBBFF, board.radar, board.radar);
	for (unsigned i = 0; i < sizeof(ciphers) / sizeof(ciphers[0]); i++) {
		if (!strcmp(arcGame.set->machine, ciphers[i].machine)) {
			segacrptDecrypt(ciphers[i].chip, program->data, opcodes, ENCRYPTED);
			for (unsigned page = 0; page < ENCRYPTED >> 8; page++) {
				bus.fetch[page] = opcodes + (page << 8);
			}
		}
	}
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.event = soundEvent;
	soundBus.acknowledge = soundTaken, soundBus.returned = soundReturned;
	arcZ80Map(&soundBus, 0x0000, 0x1FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x4000, 0x43FF, board.soundRam, board.soundRam);
	if (hw.copy) {
		arcZ80Map(&soundBus, 0xF000, 0xFFFF, board.moreRam, board.moreRam);
	}
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = (double) CRYSTAL / TICKS_FRAME, arcOutput.soundRate = (double) SOUND_HERTZ / SAMPLE_CLOCKS;
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned i = 0; i < CHIPS; i++) {
		arcStreamPart(&notes[i]);
	}
	arcStreamPart(&voice);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	board.cpu.event = board.sound.event = INT64_MAX;
	z80CtcPower(&board.ctc);
	arcDacPower(&board.dac);
	for (unsigned i = 0; i < CHIPS; i++) {
		snPower(&board.chips[i]);
		arcStreamSet(&notes[i], arcOutput.soundRate, arcOutput.soundRate, 0.5);
	}
	arcStreamSet(&voice, arcOutput.soundRate, arcOutput.soundRate, 0.05);
	board.late = arcMameLike;  // (MAME's counter of lines starts with the first picture, after the blank that it begins in)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	board.cpu.irq = board.late ? board.cpu.irq : 1;
	board.late = 0;
	for (unsigned i = 1; i <= LINES; i++) {
		uint64_t const to = (uint64_t) i * TICKS_LINE;
		arcZ80Run(&board.cpu, &bus, cyclesBefore(&board.clock, to, DOTS_HERTZ));
		soundTo(to);
	}
	show();
	int64_t const cycles = arcCycles(&board.soundClock, TICKS_FRAME);
	z80CtcTo(&board.ctc, cycles, counted);
	dacTo(cycles);
	unsigned n = voice.count;
	for (unsigned i = 0; i < CHIPS; i++) {
		snTo(&board.chips[i], SAMPLE_CLOCKS / SN_CLOCKS, cycles / SN_CLOCKS, &notes[i]);
		n = notes[i].count < n ? notes[i].count : n;
	}
	static int32_t sums[2 * ARC_SOUND_MAX];
	n -= n != 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	for (unsigned i = 0; i < CHIPS; i++) {
		arcStreamMix(&notes[i], sums, n);
	}
	arcStreamMix(&voice, sums, n);
	arcSoundFinish(sums, n);

	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	int64_t const passed = arcClockFrame(&board.soundClock, TICKS_FRAME);
	arcZ80Frame(&board.sound, passed);
	z80CtcFrame(&board.ctc, passed);
	arcDacFrame(&board.dac, passed);
	for (unsigned i = 0; i < CHIPS; i++) {
		snFrame(&board.chips[i], passed / SN_CLOCKS);
	}
	askSet();
}

static void mode(void) {
}

const struct ArcBoard senjyoBoard = { "Tehkan's board of 1983", load, unload, power, frame, mode };
