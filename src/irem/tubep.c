/* Copyright (c) Jarek Burczynski
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * After MAME's nichibutsu/tubep.cpp and nichibutsu/tubep_v.cpp (GPL-2.0-or-later). */

// Nichibutsu's boards of 1984 with four processors: two Z80s, one with a sound board of three AY-3-8910s, and an NSC8105 that feeds a circuit which draws
// sprites, shrunk by tables in ROMs, dot by dot into one of two pictures while the screen has the other. One board has a tube behind them, whose
// brightness comes from ROMs, and the other a road and an MSM5205.

#include "tubep.h"
#include "../cpu6801.h"
#include "../dac.h"
#include "../msm5205.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 19968000, CPU_HERTZ = 4000000, SOUND_HERTZ = HERTZ / 8, PAINTER_HERTZ = 6000000 / 4,  // three crystals: 19.968, 16 and 6 MHz
	LINE = 320 * 4, LINES = 264, TICKS_FRAME = LINE * LINES, BLANK = 240, TOP = 16,
	STEP_TICKS = 16 * PSG_CLOCKS, STEPS = 4, CHIPS = 3,
	VOICE_TICKS = HERTZ / 384000, CAPTURE = 6 * VOICE_TICKS,  // the MSM5205's clock, and how long after VCK's fall a level comes
	WIDTH = 256, HEIGHT = 224, RAM = 0x800, LOOKS = 0x400, NONE = 15,
	SHADES = 64, TUBE_COLORS = 32 + 256 * SHADES,
};
#define NEVER INT64_MAX
enum { SPRITE_CELLS = 0x10000, SPRITE_ROWS = 0x12000, SPRITE_PLACES = 0x14000, SPRITE_ROMS = 0x18000 };  // where each kind is in the sprites' ROMs
enum { OUT_TURNED = 0x20, OUT_GROUND = 0x40, OUT_COLORS = 0x80 };  // the first Z80's latch
enum Port { P1, P2, SYSTEM, DSW1, DSW2, DSW3, PORTS };

static struct {
	struct ArcZ80 cpu, second, sound;
	struct Arc6801 painter;
	struct ArcClock clock, secondClock, soundClock, painterClock, stepClock;
	struct Psg psg[CHIPS];
	int64_t ready;                   // when the drawing circuit has finished, in ticks
	int64_t edge, capture;           // the MSM5205's next change of VCK, and its next level
	struct ArcDac dac;
	struct Msm5205 voice;
	uint8_t work[RAM], secondWork[RAM], soundWork[RAM], letters[RAM], ground[RAM], looks[LOOKS];
	uint8_t shared[RAM], orders[RAM];  // between the two Z80s, and between the second one and the painter
	uint8_t pictures[2][256 * 256];
	uint8_t circuit[10];             // what the painter has told the drawing circuit
	uint8_t drawing;                 // the picture that it draws into
	uint8_t outs, across, around, page;  // the latch; how the tube is turned; the road's (which half of its RAM, and what its edges are)
	uint8_t latch, waits;            // the sound's command, and that it hasn't been heard
	uint8_t byte, second4;           // two nibbles for the MSM5205, and that it's the upper one's turn
	uint8_t vck, fast, silent;
	uint8_t late;
} board;
static struct {
	bool road;
	const uint32_t* port[PORTS];
	const uint8_t *sprites, *font, *ground, *spriteColors;
	uint32_t colors[TUBE_COLORS];
} hw;
static struct ArcZ80Bus bus, secondBus, soundBus;
static struct Arc6801Bus painterBus;
static struct ArcStream tones[CHIPS], spoken;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static uint64_t secondTicks(void) {
	return arcTicks(&board.secondClock, arcZ80Now());
}

// --- The drawing circuit ---

// Two adders and what turns their second number over
static unsigned added(uint8_t by, uint8_t over, unsigned to) {
	unsigned const v = by ^ over;
	return to + v + ((v & 0x80) << 1) + (over & 1);
}

