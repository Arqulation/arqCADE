/* Copyright (c) Fabrice Frances, Nicola Salmoria, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's gottlieb/gottlieb.cpp and shared/gottlieb_a.cpp (BSD-3-Clause). */

// Gottlieb's boards of 1982 to 1984: an 8088, one map of 32 x 32 tiles whose dots are in ROM or in RAM, 64 objects of 16 x 16 dots, 16 colors out of 4,096.
// Its sounds come from a board of their own: at first a 6502 with a DAC, to some of which a Votrax was added that speaks, then two 6502s with a DAC whose
// loudness another one sets, two AY-3-8913s and an SP0250.

#include "gottlieb.h"

#include "../cpu6502.h"
#include "../cpu8088.h"
#include "../dac.h"
#include "../psg.h"
#include "../riot.h"
#include "../samples.h"
#include "../sp0250.h"
#include "../tiles.h"
#include "../votrax.h"
#include "turns.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	MAIN_HERTZ = 5000000, FIRST_HERTZ = 894886, SECOND_HERTZ = 1000000,          // of the 8088, which has a cycle a dot, and of the sound boards' 6502s
	LINE = 318, LINES = 256, ROWS = 240, WIDTH = 256, FRAME = LINE * LINES, SAMPLES = 782,
	STEPS = 16, PSG_STEPS = 4, PSG_CYCLES = 4, SPEECH_CYCLES = 100, NMI_CYCLES = 1024, NMI_LONG = 4,  // in cycles of a 6502 of the second board
	OBJECTS = 64, SIDE = 16, KEPT = 0x1000, DOG = 16, ANSWERS = 4,
};
#define NEVER INT64_MAX
enum { MAIN, SOUND, OTHER, CPUS };
enum Sounds { PLAIN, SPEAKS, TWO };                      // the first board, that with the Votrax, and the second one
enum Outputs { USUAL, KNOCKS, BANKS, SELECTS };          // what else the output latch does
enum What { ACROSS, ALONG, CHOSEN };                     // what answers bits of the ports: a ball's way since the program looked, or one of three sticks

static struct {
	struct Arc8088 main;
	struct Arc6502 sound, other;
	struct Riot riot;
	struct Votrax votrax;
	struct Psg psg[2];
	struct Sp0250 speech;
	struct ArcDac dac;
	struct ArcSamples samples;
	struct Later later;
	int64_t at[CPUS], early[CPUS];
	int64_t spokenTo, strikes, calm;     // how far the Votrax is; when the second board's timer strikes next, and when its NMI line falls
	int64_t speechAt;
	uint8_t ram[0x3000], video[0x400], tiles[0x1000], objects[0x100], colors[0x20];
	uint8_t soundRam[0x400], otherRam[0x400];
	uint32_t shown[16];                  // the colors as they are for the rows to come
	uint8_t ball[2], select, bank;
	uint8_t inFront, turnedX, turnedY;   // the map lies over the objects
	uint8_t drawn, dog, late;
	uint8_t nmi, knocked;
	uint8_t command, heard[2], last;     // of the second sound board: what each of its processors reads, and the last one
	uint8_t control, notes, spoken, rate, volume, level, struck;
	uint8_t rest;                        // cycles of the PSGs' next step that the last frame had already
	uint8_t spare[2];
} board;
static struct {
	enum Sounds sounds;
	enum Outputs outputs;
	bool isFirst;                        // reactor, whose addresses are its own
	uint8_t romHalf, halves;             // which half of the tile numbers has its dots in ROM: a bit each; and which bits choose the half
	const uint8_t* tileRom;
	uint8_t* speechRom;                  // the Votrax's own
	const uint32_t *in[5], *ball[2], *joy[3], *switches;
	struct Answer { uint8_t port, what; uint32_t mask; bool low; } answers[ANSWERS];
	unsigned answerCount;
	struct ArcTiles objects;
	uint8_t levels[16];                  // of a color's four bits
	int64_t second, frame, unit[CPUS];
	struct Turns turns;
} hw;
static struct Arc8088Bus bus;
static struct Arc6502Bus soundBus, otherBus;
static struct RiotBus riot;
static struct ArcStream drum, words, tones[2], recorded;
static int running = -1;

// --- Time ---

