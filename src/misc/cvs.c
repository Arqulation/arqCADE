/* Copyright (c) Mike Coates, Couriersud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/cvs.cpp (BSD-3-Clause). */

// Century's convertible system of 1981 to 1984: a 2650 with a map of characters, eight strips of which can be moved up and down, shots of four dots, stars,
// and three 2636s for the objects. A second 2650 makes the sounds, and a third one speaks through a TMS5100.
//
// The sounds that aren't a DAC's come from circuits around an 8038 which nobody has measured. Tones stand in for them, as in MAME.

#include "cvs.h"
#include "../cpu2650.h"
#include "../dac.h"
#include "../s2636.h"
#include "../tms5110.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 50, HERTZ = 715909050, TICKS_FRAME = HERTZ / FRAMES, TICKS_CLOCK = 400, TICKS_SLOW = 800, BLANK = HERTZ / 400,  // 50 ticks to a turn of its crystal
	WIDTH = 240, HEIGHT = 248, TOP = 8, COLUMNS = 32, RAM = 0x400, MAP = 0x400, CHARACTERS = 0x1800, PLANE = 0x800, PROGRAM = 0x7400, SPEECH = 0x1000,
	STEP_HERTZ = 768000, STEPS_SAMPLE = 16, SAMPLES = STEP_HERTZ / STEPS_SAMPLE / FRAMES, SPEECH_HERTZ = 620000 / TMS5110_CLOCKS,
	SENSE_TURNS = 76,  // of the 380 Hz oscillator, in fifths of a half one, to a frame
	STARS = 0x800, STAR_ROOM = 480, CHIPS = 3, TONES = 3,
};
enum Port { IN0, IN1, IN2, IN3, DSW2, DSW3, PORTS };
enum Guard { UNGUARDED, SUPERBIK, HERO, HUNCHOLY };
enum Met { CHIPS_01 = 0x01, CHIPS_12 = 0x02, CHIPS_02 = 0x04, SHOT_CHIP = 0x08, CHIP_MAP = 0x10, SHOT_MAP = 0x80 };

static struct {
	struct Arc2650 cpu, sound, speech;
	struct ArcClock clock, slowClock, stepClock, wordClock;
	struct Tms5110 voice;
	struct ArcDac dac;
	struct S2636 chip[CHIPS];
	struct Tone {
		int32_t left;                              // of half a turn, in steps times hertz
		uint16_t hertz;
		uint8_t on, high;
	} tone[TONES];
	uint8_t ram[RAM], text[MAP], colors[MAP], shots[0x100], pens[16], characters[CHARACTERS], soundRam[0x100];
	uint32_t speaks;                               // the bit of the speech ROM that is next
	uint16_t stars;                                // how far they have moved
	uint8_t second;                                // what the 2650's flag puts between 1400 and 1BFF
	uint8_t bank, page;                            // which characters are in RAM, and which of them the program sees there
	uint8_t moved, met, effects;
	uint8_t command;                               // for the other two
	uint8_t level, bits, quieter;                  // the DACs', and that the third tone is
	uint8_t lines[3];                              // the TMS5100's
	uint8_t guard;                                 // how often it was asked, modulo 16
	uint8_t sense;                                 // where the oscillator is as the frame starts
	uint8_t late;
	uint8_t spare[6];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *tiles, *speech;
	enum Guard guard;
	bool holes;                                    // only every other mirror of 1400 to 1BFF is there
	uint8_t program[0x8000];
	uint8_t ink[0x100][8];                         // the color of each dot of a character
	uint16_t starCount;
	struct Star {
		uint16_t x;
		uint8_t y;
	} star[STARS];
} hw;
static struct Arc2650Bus bus, soundBus, speechBus;
static struct ArcStream noises, words;

// --- The sounds ---

enum { HALF_TURN = STEP_HERTZ / 2 };

static void levelSet(void) {
	int32_t sum = (board.level - 128) * 256 * 15 / 100 + (board.bits - 8) * 4096 / 5;
	for (unsigned i = 0; i < TONES; i++) {
		int32_t const loud = i < 2 ? 4915 : board.quieter ? 1229 : 2458;
		sum += !board.tone[i].on || !board.tone[i].hertz ? 0 : board.tone[i].high ? loud : -loud;
	}
	arcDacLevels(&board.dac, (int16_t) sum, (int16_t) sum);
}

