/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segahang.cpp (BSD-3-Clause). */

// The boards of the sets hangon and sharrier: System 16A's layers with half its pages, a road, sprites that shrink, a second 68000
// for the road, and a Z80 with one or two YM2203s and 8 voices of samples, or a YM2151 and 16. sharrier has an i8751 too,
// which is on the first 68000's bus and asks it for its interrupts.
// Time is counted in dots. The two 68000s take turns, at most half a line long.

#include "hangon.h"
#include "s16cipher.h"
#include "s16road.h"
#include "s16video.h"
#include "scaler.h"
#include "segapcm.h"

#include "../adc0804.h"
#include "../cpu8051.h"
#include "../ppi.h"
#include "../ym2203.h"

#include "opm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OPM_NAME(x) hangonOpm##x
#include "opm.inc"

enum {
	DOT_HERTZ = 25174800 / 4, TICKS_LINE = 400, LINES = 262, TICKS_FRAME = TICKS_LINE * LINES, LINE_BLANK = S16_HEIGHT,
	Z80_HERTZ = 4000000, OPM_HERTZ = 4000000, PCM_HERTZ = 4000000, MCU_HERTZ = 8000000, SOUND_RATE = 62500,
	COLORS = S16_COLORS,
	MCU_MARK = 0x40385,         // in the main 68000's RAM: its program is there
};
enum Kind { NOTHING, PROGRAM, WORK, TILES, TEXT, SPRITES, COLOR_RAM, SUB_PROGRAM, SUB_WORK, ROAD, PORTS };
enum Sound { SOUND_2203, SOUND_2203_PAIR, SOUND_2151 };
enum { OF_PPI, OF_INPUTS, OF_SECOND_PPI, OF_ADC, OF_NOTHING };  // what a port's address is of

static struct {
	bool harrier;               // sharrier's board, and not hangon's
	bool subKey;                // it is the second 68000 whose program is encrypted
	enum Sound sound;
	uint32_t hertz;             // the 68000s'
	const uint8_t* program;
	uint32_t programSize;
	const uint8_t* subProgram;
	uint32_t subSize;
	const uint8_t* mcuRom;
	bool mcuTime;               // the controller is what runs now
	struct S16Rom graphics;
	struct ScalerRom scaler;
	struct S16RoadRom road;
	struct SegaPcmRom pcm;
	const uint32_t* in[4];
	const uint32_t* lever[4];   // NULL for an input with nothing on it
	bool subReset;              // the second 68000 has been let go
	unsigned drawn;             // lines of this picture made so far
	bool sprites;               // and its sprites, as their RAM is now
	uint16_t picture[S16_WIDTH * S16_HEIGHT];
	ScalerDots dots;
} hw;

static struct {
	uint16_t ram[0x2000], subRam[0x2000];
	uint8_t soundRam[0x800];
	struct S16Key key;
	struct ArcPpi ppi[2];
	struct S16Video video;
	struct S16Road road;
	struct SegaPcm pcm;
	struct Adc0804 adc;
	uint8_t toSound;
	uint8_t portB, portC;       // the first 8255's lines, as last looked at
	uint8_t turn;               // and the second's port A
	uint8_t irq;
	uint8_t mcuControl;         // the controller's port 1
	uint8_t late;               // power came on at the blank's start, and nobody is told of that blank, as MAME has it
	uint8_t spare;
	int64_t opmAt, pcmAt;       // how far each has run, in its own clocks from the frame's start
} board;

static struct Arc68k cpu, sub;
static struct Arc68kBus mainBus, subBus;
static struct ArcZ80 z80_;
static struct ArcZ80Bus soundBus;
static struct Arc8051 mcu;
static struct {
	struct ArcClock main, z80, opm, pcm, mcu;
} clocks;
static struct Opm opm;
static struct Ym2203 opn[2];
static struct ArcStream streams[4];  // the FM part, the PSG and the samples; the second YM2203's PSG goes with the first's
enum { STREAM_FM, STREAM_PCM, STREAM_PSG, STREAM_SECOND };

// --- The sound side ---

static void opmTo(int64_t clock) {
	static int16_t out[2 * 1024];
	while (board.opmAt < clock) {
		int64_t const some = clock - board.opmAt < 64 * 1000 ? clock - board.opmAt : 64 * 1000;
		unsigned const n = hangonOpmRun(&opm, (uint32_t) some, out);
		for (unsigned i = 0; i < n; i++) {
			arcStreamAdd(&streams[STREAM_FM], out[2 * i], out[2 * i + 1]);
		}
		board.opmAt += some;
	}
}

static int64_t opmNow(void) {
	return arcCycles(&clocks.opm, arcTicks(&clocks.z80, arcZ80Now()));
}