static int64_t paced(int64_t clock) {
	return arcCpuPercent == 100 ? clock : (clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}

static int64_t cycleNow(void) {                          // of the sound's processor that runs, or of the first
	const struct Arc6502* const p = running == OTHER ? &board.other : &board.sound;
	return p->clock > 0 ? p->clock - (running >= SOUND) : 0;
}

static int64_t unitsNow(void) {
	return running == MAIN ? paced(board.main.clock) * hw.unit[MAIN] : running > MAIN ? cycleNow() * hw.unit[running] - board.early[running] : 0;
}

// --- Picture ---

static void colorsSet(void) {
	for (unsigned i = 0; i < 16; i++) {
		board.shown[i] = (uint32_t) hw.levels[board.colors[2 * i + 1] & 15] << 16 | (uint32_t) hw.levels[board.colors[2 * i] >> 4] << 8 | hw.levels[board.colors[2 * i] & 15];
	}
}

static void tilesDraw(uint8_t (*dots)[WIDTH], unsigned first, unsigned last, bool isOver) {
	for (unsigned y = first; y <= last; y++) {
		unsigned const from = board.turnedY ? ROWS - 1 - y : y;
		for (unsigned column = 0; column < WIDTH / 8; column++) {
			unsigned const code = board.video[(from >> 3) * 32 + (board.turnedX ? 31 - column : column)];
			bool const isRom = hw.romHalf >> ((code & hw.halves) != 0) & 1;
			const uint8_t* const row = (isRom ? hw.tileRom + code * 32 : board.tiles + (code & 0x7F) * 32) + (from & 7) * 4;
			for (unsigned x = 0; x < 8; x++) {
				unsigned const k = board.turnedX ? 7 - x : x, dot = k & 1 ? row[k >> 1] & 15u : row[k >> 1] >> 4u;
				if (dot || !isOver) {
					dots[y][column * 8 + x] = (uint8_t) dot;
				}
			}
		}
	}
}

static void objectsDraw(uint8_t (*dots)[WIDTH], unsigned first, unsigned last) {
	for (unsigned i = 0; i < OBJECTS; i++) {
		const uint8_t* const o = board.objects + 4 * i;
		int const x = board.turnedX ? 233 - (o[1] - 4) : o[1] - 4, y = board.turnedY ? 228 - (o[0] - 13) : o[0] - 13;
		const uint8_t* const from = hw.objects.dots + (size_t) (((255u ^ o[2]) + 256u * board.bank) % hw.objects.count) * SIDE * SIDE;
		for (int row = 0; row < SIDE; row++) {
			if (y + row < (int) first || y + row > (int) last) {
				continue;
			}
			const uint8_t* const line = from + (board.turnedY ? SIDE - 1 - row : row) * SIDE;
			for (int k = 0; k < SIDE; k++) {
				uint8_t const dot = line[board.turnedX ? SIDE - 1 - k : k];
				if (dot && x + k >= 8 && x + k < WIDTH) {  // (its first eight columns never show one)
					dots[y + row][x + k] = dot;
				}
			}
		}
	}
}

static void drawTo(unsigned last) {                      // the rows up to this one, as all is now
	static uint8_t dots[ROWS][WIDTH];
	unsigned const first = board.drawn;
	last = last < ROWS ? last : ROWS - 1;
	if (first > last) {
		return;
	}
	if (board.inFront) {
		memset(dots[first], 0, (size_t) (last - first + 1) * WIDTH);
	} else {
		tilesDraw(dots, first, last, false);
	}
	objectsDraw(dots, first, last);
	if (board.inFront) {
		tilesDraw(dots, first, last, true);
	}
	colorsSet();
	for (unsigned y = first; y <= last; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			arcPicture[y * WIDTH + x] = board.shown[dots[y][x]];
		}
	}
	board.drawn = (uint8_t) (last + 1);
}

// --- The main processor ---

static uint8_t portRead(unsigned port) {
	uint8_t in = (uint8_t) *hw.in[port];
	for (unsigned i = 0; i < hw.answerCount; i++) {
		const struct Answer* const a = &hw.answers[i];
		if (a->port == port) {
			unsigned const data = a->what != CHOSEN ? *hw.ball[a->what] - board.ball[a->what] : board.select < 3 ? *hw.joy[board.select] : 0xFF;
			in = (uint8_t) ((in & ~a->mask) | ((a->low ? ~data : data) & a->mask));
		}
	}
	return in;
}

static void knock(bool on) {                             // a hammer in the cabinet
	if (on && !board.knocked) {
		arcSampleStart(&board.samples, 0, 0, false);
	}
	board.knocked = on;
}

static void outputWrite(uint8_t data) {
	switch (hw.outputs) {
	case KNOCKS: knock(data >> 5 & 1); break;
	case BANKS: board.bank = data >> 4 & 1; break;
	case SELECTS: board.select = data >> 5 & 3; break;
	default: break;
	}
	if ((data & 1) != board.inFront) {
		int64_t const line = paced(board.main.clock) / LINE - (LINES - ROWS);
		if (line >= 0) {
			drawTo((unsigned) line);
		}
	}
	board.inFront = data & 1, board.turnedX = data >> 1 & 1, board.turnedY = data >> 2 & 1;
}