static void noisesTo(int64_t step) {
	while (board.dac.at < step) {
		int64_t next = step;
		int64_t const from = board.dac.at;
		for (unsigned i = 0; i < TONES; i++) {
			const struct Tone* const t = &board.tone[i];
			int64_t const turns = t->on && t->hertz ? from + t->left / t->hertz : step;
			next = turns < next ? turns : next;
		}
		arcDacTo(&board.dac, STEPS_SAMPLE, next, &noises);
		for (unsigned i = 0; i < TONES; i++) {
			struct Tone* const t = &board.tone[i];
			if (t->on && t->hertz) {
				t->left -= (int32_t) (next - from) * t->hertz;
				if (next < step && t->left < t->hertz) {
					t->left += HALF_TURN, t->high ^= 1;
				}
			}
		}
		levelSet();
	}
}

static int64_t soundStep(void) {
	return arcCycles(&board.stepClock, arcTicks(&board.slowClock, board.sound.clock));
}

static void toneSet(struct Tone* t, bool on, uint16_t hertz) {
	if (t->on != on || t->hertz != hertz) {        // it begins anew
		t->on = on, t->hertz = hertz, t->left = 0, t->high = 1;
	}
}

static uint8_t soundRead(uint16_t at) {
	return at == 0x1800 ? board.command : 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at < 0x1840 || at > 0x1887 || (at > 0x1840 && at < 0x1880)) {
		return;
	}
	noisesTo(soundStep());
	if (at == 0x1840) {
		board.level = data;
		toneSet(&board.tone[2], board.tone[2].on, (uint16_t) (data * 4));
	} else if (at < 0x1884) {
		unsigned const bit = at & 3;
		board.bits = (uint8_t) ((board.bits & ~(1u << bit)) | (data >> 7 & 1u) << bit);
	} else if (at == 0x1885) {
		board.quieter = data & 1;
	} else {
		struct Tone* const t = &board.tone[at == 0x1884 ? 2 : at & 1];
		toneSet(t, data & 1, t->hertz);
	}
	levelSet();
}

// Both slow 2650s' sense inputs are at an oscillator of 380 Hz
static bool senseAt(int64_t clock) {
	uint64_t const ticks = arcTicks(&board.slowClock, clock);
	return (board.sense * (uint64_t) TICKS_FRAME + ticks * SENSE_TURNS) / (5 * (uint64_t) TICKS_FRAME) & 1;
}

static bool soundSense(void) {
	return senseAt(board.sound.clock);
}

static void soundAcknowledge(void) {
	board.sound.irq = 0;
}

// --- The speech ---

static unsigned speechBit(void) {
	board.speaks &= SPEECH * 8 - 1;
	unsigned const bit = hw.speech[board.speaks >> 3] >> (board.speaks & 7) & 1;
	board.speaks++;
	return bit;
}

static struct Tms5110Wiring const wiring = { .kind = TI_5100, .bit = speechBit };

static void wordsTo(uint64_t ticks) {
	tms5110To(&board.voice, &wiring, arcCycles(&board.wordClock, ticks), &words);
}

static uint8_t speechRead(uint16_t at) {
	if (at != 0x1D80) {
		return 0;
	}
	wordsTo(arcTicks(&board.slowClock, board.speech.clock));
	return (uint8_t) ((~tms5110Read(&board.voice) & 1) << 7 | (board.command & 0x7F));
}

static void speechWrite(uint16_t at, uint8_t data) {
	uint8_t const low = !(data & 0x80);
	if (at == 0x1D00 || at == 0x1D40) {
		wordsTo(arcTicks(&board.slowClock, board.speech.clock));
		board.speaks = at == 0x1D00 ? (board.speaks & 0xF800) | (uint32_t) data << 3 : (board.speaks & 0x07FF) | (uint32_t) data << 11;
	} else if (at >= 0x1DDC && at < 0x1DE0) {
		wordsTo(arcTicks(&board.slowClock, board.speech.clock));
		if (at < 0x1DDF) {
			board.lines[at & 3] = low;
		}
		uint8_t const orders = (uint8_t) (board.lines[1] << 1 | board.lines[2] << 2 | board.lines[1] << 3);
		tms5110Write(&board.voice, &wiring, orders, at == 0x1DDF ? low : board.voice.strobe);
	}
}