// A dot's place comes from its column and its row, each by a table for the size. What is there already stays.
static void spriteDraw(void) {
	const uint8_t *const r = board.circuit, *const rom = hw.sprites;
	unsigned const cells = SPRITE_CELLS + ((r[6] & 63u) << 7), rows = SPRITE_ROWS + ((0x10u | (r[0] & 15u)) << 7);
	unsigned const start = r[7] | (unsigned) r[8] << 8, middle = (r[5] & 15u) << 7, high = (r[5] & 0x30u) << 7;
	uint8_t const overX = r[0] & 0x10 ? 0xFF : 0, overY = r[0] & 0x20 ? 0xFF : 0;
	const uint8_t* const looks = board.looks + ((r[9] & 63u) << 4);
	uint8_t* const to = board.pictures[board.drawing];
	for (unsigned y = 0; y != (r[2] & 0x7Fu); y++) {
		unsigned const row = rows + (rom[cells | y] & 0x7F), from = start + rom[row] + ((rom[row + 0x1000] & 15u) << 8);
		const uint8_t* const by = rom + SPRITE_PLACES + (y | middle | ((high + 0x800) & 0x1800));
		unsigned const left = added(by[0], overY, r[3] | (r[1] & 0x80u) << 1), top = added(by[0x2000], overY, r[4] | (r[2] & 0x80u) << 1);
		for (unsigned x = 0; x != (r[1] & 0x7Fu); x++) {
			unsigned const cell = rom[cells | x], two = rom[(from + (cell >> 1 & 63)) & 0xFFFF];
			const uint8_t* const byX = rom + SPRITE_PLACES + (x | middle | high);
			unsigned const across = added(byX[0], overX, left), down = added(byX[0x2000], overX, top);
			uint8_t* const dot = &to[(down & 0xFF) << 8 | (across & 0xFF)];
			if (!((across | down) & 0x100) && *dot == NONE) {
				*dot = looks[cell & 1 ? two >> 4 : two & 15] & 15;
			}
		}
	}
}

// --- The picture ---

struct Dots {                        // of the picture that is shown, as they come out of its RAM: the one there now, and the two before it
	uint8_t now, before, first;
};

static uint8_t spriteDot(struct Dots* d, uint8_t next) {
	d->first = d->before, d->before = d->now, d->now = next;
	return d->now != NONE && d->before == NONE && d->first != NONE ? d->first : d->before;  // (a hole of a single dot, from the tables, is filled)
}

static int letter(unsigned line, unsigned h) {  // the color of a letter's dot, or -1
	const uint8_t* const two = board.letters + (line >> 3 << 6 | h >> 3 << 1);
	return hw.font[two[0] << 3 | (line & 7)] << (h & 7) & 0x80 ? two[1] & 15 : -1;
}

// The tube: one ROM says how far around it a dot is, another how bright. The four quarters are the same, turned over.
static unsigned tubeColor(const uint8_t* rom, unsigned line, unsigned h) {
	unsigned const at = (h & 0x80 ? h >> 1 & 63 : ~(h >> 1) & 63) | (line & 0x80 ? line & 127 : ~line & 127) << 6;
	unsigned const other = (h & 1) ^ (~h >> 7 & 1);
	uint8_t const shade = rom[0x4000 + 0x4000 * other + at];
	bool const back = ((h ^ line) >> 7 & 1) ^ ((board.outs & OUT_GROUND) && !(line & 0x80));
	uint8_t const around = back ? (uint8_t) ~rom[at] : rom[at];
	unsigned const four = ((other ? around : around >> 4) + board.around) & 15;
	return 32 + board.ground[(((unsigned) shade + board.across) & 0xFE) << 2 | four >> 1] * SHADES + (shade >> 2);
}

static void tubeLine(unsigned line, uint16_t* to) {
	const uint8_t *const rom = hw.ground + (board.outs & OUT_GROUND ? 0x2000 : 0), *const shown = board.pictures[board.drawing ^ 1] + line * 256;
	unsigned const bank = board.outs & OUT_COLORS ? 16 : 0;
	struct Dots d = { 0, 0, 0 };
	bool before = true;
	for (unsigned h = 0; h < WIDTH; h++) {
		uint8_t const dot = spriteDot(&d, shown[h]);
		int const text = letter(line, h);
		bool const front = text >= 0 || (dot != NONE && h >= 4);
		to[h] = (uint16_t) (text >= 0 ? (unsigned) text | bank : tubeColor(rom, line, h));
		if (text < 0 && front) {     // (a sprite has the tube's brightness)
			to[h] = (uint16_t) (32 + hw.spriteColors[dot | bank] * SHADES + (to[h] - 32) % SHADES);
		}
		if (front && !before) {
			to[h - 1] = 0;           // (the change to them comes a dot too early: a thin shadow)
		}
		before = front;
	}
}