static unsigned partOf(unsigned at) {                    // which of the board's chips is there: 0 none, 1 objects, 2 colors, 3 ports
	return hw.isFirst ? at >= 0x2000 && at < 0x3000 ? 1 : at >= 0x6000 && at < 0x7000 ? 2 : at >= 0x7000 && at < 0x8000 ? 3 : 0
		: at >= 0x3000 && at < 0x3800 ? 1 : at >= 0x5000 && at < 0x5800 ? 2 : at >= 0x5800 && at < 0x6000 ? 3 : 0;
}

static uint8_t readOther(uint32_t address) {
	unsigned const at = address & 0xFFFF;
	return partOf(at) == 3 && (at & 7) < 5 ? portRead(at & 7) : 0;
}

static void writeOther(uint32_t address, uint8_t data) {
	unsigned const at = address & 0xFFFF;
	switch (partOf(at)) {
	case 1: board.objects[at & 0xFF] = data; break;
	case 2: board.colors[at & 0x1F] = data; break;
	case 3:
		switch (at & 7) {
		case 0: board.dog = DOG; break;
		case 1: board.ball[0] = (uint8_t) *hw.ball[0], board.ball[1] = (uint8_t) *hw.ball[1]; break;
		case 2:
			laterAdd(&board.later, unitsNow(), 0, data);
			arc8088Stop();
			break;
		case 3: outputWrite(data); break;
		default: break;
		}
		break;
	default: break;
	}
}

// --- The first sound board ---

static void drumTo(void) {
	arcDacTo(&board.dac, STEPS, cycleNow(), &drum);
}

static void riotAsksNow(void) {
	board.sound.cpu.irq = riotAsks(&board.riot);
	if (running < 0) {
		arc6502Seen(&board.sound);
	}
}

static void nmiSet(void) {                               // port B's last pin, turned around, and the Votrax
	bool const isPulled = (board.riot.direction[1] & 0x80) && !(board.riot.out[1] & 0x80);
	bool const line = isPulled || (hw.sounds == SPEAKS && board.votrax.asks);
	if (line && !board.nmi) {
		board.sound.cpu.nmi = true;
		if (running < 0) {
			arc6502Seen(&board.sound);
		}
	}
	board.nmi = line;
}

static void riotGives(unsigned port, uint8_t data) {
	(void) data;
	if (port) {
		nmiSet();
	}
}

static uint8_t riotTakes(unsigned port) {
	return port ? (uint8_t) ((*hw.switches & 0x7F) | (hw.sounds == SPEAKS && board.votrax.asks ? 0 : 0x80)) : board.command;
}

static void wordsTo(int64_t units) {
	if (units > board.spokenTo) {
		votraxTo(&board.votrax, (uint64_t) (units - board.spokenTo), (uint64_t) hw.second, &words);
		board.spokenTo = units;
	}
}

static int64_t wordsAt(void) {
	uint64_t const next = hw.sounds == SPEAKS ? votraxNext(&board.votrax, (uint64_t) hw.second) : UINT64_MAX;
	return next == UINT64_MAX ? NEVER : board.spokenTo + (int64_t) next;
}

static uint8_t firstRead(uint16_t address) {
	unsigned const at = address & 0x7FFF;
	if (at < 0x1000) {
		return at & 0x200 ? riotRead(&board.riot, &riot, at & 0x1F, cycleNow()) : board.riot.ram[at & 0x7F];
	}
	return 0xFF;
}

static void firstWrite(uint16_t address, uint8_t data) {
	unsigned const at = address & 0x7FFF;
	if (at < 0x1000) {
		if (at & 0x200) {
			riotWrite(&board.riot, &riot, at & 0x1F, data, cycleNow());
		} else {
			board.riot.ram[at & 0x7F] = data;
		}
	} else if (at < 0x2000) {
		drumTo();
		arcDacWrite(&board.dac, data);
	} else if (at < 0x4000 && hw.sounds == SPEAKS) {
		wordsTo(unitsNow());
		if (at < 0x3000) {
			votraxPitch(&board.votrax, data >> 6);
			votraxSay(&board.votrax, (uint8_t) ~data, (uint64_t) hw.second);
			nmiSet();
		} else {
			unsigned const step = data < 0x40 ? 0x40 : data;
			votraxClock(&board.votrax, 950000 + (step - 0xA0) * 5500, (uint64_t) hw.second);
			arcStreamRate(&words, (double) board.votrax.hertz / VOTRAX_CLOCKS, arcOutput.soundRate);
		}
	}
}

// --- The second one ---

static const struct PsgWiring wiring = { .steps = PSG_STEPS };

static void tonesTo(unsigned n) {
	psgTo(&board.psg[n], &wiring, (cycleNow() + board.rest) / PSG_CYCLES, &tones[n]);
}