static bool speechSense(void) {
	return senseAt(board.speech.clock);
}

static void othersTo(uint64_t ticks) {
	int64_t const clocks = arcCycles(&board.slowClock, ticks);
	arc2650Run(&board.sound, &soundBus, clocks);
	arc2650Run(&board.speech, &speechBus, clocks);
}

// --- The main bus ---

static uint8_t* character(uint16_t at) {           // at 1500, 1600 and 1700: the three planes of the characters in RAM, the highest bit last
	return &board.characters[(3 - (at >> 8 & 3)) * PLANE | 0x400 | (unsigned) board.page << 8 | (at & 0xFF)];
}

static uint8_t guarded(uint16_t at) {
	switch (hw.guard) {
	case SUPERBIK:
		if (at == 0x73F1 || at == 0x73F2) {
			board.guard = (board.guard + 1) & 15;
			return board.guard == 2 ? 0 : 0xFF;
		}
		break;
	case HERO:                                     // (what it wants to see: 73F0 with the lowest and the highest bit gone is to be 73F2)
		switch (at) {
		case 0x73F0: case 0x73FE: return 0xFF;
		case 0x73F1: case 0x73F9: return 0;
		case 0x73F2: return 0x7E;
		}
		break;
	case HUNCHOLY:
		if (at == 0x6FF1) {
			return 0;
		} else if (at == 0x6FF2) {
			board.guard = (board.guard + 1) & 15;
			return board.guard == 1 ? 0 : 0xFF;
		}
		break;
	default: break;
	}
	return hw.program[at & 0x7FFF];
}

static uint8_t readOther(uint16_t at) {
	unsigned const page = at >> 8 & 0x1F;
	if (page < 0x14) {
		return at < PROGRAM ? guarded(at) : 0;
	} else if (page > 0x17 || (hw.holes && at & 0x2000)) {
		return 0;
	} else if (page == 0x14) {                     // (here with the flag set: the shots are plain memory)
		return board.pens[at & 15];
	}
	return board.second ? *character(at) : s2636Read(&board.chip[3 - (page & 3)], (uint8_t) at);
}

static void writeOther(uint16_t at, uint8_t data) {
	unsigned const page = at >> 8 & 0x1F;
	if (page < 0x14 || page > 0x17 || (hw.holes && at & 0x2000)) {
		return;
	} else if (page == 0x14) {
		board.pens[at & 15] = data;
	} else if (board.second) {
		*character(at) = data;
	} else {
		s2636Write(&board.chip[3 - (page & 3)], (uint8_t) at, data);
	}
}

static void flag(bool on) {
	board.second = on;
	for (unsigned mirror = 0; mirror < 0x8000; mirror += 0x2000) {
		bool const there = !hw.holes || !(mirror & 0x2000);
		uint8_t *const shots = there && !on ? board.shots : NULL, *const map = !there ? NULL : on ? board.text : board.colors;
		arc2650Map(&bus, (uint16_t) (mirror + 0x1400), (uint16_t) (mirror + 0x14FF), shots, shots);
		arc2650Map(&bus, (uint16_t) (mirror + 0x1800), (uint16_t) (mirror + 0x1BFF), map, map);
	}
}

static uint8_t in(uint8_t port) {                  // (the address's upper half stays with the characters)
	board.bank = port >> 4 & 3, board.page = port >> 6;
	switch (port & 15) {
	case 0: return (uint8_t) *hw.port[IN0];
	case 2: return (uint8_t) *hw.port[IN1];
	case 3: return (uint8_t) *hw.port[IN2];
	case 4: return (uint8_t) *hw.port[IN3];
	case 6: return (uint8_t) *hw.port[DSW3];
	case 7: return (uint8_t) *hw.port[DSW2];
	default: return 0;
	}
}

static void out(uint8_t port, uint8_t data) {
	(void) port;
	board.moved = (uint8_t) ~data;
}