// (A YM2203's clock is the Z80's.)
static struct ArcStream secondPsg;

static void opnTo(int64_t clock) {
	ym2203To(&opn[0], clock, &streams[STREAM_FM], &streams[STREAM_PSG]);
	if (hw.sound == SOUND_2203_PAIR) {
		ym2203To(&opn[1], clock, &streams[STREAM_SECOND], &secondPsg);
	}
}

static void opnPins(void) {
	z80_.irq = ym2203Irq(&opn[0]);
	z80_.event = ym2203Next(&opn[0]);
}

static void soundEvent(int64_t now) {
	opnTo(now);
	opnPins();
	z80_.event = z80_.event <= now ? now + 1 : z80_.event;
}

static uint8_t opnRead(unsigned which, uint16_t port) {
	int64_t const now = arcZ80Now();
	opnTo(now);
	opnPins();
	return ym2203Read(&opn[which], port, now);
}

static void opnWrite(unsigned which, uint16_t port, uint8_t data) {
	int64_t const now = arcZ80Now();
	opnTo(now);
	ym2203Write(&opn[which], port, data, now);
	opnPins();
}

static void pcmTo(int64_t clock) {
	unsigned const divider = segaPcmDivider(&hw.pcm);
	while (board.pcmAt + divider <= clock) {
		int32_t out[2];
		segaPcmClock(&board.pcm, &hw.pcm, out);
		arcStreamAdd(&streams[STREAM_PCM], out[0], out[1]);
		board.pcmAt += divider;
	}
}

static void pcmSync(void) {
	pcmTo(arcCycles(&clocks.pcm, arcTicks(&clocks.z80, arcZ80Now())));
}

static void ppiPins(void);

static bool pcmAt(uint16_t address) {
	return hw.sound == SOUND_2203 ? address >= 0xE000 && address < 0xF000 : address >= 0xF000 && address < 0xF800;
}

static uint8_t soundRead(uint16_t address) {
	if (pcmAt(address)) {
		pcmSync();
		return board.pcm.ram[address & 0xFF];
	}
	return hw.sound == SOUND_2203 && (address & 0xF000) == 0xD000 ? opnRead(0, address) : 0xFF;
}

static void soundWrite(uint16_t address, uint8_t data) {
	if (pcmAt(address)) {
		pcmSync();
		board.pcm.ram[address & 0xFF] = data;
	} else if (hw.sound == SOUND_2203 && (address & 0xF000) == 0xD000) {
		opnWrite(0, address, data);
	}
}

static uint8_t soundIn(uint16_t port) {
	switch (port >> 6 & 3) {
	case 0:
		if (hw.sound == SOUND_2151 && (port & 1)) {
			int64_t const now = opmNow();
			return hangonOpmStatus(&opm, (uint32_t) (now > board.opmAt ? now - board.opmAt : 0));
		}
		return hw.sound == SOUND_2203_PAIR ? opnRead(0, port) : 0xFF;
	case 1:
		arcPpiTaken(&board.ppi[0], 0);
		ppiPins();
		return board.toSound;
	case 3:
		return hw.sound == SOUND_2203_PAIR ? opnRead(1, port) : 0xFF;
	default:
		return 0xFF;
	}
}

static void soundOut(uint16_t port, uint8_t data) {
	unsigned const place = port >> 6 & 3;
	if (hw.sound == SOUND_2203_PAIR && (place == 0 || place == 3)) {
		opnWrite(place == 3, port, data);
	} else if (hw.sound == SOUND_2151 && place == 0) {
		if (port & 1) {
			opmTo(opmNow());
			hangonOpmWrite(&opm, data);
		} else {
			hangonOpmAddress(&opm, data);
		}
	}
}

// The time by the processor that is running, the first 68000 or the controller
static uint64_t nowTicks(void) {
	return hw.mcuTime ? arcTicks(&clocks.mcu, mcu.clock) : arcTicks(&clocks.main, arc68kNow());
}

static void soundSync(void) {
	arcZ80Run(&z80_, &soundBus, arcCycles(&clocks.z80, nowTicks()));
}

// --- The picture ---

static void makeSprites(void) {
	(hw.harrier ? scalerSharrier : scalerHangon)(board.video.sprite, hw.harrier ? 0x800 : 0x400, &hw.scaler, hw.dots);
	hw.sprites = true;
}