static void speechTo(int64_t cycles) {
	for (; board.speechAt + SPEECH_CYCLES <= cycles; board.speechAt += SPEECH_CYCLES) {
		int32_t const level = sp0250Sample(&board.speech) * 256;
		arcStreamAdd(&words, level, level);
	}
}

static void otherNmi(void) {
	bool const line = board.struck && board.control & 1;
	if (line && !board.nmi) {
		board.other.cpu.nmi = true;
		if (running < 0) {
			arc6502Seen(&board.other);
		}
	}
	board.nmi = line;
}

static void controlWrite(uint8_t data) {
	uint8_t const before = board.control;
	board.control = data;
	otherNmi();
	if (before & ~data & 4) {                            // BDIR falls: the chip that bit 3 selects takes a register's number or its data
		unsigned const n = data & 8 ? 0 : 1;
		if (data & 0x10) {
			psgAddress(&board.psg[n], board.notes);
		} else {
			tonesTo(n);
			psgWrite(&board.psg[n], &wiring, board.notes);
		}
	}
	if (data & ~before & 0x40) {
		speechTo(cycleNow());
		sp0250Write(&board.speech, board.spoken);
	}
	if ((data ^ before) & 0x80) {
		speechTo(cycleNow());
		sp0250Power(&board.speech);
	}
}

static uint8_t secondRead(uint16_t at) {                 // the one that has the DAC
	if (at >= 0x8000 && at < 0xC000) {
		board.sound.cpu.irq = 0;
		return board.heard[0];
	}
	return 0xFF;
}

static void secondWrite(uint16_t at, uint8_t data) {
	if (at >= 0x4000 && at < 0x8000) {
		drumTo();
		if (at & 1) {
			board.level = data;
		} else {
			board.volume = data;
		}
		int16_t const level = (int16_t) (board.volume * (board.level - 128));
		arcDacLevels(&board.dac, level, level);
	}
}

static void drumStrike(void) {
	laterAdd(&board.later, unitsNow(), 1, 0);
	arc6502Stop();
}

static uint8_t otherRead(uint16_t at) {
	switch (at >> 11) {
	case 0x0C: case 0x0D: case 0x0E: case 0x0F:
		speechTo(cycleNow());
		return (uint8_t) ((*hw.switches & 0x7F) | (sp0250Asks(&board.speech) ? 0x80 : 0));
	case 0x15:
		board.other.cpu.irq = 0;
		return board.heard[1];
	case 0x16: drumStrike(); return 0xFF;
	default: return 0xFF;
	}
}

static void otherWrite(uint16_t at, uint8_t data) {
	switch (at >> 11) {
	case 0x04: case 0x05: case 0x06: case 0x07: board.spoken = data; break;
	case 0x08: case 0x09: case 0x0A: case 0x0B: controlWrite(data); break;
	case 0x10: case 0x11: case 0x12: case 0x13: board.notes = data; break;
	case 0x14: board.rate = data; break;
	case 0x16: drumStrike(); break;
	default: break;
	}
}

static void commandTake(uint8_t data) {
	if (hw.sounds != TWO) {
		board.command = (uint8_t) ((~data & 0x3F) | 0x40 | ((data & 15) != 15 ? 0x80 : 0));
		riotPins(&board.riot, &riot, 0, board.command);
	} else {
		if (data != 0xFF) {
			board.heard[0] = board.heard[1] = data;
			if (board.last == 0xFF) {
				board.sound.cpu.irq = board.other.cpu.irq = 1;
				arc6502Seen(&board.sound);
				arc6502Seen(&board.other);
			}
		}
		board.last = data;
	}
}

// --- Turns ---

static int64_t riotTime(void) {
	return hw.sounds == TWO ? NEVER : board.riot.ends * hw.unit[SOUND] - board.early[SOUND];
}

static int64_t next(void) {
	int64_t const times[] = { laterNext(&board.later), riotTime(), wordsAt(), board.strikes, board.calm };
	int64_t first = times[0];
	for (unsigned i = 1; i < sizeof(times) / sizeof(times[0]); i++) {
		first = times[i] < first ? times[i] : first;
	}
	return first;
}

static void happen(int64_t now) {
	struct LaterOne one;
	for (int64_t at = next(); at <= now; at = next()) {
		if (laterTake(&board.later, at, &one)) {
			if (one.what) {
				board.sound.cpu.nmi = true;
				arc6502Seen(&board.sound);
			} else {
				commandTake(one.data);
			}
		} else if (riotTime() <= at) {
			riotTo(&board.riot, &riot, board.riot.ends);
		} else if (wordsAt() <= at) {
			wordsTo(at);
			nmiSet();
		} else if (board.strikes <= at) {
			board.struck = 1;
			otherNmi();
			board.calm = at + NMI_LONG * hw.unit[OTHER];
			board.strikes = at + (int64_t) NMI_CYCLES * (256 - board.rate) * hw.unit[OTHER];
		} else {
			board.struck = 0, board.calm = NEVER;
			otherNmi();
		}
	}
}