static void roadLine(unsigned line, uint16_t* to) {
	const uint8_t *const map = hw.ground, *const cells = hw.ground + 0x1000, *const edges = hw.ground + 0x5000;
	const uint8_t *const shown = board.pictures[board.drawing ^ 1] + line * 256, *const place = board.ground + (line * 2 | (board.page & 1u) << 9);
	unsigned const from = place[0] | (place[1] & 0x0Fu) << 8, other = place[1] >> 5 & 1;
	unsigned const below = edges[line >> 3 | (board.across & 31u) << 5] >> (~line & 7) & 1;
	struct Dots d = { 0, 0, 0 };
	for (unsigned h = 0; h < WIDTH; h++) {
		uint8_t const dot = spriteDot(&d, shown[h]);
		int const text = letter(line, h);
		if (text >= 0 || dot != NONE) {
			to[h] = (uint16_t) (text >= 0 ? 0x10 | text : dot);
			continue;
		}
		unsigned const at = from + h, cell = map[(at >> 4 & 0x0F) | (line & 0xF0) | (at & 0xF00)] & 0x7F;
		unsigned const two = cells[cell << 7 | (line & 15) << 3 | (at >> 1 & 7)], color = at & 1 ? two >> 4 : two & 15;
		unsigned const beside = edges[(h >> 3 | (unsigned) board.across << 5) & 0x1FFF] >> (~h & 7) & 1;
		to[h] = (uint16_t) (0x20 | (other | (color == 13 ? below : color == 14 ? beside : 0)) << 4 | color);
	}
}

static void lineDraw(unsigned line) {
	if (arcPictureSkipped) {
		return;
	}
	uint16_t dots[WIDTH];
	bool const turned = board.outs & OUT_TURNED;  // (MAME leaves the picture as it is)
	uint32_t* const to = arcPicture + (turned ? HEIGHT - 1 - (line - TOP) : line - TOP) * WIDTH;
	(hw.road ? roadLine : tubeLine)(line, dots);
	for (unsigned h = 0; h < WIDTH; h++) {
		to[turned ? WIDTH - 1 - h : h] = hw.colors[dots[h]];
	}
}

// --- The painter's bus ---

static void painterTo(uint64_t ticks) {
	for (;;) {
		uint64_t const until = board.ready < (int64_t) ticks ? (uint64_t) (board.ready > 0 ? board.ready : 0) : ticks;
		arc6801Run(&board.painter, &painterBus, arcCycles(&board.painterClock, until));
		if (board.painter.held) {
			board.painter.held = 0;  // (only to end its run, see painterWrite)
		} else if (board.ready > (int64_t) ticks) {
			break;
		} else {
			board.ready = NEVER;
			arc6801Line(&board.painter, true);
		}
	}
}

static void painterWrite(uint16_t at, uint8_t data) {
	if (at < LOOKS) {
		board.looks[at] = data;
	} else if (at >= 0x800 && at < 0x1000) {
		board.orders[at & (RAM - 1)] = data;
	} else if (at >= 0x2000 && at < 0x200A) {
		const uint8_t* const r = board.circuit;
		board.circuit[at - 0x2000] = data;
		if (at == 0x2009) {
			arc6801Line(&board.painter, false);
			spriteDraw();
			board.ready = (int64_t) arcTicks(&board.painterClock, board.painter.clock) + 8 * ((r[1] & 0x7F) + 1) * ((r[2] & 0x7F) + 1);
			board.painter.held = 1;
		}
	}
}

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

// --- The second Z80's ---

static uint8_t secondRead(uint16_t at) {
	if (at < 0xF800) {
		return 0;
	}
	painterTo(secondTicks());
	return board.orders[at & (RAM - 1)];
}