static void drawLine(unsigned y, uint16_t* o) {
	uint8_t over[S16_WIDTH] = { 0 };
	memset(o, 0, S16_WIDTH * sizeof(*o));
	s16RoadLine(&board.road, &hw.road, y, false, o);
	s16aLayer(&board.video, &hw.graphics, 1, y, false, o, over);
	s16aLayer(&board.video, &hw.graphics, 0, y, false, o, over);
	s16RoadLine(&board.road, &hw.road, y, true, o);
	s16aText(&board.video, &hw.graphics, y, 8, o, over);
	const uint16_t* const dots = hw.dots[y];
	if (hw.harrier) {
		for (unsigned x = 0; x < S16_WIDTH; x++) {
			uint16_t const dot = dots[x];
			if (dot != SCALER_NONE && 1u << ((dot >> 9 & 2) | 1) > over[x]) {
				o[x] = (dot & 0x80F) == 0x00A ? o[x] + COLORS : 0x400 | (dot & 0x3FF);
			}
		}
	} else {
		// (A line of the first 8255 says whether a sprite's last color darkens or lights what is behind it.)
		uint16_t const other = board.portB & 0x40 ? COLORS : 2 * COLORS;
		for (unsigned x = 0; x < S16_WIDTH; x++) {
			uint16_t const dot = dots[x];
			if (dot != SCALER_NONE && 1u << (dot >> 10 & 3) > over[x]) {
				o[x] = (dot & 0x3F0) == 0x3F0 ? o[x] + other : 0x400 | (dot & 0x3FF);
			}
		}
	}
}

static void drawTo(unsigned line) {
	line = line > S16_HEIGHT ? S16_HEIGHT : line;
	if (line > hw.drawn && board.video.shown && !hw.sprites) {
		makeSprites();
	}
	for (; hw.drawn < line; hw.drawn++) {
		uint16_t* const o = hw.picture + hw.drawn * S16_WIDTH;
		if (board.video.shown) {
			drawLine(hw.drawn, o);
		} else {
			memset(o, 0xFF, S16_WIDTH * sizeof(*o));
		}
	}
}

// Something the picture depends on is about to change: what the beam has passed is as it was.
static void drawNow(void) {
	uint64_t const line = nowTicks() / TICKS_LINE;  // from the blank's start
	if (line >= LINES - LINE_BLANK) {
		drawTo((unsigned) line - (LINES - LINE_BLANK) + 1);
	}
}

static void drawColors(void) {
	static uint32_t rgb[4 * COLORS];
	if (hw.harrier) {
		s16Colors(board.video.color, COLORS, rgb);
	} else {
		// Every color dark, then every one lit
		static uint16_t color[COLORS];
		static uint32_t lit[2 * COLORS];
		for (unsigned i = 0; i < COLORS; i++) {
			color[i] = board.video.color[i] | 0x8000;
		}
		s16Colors(color, COLORS, lit);
		memcpy(rgb + 2 * COLORS, lit + COLORS, COLORS * sizeof(*rgb));
		for (unsigned i = 0; i < COLORS; i++) {
			color[i] &= 0x7FFF;
		}
		s16Colors(color, COLORS, rgb);
	}
	for (unsigned i = 0; i < S16_WIDTH * S16_HEIGHT; i++) {
		arcPicture[i] = hw.picture[i] == 0xFFFF ? 0 : rgb[hw.picture[i] & (4 * COLORS - 1)];
	}
}

// --- Controls, and what the 8255s lead to ---

static void leverSync(void) {
	const uint32_t* const from = hw.lever[board.turn >> 2 & 3];
	adc0804To(&board.adc, (int64_t) nowTicks(), from ? (uint8_t) *from : 0);
}

// Port A is the byte for the Z80, whose NMI is /OBF. Port B: bit 7 is to turn the picture over (which no cabinet here does), 6
// chooses what shadows are, 5 low holds the Z80 in reset, 4 lights the screen, 3 and 2 are lamps, 1 and 0 the coin counters.
// Port C: 2 and 1 low give the layers' columns and rows places of their own; 0 low is silence.
static void ppiPins(void) {
	uint8_t const b = arcPpiPins(&board.ppi[0], 1, 0), c = arcPpiPins(&board.ppi[0], 2, 0);
	board.toSound = arcPpiPins(&board.ppi[0], 0, 0);
	if ((b ^ board.portB) & 0x50) {
		drawNow();
		board.video.shown = b >> 4 & 1;
	}
	board.portB = b;
	if ((c ^ board.portC) & 6) {
		drawNow();
		board.video.columns = !(c & 4), board.video.rows = !(c & 2);
	}
	if (board.portC & ~c & 0x80) {
		z80_.nmi = 1;
	}
	board.portC = c;
	bool const held = !(b & 0x20);
	if (held != z80_.held) {
		if (!held) {
			arcZ80Reset(&z80_);
			if (hw.sound != SOUND_2151) {
				opnPins();
			}
		}
		z80_.held = held;
	}
}