static uint8_t inOwn(unsigned which) {
	uint8_t const met = board.met;
	if (which == ARC_2650_CONTROL) {
		return met;
	}
	board.met = 0;
	return 0;
}

static void outOwn(unsigned which, uint8_t data) {
	if (which == ARC_2650_DATA) {
		board.effects = data;                      // (bit 0 the stars, 4 and 5 lamps; the others would shade the picture or turn it over: no game does)
	} else if (data != board.command) {
		othersTo(arcTicks(&board.clock, board.cpu.clock));
		board.sound.irq |= (~board.command & data) >> 7;
		board.command = data;
	}
}

static bool sense(void) {                          // the blank
	return arcTicks(&board.clock, board.cpu.clock) < BLANK;
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The picture, and what has met in it ---

enum { SHOT_COLOR = 7 };

static void line(unsigned y, uint8_t* to) {
	static struct S2636Look const look = { -26, -5, 1, WIDTH };
	static uint8_t const starts[4] = { 0xE0, 0xC0, 0, 0x80 };  // (0: all are in ROM)
	uint8_t solid[WIDTH], dots[CHIPS][WIDTH];
	for (unsigned column = 0; column < WIDTH / 8; column++) {
		unsigned const strip = column / 4, from = (y - (strip && strip < 6 ? board.moved : 0u)) & 0xFF, at = from / 8 * COLUMNS + column;
		unsigned const code = board.text[at], color = board.colors[at], start = starts[board.bank];
		const uint8_t* const shape = (start && code >= start ? board.characters : hw.tiles) + code * 8 + (from & 7);
		unsigned const met = color & 0x80 ? 6 : (color & 3) == 3 ? 4 : color & 1 ? 0 : 2;
		for (unsigned x = 0; x < 8; x++) {
			unsigned const dot = (shape[0] << x & 0x80) >> 5 | (shape[PLANE] << x & 0x80) >> 6 | (shape[2 * PLANE] << x & 0x80) >> 7;
			to[column * 8 + x] = hw.ink[color][dot], solid[column * 8 + x] = (dot & met) != 0;
		}
	}
	for (unsigned n = 0; n < CHIPS; n++) {
		s2636Line(&board.chip[n], &look, dots[n]);
	}
	for (int i = 0; board.shots[y] && i < 4; i++) {
		int const x = 248 - board.shots[y] - i;
		if (x >= 0 && x < WIDTH) {
			board.met |= (uint8_t) ((dots[0][x] | dots[1][x] | dots[2][x] ? SHOT_CHIP : 0) | (solid[x] ? SHOT_MAP : 0));
			to[x] = SHOT_COLOR;
		}
	}
	for (unsigned x = 0; x < WIDTH; x++) {
		unsigned const all = dots[0][x] | dots[1][x] | dots[2][x];
		if (all & S2636_SOLID) {
			bool const a = dots[0][x] & S2636_SOLID, b = dots[1][x] & S2636_SOLID, c = dots[2][x] & S2636_SOLID;
			to[x] = (uint8_t) all;
			board.met |= (uint8_t) ((a && b ? CHIPS_01 : 0) | (b && c ? CHIPS_12 : 0) | (a && c ? CHIPS_02 : 0));
			board.met |= (uint8_t) (solid[x] ? (a * 1 + b * 2 + c * 4) * CHIP_MAP : 0);
		}
	}
}

static void show(void) {
	static uint8_t dots[HEIGHT * WIDTH];
	uint32_t colors[16];
	for (unsigned i = 0; i < 16; i++) {
		unsigned const bits = (uint8_t) ~board.pens[i], red = bits & 3, green = bits >> 2 & 7, blue = bits >> 5;
		colors[i] = red * 0x55 << 16 | (green << 5 | green << 2 | green >> 1) << 8 | (blue << 5 | blue << 2 | blue >> 1);
	}
	for (unsigned n = 0; n < CHIPS; n++) {
		s2636Blank(&board.chip[n]);
	}
	for (unsigned y = 0; y < HEIGHT; y++) {
		line(TOP + y, dots + y * WIDTH);
	}
	for (unsigned i = 0; board.effects & 1 && i < hw.starCount; i++) {
		unsigned const x = (hw.star[i].x + board.stars) / 2 % WIDTH, y = hw.star[i].y;
		if (y >= TOP && (y >> 4 ^ x >> 5) & 1 && !dots[(y - TOP) * WIDTH + x]) {
			dots[(y - TOP) * WIDTH + x] = SHOT_COLOR;
		}
	}
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		arcPicture[i] = colors[dots[i] & 15];
	}
}