static void secondWrite(uint16_t at, uint8_t data) {
	if (at >= 0xF800) {
		painterTo(secondTicks());
		board.orders[at & (RAM - 1)] = data;
	} else if (hw.road) {
		return;
	} else if (at >= 0xF000 && at < 0xF400) {
		painterTo(secondTicks());
		board.looks[at & (LOOKS - 1)] = data;
	} else if (at == 0xA000) {
		board.across = (uint8_t) (~data & 15) | 0xF0;
	} else if (at == 0xC000) {
		board.around = ~data & 15;
	}
}

static void secondOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (!hw.road) {
		board.second.irq = port == 0x7F ? 0 : board.second.irq;
	} else if (port == 0xB0) {
		board.page = data & 1;
	} else if (port == 0xD0) {
		board.across = data;
	}
}

static void secondTaken(void) {
	board.second.irq = hw.road ? 0 : board.second.irq;
}

static void secondTo(uint64_t ticks) {
	arcZ80Run(&board.second, &secondBus, arcCycles(&board.secondClock, ticks));
}

// --- The sound's ---

static const struct PsgWiring wiring = { .steps = STEPS };

static void voiceEvent(int64_t at) {
	if (at == board.capture) {
		if (board.silent) {
			msm5205Reset(&board.voice);
		}
		int const level = board.silent ? 0 : msm5205Next(&board.voice, board.second4 ? board.byte >> 4 : board.byte & 15);
		arcDacTo(&board.dac, STEPS, arcCycles(&board.stepClock, at > 0 ? (uint64_t) at : 0), &spoken);  // (it may have been due in the last frame's last cycle)
		arcDacLevels(&board.dac, (int16_t) level, (int16_t) level);
		board.capture = NEVER;
	}
	if (at == board.edge) {
		board.edge += (board.fast ? 24 : 48) * VOICE_TICKS;
		board.vck ^= 1;
		if (!board.vck) {
			board.capture = at + CAPTURE;
		} else {
			board.second4 ^= 1;
			board.sound.irq |= board.second4;
		}
	}
}

static void voiceNext(void) {
	int64_t const next = board.edge < board.capture ? board.edge : board.capture;
	board.sound.event = hw.road ? arcCycles(&board.soundClock, next > 0 ? (uint64_t) next : 0) : NEVER;
}

