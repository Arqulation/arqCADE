/* Copyright (c) Nicola Salmoria, Mike Coates, Frank Palazzolo, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's bally/astrocde.cpp and bally/astrocde_v.cpp (BSD-3-Clause). */

// Bally's and Midway's boards of 1978 to 1983 with the custom chips of the home computer that Bally built: a Z80, a picture of 320 x 204 dots of two bits
// in memory, which takes one set of four colors to the left of a line and another to its right, and a chip that every write to the ROM's addresses passes: it
// shifts, turns, spreads and mixes the data on its way to the picture. Later boards have another one that copies whole rectangles, stars that a noise makes
// where a color is switched to them, or a picture of four bits a dot in four pages. The sounds come from a custom chip too, or two of them, and on two games a
// Votrax speaks; the first one's sounds are circuits, played from recordings here.

#include "astrocadeio.h"
#include "astrocde.h"
#include "blank.h"
#include "../discrete/node.h"
#include "../samples.h"
#include "../votrax.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	DOTS = 7159090, MAIN_HERTZ = 1789772, LINE = 455, LINES = 262, FRAME = LINE * LINES,        // times are in dots, from the start of the blank
	WIDTH = 352, HEIGHT = 240, BLANK_LINES = LINES - HEIGHT, SOUNDS = 799,
	TOP = 22, LEFT = 4, ACROSS = 80,                 // where the chips' own picture begins: a line, and a byte; and how many bytes it is wide
	PICTURE = 0x4000, PAGES = 4, RAM = 0x4000, RAM_AT = 0xC000, KEPT = 0x800, LOCKED = 0x40,
	NOISE = (1 << 17) - 1, DOG = 128, IO_EARLY = 3, MOST_LINES = 2,
};
#define NEVER INT64_MAX
enum Kind { SEAWOLF, BASES, ZAP, WOW, GORF, ROBBY, PROFESSOR, DEMONS };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, soundClock;               // (the sound chips' is the same but for a player's setting)
	struct AstrocadeSound sound[2];
	struct Votrax votrax;
	struct ArcSamples recorded;
	int64_t off;                                     // when the interrupt's line is let go of
	int64_t spokenTo;
	uint64_t frames;
	int32_t filter[4];                               // the capacitors behind the Votrax
	uint8_t picture[PICTURE], ram[RAM], kept[KEPT], locked[LOCKED];
	uint16_t pens[16];                               // of the picture with four bits a dot
	uint8_t colors[8];
	uint8_t mode, split, border, seen;               // seen: how many of its lines
	uint8_t vector, asks, askLine, height, width;    // asks: which interrupts; the last two are where a light pen was
	uint8_t control, expands, turns, before, turning[4], ink[2], touched;  // of the chip that writes pass
	uint16_t source, target;                         // and the one that copies rectangles
	uint8_t copyMode, skip, across, down;
	uint8_t sparkle[4];
	uint8_t readPage, writePage, seenPage, touchedToo, map[4], strip, shift, mix;
	uint16_t mask;
	uint8_t bank, bankHigh;
	uint8_t isOpen;                                  // the RAM that is protected can be written once
	uint8_t holds;                                   // the interrupt's line stays until it is taken
	uint8_t dog, begun, late, quiet;                 // quiet: gorf's first chip isn't heard, the Votrax is
	uint8_t select, ballAt, was[2];                  // seawolf2's last two sounds
} board;
static uint16_t pages[PAGES][PICTURE];
static struct {
	enum Kind kind;
	bool isDeep, copies, isColor, hasStars, speaks, isStereo, hasDog;
	unsigned sounds, dogPort;
	const uint8_t *rom, *banks, *more;
	uint8_t* speechRom;
	const uint32_t *in[4], *monitor, *ball[4];
	struct { struct ArcPortLine line; uint8_t port; } lines[MOST_LINES];
	unsigned lineCount;
	uint32_t pens[4096];
	uint8_t* stars;
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream voices[2], words, recordings;
static struct { int64_t cycle; int line; } due;      // the line of the picture that is drawn when the processor's turn is over, and when that is; or -1

// --- Time ---

static uint64_t now(void) {                          // of the access that the processor makes
	int64_t const cycles = arcZ80Now() - IO_EARLY;
	return arcTicks(&board.clock, cycles < 0 ? 0 : (uint64_t) cycles);
}

static int64_t lineAt(unsigned line) {               // where in a frame a line of the monitor starts
	return (int64_t) ((line + BLANK_LINES) % LINES) * LINE;
}

// --- The picture ---

static void lineDraw(unsigned y) {
	if (arcPictureSkipped) {
		return;
	}
	uint32_t* const to = &arcPicture[y * WIDTH];
	unsigned const row = (y + LINES - TOP) % LINES;
	bool const isSeen = row < board.seen;
	if (hw.isDeep) {
		const uint16_t* const from = &pages[board.seenPage][row * ACROSS & (PICTURE - 1)];
		for (unsigned x = 0; x < WIDTH / 4; x++) {
			unsigned const data = isSeen && x >= LEFT && x < LEFT + ACROSS ? from[x - LEFT] : 0;
			for (unsigned i = 0; i < 4; i++) {
				to[4 * x + i] = hw.pens[board.pens[data >> (12 - 4 * i) & 15]];
			}
		}
		return;
	}
	unsigned const step = 2 - board.mode, colorMask = hw.isColor || (hw.monitor && *hw.monitor & 1) ? 0x1F0 : 0;
	const uint8_t* from = board.picture + row / step * (ACROSS / step);
	uint32_t star = row * LINE, spark = 0;
	if (hw.hasStars) {
		spark = (uint32_t) ((board.frames * FRAME % NOISE + y * LINE) % NOISE);
	}
	for (unsigned x = 0; x < WIDTH / 4; x += step) {
		int const at = (int) x - LEFT;
		const uint8_t* const colors = board.colors + (at < board.split ? 4 : 0);
		unsigned data = isSeen && at >= 0 && at < ACROSS ? *from++ : board.border;
		for (unsigned i = 0; i < 4; i++, data <<= 2) {
			unsigned const dot = data >> 6 & 3;
			unsigned color = colors[dot] * 2u, light = color & 15;
			if (hw.hasStars) {
				if (!board.sparkle[dot]) {
					if (dot || hw.stars[star] & 0x10) {
						light = hw.stars[spark] & 15;
					} else {
						color = light = 0;
					}
				}
				star++, spark = spark + 1 >= NOISE ? 0 : spark + 1;
			}
			uint32_t const pen = hw.pens[(color & colorMask) | light];
			for (unsigned k = 0; k < step; k++) {
				to[4 * x + i * step + k] = pen;
			}
		}
	}
}

static void lineEnd(void) {
	if (due.line >= 0) {
		lineDraw((unsigned) due.line);
		due.line = -1;
	}
}

static void changes(void) {                          // before a write changes what is seen: its instruction may have begun while the line before was drawn
	if (arcZ80Now() - IO_EARLY >= due.cycle) {
		lineEnd();
	}
}

// --- The picture with four bits a dot ---

static uint8_t pageRead(unsigned at) {
	unsigned const data = (unsigned) pages[board.readPage][at] >> board.shift;
	return (uint8_t) ((data >> 6 & 0xC0) | (data >> 4 & 0x30) | (data >> 2 & 0x0C) | (data & 0x03));
}

static void pageWrite(unsigned at, uint8_t data) {
	unsigned const old = pages[board.writePage][at];
	unsigned result = 0;
	for (unsigned i = 0; i < 4; i++) {
		unsigned const is = board.map[data >> (6 - 2 * i) & 3], was = old >> (12 - 4 * i) & 15;
		unsigned dot = is;
		switch (board.mix) {
		case 1: dot = is ^ was; break;
		case 2: dot = is ? is : was; break;
		case 3: dot = was ? was : is; break;
		default: break;
		}
		result = result << 4 | dot;
		// what met what there, for the program to ask
		board.touchedToo |= (was == 2 && is & 8) || (was == 3 && (is & 12) == 4);
		board.touchedToo |= is && (was & 12) == 4 ? 2 : 0;
		board.touchedToo |= is && was & 8 ? 4 : 0;
	}
	pages[board.writePage][at] = (uint16_t) ((result & board.mask) | (old & ~(unsigned) board.mask));
}

static void banksSet(void) {
	bool const isRom = board.bank && board.bank < 4 + 0x28;
	const uint8_t* const from = board.bank < 4 ? hw.banks + board.bank * 0x8000 : hw.more + (board.bank - 4) * PICTURE;
	for (unsigned i = 0; i < 0x40; i++) {
		bus.read[0x40 + i] = isRom ? from + i * 0x100 : NULL;
		bus.read[0x80 + i] = hw.banks + 0x4000 + board.bankHigh * 0x8000 + i * 0x100;
	}
}

// --- Memory ---

static uint8_t read(uint16_t at) {                   // by the chips as well
	const uint8_t* const page = bus.read[at >> 8];
	return page ? page[at & 0xFF] : bus.readOther(at);
}

static void write(uint16_t at, uint8_t data) {
	uint8_t* const page = at >> 14 == 1 && !hw.isDeep ? board.picture + (at & 0x3F00) : bus.write[at >> 8];
	if (page) {
		page[at & 0xFF] = data;
	} else {
		bus.writeOther(at, data);
	}
}

static void passed(unsigned at, uint8_t data) {      // a write to the ROM's addresses goes to the picture, through a chip
	if (board.control & 8) {                         // four of its bits become dots of two colors
		board.expands ^= 1;
		unsigned const bits = data >> (4 * board.expands);
		data = (uint8_t) (board.ink[bits >> 3 & 1] << 6 | board.ink[bits >> 2 & 1] << 4 | board.ink[bits >> 1 & 1] << 2 | board.ink[bits & 1]);
	}
	uint8_t const before = board.before;
	board.before = data;
	if (board.control & 4) {                         // four bytes are taken in, and given out by columns
		if (!(board.turns & 4)) {
			board.turning[board.turns++ & 3] = data;
			return;
		}
		unsigned const shift = 2 * (~(unsigned) board.turns++ & 3);
		data = 0;
		for (unsigned i = 0; i < 4; i++) {
			data = (uint8_t) (data | (board.turning[i] >> shift & 3) << (2 * i));
		}
	} else {
		unsigned const shift = 2 * (board.control & 3);
		data = (uint8_t) (data >> shift | before << (8 - shift));
	}
	if (board.control & 0x40) {                      // left becomes right
		data = (uint8_t) (data >> 6 | (data >> 2 & 0x0C) | (data << 2 & 0x30) | data << 6);
	}
	if (board.control & 0x30) {
		uint8_t const old = read((uint16_t) (0x4000 + at));
		board.touched &= 15;
		for (unsigned i = 0; i < 4; i++) {
			unsigned const dot = 0xC0 >> (2 * i);
			board.touched |= old & dot && data & dot ? 0x11 << i : 0;
		}
		data = board.control & 0x10 ? data | old : data ^ old;
	}
	write((uint16_t) (0x4000 + at), data);
}

static uint8_t* lockedAt(unsigned at) {              // memory that takes a write only after the program asked for it; NULL for none there
	bool const isKept = hw.kind == ROBBY || hw.kind == PROFESSOR;
	return isKept ? at >= 0xE000 && at < 0xE200 ? board.kept + (at - 0xE000) : NULL
		: hw.kind >= ZAP && hw.kind <= GORF && at >= 0xD000 && at < 0xD000 + LOCKED ? board.locked + (at - 0xD000) : NULL;
}

static uint8_t readOther(uint16_t at) {
	uint8_t* const locked = lockedAt(at);
	if (locked) {
		board.isOpen = 0;
		return *locked;
	}
	return at >> 14 == 1 && hw.isDeep && !board.bank ? pageRead(at & (PICTURE - 1)) : at >> 8 == 0xD0 && hw.kind >= ZAP && hw.kind <= GORF ? board.ram[at - RAM_AT] : 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	uint8_t* const locked = lockedAt(at);
	if (locked) {
		if (board.isOpen) {
			*locked = data;
		}
		board.isOpen = 0;
	} else if (at < 0x4000) {
		changes();
		passed(at, data);
	} else if (at < 0x8000) {
		changes();
		if (hw.isDeep) {
			pageWrite(at & (PICTURE - 1), data);
		} else {
			board.picture[at & (PICTURE - 1)] = data;
		}
	} else if (at >> 8 == 0xD0 && hw.kind >= ZAP && hw.kind <= GORF) {
		board.ram[at - RAM_AT] = data;
	}
}

// --- The chip that copies rectangles ---

static void sourceStep(unsigned left, bool* isHeld) {
	if (*isHeld && board.copyMode & 4 && (left || !(board.copyMode & 8))) {
		board.source++;
	}
	if (board.copyMode & 2) {
		*isHeld = !*isHeld;
	}
}

static void targetStep(unsigned left) {
	if (left) {
		board.target = (uint16_t) (board.target + (board.copyMode & 0x20 ? 1 : -1));
	}
}

static void copy(void) {
	bool isHeld = !(board.copyMode & 2);
	bool const isBack = board.copyMode & 1;          // from the target to the source
	int64_t cycles = 0;
	unsigned rows = board.down;
	do {
		unsigned left = board.across;
		do {
			uint8_t const data = !left && board.copyMode & 8 ? 0 : read(isBack ? board.target : board.source);
			if (isBack) {
				targetStep(left);
			} else {
				sourceStep(left, &isHeld);
			}
			write(isBack ? board.source : board.target, data);
			if (isBack) {
				sourceStep(left, &isHeld);
			} else {
				targetStep(left);
			}
			cycles += 4;
		} while (left--);
		unsigned const sum = (board.target & 0xFFu) + board.skip;
		board.target = (uint16_t) ((board.target & 0xFF00) | (sum & 0xFF));
		board.target = (uint16_t) (board.copyMode & 0x10 ? board.target - ((sum & 0x100) ^ 0x100) : board.target + (sum & 0x100));
	} while (rows--);
	board.down = 0xFF;                               // (its counter has run out)
	arcZ80Wait(cycles);
}

static void copyWrite(unsigned at, uint8_t data) {
	switch (at) {
	case 0: board.source = (uint16_t) ((board.source & 0xFF00) | data); break;
	case 1: board.source = (uint16_t) ((board.source & 0x00FF) | data << 8); break;
	case 2: board.copyMode = data & 0x3F, board.target &= 0xFF00; break;
	case 3: board.skip = data; break;
	case 4: board.target = (uint16_t) (((board.target + board.skip) & 0xFF) | data << 8); break;
	case 5: board.across = data; break;
	default:
		changes();
		board.down = data;
		copy();
		break;
	}
}

// --- Sound ---

static int64_t soundNow(void) {
	return (int64_t) arcCycles(&board.soundClock, now());
}

static void voicesTo(unsigned which, int64_t cycles) {
	astrocadeTo(&board.sound[which], cycles, &voices[which], !hw.isStereo ? 3 : which ? 2 : 1);
}

static void wordsTo(int64_t dots) {
	if (hw.speaks && dots > board.spokenTo) {
		votraxTo(&board.votrax, (uint64_t) (dots - board.spokenTo), DOTS, &words);
		board.spokenTo = dots;
	}
}

static void say(uint8_t data) {
	wordsTo((int64_t) now());
	votraxClock(&board.votrax, data & 0x40 ? 782000 : 756000, DOTS);
	arcStreamRate(&words, (double) board.votrax.hertz / VOTRAX_CLOCKS, arcOutput.soundRate);
	votraxPitch(&board.votrax, data & 0x80 ? 0 : 2);
	votraxSay(&board.votrax, data & 0x3F, DOTS);
}

static void recordingStart(unsigned channel, unsigned sound) {
	arcSampleStart(&board.recorded, channel, sound, false);
}

static void seaSounds(unsigned which, uint8_t data) {  // seawolf2's: the first five channels are on the left, the others on the right
	uint8_t const rises = data & ~board.was[which];
	board.was[which] = data;
	if (!which) {
		static const uint8_t starts[6][2] = { { 1, 1 }, { 0, 0 }, { 4, 4 }, { 6, 1 }, { 5, 0 }, { 9, 4 } };
		for (unsigned i = 0; i < 6; i++) {
			if (rises >> i & 1) {
				recordingStart(starts[i][0], starts[i][1]);
			}
		}
		return;
	}
	for (unsigned i = 0; i < 10; i++) {
		board.recorded.channel[i].volume = i == 2 ? (uint16_t) ((~data & 7) * 256 / 7) : i == 7 ? (uint16_t) ((data & 7) * 256 / 7) : data & 0x80 ? 256 : 0;
	}
	if (rises & 0x08) {
		recordingStart(2, 2);
		recordingStart(7, 2);
	}
	if (rises & 0x10) {
		recordingStart(8, 3);
	}
	if (rises & 0x20) {
		recordingStart(3, 3);
	}
}

// --- Ports ---

static void latchWrite(uint8_t data) {               // one of eight wires
	unsigned const wire = data >> 1 & 7;
	if ((hw.kind == WOW || hw.kind == GORF) && wire >= 2 && wire < 6) {
		changes();
		board.sparkle[wire - 2] = data & 1;
	} else if (hw.kind == GORF && wire == 6) {
		voicesTo(0, soundNow());
		wordsTo((int64_t) now());
		board.quiet = data & 1;
	}
}

static void given(unsigned port, uint8_t data) {     // what stands on the upper address lines while one of eight inputs is read
	if (hw.hasDog && port == hw.dogPort) {
		board.dog = DOG;
	} else if (port == 4 && hw.kind == DEMONS) {
		board.select = data >> 4 & 1;
		board.ballAt = (uint8_t) *hw.ball[board.select];
	} else if (port == 5 && (hw.kind == WOW || hw.kind == GORF)) {
		latchWrite(data);
	} else if (port == 7 && hw.speaks) {
		say(data);
	}
}

static uint8_t handleRead(unsigned which) {
	uint8_t in = hw.in[which] ? (uint8_t) *hw.in[which] : 0xFF;
	for (unsigned i = 0; i < hw.lineCount; i++) {
		if (hw.lines[i].port == which) {
			unsigned data;
			if (hw.speaks) {
				wordsTo((int64_t) now());
				data = board.votrax.asks ? 0xFF : 0;
			} else {
				data = *hw.ball[board.select] - board.ballAt;
			}
			in = (uint8_t) ((in & ~hw.lines[i].line.mask) | ((hw.lines[i].line.low ? ~data : data) & hw.lines[i].line.mask));
		}
	}
	return in;
}

static uint8_t portIn(uint16_t port) {
	unsigned const at = port & 0xFF;
	if (at < 0x10) {
		uint8_t data = 0xFF;
		switch (at) {
		case 0x08: data = board.touched, board.touched = 0; break;
		case 0x0E: data = board.height; break;
		case 0x0F: data = board.width; break;
		default: break;
		}
		return data;
	}
	if (hw.kind == SEAWOLF) {
		if (at < 0x12) {                             // a turning handle, whose disk has a code in which one bit changes at a time
			unsigned const in = *hw.in[at & 3], place = in & 0x3F;
			return (uint8_t) ((in & 0xC0) | (place ^ place >> 1 ^ 0x20));
		}
		return at < 0x14 ? (uint8_t) *hw.in[at & 3] : 0;
	}
	if (at < 0x20) {
		if (at < 0x18) {
			given(at & 7, (uint8_t) (port >> 8));
			return handleRead(at & 3);
		}
		return at < 0x1C ? 0xFF : hw.kind == DEMONS && at < 0x1E ? (uint8_t) *hw.ball[2 + (at & 1)] : 0;
	}
	return at == 0xC3 && hw.isDeep ? board.touchedToo : 0;
}

static void letGo(void) {
	board.cpu.irq = 0;
}

static void chipWrite(unsigned at, uint16_t port, uint8_t data) {
	if (at < 0x0C) {
		changes();
	}
	switch (at) {
	case 0x08: board.mode = data & 1; break;
	case 0x09: board.split = 2 * (data & 0x3F), board.border = (uint8_t) ((data >> 6) * 0x55); break;
	case 0x0A: board.seen = data; break;
	case 0x0B: board.colors[port >> 8 & 7] = data; break;
	case 0x0C: board.control = data, board.expands = 0, board.turns = 0, board.before = 0; break;
	case 0x0D: board.vector = data, letGo(); break;
	case 0x0E: board.asks = data, letGo(); break;
	case 0x0F: board.askLine = data, letGo(); break;
	default: board.colors[at] = data; break;
	}
}

static void deepWrite(unsigned at, uint8_t data) {
	uint16_t* const pen = &board.pens[data >> 4];
	if (at < 0xC3) {
		changes();
	}
	switch (at) {
	case 0xBF: board.readPage = data & 3, board.writePage = data >> 2 & 3, board.seenPage = data >> 4 & 3; break;
	case 0xC0: *pen = (uint16_t) ((*pen & ~0xF00) | (data & 15) << 8); break;
	case 0xC1: *pen = (uint16_t) ((*pen & ~0x0F0) | (data & 15) << 4); break;
	case 0xC2: *pen = (uint16_t) ((*pen & ~0x00F) | (data & 15)); break;
	case 0xC3: board.map[data >> 4 & 3] = data & 15, board.touchedToo = 0; break;
	case 0xC4: board.strip = data & 15, board.shift = data >> 3 & 2; break;
	case 0xC5: board.mask = (uint16_t) ((data & 15) * 0x1111), board.mix = data >> 4 & 3; break;
	case 0xF3:
		board.bank = board.bankHigh = data >> 5 & 3;
		if (hw.kind == PROFESSOR && data & 0x80) {   // the board with the questions
			board.bank = (uint8_t) (4 + (data - 0x80 < 0x28 ? data - 0x80 : 0x28));
		}
		banksSet();
		break;
	default: break;
	}
}

static void portOut(uint16_t port, uint8_t data) {
	unsigned const at = port & 0xFF;
	if (at < 0x10) {
		chipWrite(at, port, data);
	} else if (at == 0x19) {
		board.ink[0] = data & 3, board.ink[1] = data >> 2 & 3;
	} else if (hw.kind == SEAWOLF) {
		if ((at & 0xE6) == 0x40) {
			seaSounds(at & 1, data);
		}
	} else if (at < 0x19) {
		if (hw.sounds) {
			voicesTo(0, soundNow());
			astrocadeWrite(&board.sound[0], port - 0x10u, data);
		}
	} else if (at >= 0x50 && at < 0x59 && hw.sounds > 1) {
		voicesTo(1, soundNow());
		astrocadeWrite(&board.sound[1], port - 0x50u, data);
	} else if (at >= 0x78 && at < 0x7F && hw.copies) {
		copyWrite(at - 0x78, data);
	} else if (port == 0xA55B && hw.copies) {
		board.isOpen = 1;
	} else if (at >= 0x28 && at < 0x30 && hw.kind == BASES) {
		board.select = data & 3;
		board.ballAt = (uint8_t) *hw.ball[board.select];
	} else if (hw.isDeep) {
		deepWrite(at, data);
	}
}

// --- The interrupts ---

static void taken(void) {
	if (board.holds) {
		board.cpu.irq = 0;
	}
}

static void call(uint8_t vector, bool holds, int64_t line, int64_t until) {  // until: where in a frame its line is let go of at the latest
	board.cpu.irq = 1, board.cpu.vector = vector, board.holds = holds;
	if (holds) {
		board.off = until > line ? until : until + FRAME;
	} else {                                         // it is there for the next instruction only; in MAME for one cycle, which an instruction has to begin at
		int64_t const cycle = blankCycles(&board.clock, (uint64_t) line, DOTS);
		arcZ80Run(&board.cpu, &bus, (arcMameLike || board.cpu.clock < cycle ? cycle : board.cpu.clock) + 1);
		board.cpu.irq = 0, board.off = NEVER;
	}
}

static void runTo(int64_t dots) {
	while (board.off <= dots) {
		arcZ80Run(&board.cpu, &bus, blankCycles(&board.clock, (uint64_t) board.off, DOTS));
		board.cpu.irq = 0, board.off = NEVER;
	}
	arcZ80Run(&board.cpu, &bus, blankCycles(&board.clock, (uint64_t) dots, DOTS));
}

static void lineStart(unsigned line) {               // of the monitor's; the chips count theirs from another one
	unsigned const own = (line + LINES - TOP) % LINES;
	int64_t const at = lineAt(line);
	if (own == board.askLine && board.asks & 8) {
		call(board.vector, !(board.asks & 4), at, lineAt(0));
	} else if (hw.hasStars && board.asks & 0x12) {   // a light pen that sees every line
		call(board.vector & 0xF0, !(board.asks & 1), at, lineAt(own));
		board.height = (uint8_t) own, board.width = 8;
	}
}

// --- The board ---

static void clockSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = DOTS;
	board.soundClock.hertz = MAIN_HERTZ, board.soundClock.base = DOTS;
}

