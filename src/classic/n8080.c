/* Copyright (c) Pierpaolo Prazzoli
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nintendo/n8080.cpp and n8080_a.cpp (BSD-3-Clause). */

// Nintendo's boards of 1979 and 1980 with an 8080: a picture of single dots, colored by their place, and helifire's sky and sea behind it. Each has a
// sound board with an 8035 and an SN76477, helifire's one a converter whose volume it lets rise and fall.

#include "blank.h"
#include "n8080.h"
#include "../cpu8048.h"
#include "../cpu8080.h"
#include "../dac.h"
#include "../sn76477.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

enum {
	DOTS = 320, WIDTH = 256, TOP = 16, HEIGHT = 224, BLANK = TOP + HEIGHT, MIDDLE = 128, SOUNDS = 792, VIDEO = 0x4000, COLOR_RAM = 0x2000,
	FIRST_ENTRY = 0xCF, SECOND_ENTRY = 0xD7, SOUND_PULSES = 15, DAC_TICKS = 80, MONOS = 3, STARS = 63, SKY = 8,
	CANNON = 550 * 68 * 10,                                // microseconds
};
#define NEVER INT64_MAX
enum Kind { SPACEFEV, SHERIFF, HELIFIRE };
#define FOR_ATTACK 200.0                                   // a second by the times that the converter's volume takes to rise and to fall
#define FOR_DECAY 6.25

static struct {
	struct Arc8080 cpu;
	struct Arc8048 sound;
	struct ArcClock clock, soundClock, stepClock;
	struct Sn76477 noise;
	struct ArcDac dac;
	double volume;                                         // helifire's converter's
	int64_t volumeAt;
	int64_t mono[MONOS];                                   // when each of the sound board's three times is over, and
	int64_t monoFrom;                                      // when the last began
	int64_t tick;                                          // of a millisecond
	int64_t cannon;
	uint32_t frames, sky, line;                            // helifire's sky scrolls by lines, and its steps change with every second time round
	uint16_t pins, shift;
	uint8_t video[VIDEO], colors[COLOR_RAM];
	uint8_t shiftBy, mode, color, flip, red, cannonRed, flash, before;
	uint8_t rises, level, late;
	uint8_t pens;                                          // helifire's eight colors: what its flashing made of them
	uint8_t spare[4];
} board;
static struct {
	enum Kind kind;
	const uint8_t *rom, *prom;
	uint32_t ticks, lines, frame;                          // the dots of a second, and of a picture
	const uint32_t *in[4], *video, *pots[2];
	struct Sn76477Rates rates;
	uint8_t series[STARS];
	uint32_t back[0x400];
} hw;
static struct Arc8080Bus bus;
static struct Arc8048Bus soundBus;
static struct ArcStream noise, tones;

static uint64_t ticksNow(void) {
	return arcTicks(&board.clock, board.cpu.clock);
}

// --- The picture: as it is at the blank ---

static uint32_t pure(unsigned color) {
	return (color & 1 ? 0xFF0000u : 0) | (color & 2 ? 0x00FF00u : 0) | (color & 4 ? 0x0000FFu : 0);
}

static unsigned spacefevColor(unsigned column) {
	static const uint8_t saucer[6] = { 1, 2, 7, 3, 5, 6 };
	unsigned color = column == 6 ? board.cannonRed ? 1 : 7 : column == 0x1B ? saucer[board.frames / 32 % 6] : 0;
	if (*hw.video) {                                       // (a monitor without colors)
		return 7;
	} else if (board.red) {
		return 1;
	}
	for (unsigned i = color + 1; i < 8; i++) {
		color = hw.prom[column] >> i & 1 ? color : i;
	}
	return color;
}

static unsigned sheriffColor(unsigned column, unsigned y) {
	uint8_t const color = hw.prom[(y >> 3) << 5 | column];
	return board.mode == 3 ? 7 : board.mode == 2 || (board.mode == 1 && !(color & 8)) ? board.color ^ 7u : color & 7u;
}