static void voiceDue(int64_t now) {
	(void) now;
	voiceEvent(board.edge < board.capture ? board.edge : board.capture);
	voiceNext();
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static uint8_t soundRead(uint16_t at) {
	board.sound.irq = at == 0xD000 && !hw.road ? 0 : board.sound.irq;
	return 0;
}

static uint8_t soundIn(uint16_t port) {
	port &= 0xFF;
	return hw.road ? (port ? 0 : board.latch) : port == 6 ? (uint8_t) ((board.latch & 0x7F) | board.waits << 7) : 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	uint64_t const now = arcTicks(&board.soundClock, arcZ80Now());
	port &= 0xFF;
	unsigned const at = port - (hw.road ? 0x90u : 0);
	if (at < 2 * CHIPS) {
		struct Psg* const p = &board.psg[at >> 1];
		if (at & 1) {
			psgTo(p, &wiring, arcCycles(&board.stepClock, now), &tones[at >> 1]);
			psgWrite(p, &wiring, data);
		} else {
			psgAddress(p, data);
		}
	} else if (!hw.road) {
		board.waits = port == 7 ? 0 : board.waits;
	} else if (port == 0x10) {
		board.silent = ~data & 1;
	} else if (port == 0x18 && (data & 1) != board.fast) {
		board.fast = data & 1;
		board.edge = (int64_t) now + (board.fast ? 24 : 48) * VOICE_TICKS;
		voiceNext();
	} else if (port == 0x80) {
		board.byte = data;
	}
}

static void soundTaken(void) {
	board.sound.irq = hw.road ? 0 : board.sound.irq;
}

// --- The first Z80's ---

static uint8_t readOther(uint16_t at) {
	if (!hw.road || (at & 0xF800) != 0xE000) {
		return 0;
	}
	secondTo(nowTicks());
	return board.shared[at & (RAM - 1)];
}

static void writeOther(uint16_t at, uint8_t data) {
	if ((at & 0xF800) == 0xE000) {
		secondTo(nowTicks());
		board.shared[at & (RAM - 1)] = data;
	}
}

static uint8_t portIn(uint16_t port) {
	static const uint8_t which[2][6] = { { DSW1, DSW2, DSW3, SYSTEM, P2, P1 }, { DSW2, DSW1, SYSTEM, P1, P2, PORTS } };
	unsigned const at = (port >> 4 & 15) - 8u;
	if (port & 15) {
		return 0;
	} else if (at < 6 && which[hw.road][at] < PORTS) {
		return (uint8_t) *hw.port[which[hw.road][at]];
	}
	return hw.road && !(port & 0xFF) ? (uint8_t) *hw.port[DSW2] : 0;  // (which the program reads there too, by mistake)
}

static void commandSend(uint8_t data) {
	soundTo(nowTicks());
	board.latch = data, board.waits = 1;
	board.sound.nmi |= hw.road;
}

static void portOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if ((port & 0xF8) == (hw.road ? 0xD0 : 0xB0)) {
		uint8_t const bit = (uint8_t) (1u << (port & 7));
		board.outs = data & 1 ? board.outs | bit : board.outs & (uint8_t) ~bit;
	} else if (port == (hw.road ? 0xE0 : 0x80)) {
		board.cpu.irq = 0;
	} else if (port == (hw.road ? 0xF0 : 0xD0)) {
		commandSend(data);
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.secondClock.hertz = CPU_HERTZ;
	board.soundClock.hertz = SOUND_HERTZ, board.painterClock.hertz = PAINTER_HERTZ;
	board.clock.base = board.secondClock.base = board.soundClock.base = board.painterClock.base = HERTZ;
	board.stepClock.hertz = 1, board.stepClock.base = STEP_TICKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= HERTZ, board.secondClock.rest %= HERTZ, board.soundClock.rest %= HERTZ, board.painterClock.rest %= HERTZ, board.stepClock.rest %= STEP_TICKS;
	arcZ80Loaded(&board.cpu), arcZ80Loaded(&board.second), arcZ80Loaded(&board.sound), arc6801Loaded(&board.painter);
	for (unsigned i = 0; i < CHIPS; i++) {
		psgLoaded(&board.psg[i]), arcStreamLoaded(&tones[i]);
	}
	if (hw.road) {
		arcDacLoaded(&board.dac, STEPS), msm5205Loaded(&board.voice), arcStreamLoaded(&spoken);
		board.edge = board.edge >= 0 && board.edge <= TICKS_FRAME ? board.edge : 48 * VOICE_TICKS;
	}
	board.painter.held = 0;
	voiceNext();
	board.drawing &= 1, board.waits &= 1, board.second4 &= 1, board.vck &= 1, board.fast &= 1, board.silent &= 1, board.late &= 1;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

// What the outputs of a byte's bits make of a color: three resistors each for red and green, two for blue
static void plainColors(const uint8_t* proms, unsigned count) {
	static const struct ArcWire wires[2] = { { 3, { 1000, 470, 220 }, 470, 0 }, { 2, { 470, 220 }, 470, 0 } };
	uint8_t levels[2][256];
	arcWires(wires, 2, levels);
	for (unsigned i = 0; i < count; i++) {
		unsigned const c = proms[i];
		hw.colors[i] = (uint32_t) levels[0][c & 7] << 16 | (uint32_t) levels[0][c >> 3 & 7] << 8 | levels[1][c >> 6];
	}
}

// Six bits of brightness go to each color through up to three sets of resistors, which the other eight bits let through (while they are low)
static void tubeColors(void) {
	static const uint16_t ohms[3][6] = { { 33000, 15000, 8200, 4700, 2200, 1000 }, { 15000, 8200, 4700, 2200, 1000, 470 }, { 8200, 4700, 2200, 1000, 470, 220 } };
	static const uint8_t sets[3][2] = { { 0, 3 }, { 0, 3 }, { 1, 3 } }, bits[3] = { 0, 3, 6 };  // of red, green and blue
	double full = 0, all[3];
	for (unsigned c = 0; c < 3; c++) {
		double sum = 0;
		for (unsigned s = sets[c][0]; s < sets[c][1]; s++) {
			for (unsigned i = 0; i < 6; i++) {
				sum += 1.0 / ohms[s][i];
			}
		}
		all[c] = sum + 1.0 / 470;
		full = sum / all[c] > full ? sum / all[c] : full;
	}
	for (unsigned i = 0; i < 256 * SHADES; i++) {
		uint32_t color = 0;
		for (unsigned c = 0; c < 3; c++) {
			double sum = 0;
			for (unsigned s = sets[c][0]; s < sets[c][1]; s++) {
				for (unsigned b = 0; b < 6 && !(i / SHADES >> (bits[c] + s - sets[c][0]) & 1); b++) {
					sum += i >> b & 1 ? 0 : 1.0 / ohms[s][b];
				}
			}
			color = color << 8 | (uint32_t) (sum / all[c] / full * 255 + 0.5);
		}
		hw.colors[32 + i] = color;
	}
}

static void busesSet(const uint8_t* program, const uint8_t* second, const uint8_t* sound, const uint8_t* painter) {
	memset(&bus, 0, sizeof(bus)), memset(&secondBus, 0, sizeof(secondBus)), memset(&soundBus, 0, sizeof(soundBus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut;
	arcZ80Map(&bus, 0x0000, hw.road ? 0x9FFF : 0x7FFF, program, NULL);
	arcZ80Map(&bus, 0xA000, 0xA7FF, board.work, board.work);
	arcZ80Map(&bus, 0xC000, 0xC7FF, NULL, board.letters);
	secondBus.readOther = secondRead, secondBus.writeOther = secondWrite, secondBus.in = nothing, secondBus.out = secondOut, secondBus.acknowledge = secondTaken;
	arcZ80Map(&secondBus, 0x0000, 0x7FFF, second, NULL);
	arcZ80Map(&secondBus, 0xE000, 0xE7FF, board.shared, board.shared);  // (when the first Z80 comes to it, the second has got as far)
	if (hw.road) {
		arcZ80Map(&secondBus, 0xA000, 0xA7FF, board.secondWork, board.secondWork);
		arcZ80Map(&secondBus, 0xE800, 0xEFFF, board.ground, board.ground);
	} else {
		arcZ80Map(&bus, 0xE800, 0xEBFF, NULL, board.ground);
		arcZ80Map(&secondBus, 0xE800, 0xEBFF, NULL, board.ground);
	}
	soundBus.readOther = soundRead, soundBus.writeOther = nowhere, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.acknowledge = soundTaken, soundBus.event = voiceDue;
	arcZ80Map(&soundBus, 0x0000, hw.road ? 0x7FFF : 0x3FFF, sound, NULL);
	arcZ80Map(&soundBus, 0xE000, 0xE7FF, board.soundWork, board.soundWork);
	painterBus = (struct Arc6801Bus) { .kind = strcmp(arcGame.set->machine, "tubepb") ? ARC_NSC8105 : ARC_6802, .bare = true,
		.program = painter + 0xC000, .size = 0x4000, .read = nothing, .write = painterWrite };
	for (unsigned page = 0; page < 8; page++) {
		painterBus.pages[page] = page < LOOKS >> 8 ? board.looks + (page << 8) : NULL;
		painterBus.pages[8 + page] = board.orders + (page << 8);
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SYSTEM", "DSW1", "DSW2", "DSW3" };
	static const char* const parts[8] = { "maincpu", "slave", "soundcpu", "mcu", "sprites", "text", "background", "proms" };
	const struct ArcMemory* m[8];
	memset(&hw, 0, sizeof(hw));
	hw.road = !strcmp(arcGame.set->machine, "rjammer");
	uint32_t const sizes[8] = { 0x10000, 0x10000, 0x10000, 0x10000, SPRITE_ROMS, 0x1000, hw.road ? 0x7000 : 0xC000, 0x40 };
	for (unsigned i = 0; i < 8; i++) {
		m[i] = arcMemory(parts[i]);
		if (!m[i] || m[i]->size < sizes[i]) {
			unload();
			snprintf(problem, size, "ROMs are missing");
			return false;
		}
	}
	hw.sprites = m[4]->data, hw.font = m[5]->data, hw.ground = m[6]->data, hw.spriteColors = m[7]->data + 32;
	plainColors(m[7]->data, hw.road ? 64 : 32);
	if (!hw.road) {
		tubeColors();
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	busesSet(m[0]->data, m[1]->data, m[2]->data, m[3]->data);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0, arcOutput.soundRate = (double) HERTZ / STEP_TICKS / STEPS;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, RAM, 0xA000 };
	arcWatched[1] = (struct ArcWork) { board.letters, RAM, 0xC000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned i = 0; i < CHIPS; i++) {
		arcStreamPart(&tones[i]);
	}
	if (hw.road) {
		arcStreamPart(&spoken);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu), arcZ80Power(&board.second), arcZ80Power(&board.sound), arc6801Power(&board.painter, &painterBus);
	board.cpu.event = board.second.event = NEVER;
	board.cpu.vector = board.second.vector = board.sound.vector = 0xFF;
	for (unsigned i = 0; i < CHIPS; i++) {
		psgPower(&board.psg[i]);
		arcStreamSet(&tones[i], arcOutput.soundRate, arcOutput.soundRate, hw.road ? 0.0375 : 0.05);
	}
	if (hw.road) {
		arcDacPower(&board.dac), msm5205Reset(&board.voice);
		arcStreamSet(&spoken, arcOutput.soundRate, arcOutput.soundRate, 0.325 * 8);
		board.silent = 1;
	}
	board.ready = board.capture = NEVER, board.edge = 48 * VOICE_TICKS;
	board.across = hw.road ? 0 : 0xFF, board.around = 15;
	voiceNext();
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

static void allTo(uint64_t ticks) {
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, ticks));
	secondTo(ticks);
	painterTo(ticks);
	soundTo(ticks);
}

static void lineBegins(unsigned line) {
	if (line == BLANK) {
		board.cpu.irq |= !board.late;
		board.late = 0;
	} else if (line == TOP) {
		board.second.irq = 1;
		board.drawing ^= 1;
		memset(board.pictures[board.drawing], NONE, sizeof(board.pictures[0]));
		arc6801Nmi(&board.painter);
	} else if ((line == 64 || line == 192) && !hw.road) {
		board.sound.irq = 1;
	}
}

// From one blank's start to the next. The painter gets a new picture to draw into as the screen starts with the last one.
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	for (unsigned i = 0; i < LINES; i++) {
		unsigned const line = (BLANK + i) % LINES;
		allTo((uint64_t) i * LINE);
		lineBegins(line);
		if (line >= TOP && line < TOP + HEIGHT) {
			lineDraw(line);
		}
	}
	allTo(TICKS_FRAME);

	unsigned n = 0;
	for (unsigned i = 0; i < CHIPS; i++) {
		psgTo(&board.psg[i], &wiring, arcCycles(&board.stepClock, TICKS_FRAME), &tones[i]);
		if (!i) {
			n = tones[0].count - 1;
			memset(sums, 0, 2 * n * sizeof(sums[0]));
		}
		arcStreamMix(&tones[i], sums, n);
	}
	if (hw.road) {
		arcDacTo(&board.dac, STEPS, arcCycles(&board.stepClock, TICKS_FRAME), &spoken);
		arcStreamMix(&spoken, sums, n);
	}
	arcSoundFinish(sums, n);

	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.second, arcClockFrame(&board.secondClock, TICKS_FRAME));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	arc6801Frame(&board.painter, arcClockFrame(&board.painterClock, TICKS_FRAME));
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	for (unsigned i = 0; i < CHIPS; i++) {
		psgFrame(&board.psg[i], steps);
	}
	if (hw.road) {
		arcDacFrame(&board.dac, steps);
		board.edge -= TICKS_FRAME, board.capture -= board.capture == NEVER ? 0 : TICKS_FRAME;
	}
	board.ready -= board.ready == NEVER ? 0 : TICKS_FRAME;
	voiceNext();
}

static void mode(void) {
}

const struct ArcBoard tubepBoard = { "Nichibutsu's boards with four processors", load, unload, power, frame, mode };