static void stateLoaded(void) {
	clockSet();
	board.clock.rest %= board.clock.base, board.soundClock.rest %= board.soundClock.base;
	arcZ80Loaded(&board.cpu);
	board.cpu.event = NEVER;
	astrocadeLoaded(&board.sound[0]);
	astrocadeLoaded(&board.sound[1]);
	arcStreamLoaded(&voices[0]);
	arcStreamLoaded(&voices[1]);
	arcStreamLoaded(&words);
	arcStreamLoaded(&recordings);
	if (hw.speaks) {
		votraxLoaded(&board.votrax, hw.speechRom);
		arcStreamRate(&words, (double) board.votrax.hertz / VOTRAX_CLOCKS, arcOutput.soundRate);
	}
	board.off = board.off < 0 || board.off > 2 * FRAME ? NEVER : board.off;
	board.spokenTo = 0;
	board.mode &= 1, board.split &= 0x7E, board.readPage &= 3, board.writePage &= 3, board.seenPage &= 3, board.shift &= 2, board.mix &= 3;
	board.ink[0] &= 3, board.ink[1] &= 3, board.select &= 3, board.dog = board.dog > DOG ? DOG : board.dog;
	board.bankHigh &= 3, board.bank = board.bank > 4 + 0x28 || (hw.kind != PROFESSOR && board.bank > 3) ? 0 : board.bank;
	for (unsigned i = 0; i < 16; i++) {
		board.pens[i] &= 0xFFF;
	}
	for (unsigned i = 0; i < 4; i++) {
		board.map[i] &= 15;
	}
	if (hw.isDeep) {
		banksSet();
	}
}