static void runMain(int64_t until) {
	running = MAIN;
	arc8088Run(&board.main, &bus, (until * arcCpuPercent + 99) / 100);
	running = -1;
	board.at[MAIN] = paced(board.main.clock);
}

static void runSound(int64_t until) {
	running = SOUND;
	arc6502Run(&board.sound, &soundBus, until);
	running = -1;
	board.at[SOUND] = board.sound.clock;
}

static void runOther(int64_t until) {
	running = OTHER;
	arc6502Run(&board.other, &otherBus, until);
	running = -1;
	board.at[OTHER] = board.other.clock;
}

// --- The board ---

static void soundsSet(void) {
	double const first = (double) FIRST_HERTZ / STEPS;
	arcStreamSet(&drum, hw.sounds == TWO ? (double) SECOND_HERTZ / STEPS : first, arcOutput.soundRate, hw.sounds == TWO || hw.sounds == PLAIN ? 0.25 : 0.2);
	arcStreamSet(&words, hw.sounds == TWO ? (double) SECOND_HERTZ / SPEECH_CYCLES : 720000.0 / VOTRAX_CLOCKS, arcOutput.soundRate, hw.sounds == TWO ? 1.0 : 0.8);
	for (unsigned n = 0; n < 2; n++) {
		arcStreamSet(&tones[n], (double) SECOND_HERTZ / PSG_CYCLES / PSG_STEPS, arcOutput.soundRate, 0.25);
	}
	arcStreamSet(&recorded, arcOutput.soundRate, arcOutput.soundRate, 1.0);
}

static void loadedState(void) {
	arc8088Loaded(&board.main);
	arc6502Loaded(&board.sound);
	arc6502Loaded(&board.other);
	riotLoaded(&board.riot);
	votraxLoaded(&board.votrax, hw.speechRom);
	sp0250Loaded(&board.speech);
	arcDacLoaded(&board.dac, STEPS);
	laterLoaded(&board.later);
	for (unsigned n = 0; n < 2; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&tones[n]);
	}
	arcStreamLoaded(&drum);
	arcStreamLoaded(&words);
	arcStreamLoaded(&recorded);
	if (hw.sounds == SPEAKS) {
		arcStreamRate(&words, (double) board.votrax.hertz / VOTRAX_CLOCKS, arcOutput.soundRate);
	}
	for (unsigned n = 0; n < CPUS; n++) {
		board.early[n] = board.early[n] < 0 || board.early[n] >= hw.unit[n] ? 0 : board.early[n];
	}
	board.select &= 3, board.bank &= 1, board.inFront &= 1, board.turnedX &= 1, board.turnedY &= 1;
	board.drawn = 0, board.dog = board.dog > DOG ? DOG : board.dog;
	board.spokenTo = board.spokenTo < 0 || board.spokenTo > hw.frame ? 0 : board.spokenTo;
	board.speechAt = board.speechAt < -SPEECH_CYCLES || board.speechAt > SPEECH_CYCLES ? 0 : board.speechAt;
	board.strikes = hw.sounds != TWO ? NEVER : board.strikes < 0 ? 0 : board.strikes;
	board.calm = board.calm < 0 ? NEVER : board.calm;
	board.rest %= PSG_CYCLES;
}

static void unload(void) {
	arcTilesFree(&hw.objects);
	arcSamplesFree();
	free(hw.speechRom);
	hw.speechRom = NULL;
}

static void answersFind(void) {
	static const char* const ports[5] = { "DSW", "IN1", "IN2", "IN3", "IN4" };
	for (unsigned i = 0; i < 5; i++) {
		struct ArcPortLine lines[ANSWERS];
		unsigned const count = arcPortLines(ports[i], lines, ANSWERS);
		hw.in[i] = arcPort(ports[i]);
		for (unsigned k = 0; k < count && hw.answerCount < ANSWERS; k++) {
			enum What const what = strstr(lines[k].name, "joystick") ? CHOSEN : i == 3 ? ALONG : ACROSS;
			hw.answers[hw.answerCount++] = (struct Answer) { (uint8_t) i, (uint8_t) what, lines[k].mask, lines[k].low };
		}
	}
}