static void nextLine(void) {
	board.line = (board.line + 1) % (board.sky % 4 == 2 ? 256 : board.flip ? 255 : 257);
	board.sky += board.line == 128;
}

static void skyDraw(uint32_t* to, unsigned line) {         // the sea's and the sky's colors are a capacitor's that empties along each line
	static const uint8_t waves[8] = { 0, 1, 2, 2, 2, 1, 0, 0 };
	unsigned const level = 120u + waves[line & 7], sun = *hw.pots[0], sea = *hw.pots[1];
	unsigned star = WIDTH;
	if ((line & 7) == 4 || (line & 7) == 5) {
		uint8_t const s = hw.series[320 * (line & 7 & 1 ? line - 1 : line) % STARS];
		star = (line & 1 ? 0 : 0x80) + ((s & 1u) << 6 | (s & 2u) << 4 | (s & 4u) << 2 | (s & 8u));
	}
	for (unsigned x = 0; x < WIDTH; x++) {
		unsigned const pen = x < level ? sea + x : 0x200 + sun + x - level;
		to[x] = hw.back[pen & 0x3FF];
	}
	if (star < WIDTH && star >= level) {                   // (the sea covers them; MAME sets a bit of the color's number, which is eight above the place in this table)
		to[star] = hw.back[(((0x200 + sun + star - level + SKY) | 0x100) - SKY) & 0x3FF];
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	uint32_t const line = board.line, sky = board.sky;
	for (unsigned y = 0; y < BLANK; y++) {
		unsigned const from = board.flip ? 255 - y : y;
		const uint8_t* const row = board.video + (hw.kind == HELIFIRE && board.flip ? 0x1FE0 - 32 * y : 32 * from);
		uint32_t* const to = y >= TOP ? arcPicture + (y - TOP) * WIDTH : NULL;
		if (hw.kind == HELIFIRE) {
			if (to) {
				skyDraw(to, board.line);
			}
			nextLine();
		}
		for (unsigned column = 0; column < 32 && to; column++) {
			unsigned const at = board.flip ? 31 - column : column;
			uint8_t const bits = row[at];
			unsigned const color = hw.kind == SPACEFEV ? spacefevColor(at) : hw.kind == SHERIFF ? sheriffColor(at, from) : 0;
			uint32_t light = pure(color);
			if (hw.kind == HELIFIRE) {
				if (!bits) {
					continue;
				}
				unsigned const own = board.colors[(size_t) (row - board.video) + at] & 7;
				unsigned const green = (own >> 1 | (board.pens & 1 && own & 4)) & 1, red = (own | (board.pens & 2 && green)) & 1;
				light = pure(red | green << 1 | (own & 4));
			}
			for (unsigned x = 0; x < 8; x++) {
				bool const dot = bits >> (board.flip ? 7 - x : x) & 1;
				if (dot || hw.kind != HELIFIRE) {
					to[8 * column + x] = dot ? light : 0;
				}
			}
		}
	}
	board.line = line, board.sky = sky;
}

static void visible(void) {                                // helifire's, as its picture begins
	uint32_t const number = board.frames - 1;
	board.pens = board.flash ? (hw.series[(number >> 1) % STARS] >> 5 & 1) | (number >> 2 & 1) << 1 : 0;
	for (unsigned i = 0; i < 256; i++) {
		nextLine();
	}
}

// --- The sound board ---

static bool runs(unsigned mono) {
	return board.mono[mono] != NEVER;
}

static double beside(double one, double other) {           // two resistors
	return 1 / (1 / one + 1 / other);
}

static void noiseSet(int64_t at) {                         // what the times that run make of the chip's parts
	struct Sn76477Parts p = { .noise = 36e3, .filterCap = 1e-9, .envelopeCap = 1e-6, .attack = 20e3, .amplitude = 150e3, .feedback = 47e3, .vcoCap = 1e-9, .slfCap = 47e-9,
		.oneShotCap = 47e-9 };
	if (hw.kind == SPACEFEV) {
		p.filter = 150e3, p.slf = 1e6, p.oneShot = 820e3;
		p.decay = runs(0) ? 1e6 : beside(150e3, 1e6), p.vco = runs(1) ? 1.5e6 : beside(620e3, 1.5e6);
		p.vcoVolts = runs(2) ? 5 * (1 - exp(-(double) (at - board.monoFrom) / hw.ticks / 0.22)) : 0;
		board.noise.vcoBySlf = runs(1), board.noise.mixer = runs(0) ? 2 : 0;
		sn76477Off(&board.noise, !runs(0) && !runs(1) && !runs(2));
	} else {
		p.filter = 100e3, p.decay = 620e3, p.slf = 1.5e6, p.oneShot = 560e3, p.vco = 1.5e6;
		p.vcoVolts = runs(1) ? 5 : 0;
		board.noise.vcoBySlf = runs(0), board.noise.mixer = runs(0) ? 0 : 2;
		sn76477Off(&board.noise, !runs(0) && !runs(1));
	}
	sn76477Rates(&hw.rates, &p);
}

static void noiseTo(int64_t ticks) {
	for (;;) {
		unsigned first = MONOS;
		int64_t at = hw.kind == SPACEFEV && runs(2) ? board.tick : NEVER;
		for (unsigned i = 0; i < MONOS; i++) {
			if (board.mono[i] < at) {
				first = i, at = board.mono[i];
			}
		}
		if (at > ticks) {
			break;
		}
		sn76477To(&board.noise, &hw.rates, arcCycles(&board.stepClock, (uint64_t) at), &noise);
		if (first < MONOS) {
			board.mono[first] = NEVER;
		} else {
			board.tick += hw.ticks / 1000;
		}
		noiseSet(at);
	}
	sn76477To(&board.noise, &hw.rates, arcCycles(&board.stepClock, (uint64_t) ticks), &noise);
	while (board.tick <= ticks) {
		board.tick += hw.ticks / 1000;
	}
}

static void volumeMoves(int64_t at) {
	double const time = (double) (at - board.volumeAt) / hw.ticks;
	board.volume = board.rises ? 1 - (1 - board.volume) * exp(-time * FOR_ATTACK) : board.volume * exp(-time * FOR_DECAY);
	board.volumeAt = at;
}

static void levelSet(void) {
	int16_t const level = (int16_t) ((board.level / 128.0 - 1) * board.volume * INT16_MAX);  // (this one goes below the middle too)
	arcDacLevels(&board.dac, level, level);
}

static void converterTo(int64_t ticks) {
	while (board.tick <= ticks) {
		arcDacTo(&board.dac, DAC_TICKS, board.tick, &tones);
		volumeMoves(board.tick);
		levelSet();
		board.tick += hw.ticks / 1000;
	}
	arcDacTo(&board.dac, DAC_TICKS, ticks, &tones);
}

static int64_t soundNow(void) {
	return (int64_t) arcTicks(&board.soundClock, board.sound.clock);
}

static void soundOut(unsigned port, uint8_t data) {
	int64_t const at = soundNow();
	if (hw.kind != HELIFIRE) {
		if (port == 2) {
			int16_t const level = data & 0x80 ? INT16_MAX : 0;
			arcDacTo(&board.dac, DAC_TICKS, at, &tones);
			arcDacLevels(&board.dac, level, level);
		}
	} else if (port == 1) {
		converterTo(at);
		board.level = data;
		levelSet();
	} else if (port == 2) {
		converterTo(at);
		board.rises = data >> 7, board.volumeAt = at;
	}
}

static uint8_t pin(unsigned n, unsigned to) {
	return (uint8_t) ((board.pins >> n & 1) << to);
}

static uint8_t soundIn(unsigned port) {
	if (hw.kind == HELIFIRE) {
		return port == 2 ? pin(12, 4) : 0xFF;
	}
	return port == 1 ? pin(1, 7) | pin(2, 6) | pin(3, 5) | pin(5, 4) | pin(8, 3) | pin(9, 2) | pin(10, 1) | pin(11, 0) : 0xFF;
}

static uint8_t soundRead(uint8_t at) {
	(void) at;
	return hw.kind == HELIFIRE ? pin(1, 3) | pin(9, 2) | pin(8, 1) | pin(7, 0) : 0xFF;
}

static bool soundTest(unsigned n) {
	return hw.kind == HELIFIRE ? pin(n ? 4 : 3, 0) : pin(n ? 12 : 7, 0);
}

static void soundTo(int64_t ticks) {
	arc8048Run(&board.sound, &soundBus, arcCycles(&board.soundClock, (uint64_t) ticks));
}

static void monoStart(unsigned which, int64_t microseconds, int64_t now) {
	board.mono[which] = now + microseconds * (hw.ticks / 1000) / 1000;
	board.monoFrom = which == 2 ? now : board.monoFrom;
}

static void pinsSet(uint16_t to, int64_t now) {
	uint16_t const falls = board.pins & ~to;
	soundTo(now);
	if (hw.kind == HELIFIRE) {
		board.pins = to;
		board.sound.irq = !(to >> 6 & 1);
		return;
	}
	noiseTo(now);
	board.pins = to;
	if (hw.kind == SPACEFEV) {
		if (falls & 1 << 3) {
			board.mono[1] = NEVER;
		}
		if (falls & (1 << 3 | 1 << 6)) {
			board.mono[2] = NEVER;
			noiseSet(now);
		}
		if (falls & 1 << 3) {
			monoStart(0, 550 * 36 * 100, now);
		}
		if (falls & 1 << 6) {
			monoStart(1, 550 * 22 * 33, now);
		}
		if (falls & 1 << 4) {
			monoStart(2, 550 * 22 * 33, now);
		}
	} else {
		if (falls & 1 << 6) {
			board.mono[1] = NEVER;
			noiseSet(now);
			monoStart(0, 550 * 33 * 33, now);
		}
		if (falls & 1 << 4) {
			monoStart(1, 550 * 33 * 33, now);
		}
	}
	noiseSet(now);
	board.sound.irq = (to & (1 << 2 | 1 << 3 | 1 << 5)) != (1 << 2 | 1 << 3 | 1 << 5);
}

static void soundWrite(unsigned which, uint8_t data) {
	static const uint8_t places[2][6] = { { 7, 5, 6, 3, 4, 1 }, { 8, 9, 10, 11, 2, 12 } };
	int64_t const now = (int64_t) ticksNow();
	uint16_t pins = board.pins;
	for (unsigned i = 0; i < 6; i++) {
		uint16_t const bit = (uint16_t) (1 << places[which][i]);
		pins = (uint16_t) (data >> i & 1 ? pins & ~bit : pins | bit);
	}
	if (hw.kind == SPACEFEV && !which) {
		if (data & ~board.before & 0x10) {
			board.cannonRed = 1, board.cannon = now + (int64_t) CANNON * (hw.ticks / 1000) / 1000;
		}
		board.red = data >> 3 & 1, board.before = data;
	} else if (hw.kind == SPACEFEV) {
		board.flip = data >> 5 & 1;
	} else if (hw.kind == HELIFIRE && which) {
		board.flash = data >> 5 & 1;
	}
	pinsSet(pins, now);
}

// --- The 8080 ---

static uint8_t portIn(uint8_t port) {
	switch (port & 7) {
	case 0: return (uint8_t) *hw.in[0];
	case 1: return (uint8_t) *hw.in[1];
	case 2: return (uint8_t) *hw.in[2];
	case 3: return (uint8_t) (board.shift >> (8 - board.shiftBy));
	case 4: return (uint8_t) *hw.in[3];
	default: return 0;
	}
}

static void portOut(uint8_t port, uint8_t data) {
	switch (port & 7) {
	case 2: board.shiftBy = data & 7; break;
	case 3: board.shift = (uint16_t) (board.shift >> 8 | data << 8); break;
	case 4: case 5: soundWrite(port & 1, data); break;
	case 6: board.mode = data >> 3 & 3, board.color = data & 7, board.flip = data >> 5 & 1; break;
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

static void ask(uint8_t entry) {                           // (only while its program lets interrupts through: else there is none)
	board.cpu.irq = board.cpu.enabled, board.cpu.vector = entry;
}

// --- The board ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) 2 * arcCpuPercent, 5 * 100);
	arcClockRate(&board.soundClock, hw.kind == HELIFIRE ? 5000000 : 6000000, (uint64_t) hw.ticks * SOUND_PULSES);
	arcClockRate(&board.stepClock, SN76477_HERTZ, hw.ticks);
}

static void stateLoaded(void) {
	clocksSet();
	arc8080Loaded(&board.cpu);
	arc8048Loaded(&board.sound);
	sn76477Loaded(&board.noise);
	arcDacLoaded(&board.dac, DAC_TICKS);
	arcStreamLoaded(&noise);
	arcStreamLoaded(&tones);
	board.tick = board.tick < 0 || board.tick > hw.ticks ? 0 : board.tick;
	board.volume = board.volume >= 0 && board.volume <= 1 ? board.volume : 1;
	board.flip &= 1, board.shiftBy &= 7, board.color &= 7, board.pens &= 3, board.line %= 257;
	if (hw.kind != HELIFIRE) {
		noiseSet(board.monoFrom);
	}
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[4] = { "IN0", "IN1", "IN2", "IN3" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const prom = arcMemory("proms"), *const sound = arcMemory("soundboard:cpu");
	const char* const machine = arcGame.set->machine;
	memset(&hw, 0, sizeof(hw));
	hw.kind = !strcmp(machine, "helifire") ? HELIFIRE : !strcmp(machine, "spacefev") ? SPACEFEV : SHERIFF;
	if (!program || program->size < 0x4000 || !sound || sound->size < 0x400 || (hw.kind != HELIFIRE && (!prom || prom->size < (hw.kind == SPACEFEV ? 0x20u : 0x400u)))) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	bool const later = !strcmp(machine, "westgun2");
	hw.ticks = later ? 19968000 / 4 : 20160000 / 4, hw.lines = later ? 262 : 256, hw.frame = hw.lines * DOTS;
	hw.rom = program->data, hw.prom = prom ? prom->data : NULL;
	for (unsigned i = 0; i < 4; i++) {
		hw.in[i] = arcPort(tags[i]);
	}
	hw.video = arcPort("VIDEO"), hw.pots[0] = arcPort("POT0"), hw.pots[1] = arcPort("POT1");
	for (unsigned i = 0; i < 0x100; i++) {
		uint32_t const level = (uint32_t) (0xFF * exp(-3.0 * i / 255));
		hw.back[i] = level, hw.back[0x100 + i] = 0xC000 | level, hw.back[0x200 + i] = level << 16, hw.back[0x300 + i] = level << 16 | 0xC000;
	}
	uint8_t bits = 0;
	for (unsigned i = 0; i < STARS; i++) {
		bits = (uint8_t) (bits << 1 | ((bits >> 6 ^ bits >> 7 ^ 1) & 1));
		hw.series[i] = bits;
	}

	memset(&bus, 0, sizeof(bus));
	bus.in = portIn, bus.out = portOut, bus.acknowledge = taken;
	for (unsigned half = 0; half < (hw.kind == HELIFIRE ? 1u : 2u); half++) {
		uint16_t const at = (uint16_t) (half << 15);
		arc8080Map(&bus, at, at + 0x3FFF, hw.rom, NULL);
		arc8080Map(&bus, at + 0x4000, at + 0x7FFF, board.video, board.video);
	}
	if (hw.kind == HELIFIRE) {
		arc8080Map(&bus, 0xC000, 0xDFFF, board.colors, board.colors);
	}
	soundBus = (struct Arc8048Bus) { .program = sound->data, .lines = 0x3FF, .ram = 0x3F, .in = soundIn, .out = soundOut, .read = soundRead, .test = soundTest };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) hw.ticks / hw.frame, arcOutput.soundRate = SOUNDS * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.video, VIDEO, 0x4000 };
	arcWatched[1] = (struct ArcWork) { board.colors, COLOR_RAM, 0xC000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noise);
	arcStreamPart(&tones);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcClockSet(&board.clock, (uint64_t) 2 * arcCpuPercent, 5 * 100);
	arcClockSet(&board.soundClock, hw.kind == HELIFIRE ? 5000000 : 6000000, (uint64_t) hw.ticks * SOUND_PULSES);
	arcClockSet(&board.stepClock, SN76477_HERTZ, hw.ticks);
	arc8080Power(&board.cpu);
	arc8048Power(&board.sound);
	sn76477Power(&board.noise);
	arcDacPower(&board.dac);
	arcStreamSet(&noise, (double) SN76477_HERTZ / SN76477_STEPS, arcOutput.soundRate, 0.35);
	arcStreamSet(&tones, (double) hw.ticks / DAC_TICKS, arcOutput.soundRate, 0.15);
	board.noise.shape = 1;
	sn76477Off(&board.noise, true);
	for (unsigned i = 0; i < MONOS; i++) {
		board.mono[i] = NEVER;
	}
	board.volume = 1, board.tick = hw.ticks / 1000, board.cannon = NEVER, board.late = arcMameLike;
	soundWrite(0, 0);
	soundWrite(1, 0);
	board.cannonRed = 0;
}

static void runTo(int64_t ticks) {
	if (board.cannon <= ticks) {                           // (the picture is only looked at when it is over)
		board.cannonRed = 0, board.cannon = NEVER;
	}
	arc8080Run(&board.cpu, &bus, ticks == hw.frame ? blankCycles(&board.clock, hw.frame, hw.ticks) : arcCycles(&board.clock, (uint64_t) ticks));
	soundTo(ticks);
}

static void earlier(int64_t* at) {
	*at -= *at == NEVER ? 0 : hw.frame;
}

static void frame(void) {
	static int32_t sums[2 * SOUNDS];
	clocksSet();
	board.frames++;
	if (!board.late) {
		ask(SECOND_ENTRY);
	}
	bool const first = board.late;                         // (MAME's first blank has no end either)
	board.late = 0;
	if (hw.kind == HELIFIRE) {
		runTo((int64_t) (hw.lines - HEIGHT) * DOTS);
		if (!first) {
			visible();
		}
	}
	runTo((int64_t) (hw.lines - BLANK + MIDDLE) * DOTS);
	ask(FIRST_ENTRY);
	runTo(hw.frame);
	show();

	memset(sums, 0, sizeof(sums));
	if (hw.kind == HELIFIRE) {
		converterTo(hw.frame);
	} else {
		noiseTo(hw.frame);
		arcStreamMix(&noise, sums, SOUNDS);
		sn76477Frame(&board.noise, arcClockFrame(&board.stepClock, hw.frame));
		arcDacTo(&board.dac, DAC_TICKS, hw.frame, &tones);
	}
	arcStreamMix(&tones, sums, SOUNDS);
	arcDacFrame(&board.dac, hw.frame);
	arcSoundFinish(sums, SOUNDS);
	for (unsigned i = 0; i < MONOS; i++) {
		earlier(&board.mono[i]);
	}
	earlier(&board.cannon);
	board.monoFrom -= hw.frame, board.volumeAt -= hw.frame, board.tick -= hw.frame;
	arc8048Frame(&board.sound, arcClockFrame(&board.soundClock, hw.frame));
	arc8080Frame(&board.cpu, arcClockFrame(&board.clock, hw.frame));
}

static void mode(void) {
}

const struct ArcBoard n8080Board = { "Nintendo's boards of 1979 with an 8080", load, unload, power, frame, mode };