static void unload(void) {
	arcSamplesFree();
	free(hw.speechRom);
	free(hw.stars);
	memset(&hw, 0, sizeof(hw));
}

static void colorsMake(void) {                       // 32 hues around a circle, each in 16 steps of brightness
	for (unsigned color = 0; color < 32; color++) {
		double const angle = color / 32.0 * (2.0 * 3.14159265358979323846);
		float const red = color ? (float) (0.75 * arcSin(angle)) : 0, blue = color ? (float) (1.15 * arcSin(angle + 3.14159265358979323846 / 2)) : 0;
		for (unsigned light = 0; light < 16; light++) {
			float const y = (float) (light / 15.0);
			int parts[3] = { (int) ((red + y) * 255), (int) (((y - 0.299f * (red + y) - 0.114f * (blue + y)) / 0.587f) * 255), (int) ((blue + y) * 255) };
			uint32_t value = 0;
			if (arcMameLike && !color && light && light % 7 == 0) {
				parts[1]--;                          // (MAME's compiler multiplies and adds in one step, which comes out a hair lower)
			}
			for (unsigned i = 0; i < 3; i++) {
				value = value << 8 | (uint32_t) (parts[i] < 0 ? 0 : parts[i] > 255 ? 255 : parts[i]);
			}
			hw.pens[color * 16 + light] = value;
		}
	}
}