// Port A: bit 6 low is the second 68000's interrupt, 5 holds it in reset, 3 and 2 choose the converter's input.
static void secondPins(void) {
	uint8_t const a = arcPpiPins(&board.ppi[1], 0, 0);
	leverSync();
	arc68kIrq(&sub, a & 0x40 ? 0 : 4);
	bool const held = a & 0x20;
	if (held != sub.held) {
		sub.held = held;
		if (!held) {
			hw.subReset = true;
			arc68kStop();
		}
	}
	board.turn = a;
}

static unsigned portOf(uint32_t address) {
	if (hw.harrier) {
		return address >> 4 & 3;
	}
	switch (address & 0x3020) {
	case 0x0000: return OF_PPI;
	case 0x1000: return OF_INPUTS;
	case 0x3000: return OF_SECOND_PPI;
	case 0x3020: return OF_ADC;
	default: return OF_NOTHING;
	}
}

static uint16_t portRead(uint32_t address) {
	unsigned const n = address >> 1 & 3;
	switch (portOf(address)) {
	case OF_PPI:
		return 0xFF00 | arcPpiRead(&board.ppi[0], n, 0);
	case OF_INPUTS:
		return 0xFF00 | (uint16_t) *hw.in[n];
	case OF_SECOND_PPI:
		leverSync();
		return 0xFF00 | arcPpiRead(&board.ppi[1], n, n == 2 && !board.adc.ready ? 0x40 : 0);
	case OF_ADC:
		leverSync();
		return 0xFF00 | adc0804Read(&board.adc);
	default:
		return 0xFFFF;
	}
}

static void portWrite(uint32_t address, uint8_t data) {
	unsigned const n = address >> 1 & 3;
	switch (portOf(address)) {
	case OF_PPI:
		soundSync();
		arcPpiWrite(&board.ppi[0], n, data);
		ppiPins();
		break;
	case OF_SECOND_PPI:
		arcPpiWrite(&board.ppi[1], n, data);
		secondPins();
		break;
	case OF_ADC:
		leverSync();
		adc0804Start(&board.adc, (int64_t) nowTicks(), ADC0804_CLOCKS * 6);
		break;
	default:
		break;
	}
}

// --- The first 68000 ---

struct Place {
	uint32_t first, last;
	uint8_t kind[2];  // on hangon's board and on sharrier's: NOTHING for a place of the other
};
static const struct Place places[] = {
	{ 0x000000, 0x03FFFF, { PROGRAM, PROGRAM } },
	{ 0x20C000, 0x20FFFF, { WORK, NOTHING } }, { 0x400000, 0x403FFF, { TILES, NOTHING } }, { 0x410000, 0x410FFF, { TEXT, NOTHING } },
	{ 0x600000, 0x6007FF, { SPRITES, NOTHING } }, { 0xA00000, 0xA00FFF, { COLOR_RAM, NOTHING } },
	{ 0xC00000, 0xC3FFFF, { SUB_PROGRAM, NOTHING } }, { 0xC7C000, 0xC7FFFF, { SUB_WORK, NOTHING } }, { 0xE00000, 0xFFFFFF, { PORTS, NOTHING } },
	{ 0x040000, 0x043FFF, { NOTHING, WORK } }, { 0x100000, 0x107FFF, { NOTHING, TILES } }, { 0x108000, 0x108FFF, { NOTHING, TEXT } },
	{ 0x110000, 0x110FFF, { NOTHING, COLOR_RAM } }, { 0x124000, 0x127FFF, { NOTHING, SUB_WORK } }, { 0x130000, 0x130FFF, { NOTHING, SPRITES } },
	{ 0x140000, 0x14FFFF, { NOTHING, PORTS } },
	{ 0xC68000, 0xC68FFF, { ROAD, ROAD } },
};

static enum Kind kindAt(uint32_t address, uint32_t* at) {
	for (unsigned i = 0; i < sizeof(places) / sizeof(places[0]); i++) {
		if (address >= places[i].first && address <= places[i].last && places[i].kind[hw.harrier]) {
			*at = address - places[i].first;
			return places[i].kind[hw.harrier];
		}
	}
	return NOTHING;
}

static void irq(int level) {
	board.irq = (uint8_t) level;
	arc68kIrq(&cpu, level);
}

static void irqTaken(int level) {
	(void) level;
	if (!hw.mcuRom) {  // (the controller holds its own until it has done with it)
		irq(0);
	}
}

static inline void put(uint16_t* at, uint16_t data, uint16_t mask) {
	*at = (uint16_t) ((*at & ~mask) | (data & mask));
}

static uint16_t mainRead(uint32_t address, uint16_t mask) {
	uint32_t at = 0;
	switch (kindAt(address, &at)) {
	case SPRITES:
		return board.video.sprite[at >> 1];
	case PORTS:
		return mask & 0xFF ? portRead(address) : 0xFFFF;
	default:
		return 0xFFFF;
	}
}