static void mapSet(const struct ArcMemory* program) {
	const char* const machine = arcGame.set->machine;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	for (uint32_t base = 0; base < 0x100000; base += 0x10000) {
		if (hw.isFirst) {
			arc8088Map(&bus, base, base + 0x1FFF, board.ram, board.ram);
			for (uint32_t at = 0x3000; at < 0x4000; at += 0x400) {
				arc8088Map(&bus, base + at, base + at + 0x3FF, board.video, board.video);
			}
			arc8088Map(&bus, base + 0x8000, base + 0xFFFF, program->data + 0x8000, NULL);
		} else {
			bool const isRom = !strcmp(machine, "gottlieb1_rom"), isHalf = !strcmp(machine, "gottlieb2_ram_rom");
			arc8088Map(&bus, base, base + 0x2FFF, board.ram, board.ram);
			if (isRom || isHalf) {
				unsigned const from = isRom ? 0x1000 : 0x2000;
				arc8088Map(&bus, base + from, base + 0x2FFF, program->data + from, NULL);
			}
			arc8088Map(&bus, base + 0x3800, base + 0x3BFF, board.video, board.video);
			arc8088Map(&bus, base + 0x3C00, base + 0x3FFF, board.video, board.video);
			arc8088Map(&bus, base + 0x6000, base + 0xFFFF, program->data + 0x6000, NULL);
		}
		arc8088Map(&bus, base + 0x4000, base + 0x4FFF, board.tiles, board.tiles);
	}
}

static void soundMapSet(const struct ArcMemory* sound, const struct ArcMemory* other) {
	memset(&soundBus, 0, sizeof(soundBus));
	memset(&otherBus, 0, sizeof(otherBus));
	if (hw.sounds != TWO) {
		soundBus.readOther = firstRead, soundBus.writeOther = firstWrite;
		arc6502Map(&soundBus, 0x6000, 0x7FFF, sound->data + 0x6000, NULL);
		arc6502Map(&soundBus, 0xE000, 0xFFFF, sound->data + 0x6000, NULL);
		riot = (struct RiotBus) { .in = riotTakes, .out = riotGives, .asks = riotAsksNow };
	} else {
		soundBus.readOther = secondRead, soundBus.writeOther = secondWrite;
		for (unsigned at = 0; at < 0x4000; at += 0x400) {
			arc6502Map(&soundBus, at, at + 0x3FF, board.soundRam, board.soundRam);
		}
		arc6502Map(&soundBus, 0xC000, 0xDFFF, sound->data + 0xC000, NULL);
		arc6502Map(&soundBus, 0xE000, 0xFFFF, sound->data + 0xC000, NULL);
		otherBus.readOther = otherRead, otherBus.writeOther = otherWrite;
		for (unsigned at = 0; at < 0x2000; at += 0x400) {
			arc6502Map(&otherBus, at, at + 0x3FF, board.otherRam, board.otherRam);
		}
		arc6502Map(&otherBus, 0xC000, 0xFFFF, other->data + 0xC000, NULL);
	}
}