static void deepColorsMake(void) {                   // four bits each of red, green and blue
	static const double ohms[4] = { 6200, 3000, 1500, 750 };
	double most = 0;
	uint32_t levels[16];
	for (unsigned i = 0; i < 4; i++) {
		most += 1 / ohms[i];
	}
	for (unsigned i = 0; i < 16; i++) {
		double sum = 0;
		for (unsigned bit = 0; bit < 4; bit++) {
			sum += i >> bit & 1 ? 255 / ohms[bit] / most : 0;
		}
		levels[i] = (uint32_t) (sum + 0.5);
	}
	for (unsigned i = 0; i < 4096; i++) {
		hw.pens[i] = levels[i >> 8] << 16 | levels[i >> 4 & 15] << 8 | levels[i & 15];
	}
}

static bool starsMake(void) {                        // a shift register of 17 bits: how bright a sparkle is, and where a star
	hw.stars = malloc(NOISE);
	uint32_t shift = 0;
	for (unsigned i = 0; i < NOISE && hw.stars; i++) {
		shift = shift >> 1 | ((shift >> 12 ^ ~shift) & 1) << 16;
		hw.stars[i] = (uint8_t) ((shift >> 4 & 1) << 3 | (shift >> 12 & 1) << 2 | (shift >> 16 & 1) << 1 | (shift >> 8 & 1) | ((shift & 0xFF) == 0xFE ? 0x10 : 0));
	}
	return hw.stars;
}