static void mainWrite(uint32_t address, uint16_t data, uint16_t mask) {
	uint32_t at = 0;
	switch (kindAt(address, &at)) {
	case SPRITES:
		put(&board.video.sprite[at >> 1], data, mask);
		hw.sprites = false;
		break;
	case TEXT:
		if (at >= 0xE80) {  // the layers' places and pages
			drawNow();
		}
		put(&board.video.text[at >> 1], data, mask);
		break;
	case PORTS:
		if (mask & 0xFF) {
			portWrite(address, (uint8_t) data);
		}
		break;
	default:
		break;
	}
}

static void mapAll(void) {
	for (uint32_t page = 0; page < ARC_68K_PAGES; page++) {
		uint32_t at = 0;
		uint8_t* write = NULL;
		const uint8_t* read = NULL;
		switch (kindAt(page << ARC_68K_PAGE, &at)) {
		case PROGRAM: read = at < hw.programSize ? hw.program + at : NULL; break;
		case SUB_PROGRAM: read = at < hw.subSize ? hw.subProgram + at : NULL; break;
		case WORK: read = write = (uint8_t*) board.ram + at; break;
		case SUB_WORK: read = write = (uint8_t*) board.subRam + at; break;
		case TILES: read = write = (uint8_t*) board.video.tile + at; break;
		case TEXT: read = (const uint8_t*) board.video.text; break;
		case COLOR_RAM: read = write = (uint8_t*) board.video.color; break;
		case ROAD: read = write = (uint8_t*) board.road.ram; break;
		default: break;
		}
		mainBus.read[page] = read, mainBus.write[page] = write;
	}
	for (uint32_t base = 0; base < 0x1000000; base += 0x80000) {
		arc68kMap(&subBus, base, base + hw.subSize - 1, hw.subProgram, NULL);
		arc68kMap(&subBus, base + 0x68000, base + 0x68FFF, board.road.ram, board.road.ram);
		arc68kMap(&subBus, base + 0x7C000, base + 0x7FFFF, board.subRam, board.subRam);
	}
	s16CipherMap();
}

static uint16_t subRead(uint32_t address, uint16_t mask) {
	(void) address, (void) mask;
	return 0xFFFF;
}

static void subWrite(uint32_t address, uint16_t data, uint16_t mask) {
	(void) address, (void) data, (void) mask;
}

// --- The controller, an i8751 ---

// Its port 1: bits 6 and 5 to 3 are the bus's A20 and A18 to A16, and the lowest three, low, ask the 68000 for an interrupt.
static uint32_t mcuTarget(uint16_t address) {
	return (board.mcuControl & 0x40u) << 14 | (board.mcuControl & 0x38u) << 13 | (address ^ 1u);
}

static uint8_t mcuRead(uint16_t address) {
	return arc68kByteRead(&mainBus, mcuTarget(address));
}

static void mcuWrite(uint16_t address, uint8_t data) {
	uint32_t const target = mcuTarget(address);
	if (!arcMameLike || target != MCU_MARK) {
		arc68kByteWrite(&mainBus, target, data);
	}
}

// Its program starts by summing its own ROM. Then it has AF on this port for a tenth of a second, and never again; clears a mark in the
// 68000's RAM; and waits for longer than the 68000's program takes from its reset to setting that mark. From then on the game has no
// stick if the mark isn't there. So AF has to be what resets the 68000: its program, started with the controller's, would have set the
// mark long before it is cleared. (MAME drops that one write instead.)
static void mcuHolds(bool held) {
	if (cpu.held && !held) {
		arc68kReset(&cpu, &mainBus);
	}
	cpu.held = held;
}

static void mcuOut(unsigned port, uint8_t data) {
	if (port == 1) {
		irq(~data & 7);
		board.mcuControl = data;
		mcuHolds(!arcMameLike && (data & 0x78) == 0x28);
	}
}

static struct Arc8051Bus mcuBus = { .read = mcuRead, .write = mcuWrite, .out = mcuOut };

static void mcuTo(uint64_t ticks) {
	hw.mcuTime = true;
	arc8051Run(&mcu, &mcuBus, arcCycles(&clocks.mcu, ticks));
	hw.mcuTime = false;
}

// --- Turns ---

static void runTo(uint64_t ticks) {
	int64_t const until = arcCycles(&clocks.main, ticks);
	while (cpu.clock < until) {
		arc68kRun(&cpu, &mainBus, until);
		if (hw.subReset) {
			hw.subReset = false;
			sub.clock = sub.clock > cpu.clock ? sub.clock : cpu.clock;
			if (hw.subKey) {
				s16CipherReset();
			}
			arc68kReset(&sub, &subBus);
		}
	}
	arc68kRun(&sub, &subBus, until);
}

// --- Loading ---