static bool load(char* problem, size_t size) {
	const char *const machine = arcGame.set->machine, *const init = arcGame.set->init;
	bool const isTwo = !strncmp(machine, "gottlieb2", 9);
	const struct ArcMemory *const program = arcMemory("maincpu"), *const tiles = arcMemory("bgtiles"), *const objects = arcMemory("sprites");
	const struct ArcMemory *const sound = arcMemory(isTwo ? "r2sound:audiocpu" : "r1sound:audiocpu"), *const other = arcMemory("r2sound:speechcpu");
	memset(&hw, 0, sizeof(hw));
	if (!strcmp(machine, "g2laser") || !strcmp(machine, "cobram3")) {
		snprintf(problem, size, "arqCADE can't run this set yet (%s): it plays from a laserdisc", arcGame.set->name);
		return false;
	}
	hw.isFirst = !strcmp(machine, "reactor");
	bool const speaks = hw.isFirst || !strncmp(machine, "qbert", 5) || !strcmp(machine, "gottlieb1_votrax");
	hw.sounds = isTwo ? TWO : speaks ? SPEAKS : PLAIN;
	if (!program || !tiles || !objects || !sound || (isTwo && !other) || program->size < 0x10000 || tiles->size < 0x2000 || !objects->size || sound->size < 0x10000 || (isTwo && other->size < 0x10000)) {
		snprintf(problem, size, "Something of this set (%s) is missing", machine);
		return false;
	}
	hw.romHalf = !strcmp(init, "ramtiles") || !strcmp(init, "stooges") ? 0 : !strcmp(init, "screwloo") ? 2 : !strcmp(init, "vidvince") ? 1 : 3;
	hw.halves = !strcmp(init, "screwloo") ? 0xC0 : 0x80;
	hw.outputs = !strcmp(init, "qbert") ? KNOCKS : !strcmp(init, "qbertqub") ? BANKS : !strcmp(init, "stooges") ? SELECTS : USUAL;
	hw.tileRom = tiles->data;
	if (speaks) {                                            // the first ones have the SC-01, the later ones the SC-01-A
		bool const isOld = hw.isFirst || !strcmp(machine, "qbert_old");
		hw.speechRom = isOld ? arcChipFile("votrsc01", 0x528D1C57, VOTRAX_ROM) : arcChipFile("votrsc01a", 0xFC416227, VOTRAX_ROM);
		if (!hw.speechRom) {
			snprintf(problem, size, "%s.zip, with the program of the chip that speaks, is missing", isOld ? "votrsc01" : "votrsc01a");
			return false;
		}
	}
	hw.ball[0] = arcPort("TRACKX"), hw.ball[1] = arcPort("TRACKY");
	hw.joy[0] = arcPort("P2JOY"), hw.joy[1] = arcPort("P3JOY"), hw.joy[2] = arcPort("P1JOY");
	hw.switches = arcPort(isTwo ? "SB2" : "SB1");
	answersFind();

	unsigned const plane = (unsigned) objects->size / 4;
	struct ArcLayout layout = { .width = SIDE, .height = SIDE, .planes = 4, .count = plane / 32, .step = 256 };
	for (unsigned i = 0; i < SIDE; i++) {
		layout.x[i] = i, layout.y[i] = i * SIDE;
		if (i < 4) {
			layout.plane[i] = i * plane * 8;
		}
	}
	if (!arcTilesLoad(&hw.objects, objects, &layout)) {
		snprintf(problem, size, "Its objects aren't there.");
		return false;
	}
	static const double ohms[4] = { 2000, 1000, 470, 240 };  // from each bit to the color's wire, which has 180 to ground
	double most = 0;                                         // (whatever goes to ground, all four bits are made the brightest)
	for (unsigned i = 0; i < 4; i++) {
		most += 1 / ohms[i];
	}
	for (unsigned i = 0; i < 16; i++) {
		double sum = 0;
		for (unsigned bit = 0; bit < 4; bit++) {
			sum += i >> bit & 1 ? 255 / ohms[bit] / most : 0;
		}
		hw.levels[i] = (uint8_t) (sum + 0.5);
	}
	mapSet(program);
	soundMapSet(sound, other);

	int64_t const soundHertz = isTwo ? SECOND_HERTZ : FIRST_HERTZ;
	hw.unit[MAIN] = isTwo ? 1 : FIRST_HERTZ / 2, hw.unit[SOUND] = hw.unit[OTHER] = isTwo ? MAIN_HERTZ / SECOND_HERTZ : MAIN_HERTZ / 2;
	hw.second = soundHertz * hw.unit[SOUND], hw.frame = FRAME * hw.unit[MAIN];
	static const char* const names[] = { "knocker", NULL };
	if (hw.outputs == KNOCKS) {
		arcSamplesLoad("qbert", names, problem, size);
	}

	arcOutput.width = WIDTH, arcOutput.height = ROWS;
	arcOutput.frameRate = (double) MAIN_HERTZ / FRAME, arcOutput.soundRate = SAMPLES * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.ram, hw.isFirst ? 0x2000 : sizeof(board.ram), 0x0000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.video, sizeof(board.video), 0x3800 };
	arcWatched[2] = (struct ArcWork) { board.tiles, sizeof(board.tiles), 0x4000 };
	arcWatched[3] = (struct ArcWork) { board.objects, sizeof(board.objects), 0x3000 };
	arcWatched[4] = (struct ArcWork) { board.colors, sizeof(board.colors), 0x5000 };
	if (!hw.isFirst) {
		arcKept = (struct ArcKept) { board.ram, KEPT };
		memset(board.ram, 0xFF, KEPT);                       // (as a new battery finds it)
	}
	arcStatePart(&board, sizeof(board), loadedState);
	arcStreamPart(&drum);
	arcStreamPart(&words);
	arcStreamPart(&tones[0]);
	arcStreamPart(&tones[1]);
	arcStreamPart(&recorded);
	return true;
}

static void reset(void) {
	arc8088Reset(&board.main);
	arc6502Reset(&board.sound, &soundBus);
	if (hw.sounds == TWO) {
		arc6502Reset(&board.other, &otherBus);
		for (unsigned n = 0; n < 2; n++) {
			psgPower(&board.psg[n]);
		}
		sp0250Power(&board.speech);
	} else {
		riotReset(&board.riot, &riot);
		if (hw.sounds == SPEAKS) {
			votraxPower(&board.votrax, hw.speechRom, board.votrax.hertz);
		}
		nmiSet();
	}
	board.dog = DOG;
}