static bool load(char* problem, size_t size) {
	static const char* const machines[] = { [SEAWOLF] = "seawolf2", [BASES] = "ebases", [ZAP] = "spacezap", [WOW] = "wow", [GORF] = "gorf", [ROBBY] = "robby",
		[PROFESSOR] = "profpac", [DEMONS] = "demndrgn" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const banks = arcMemory("banks"), *const more = arcMemory("epromboard");
	const char* const machine = arcGame.set->machine;
	memset(&hw, 0, sizeof(hw));
	unsigned kind = 0;
	while (kind < sizeof(machines) / sizeof(machines[0]) && strcmp(machine, machines[kind])) {
		kind++;
	}
	hw.kind = kind, hw.isDeep = kind >= PROFESSOR;
	if (kind > DEMONS || !program || program->size < (kind == SEAWOLF ? 0x2000 : kind <= ZAP ? 0x4000 : 0x10000) || (hw.isDeep && (!banks || banks->size < 0x20000))
		|| (kind == PROFESSOR && (!more || more->size < 0xA0000))) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	hw.rom = program->data, hw.banks = hw.isDeep ? banks->data : NULL, hw.more = more ? more->data : NULL;
	hw.copies = kind >= ZAP, hw.hasStars = hw.speaks = kind == WOW || kind == GORF, hw.isColor = kind != BASES && kind != ZAP;
	hw.sounds = kind == SEAWOLF || kind == DEMONS ? 0 : kind <= ZAP ? 1 : 2, hw.isStereo = kind == WOW || kind == ROBBY || kind == PROFESSOR;
	hw.hasDog = kind != SEAWOLF && kind != DEMONS, hw.dogPort = kind == BASES ? 1 : 0;
	for (unsigned i = 0; i < 4; i++) {
		static const char* const tags[4] = { "P1HANDLE", "P2HANDLE", "P3HANDLE", "P4HANDLE" };
		struct ArcPortLine line;
		hw.in[i] = arcPort(tags[i]);
		if (kind != SEAWOLF && hw.lineCount < MOST_LINES && arcPortLines(tags[i], &line, 1)) {
			hw.lines[hw.lineCount].line = line;
			hw.lines[hw.lineCount++].port = (uint8_t) i;
		}
	}
	hw.monitor = kind == BASES || kind == ZAP ? arcPort("FAKE") : NULL;
	if (kind == BASES) {
		hw.ball[0] = arcPort("TRACKX2"), hw.ball[1] = arcPort("TRACKY2"), hw.ball[2] = arcPort("TRACKX1"), hw.ball[3] = arcPort("TRACKY1");
	} else if (kind == DEMONS) {
		hw.ball[0] = arcPort("MOVEX"), hw.ball[1] = arcPort("MOVEY"), hw.ball[2] = arcPort("FIREX"), hw.ball[3] = arcPort("FIREY");
	}
	if (hw.speaks && !(hw.speechRom = arcChipFile("votrsc01", 0x528D1C57, VOTRAX_ROM))) {
		snprintf(problem, size, "votrsc01.zip, with the program of the chip that speaks, is missing");
		return false;
	}
	if (hw.hasStars && !starsMake()) {
		snprintf(problem, size, "Not enough memory for its stars.");
		return false;
	}
	if (hw.isDeep) {
		deepColorsMake();
	}
	static const char* const names[] = { "shiphit", "torpedo", "dive", "sonar", "minehit", NULL };
	if (kind == SEAWOLF) {
		arcSamplesLoad("seawolf", names, problem, size);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, kind == SEAWOLF ? 0x1FFF : 0x3FFF, hw.rom, NULL);
	if (!hw.isDeep) {
		arcZ80Map(&bus, 0x4000, 0x7FFF, board.picture, NULL);
	}
	switch (kind) {
	case SEAWOLF: arcZ80Map(&bus, 0xC000, 0xC3FF, board.ram, board.ram); break;
	case BASES: break;
	case ZAP: arcZ80Map(&bus, 0xD100, 0xD7FF, board.ram + 0x1100, board.ram + 0x1100); break;
	case WOW: case GORF:
		arcZ80Map(&bus, 0x8000, 0xCFFF, hw.rom + 0x8000, NULL);
		arcZ80Map(&bus, 0xD100, 0xDFFF, board.ram + 0x1100, board.ram + 0x1100);
		break;
	default:
		if (kind == ROBBY) {
			arcZ80Map(&bus, 0x8000, 0xDFFF, hw.rom + 0x8000, NULL);
		} else {
			arcZ80Map(&bus, 0xC000, 0xDFFF, hw.rom + 0xC000, NULL);
		}
		arcZ80Map(&bus, kind == DEMONS ? 0xE000 : 0xE200, 0xE7FF, board.kept + (kind == DEMONS ? 0 : 0x200), board.kept + (kind == DEMONS ? 0 : 0x200));
		arcZ80Map(&bus, 0xE800, 0xFFFF, board.ram + 0x2800, board.ram + 0x2800);
		break;
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) DOTS / FRAME, arcOutput.soundRate = SOUNDS * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	unsigned const start = kind == SEAWOLF ? 0xC000 : kind >= ROBBY ? 0xE800 : 0xD040;
	arcWork = kind == BASES ? (struct ArcWork) { board.picture, PICTURE, 0x4000 } : (struct ArcWork) { board.ram + (start - RAM_AT), 0x1800, start };
	arcWatched[0] = (struct ArcWork) { board.ram + (start - RAM_AT), 0x1800, start };
	arcWatched[1] = (struct ArcWork) { board.picture, PICTURE, 0x4000 };
	arcWatched[2] = (struct ArcWork) { board.kept, KEPT, 0xE000 };
	arcWatched[3] = (struct ArcWork) { board.locked, LOCKED, 0xD000 };
	if (kind >= ROBBY) {
		arcKept = (struct ArcKept) { board.kept, KEPT };
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	if (hw.isDeep) {
		arcStatePart(pages, sizeof(pages), NULL);
	}
	arcStreamPart(&voices[0]);
	arcStreamPart(&voices[1]);
	arcStreamPart(&words);
	arcStreamPart(&recordings);
	return true;
}

static void reset(void) {
	arcZ80Reset(&board.cpu);
	board.cpu.irq = 0;
	astrocadePower(&board.sound[0]);
	astrocadePower(&board.sound[1]);
	memset(board.sparkle, 0, sizeof(board.sparkle));
	board.quiet = 0;
	if (hw.speaks) {
		votraxPower(&board.votrax, hw.speechRom, board.votrax.hertz);
	}
	board.dog = DOG;
}

static void power(void) {
	static uint8_t kept[KEPT];
	memcpy(kept, board.kept, KEPT);
	memset(&board, 0, sizeof(board));
	memset(pages, 0, sizeof(pages));
	if (hw.kind >= ROBBY) {
		memcpy(board.kept, kept, KEPT);
	}
	clockSet();
	if (!hw.isDeep) {
		colorsMake();
	}
	arcZ80Power(&board.cpu);
	board.cpu.event = board.off = NEVER;
	arcSamplesPower(&board.recorded);
	for (unsigned i = 0; i < 10 && hw.kind == SEAWOLF; i++) {
		board.recorded.channel[i].side = i < 5 ? 1 : 2;
	}
	board.was[0] = board.was[1] = 0xFF;
	board.votrax.hertz = 756000;
	double const gain = hw.isStereo || hw.kind == GORF ? 0.35 : 0.5;
	for (unsigned i = 0; i < 2; i++) {
		arcStreamSet(&voices[i], (double) MAIN_HERTZ / ASTROCADE_CYCLES, arcOutput.soundRate, gain * 32768 / ASTROCADE_FULL);
	}
	arcStreamSet(&words, 756000.0 / VOTRAX_CLOCKS, arcOutput.soundRate, hw.kind == GORF ? 0.45 : 0.65);
	arcStreamSet(&recordings, arcOutput.soundRate, arcOutput.soundRate, 0.25);
	reset();
	if (hw.isDeep) {
		banksSet();
	}
	board.late = arcMameLike;                        // (MAME's screens start at a blank that nobody is told of)
}

static void mix(int32_t* sums, struct ArcStream* s, bool isHeard) {
	static int32_t other[2 * SOUNDS];
	arcStreamMix(s, isHeard ? sums : other, SOUNDS);
}

static void wordsMix(int32_t* sums) {
	if (hw.kind == GORF) {
		mix(sums, &words, board.quiet);
		return;
	}
	// wow's go through four resistors and capacitors one behind the other: 110,000 ohms, 560 pF
	static int32_t heard[2 * SOUNDS];
	memset(heard, 0, sizeof(heard));
	arcStreamMix(&words, heard, SOUNDS);
	int32_t const part = (int32_t) (65536 * (1.0 - arcExp(-1.0 / (110e3 * 560e-12 * arcOutput.soundRate))) + 0.5);
	for (unsigned i = 0; i < SOUNDS; i++) {
		int32_t level = heard[2 * i];
		for (unsigned k = 0; k < 4; k++) {
			board.filter[k] += (int32_t) (((int64_t) (level - board.filter[k]) * part) >> 16);
			level = board.filter[k];
		}
		sums[2 * i] += level, sums[2 * i + 1] += level;
	}
}

static void frame(void) {
	if (!board.late && hw.hasDog && !--board.dog) {
		reset();
	}
	board.late = 0;
	for (unsigned k = 0; k < LINES; k++) {
		unsigned const line = (HEIGHT + k) % LINES;
		due.line = k > BLANK_LINES ? (int) line - 1 : -1, due.cycle = blankCycles(&board.clock, k * LINE, DOTS);
		runTo(k * LINE);
		lineEnd();
		if (board.begun || k > BLANK_LINES) {        // (its first interrupt can be at line 1)
			lineStart(line);
		}
	}
	due.line = HEIGHT - 1, due.cycle = blankCycles(&board.clock, FRAME, DOTS);
	runTo(FRAME);
	lineEnd();
	board.begun = 1, board.frames++;

	static int32_t sums[2 * SOUNDS];
	memset(sums, 0, sizeof(sums));
	int64_t const clocks = arcClockFrame(&board.soundClock, FRAME);
	for (unsigned i = 0; i < hw.sounds; i++) {
		voicesTo(i, clocks);
		mix(sums, &voices[i], !(board.quiet && !i));
		astrocadeFrame(&board.sound[i], clocks);
	}
	if (hw.speaks) {
		wordsTo(FRAME);
		board.spokenTo = 0;
		wordsMix(sums);
	}
	if (hw.kind == SEAWOLF) {
		arcSamplesTo(&board.recorded, SOUNDS, (unsigned) arcOutput.soundRate, &recordings);
		arcStreamMix(&recordings, sums, SOUNDS);
	}
	arcSoundFinish(sums, SOUNDS);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, FRAME));
	board.off -= board.off == NEVER ? 0 : FRAME;
}

static void mode(void) {
}

const struct ArcBoard astrocdeBoard = { "Bally's boards with the chips of its home computer", load, unload, power, frame, mode };