static void clocksSet(void) {
	clocks.main.hertz = (uint64_t) hw.hertz * arcCpuPercent / 100, clocks.z80.hertz = Z80_HERTZ;
	clocks.opm.hertz = OPM_HERTZ, clocks.pcm.hertz = PCM_HERTZ, clocks.mcu.hertz = MCU_HERTZ / ARC_8051_DIVIDER;
	struct ArcClock* const all = &clocks.main;
	for (unsigned i = 0; i < sizeof(clocks) / sizeof(*all); i++) {
		all[i].base = DOT_HERTZ;
		all[i].rest %= DOT_HERTZ;
	}
}

static void stateLoaded(void) {
	arc68kLoaded(&cpu);
	arc68kLoaded(&sub);
	arcZ80Loaded(&z80_);
	arc8051Loaded(&mcu);
	hangonOpmLoaded(&opm);
	ym2203Loaded(&opn[0]);
	ym2203Loaded(&opn[1]);
	for (unsigned i = 0; i < 4; i++) {
		arcStreamLoaded(&streams[i]);
	}
	arcStreamLoaded(&secondPsg);
	s16VideoLoaded(&board.video);
	board.opmAt = board.opmAt < -100000 || board.opmAt > 100000 ? 0 : board.opmAt;
	board.pcmAt = board.pcmAt < -100000 || board.pcmAt > 100000 ? 0 : board.pcmAt;
	board.irq &= 7;
	clocksSet();
	mapAll();
	arc68kIrq(&cpu, board.irq);
	if (hw.sound != SOUND_2151) {
		opnPins();
	}
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const program = arcMemory("maincpu");
	struct ArcMemory* const second = arcMemory("subcpu");
	struct ArcMemory* const tiles = arcMemory("gfx1");
	struct ArcMemory* const sprites = arcMemory("sprites");
	struct ArcMemory* const zoom = arcMemory("sprites:zoom");
	struct ArcMemory* const road = arcMemory("segaic16road");
	struct ArcMemory* const sound = arcMemory("soundcpu");
	struct ArcMemory* const pcm = arcMemory("pcm");
	memset(&hw, 0, sizeof(hw));
	static const struct {
		const char* machine;
		bool harrier;
		uint8_t sound, cipher;
		uint32_t hertz;
	} machines[] = {
		{ "hangon", false, SOUND_2203, S16_PLAIN, DOT_HERTZ }, { "shangupb", false, SOUND_2151, S16_PLAIN, 10000000 },
		{ "shangonro", false, SOUND_2151, S16_FD1094, 10000000 },
		{ "sharrier", true, SOUND_2203, S16_PLAIN, 10000000 },
		{ "enduror", true, SOUND_2151, S16_FD1089B, 10000000 }, { "enduror1", true, SOUND_2203, S16_FD1089B, 10000000 },
		{ "endurord", true, SOUND_2151, S16_PLAIN, 10000000 }, { "enduror1d", true, SOUND_2203, S16_PLAIN, 10000000 },
		{ "endurobl", true, SOUND_2203, S16_MOVED, 10000000 }, { "endurob2", true, SOUND_2203_PAIR, S16_PLAIN, 10000000 },
	};
	int cipher = -1;
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		if (!strcmp(set->machine, machines[i].machine)) {
			cipher = machines[i].cipher;
			hw.harrier = machines[i].harrier, hw.sound = machines[i].sound, hw.hertz = machines[i].hertz;
		}
	}
	hw.subKey = cipher == S16_FD1094;
	if (cipher < 0) {
		snprintf(problem, size, "arqCADE can't run this set yet (%s, %s)", set->machine, set->init);
		return false;
	}
	if (!program || !second || !tiles || !sprites || !zoom || !road || !sound || !pcm || !pcm->size || (pcm->size & (pcm->size - 1)) || sound->size < 0x8000
			|| second->size < 0x1000 || zoom->size < 0x2000) {
		snprintf(problem, size, "arqCADE has no board for this set");
		return false;
	}
	arcWordsToHost(program->data, program->size);
	arcWordsToHost(second->data, second->size);
	if (!s16Tiles(&hw.graphics, tiles->data, (uint32_t) tiles->size)
			|| !s16RoadLoad(&hw.road, hw.harrier ? S16_ROAD_SHARRIER : S16_ROAD_HANGON, road->data, (uint32_t) road->size)) {
		snprintf(problem, size, "There isn't enough memory");
		return false;
	}
	hw.pcm = hw.sound == SOUND_2203 ? (struct SegaPcmRom) { .data = pcm->data, .mask = (uint32_t) pcm->size - 1, .voices = 8 }
		: (struct SegaPcmRom) { .data = pcm->data, .mask = (uint32_t) pcm->size - 1, .voices = 16, .bankShift = 12, .bankMask = 0x70 };
	hw.program = program->data, hw.programSize = program->size < 0x40000 ? (uint32_t) program->size : 0x40000;
	hw.subProgram = second->data, hw.subSize = second->size < 0x40000 ? (uint32_t) second->size : 0x40000;
	hw.graphics.fourPages = true;
	hw.scaler = (struct ScalerRom) { sprites->data, (uint32_t) (sprites->size / (hw.harrier ? 0x20000 : 0x10000)), zoom->data };
	hw.road.colors = 0x038, hw.road.ground = 0x7C0, hw.road.sky = 0x7C0;
	if (hw.harrier) {
		const struct ArcMemory* const rom = arcMemory("mcu");
		if (!strcmp(set->machine, "sharrier")) {
			if (!rom || rom->size < 0x1000) {
				snprintf(problem, size, "This set's controller is missing");
				return false;
			}
			hw.mcuRom = mcuBus.rom = rom->data, mcuBus.mask = 0xFFF;
		}
	}
	memset(&mainBus, 0, sizeof(mainBus));
	mainBus.readOther = mainRead, mainBus.writeOther = mainWrite, mainBus.acknowledge = irqTaken;
	memset(&subBus, 0, sizeof(subBus));
	subBus.readOther = subRead, subBus.writeOther = subWrite;
	if (!s16CipherLoad((enum S16Cipher) cipher, hw.subKey ? second : program, hw.subKey ? &subBus : &mainBus, &board.key, problem, size)) {
		return false;
	}
	static const char* const in[2][4] = { { "SERVICE", "COINAGE", "DSW", "UNKNOWN" }, { "SERVICE", "UNKNOWN", "COINAGE", "DSW" } };
	for (unsigned i = 0; i < 4; i++) {
		char tag[8];
		hw.in[i] = arcPort(in[hw.harrier][i]);
		snprintf(tag, sizeof(tag), "ADC%u", i);
		hw.lever[i] = arcPort(tag) != arcPort("") ? arcPort(tag) : NULL;
	}

	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut;
	soundBus.event = hw.sound == SOUND_2151 ? NULL : soundEvent;
	arcZ80Map(&soundBus, 0, 0x7FFF, sound->data, NULL);
	if (hw.sound == SOUND_2203) {
		arcZ80Map(&soundBus, 0xC000, 0xC7FF, board.soundRam, board.soundRam);
		arcZ80Map(&soundBus, 0xC800, 0xCFFF, board.soundRam, board.soundRam);
	} else {
		arcZ80Map(&soundBus, 0xF800, 0xFFFF, board.soundRam, board.soundRam);
	}

	arcOutput.width = S16_WIDTH, arcOutput.height = S16_HEIGHT;
	arcOutput.frameRate = (double) DOT_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), hw.harrier ? 0x040000 : 0x20C000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.video.tile, hw.harrier ? 0x8000 : 0x4000, hw.harrier ? 0x100000 : 0x400000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.video.text, sizeof(board.video.text), hw.harrier ? 0x108000 : 0x410000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.video.color, sizeof(board.video.color), hw.harrier ? 0x110000 : 0xA00000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.video.sprite, hw.harrier ? 0x1000 : 0x800, hw.harrier ? 0x130000 : 0x600000 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.road.ram, sizeof(board.road.ram), 0 };
	arcStatePart(&board, sizeof(board), NULL);
	arcStatePart(&cpu, sizeof(cpu), NULL);
	arcStatePart(&sub, sizeof(sub), NULL);
	arcStatePart(&clocks, sizeof(clocks), NULL);
	arcStatePart(&z80_, sizeof(z80_), NULL);
	arcStatePart(&mcu, sizeof(mcu), NULL);
	arcStatePart(&opm, sizeof(opm), NULL);
	arcStatePart(opn, sizeof(opn), NULL);
	for (unsigned i = 0; i < 4; i++) {
		arcStreamPart(&streams[i]);
	}
	arcStreamPart(&secondPsg);
	arcStatePart(NULL, 0, stateLoaded);
	return true;
}