// --- Loading ---

static void clocks(void) {
	arcClockSet(&board.clock, 1, TICKS_CLOCK);
	arcClockSet(&board.slowClock, 1, TICKS_SLOW);
	arcClockSet(&board.stepClock, STEP_HERTZ, HERTZ);
	arcClockSet(&board.wordClock, SPEECH_HERTZ, HERTZ);
}

static void stateLoaded(void) {
	uint64_t const rests[4] = { board.clock.rest, board.slowClock.rest, board.stepClock.rest, board.wordClock.rest };
	arc2650Loaded(&board.cpu);
	arc2650Loaded(&board.sound);
	arc2650Loaded(&board.speech);
	clocks();
	board.clock.rest = rests[0] % TICKS_CLOCK, board.slowClock.rest = rests[1] % TICKS_SLOW;
	board.stepClock.rest = rests[2] % HERTZ, board.wordClock.rest = rests[3] % HERTZ;
	tms5110Loaded(&board.voice, &wiring);
	arcDacLoaded(&board.dac, STEPS_SAMPLE);
	arcStreamLoaded(&noises);
	arcStreamLoaded(&words);
	for (unsigned i = 0; i < CHIPS; i++) {
		s2636Loaded(&board.chip[i]);
	}
	for (unsigned i = 0; i < TONES; i++) {
		board.tone[i].left = board.tone[i].left < 0 || board.tone[i].left > HALF_TURN ? 0 : board.tone[i].left;
		board.tone[i].on &= 1, board.tone[i].high &= 1;
	}
	board.speaks &= 0x7FFFF, board.stars %= STAR_ROOM, board.bank &= 3, board.page &= 3, board.bits &= 15, board.quieter &= 1, board.guard &= 15, board.late &= 1;
	board.sense %= 10;
	for (unsigned i = 0; i < 3; i++) {
		board.lines[i] &= 1;
	}
	flag(board.second & 1);
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static void starsFind(void) {                      // where a shift register of 18 bits has eight given ones
	uint32_t bits = 0;
	for (unsigned i = 0; i < 256 * STAR_ROOM && hw.starCount < STARS; i++) {
		bits <<= 1;
		bits |= (~bits >> 17 ^ bits >> 5) & 1;
		if ((bits & 0x100FE) == 0xFE) {
			hw.star[hw.starCount++] = (struct Star) { (uint16_t) (i % STAR_ROOM), (uint8_t) (i / STAR_ROOM) };
		}
	}
}

static uint8_t swapped(uint8_t data, unsigned a, unsigned b) {
	return (uint8_t) ((data & ~(1u << a | 1u << b)) | (data >> a & 1u) << b | (data >> b & 1u) << a);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "IN3", "DSW2", "DSW3" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const speaker = arcMemory("speechcpu");
	const struct ArcMemory *const tiles = arcMemory("tiles"), *const speech = arcMemory("speechdata"), *const proms = arcMemory("proms");
	const char* const init = arcGame.set->init;
	memset(&hw, 0, sizeof(hw));
	hw.guard = !strcmp(init, "superbik") ? SUPERBIK : !strcmp(init, "hero") ? HERO : !strcmp(init, "huncholy") ? HUNCHOLY : UNGUARDED;
	hw.holes = !strcmp(init, "raiders");
	bool const otherWires = !strcmp(init, "hunchbaka");
	if (!program || program->size < PROGRAM || !sound || sound->size < 0x1000 || !speaker || speaker->size < 0x800 || !tiles || tiles->size < CHARACTERS
			|| !speech || speech->size < SPEECH || !proms || proms->size < 0x800 || (*init && !hw.guard && !hw.holes && !otherWires)) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < PROGRAM; i++) {       // two data lines of some boards are swapped
		hw.program[i] = hw.holes ? swapped(program->data[i], 1, 6) : otherWires ? swapped(program->data[i], 2, 5) : program->data[i];
	}
	for (unsigned color = 0; color < 0x100; color++) {
		for (unsigned i = 0; i < 8; i++) {
			hw.ink[color][i] = swapped(proms->data[i << 8 | color] & 7, 0, 2);
		}
	}
	hw.tiles = tiles->data, hw.speech = speech->data;
	starsFind();

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.inOwn = inOwn, bus.outOwn = outOwn;
	bus.sense = sense, bus.flag = flag, bus.acknowledge = acknowledge;
	for (unsigned at = 0; at < 0x8000; at += 0x2000) {
		arc2650Map(&bus, (uint16_t) at, (uint16_t) (at + 0x13FF), hw.program + at, NULL);
		arc2650Map(&bus, (uint16_t) (at + 0x1C00), (uint16_t) (at + 0x1FFF), board.ram, board.ram);
	}
	if (hw.guard) {
		unsigned const at = hw.guard == HUNCHOLY ? 0x6F00 : 0x7300;
		arc2650Map(&bus, (uint16_t) at, (uint16_t) (at + 0xFF), NULL, NULL);
	}
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.sense = soundSense, soundBus.acknowledge = soundAcknowledge;
	arc2650Map(&soundBus, 0x0000, 0x0FFF, sound->data, NULL);
	arc2650Map(&soundBus, 0x1000, 0x10FF, board.soundRam, board.soundRam);
	memset(&speechBus, 0, sizeof(speechBus));
	speechBus.readOther = speechRead, speechBus.writeOther = speechWrite, speechBus.sense = speechSense;
	arc2650Map(&speechBus, 0x0000, 0x07FF, speaker->data, NULL);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = SAMPLES * FRAMES;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0x1C00 };
	arcWatched[1] = (struct ArcWork) { board.text, MAP, 0x1800 };
	arcWatched[2] = (struct ArcWork) { board.colors, MAP, 0x1800 };
	arcWatched[3] = (struct ArcWork) { board.shots, sizeof(board.shots), 0x1400 };
	arcWatched[4] = (struct ArcWork) { board.characters, CHARACTERS, 0x1500 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noises);
	arcStreamPart(&words);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocks();
	arc2650Power(&board.cpu);
	arc2650Power(&board.sound);
	arc2650Power(&board.speech);
	board.cpu.vector = board.sound.vector = 3;
	tms5110Power(&board.voice);
	arcDacPower(&board.dac);
	for (unsigned i = 0; i < CHIPS; i++) {
		s2636Power(&board.chip[i]);
	}
	for (unsigned i = 0; i < CHARACTERS; i++) {    // (a title is drawn before the characters it needs are there: they aren't empty then)
		board.characters[i] = i & 0x400 ? 0xFF : 0;
	}
	board.tone[0].hertz = 600, board.tone[1].hertz = 150;
	arcStreamSet(&noises, arcOutput.soundRate, arcOutput.soundRate, 1.0);
	arcStreamSet(&words, SPEECH_HERTZ, arcOutput.soundRate, 0.30);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
	flag(false);
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	if (!board.late) {
		board.cpu.irq = 1;
		board.stars = (uint16_t) ((board.stars + 1) % STAR_ROOM);
	}
	board.late = 0;
	arc2650Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	othersTo(TICKS_FRAME);
	show();
	noisesTo(arcCycles(&board.stepClock, TICKS_FRAME));
	wordsTo(TICKS_FRAME);
	memset(sums, 0, 2 * SAMPLES * sizeof(sums[0]));
	arcStreamMix(&noises, sums, SAMPLES);
	arcStreamMix(&words, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);
	arcDacFrame(&board.dac, arcClockFrame(&board.stepClock, TICKS_FRAME));
	tms5110Frame(&board.voice, arcClockFrame(&board.wordClock, TICKS_FRAME));
	arc2650Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	int64_t const clocks = arcClockFrame(&board.slowClock, TICKS_FRAME);
	arc2650Frame(&board.sound, clocks);
	arc2650Frame(&board.speech, clocks);
	board.sense = (uint8_t) ((board.sense + SENSE_TURNS) % 10);
}

static void mode(void) {
}

const struct ArcBoard cvsBoard = { "Century's convertible system", load, unload, power, frame, mode };