static void power(void) {
	uint8_t kept[KEPT];
	memcpy(kept, board.ram, KEPT);
	memset(&board, 0, sizeof(board));
	if (!hw.isFirst) {
		memcpy(board.ram, kept, KEPT);
	}
	soundsSet();
	arc8088Power(&board.main);
	board.main.event = NEVER;
	arc6502Power(&board.sound, &soundBus);
	arc6502Power(&board.other, &otherBus);
	board.sound.event = board.other.event = NEVER;
	arcDacPower(&board.dac);
	riotPower(&board.riot);
	arcSamplesPower(&board.samples);
	board.strikes = hw.sounds == TWO ? (int64_t) NMI_CYCLES * 256 * hw.unit[OTHER] : NEVER, board.calm = NEVER;
	if (hw.sounds == SPEAKS) {
		votraxPower(&board.votrax, hw.speechRom, 950000 - (0xA0 - 0x40) * 5500);
	} else {
		board.votrax.hertz = 950000;                         // (one that isn't there: its stream has a rate all the same)
	}
	arcStreamRate(&words, hw.sounds == TWO ? (double) SECOND_HERTZ / SPEECH_CYCLES : (double) board.votrax.hertz / VOTRAX_CLOCKS, arcOutput.soundRate);
	for (unsigned n = 0; n < 2; n++) {
		psgPower(&board.psg[n]);
	}
	sp0250Power(&board.speech);
	reset();
	board.late = 1;                                          // (the blank that it starts in has begun already: its interrupt would come before the program has a stack)
}

static void frame(void) {
	if (!board.late) {
		if (!--board.dog) {
			reset();
		}
		board.main.nmi = 1;
	}
	board.late = 0;
	hw.turns = (struct Turns) { .cpus = { { runMain, &board.at[MAIN], (int32_t) hw.unit[MAIN], NULL, 0 },
		{ runSound, &board.at[SOUND], (int32_t) hw.unit[SOUND], NULL, (int32_t) board.early[SOUND] },
		{ runOther, &board.at[OTHER], (int32_t) hw.unit[OTHER], NULL, (int32_t) board.early[OTHER] } },
		.count = hw.sounds == TWO ? 3 : 2, .longest = hw.second / 60, .next = next, .happen = happen };
	turnsRun(&hw.turns, 0, hw.frame);
	drawTo(ROWS - 1);

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	int64_t const cycles = (hw.frame + board.early[SOUND]) / hw.unit[SOUND];
	arcDacTo(&board.dac, STEPS, cycles, &drum);
	arcStreamMix(&drum, sums, SAMPLES);
	if (hw.sounds == TWO) {
		speechTo(cycles);
		for (unsigned n = 0; n < 2; n++) {
			psgTo(&board.psg[n], &wiring, (cycles + board.rest) / PSG_CYCLES, &tones[n]);
			arcStreamMix(&tones[n], sums, SAMPLES);
		}
	} else {
		wordsTo(hw.sounds == SPEAKS ? hw.frame : 0);
	}
	if (hw.sounds != PLAIN) {
		arcStreamMix(&words, sums, SAMPLES);
	}
	if (hw.outputs == KNOCKS) {
		arcSamplesTo(&board.samples, SAMPLES, (unsigned) arcOutput.soundRate, &recorded);
		arcStreamMix(&recorded, sums, SAMPLES);
	}
	arcSoundFinish(sums, SAMPLES);

	arc8088Frame(&board.main, (int64_t) FRAME * arcCpuPercent / 100);
	board.at[MAIN] = paced(board.main.clock);
	arc6502Frame(&board.sound, cycles);
	board.at[SOUND] = board.sound.clock;
	arcDacFrame(&board.dac, cycles);
	board.early[SOUND] = (hw.frame + board.early[SOUND]) % hw.unit[SOUND];
	if (hw.sounds == TWO) {
		arc6502Frame(&board.other, cycles);
		board.at[OTHER] = board.other.clock, board.early[OTHER] = board.early[SOUND];
		board.speechAt -= cycles;
		for (unsigned n = 0; n < 2; n++) {
			psgFrame(&board.psg[n], (cycles + board.rest) / PSG_CYCLES);
		}
		board.rest = (uint8_t) ((cycles + board.rest) % PSG_CYCLES);
	} else {
		riotFrame(&board.riot, cycles);
		board.spokenTo -= hw.sounds == SPEAKS ? hw.frame : 0;
	}
	board.strikes -= board.strikes == NEVER ? 0 : hw.frame;
	board.calm -= board.calm == NEVER ? 0 : hw.frame;
	laterFrame(&board.later, hw.frame);
	board.drawn = 0;
}

static void mode(void) {
}

const struct ArcBoard gottliebBoard = { "Gottlieb's board of 1982", load, unload, power, frame, mode };