static void unload(void) {
	free(hw.graphics.tiles);
	free(hw.road.dots);
	s16CipherFree();
	memset(&hw, 0, sizeof(hw));
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(&clocks, 0, sizeof(clocks));
	clocksSet();
	s16VideoPower(&board.video);
	board.video.shown = 0;
	board.video.columns = board.video.rows = 1;  // (an 8255's lines are low until the program sets it)
	arcPpiReset(&board.ppi[0]);
	arcPpiReset(&board.ppi[1]);
	segaPcmPower(&board.pcm);
	hangonOpmPower(&opm);
	hangonOpmReset(&opm);
	ym2203Power(&opn[0]);
	ym2203Power(&opn[1]);
	bool const fm = hw.sound != SOUND_2151;
	arcStreamSet(&streams[STREAM_FM], fm ? (double) Z80_HERTZ / YM2203_FM : SOUND_RATE, SOUND_RATE, fm ? 0.15 : 0.30);
	arcStreamSet(&streams[STREAM_SECOND], (double) Z80_HERTZ / YM2203_FM, SOUND_RATE, 0.15);
	arcStreamSet(&streams[STREAM_PSG], (double) Z80_HERTZ / YM2203_PSG, SOUND_RATE, 0.05);
	arcStreamSet(&secondPsg, (double) Z80_HERTZ / YM2203_PSG, SOUND_RATE, 0.05);
	arcStreamSet(&streams[STREAM_PCM], (double) PCM_HERTZ / segaPcmDivider(&hw.pcm), SOUND_RATE, fm ? 0.40 : 0.70);
	arcZ80Power(&z80_);
	z80_.vector = 0xFF;
	z80_.event = INT64_MAX;
	z80_.held = 1;
	memset(&mcu, 0, sizeof(mcu));
	arc8051Reset(&mcu);
	board.mcuControl = 0xFF;
	mapAll();
	s16CipherReset();
	arc68kPower(&sub, &subBus);
	arc68kPower(&cpu, &mainBus);
	hw.subReset = false;
	arc68kIrq(&sub, 4);
	irq(0);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clocks.main.hertz = (uint64_t) hw.hertz * arcCpuPercent / 100;
	hw.drawn = 0, hw.sprites = false;
	if (!hw.mcuRom && !board.late) {
		irq(4);
	}
	unsigned const parts = hw.mcuRom ? 4 : 2;
	for (unsigned i = 0; i < LINES; i++) {
		mcu.int0 = i < LINES - LINE_BLANK && !board.late;
		for (unsigned k = 1; k <= parts; k++) {
			uint64_t const until = (uint64_t) i * TICKS_LINE + TICKS_LINE * k / parts;
			runTo(until);
			if (hw.mcuRom) {
				mcuTo(until);
			}
		}
		arcZ80Run(&z80_, &soundBus, arcCycles(&clocks.z80, (uint64_t) (i + 1) * TICKS_LINE));
	}
	board.late = 0;
	const uint32_t* const from = hw.lever[board.turn >> 2 & 3];
	adc0804To(&board.adc, TICKS_FRAME, from ? (uint8_t) *from : 0);
	board.adc.done -= board.adc.busy ? TICKS_FRAME : board.adc.done;
	drawTo(S16_HEIGHT);
	drawColors();

	static int32_t sums[2 * ARC_SOUND_MAX];
	int64_t const z80Cycles = arcCycles(&clocks.z80, TICKS_FRAME);
	if (hw.sound == SOUND_2151) {
		opmTo(arcCycles(&clocks.opm, TICKS_FRAME));
	} else {
		opnTo(z80Cycles);
	}
	pcmTo(arcCycles(&clocks.pcm, TICKS_FRAME));
	// (The PSG's samples are at the mixing rate, as the YM2151's are.)
	unsigned const n = streams[hw.sound == SOUND_2151 ? STREAM_FM : STREAM_PSG].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&streams[STREAM_FM], sums, n);
	arcStreamMix(&streams[STREAM_PCM], sums, n);
	if (hw.sound != SOUND_2151) {
		arcStreamMix(&streams[STREAM_PSG], sums, n);
	}
	if (hw.sound == SOUND_2203_PAIR) {
		arcStreamMix(&streams[STREAM_SECOND], sums, n);
		arcStreamMix(&secondPsg, sums, n);
	}
	if (!(board.portC & 1)) {
		memset(sums, 0, 2 * n * sizeof(sums[0]));
	}
	arcSoundFinish(sums, n);
	int64_t const passed = arcClockFrame(&clocks.z80, TICKS_FRAME);
	arcZ80Frame(&z80_, passed);
	if (hw.sound != SOUND_2151) {
		ym2203Frame(&opn[0], passed);
		ym2203Frame(&opn[1], hw.sound == SOUND_2203_PAIR ? passed : 0);
		opnPins();
	} else {
		board.opmAt -= arcClockFrame(&clocks.opm, TICKS_FRAME);
	}
	board.pcmAt -= arcClockFrame(&clocks.pcm, TICKS_FRAME);
	if (hw.mcuRom) {
		mcu.clock -= arcClockFrame(&clocks.mcu, TICKS_FRAME);
	}
	int64_t const cycles = arcClockFrame(&clocks.main, TICKS_FRAME);
	arc68kFrame(&cpu, cycles);
	arc68kFrame(&sub, cycles);
}

static void mode(void) {
}

const struct ArcBoard hangonBoard = { "Sega's boards of hangon and sharrier", load, unload, power, frame, mode };
