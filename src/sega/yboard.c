/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segaybd.cpp, sega/sega16sp.cpp and sega/segaic16.cpp (BSD-3-Clause). */

// Sega's Y Board: three 68000s around a shared RAM, sprites in a picture of 512 x 512 that is turned and stretched as a whole
// onto the screen, System 16B's sprites before it, and the X Board's sound side. One version has a board to link cabinets.
// Time is counted in dots of a screen of 342 x 262 at 60 Hz, as MAME has it.

#include "yboard.h"
#include "maths.h"
#include "../simd.h"
#include "s16video.h"
#include "../strips.h"
#include "s5296.h"
#include "segasound.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	TICKS_LINE = 342, LINES = 262, TICKS_FRAME = TICKS_LINE * LINES, DOT_HERTZ = 60 * TICKS_FRAME, LINE_BLANK = S16_HEIGHT,
	LINE_TIMER = 170,   // MAME's, found by trial: nothing on the board is known to set it
	MAIN_HERTZ = 50000000 / 4, SOUND_HERTZ8 = 32215900, LINK_HERTZ = 8000000, COLORS = 0x2000,
	TURNS = 4, TURNS_CLOSE = 64,  // of a line that the 68000s take, and in one that begins with an interrupt to all of them
	FIELD = 512, FIELD_AT = 0x600,  // the sprites' picture, and the place its corner has
	NONE = 0xFFFF,
};
enum { MAIN, SUB_X, SUB_Y, PROCESSORS };
enum Kind { NOTHING, PROGRAM, SHARED, WORK, BACKUP, SPRITES, TURN, FRONT, COLOR_RAM, TURN_SWAP, TIMES, SOUND, OVER, PINS, LEVERS, LINK };

static struct {
	const uint8_t* program[PROCESSORS];
	uint32_t programSize[PROCESSORS];
	struct S16Rom front;        // its sprites only
	uint64_t* sprites;          // 16 dots each, the first highest
	uint32_t spriteBanks;       // of 512 KiB
	const uint32_t* io[8];
	const uint32_t* lever[6];   // NULL for an input with nothing on it
	const uint32_t* linkSwitch[2];
	bool link;
	uint8_t wakes;              // the other two 68000s whose reset has just ended, bits as in port E
	uint16_t picture[S16_WIDTH * S16_HEIGHT];
	uint16_t field[FIELD][FIELD];  // bits 0-8 the color, 9-12 the priority, 13-15 the palette
} hw;

static struct {
	uint16_t shared[0x8000], work[PROCESSORS][0x8000], backup[0x2000];
	uint16_t sprite[0x8000], color[COLORS];
	uint16_t turn[2][0x400];    // the one the program has, and the one that is used
	struct S5248 times[PROCESSORS];
	struct S5249 over[PROCESSORS];
	struct S5296 io;
	uint8_t control;            // the I/O chip's port E
	uint8_t loud;               // and bit 7 of its port H
	uint8_t shift;              // the converter's byte, on its way out bit by bit
	uint8_t shown;
	uint8_t timer, blank;       // the two interrupts
	uint8_t late;               // power came on at the blank's start, and nobody is told of that blank, as MAME has it
	uint8_t linkAsks;           // the link board's processor has an interrupt from the main one
	uint32_t noise;
	uint8_t linkShared[0x800], linkRam[0x2000];
} board;

static struct S16Video video;   // only the sprites of it
static struct Arc68k cpu[PROCESSORS];
static struct Arc68kBus bus[PROCESSORS];
static struct ArcClock clock_;  // all three's
static struct ArcZ80 linkCpu;
static struct ArcZ80Bus linkBus;
static struct ArcClock linkClock;

static uint64_t nowTicks(void) {  // while one of them runs
	return arcTicks(&clock_, arc68kNow());
}

// --- The picture ---

// A list of 8 words to a sprite, each with the number of the next. The rows are cut off at places that the turning RAM has for
// every two of them, or left out.
static void drawField(int start, int end) {
	memset(hw.field[start], 0xFF, (size_t) (end - start) * sizeof(hw.field[0]));
	uint8_t seen[0x1000] = { 0 };
	unsigned next = 0;
	for (const uint16_t* s = board.sprite; !(s[0] & 0x8000) && !seen[next]; s = board.sprite + 8 * next) {
		seen[next] = 1;
		next = s[7] & 0xFFF;
		if ((s[0] & 0x5000) || !s[4] || !hw.spriteBanks) {
			continue;
		}
		const uint16_t* const colors = board.sprite + ((s[0] & 0x7FF) << 4);
		unsigned const bank = (s[1] >> 8 & 0x10) | s[2] >> 12;
		const uint64_t* const data = hw.sprites + (size_t) 0x10000 * (bank % hw.spriteBanks);
		int const left = (s[1] & 0xFFF) - FIELD_AT, top = (s[2] & 0xFFF) - FIELD_AT;
		int const down = s[5] & 0x4000 ? 1 : -1, right = s[5] & 0x1000 ? 1 : -1;
		bool const backward = !(s[5] & 0x2000);
		unsigned const step = s[5] & 0x7FF ? s[5] & 0x7FF : 1, whole = 0x2000 / step, left16 = 0x2000 % step;
		uint16_t const look = (uint16_t) (s[6] << 1 & 0xFE00);
		int const pitch = (int8_t) (s[6] & 0xFF);
		uint16_t pen[16];
		for (unsigned i = 0; i < 16; i++) {
			pen[i] = colors[i] < 0x1FE ? look | colors[i] : NONE;
		}
		unsigned const order = backward ? 0 : 15;
		uint16_t at = s[3];
		unsigned rest = 0;
		for (int y = top, rows = s[4]; rows > 0; rows--, y += down) {
			if (y >= 0 && y < FIELD) {
				uint16_t const first = board.turn[1][y & ~1], last = board.turn[1][y | 1];
				if (first & (down < 0 ? 0x8000 : 0x4000)) {  // above the top, going up, or below the bottom, going down
					break;
				}
				if (!(first & 0xC000) && y >= start && y < end) {
					int const from = first < FIELD_AT ? 0 : first - FIELD_AT, to = last > FIELD_AT + FIELD - 1 ? FIELD - 1 : last - FIELD_AT;
					uint16_t* const o = hw.field[y];
					uint16_t word = at;
					unsigned over = 0;
					for (int x = left; right > 0 ? x <= to : x >= from; word = (uint16_t) (backward ? word - 1 : word + 1)) {
						uint64_t const dots = data[word];
						// Sixteen dots are 2000h of `over`, and as many of the field as `step` is in what is left of it.
						int const count = (int) (whole + (left16 > over)), next16 = x + right * count;
						if ((!dots && colors[0] >= 0x1FE) || (right > 0 ? next16 <= from : next16 >= to)) {
							over += (unsigned) count * step - 0x2000, x = next16;
							if ((backward ? dots >> 60 : dots & 15) == 15) {
								break;
							}
							continue;
						}
						// For each of those of the field, which of the sixteen it is: a dot's place, times 200h, is `at16`
						int const before = right > 0 ? from - x : x - to, behind = right > 0 ? to - x : x - from;
						int const begin = before > 0 ? before : 0, end16 = behind + 1 < count ? behind + 1 : count;
						uint32_t at16 = over + (uint32_t) begin * step;
						uint16_t* to16 = o + x + right * begin;
						for (int k = begin; k < end16; k++, at16 += step, to16 += right) {
							uint16_t const color = pen[dots >> ((at16 >> 9 ^ order) * 4) & 15];
							*to16 = color == NONE ? *to16 : color;
						}
						over += (unsigned) count * step - 0x2000, x = next16;
						unsigned const dot = backward ? dots >> 60 : dots & 15;
						if (dot == 15) {
							break;
						}
					}
				}
			}
			rest += step;
			at = (uint16_t) (at + pitch * (int) (rest >> 9));
			rest &= 0x1FF;
		}
	}
}

static uint32_t turnPlace(unsigned n) {
	return (uint32_t) board.turn[1][0x3F0 + n] << 16 | board.turn[1][0x3F1 + n];
}

static void drawLines(int top, int bottom) {
	uint32_t const downDown = turnPlace(4), rightRight = turnPlace(6), rightDown = turnPlace(8), downRight = turnPlace(10);
	uint32_t startX = turnPlace(0) + rightRight * 27 + (uint32_t) top * rightDown, startY = turnPlace(2) + downRight * 27 + (uint32_t) top * downDown;
	for (int y = top; y < bottom; y++, startX += rightDown, startY += downDown) {
		uint16_t* const o = hw.picture + y * S16_WIDTH;
		const uint16_t* const front = s16Dots((unsigned) y);
		uint32_t atX = startX, atY = startY;
		for (unsigned x = 0; x < S16_WIDTH; x += 8) {
			uint16_t rows[8], dots[8];
			for (unsigned i = 0; i < 8; i++, atX += rightRight, atY += downRight) {
				rows[i] = atY >> 14 & 0x1FF;
				dots[i] = hw.field[rows[i]][atX >> 14 & 0x1FF];
			}
			Dots const dot = dotsLoad(dots), none = (Dots) (dot == NONE), over = dotsLoad(front + x);
			// (Where no sprite is, each row has a color of its own.)
			Dots const under = dotsPick(none, dotsLoad(rows), (dot & 0x1FF) | (dot >> 6 & 0x200) | (dot >> 3 & 0xC00) | 0x1000);
			Dots const behind = dotsPick(none, (Dots) { 0 } + 0x1F, (dot >> 8 & 0x1F) | 1);
			Dots const seen = (Dots) (over != NONE) & (Dots) ((over >> 11 & 0x1E) < behind), shadow = (Dots) ((over & 15) == 14);
			dotsStore(o + x, dotsPick(seen, dotsPick(shadow, under + COLORS, 0x800 | (over & 0x7FF)), under));
		}
	}
}

static void draw(void) {
	if (!board.shown) {
		memset(hw.picture, 0xFF, sizeof(hw.picture));
		return;
	}
	arcStrips(drawField, FIELD);
	s16Sprites(&video, &hw.front);
	arcStrips(drawLines, S16_HEIGHT);
}

// --- The 68000s ---

static void interrupts(void) {
	int const level = board.timer && board.blank ? 6 : board.blank ? 4 : board.timer ? 2 : 0;
	for (unsigned i = 0; i < PROCESSORS; i++) {
		arc68kIrq(&cpu[i], level);
	}
}

static uint8_t leverPlace(unsigned n) {
	n = n == 3 ? 3u + (board.control & 3) : n;
	return (uint8_t) (n < 6 && hw.lever[n] ? *hw.lever[n] : n < 3 ? 0xFFu : 0x80u);
}

// Port E: bit 7 lights the screen, 4 low holds the sound side in reset, 3 and 2 high the other two 68000s, 1 and 0 choose what
// the converter's last input is on. Port D is for a cabinet's motors, and port H for its lamps, with bit 7 low for silence.
static void ioPins(unsigned port, uint8_t data) {
	if (port == 7) {
		board.loud = data >> 7;
	} else if (port == 4) {
		uint8_t const change = board.control ^ data;
		board.control = data;
		board.shown = data >> 7;
		segaSoundTo(0, nowTicks());
		segaSoundHold(0, !(data & 0x10));
		for (unsigned i = SUB_X; i <= SUB_Y; i++) {
			uint8_t const line = i == SUB_X ? 8 : 4;
			if ((change & line) && !(data & line)) {
				hw.wakes |= line;
				arc68kStop();
			}
		}
	}
}

static inline void put(uint16_t* at, uint16_t data, uint16_t mask) {
	*at = (uint16_t) ((*at & ~mask) | (data & mask));
}

// What is at an address of a 68000's 2 MiB, and how far into it
static enum Kind kindAt(unsigned which, uint32_t address, uint32_t* at) {
	address &= 0x1FFFFF;
	*at = address & 0xFFFF;
	if (address < 0x80000) {
		*at = address;
		return PROGRAM;
	}
	switch (address >> 16) {
	case 0x08:
		switch (address >> 13 & 7) {
		case 0: return TIMES;
		case 1: return which == MAIN ? SOUND : NOTHING;
		case 2: return OVER;
		default: return NOTHING;
		}
	case 0x0C: return SHARED;
	case 0x10: return which != MAIN ? NOTHING : *at < 0x20 ? PINS : *at >= 0x40 && *at < 0x48 ? LEVERS : NOTHING;
	case 0x18:
		if (which == SUB_Y) {
			*at = address & (address & 0x8000 ? 0xFFF : 0x7FF);
			return address & 0x8000 ? FRONT : TURN;
		}
		return which == SUB_X ? SPRITES : NOTHING;
	case 0x19:
		if (which == SUB_Y) {
			*at = address & 0x3FFF;
			return address & 0x8000 ? TURN_SWAP : COLOR_RAM;
		}
		return which == MAIN && hw.link && *at < 0x2002 ? LINK : NOTHING;
	case 0x1F:
		if (which == SUB_X) {
			*at = address & 0x3FFF;
			return (address & 0xC000) == 0xC000 ? BACKUP : address & 0x8000 ? WORK : NOTHING;
		}
		return WORK;
	default:
		return NOTHING;
	}
}

static uint16_t otherRead(unsigned which, uint32_t address) {
	uint32_t at = 0;
	switch (kindAt(which, address, &at)) {
	case TIMES:
		return s5248Read(&board.times[which], address >> 1 & 3);
	case OVER:
		return s5249Read(&board.over[which], address >> 1 & 15);
	case TURN:
		return board.turn[0][at >> 1];
	case TURN_SWAP:
		for (unsigned i = 0; i < 0x400; i++) {
			uint16_t const t = board.turn[0][i];
			board.turn[0][i] = board.turn[1][i], board.turn[1][i] = t;
		}
		return 0xFFFF;
	case PINS:
		return 0xFF00 | s5296Read(&board.io, at >> 1, hw.io);
	case LEVERS: {
		uint16_t const data = 0xFF7F | (board.shift & 0x80);
		board.shift = (uint8_t) (board.shift << 1);
		return data;
	}
	case LINK:
		if (at < 0x1000) {
			return 0xFF00 | board.linkShared[at >> 1];
		}
		if (at == 0x1000) {  // (a chip that isn't known: MAME answers with noise)
			board.noise = board.noise * 1103515245 + 12345;
			return (uint16_t) (board.noise >> 16);
		}
		return at == 0x2000 ? 0 : 0xFFFF;
	default:
		return 0xFFFF;
	}
}

static void otherWrite(unsigned which, uint32_t address, uint16_t data, uint16_t mask) {
	uint32_t at = 0;
	switch (kindAt(which, address, &at)) {
	case TIMES:
		s5248Write(&board.times[which], address >> 1 & 3, data, mask);
		break;
	case OVER:
		s5249Write(&board.over[which], address >> 1 & 15, data, mask);
		break;
	case TURN:
		put(&board.turn[0][at >> 1], data, mask);
		break;
	case SOUND:
		if (mask & 0xFF) {
			segaSoundTo(0, nowTicks());
			segaSoundByte(0, (uint8_t) data);
		}
		break;
	case PINS:
		if (mask & 0xFF) {
			s5296Write(&board.io, at >> 1, (uint8_t) data, ioPins);
		}
		break;
	case LEVERS:
		if (mask & 0xFF) {
			board.shift = leverPlace(at >> 1 & 3);
		}
		break;
	case LINK:
		if (at < 0x1000 && (mask & 0xFF)) {
			board.linkShared[at >> 1] = (uint8_t) data;
			board.linkAsks |= at >> 1 == 0x7FF;
			linkCpu.irq = board.linkAsks;
		}
		break;
	default:
		break;
	}
}

static uint16_t mainRead(uint32_t address, uint16_t mask) {
	(void) mask;
	return otherRead(MAIN, address);
}

static void mainWrite(uint32_t address, uint16_t data, uint16_t mask) {
	otherWrite(MAIN, address, data, mask);
}

static uint16_t xRead(uint32_t address, uint16_t mask) {
	(void) mask;
	return otherRead(SUB_X, address);
}

static void xWrite(uint32_t address, uint16_t data, uint16_t mask) {
	otherWrite(SUB_X, address, data, mask);
}

static uint16_t yRead(uint32_t address, uint16_t mask) {
	(void) mask;
	return otherRead(SUB_Y, address);
}

static void yWrite(uint32_t address, uint16_t data, uint16_t mask) {
	otherWrite(SUB_Y, address, data, mask);
}

static void mapAll(void) {
	for (unsigned which = 0; which < PROCESSORS; which++) {
		for (uint32_t page = 0; page < ARC_68K_PAGES; page++) {
			uint32_t at = 0;
			uint8_t* write = NULL;
			const uint8_t* read = NULL;
			switch (kindAt(which, page << ARC_68K_PAGE, &at)) {
			case PROGRAM: read = at < hw.programSize[which] ? hw.program[which] + at : NULL; break;
			case SHARED: read = write = (uint8_t*) board.shared + at; break;
			case WORK: read = write = (uint8_t*) board.work[which] + at; break;
			case BACKUP: read = write = (uint8_t*) board.backup + at; break;
			case SPRITES: read = write = (uint8_t*) board.sprite + at; break;
			case FRONT: read = write = (uint8_t*) video.sprite + at; break;
			case COLOR_RAM: read = write = (uint8_t*) board.color + at; break;
			default: break;
			}
			bus[which].read[page] = read, bus[which].write[page] = write;
		}
	}
}

// --- The link board ---

static uint8_t linkRead(uint16_t address) {
	if (address >= 0x4000 && address < 0x4800) {
		if (address == 0x47FF) {
			board.linkAsks = 0;
			linkCpu.irq = 0;
		}
		return board.linkShared[address & 0x7FF];
	}
	return 0xFF;
}

static void linkWrite(uint16_t address, uint8_t data) {
	if (address >= 0x4000 && address < 0x4800) {
		board.linkShared[address & 0x7FF] = data;
	}
}

static uint8_t linkIn(uint16_t port) {
	port &= 0xFF;
	return port == 0x40 ? (uint8_t) *hw.linkSwitch[0] : port == 0xC0 ? (uint8_t) *hw.linkSwitch[1] : 0xFF;
}

static void linkOut(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

// ---

static void runTo(uint64_t ticks) {
	int64_t const until = arcCycles(&clock_, ticks);
	while (cpu[MAIN].clock < until) {
		arc68kRun(&cpu[MAIN], &bus[MAIN], until);
		for (unsigned i = SUB_X; i <= SUB_Y && hw.wakes; i++) {
			if (hw.wakes & (i == SUB_X ? 8 : 4)) {
				cpu[i].clock = cpu[i].clock > cpu[MAIN].clock ? cpu[i].clock : cpu[MAIN].clock;
				arc68kReset(&cpu[i], &bus[i]);
			}
		}
		hw.wakes = 0;
	}
	for (unsigned i = SUB_X; i <= SUB_Y; i++) {
		if (board.control & (i == SUB_X ? 8 : 4)) {  // held in reset
			cpu[i].clock = cpu[i].clock > until ? cpu[i].clock : until;
		} else {
			arc68kRun(&cpu[i], &bus[i], until);
		}
	}
	if (hw.link) {
		arcZ80Run(&linkCpu, &linkBus, arcCycles(&linkClock, ticks));
	}
}

static void clockSet(void) {
	clock_.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, clock_.base = DOT_HERTZ;
	clock_.rest %= DOT_HERTZ;
}

static void stateLoaded(void) {
	for (unsigned i = 0; i < PROCESSORS; i++) {
		arc68kLoaded(&cpu[i]);
	}
	segaSoundLoaded(0);
	if (hw.link) {
		arcZ80Loaded(&linkCpu);
		linkClock.hertz = LINK_HERTZ, linkClock.base = DOT_HERTZ, linkClock.rest %= DOT_HERTZ;
	}
	clockSet();
	mapAll();
	interrupts();
}

static bool load(char* problem, size_t size) {
	static const char* const programs[PROCESSORS] = { "maincpu", "subx", "suby" };
	static const uint32_t nothing = 0xFF;
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const front = arcMemory("bsprites");
	struct ArcMemory* const sprites = arcMemory("ysprites");
	struct ArcMemory* const sound = arcMemory("soundcpu");
	struct ArcMemory* const pcm = arcMemory("pcm");
	memset(&hw, 0, sizeof(hw));
	hw.link = !strcmp(set->machine, "yboard_link");
	struct ArcMemory* const link = hw.link ? arcMemory("linkcpu") : NULL;
	bool good = front && sprites && sound && pcm && sound->size >= 0xF000 && pcm->size && !(pcm->size & (pcm->size - 1)) && (!hw.link || (link && link->size >= 0x1000));
	for (unsigned i = 0; i < PROCESSORS && good; i++) {
		struct ArcMemory* const m = arcMemory(programs[i]);
		good = m && m->size >= 0x1000;
		if (good) {
			arcWordsToHost(m->data, m->size);
			uint32_t const most = i == MAIN ? 0x80000 : 0x40000;
			hw.program[i] = m->data, hw.programSize[i] = m->size < most ? (uint32_t) m->size : most;
		}
	}
	if (!good) {
		snprintf(problem, size, "arqCADE has no board for this set");
		return false;
	}
	hw.sprites = malloc(sprites->size + 8);
	if (!hw.sprites) {
		snprintf(problem, size, "There isn't enough memory");
		return false;
	}
	for (size_t i = 0; i + 8 <= sprites->size; i += 8) {
		uint64_t word = 0;
		for (unsigned k = 0; k < 8; k++) {
			word = word << 8 | sprites->data[i + k];
		}
		hw.sprites[i / 8] = word;
	}
	hw.spriteBanks = (uint32_t) (sprites->size / 0x80000);
	arcWordsToHost(front->data, front->size);
	hw.front.sprites = (const uint16_t*) (const void*) front->data, hw.front.spriteBanks = (uint32_t) (front->size / 0x20000);
	hw.front.spriteWords = S16_SPRITE_WORDS, hw.front.spriteLeft = -184;
	static const char* const wires[8] = { "P1", "GENERAL", "LIMITSW", NULL, NULL, "DSW", "COINAGE", NULL };
	for (unsigned i = 0; i < 8; i++) {
		hw.io[i] = wires[i] ? arcPort(wires[i]) : &nothing;
	}
	for (unsigned i = 0; i < 6; i++) {
		char tag[8];
		snprintf(tag, sizeof(tag), "ADC.%u", i);
		hw.lever[i] = arcPort(tag) != arcPort("") ? arcPort(tag) : NULL;
	}
	hw.linkSwitch[0] = arcPort("LinkID_DSW1"), hw.linkSwitch[1] = arcPort("LinkID_DSW2");
	memset(bus, 0, sizeof(bus));
	bus[MAIN].readOther = mainRead, bus[MAIN].writeOther = mainWrite;
	bus[SUB_X].readOther = xRead, bus[SUB_X].writeOther = xWrite;
	bus[SUB_Y].readOther = yRead, bus[SUB_Y].writeOther = yWrite;
	if (hw.link) {
		memset(&linkBus, 0, sizeof(linkBus));
		linkBus.readOther = linkRead, linkBus.writeOther = linkWrite, linkBus.in = linkIn, linkBus.out = linkOut;
		arcZ80Map(&linkBus, 0, 0xFFF, link->data, NULL);
		arcZ80Map(&linkBus, 0x2000, 0x3FFF, board.linkRam, board.linkRam);
	}

	struct SegaSoundRom const rom = { .program = sound->data, .samples = pcm->data, .samplesMask = (uint32_t) pcm->size - 1, .bankShift = 13, .bankMask = 0xF8,
		.hertz8 = SOUND_HERTZ8, .fm = true, .fmGain = 0.30, .samplesGain = 0.70 };
	arcOutput.width = S16_WIDTH, arcOutput.height = S16_HEIGHT;
	arcOutput.frameRate = (double) DOT_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = segaSoundRate(&rom);
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { ARC_BIG(board.work[MAIN]), sizeof(board.work[MAIN]), 0x1F0000 };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) board.shared, sizeof(board.shared), 0x0C0000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.sprite, sizeof(board.sprite), 0x180000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.turn[0], sizeof(board.turn[0]), 0x198000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0x190000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) video.sprite, sizeof(video.sprite), 0x188000 };
	arcKept = (struct ArcKept) { (uint8_t*) board.backup, sizeof(board.backup) };
	arcStatePart(&board, sizeof(board), NULL);
	arcStatePart(video.sprite, sizeof(video.sprite), NULL);
	arcStatePart(cpu, sizeof(cpu), NULL);
	arcStatePart(&clock_, sizeof(clock_), NULL);
	if (hw.link) {
		arcStatePart(&linkCpu, sizeof(linkCpu), NULL);
		arcStatePart(&linkClock, sizeof(linkClock), NULL);
	}
	segaSoundLoad(0, &rom, DOT_HERTZ);
	arcStatePart(NULL, 0, stateLoaded);
	return true;
}

static void unload(void) {
	free(hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static void power(void) {
	static uint16_t kept[0x2000];
	memcpy(kept, board.backup, sizeof(kept));  // (what the battery held, put there before)
	memset(&board, 0, sizeof(board));
	memcpy(board.backup, kept, sizeof(kept));
	board.noise = 1;
	memset(&video, 0, sizeof(video));
	for (unsigned i = 0; i < 16; i++) {
		video.spriteBank[i] = (uint8_t) i;
	}
	memset(&clock_, 0, sizeof(clock_));
	clockSet();
	segaSoundPower(0);
	segaSoundHold(0, true);  // the I/O chip's pins are inputs yet, and low
	mapAll();
	for (unsigned i = 0; i < PROCESSORS; i++) {
		arc68kPower(&cpu[i], &bus[i]);
	}
	if (hw.link) {
		arcClockSet(&linkClock, LINK_HERTZ, DOT_HERTZ);
		arcZ80Power(&linkCpu);
		linkCpu.vector = 0xEF;
		linkCpu.event = INT64_MAX;
	}
	interrupts();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clock_.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100;
	for (unsigned i = 0; i < LINES; i++) {
		uint64_t const start = (uint64_t) i * TICKS_LINE;
		unsigned const line = (LINE_BLANK + i) % LINES;
		board.timer = line == LINE_TIMER && !board.late;
		board.blank = line == LINE_BLANK - 1;
		interrupts();
		unsigned const turns = board.timer || board.blank ? TURNS_CLOSE : TURNS;
		for (unsigned k = 1; k <= turns; k++) {
			runTo(start + TICKS_LINE * k / turns);
		}
		segaSoundTo(0, start + TICKS_LINE);
	}
	board.late = 0;
	draw();
	s16Show(hw.picture, board.color, COLORS);

	static int32_t sums[2 * ARC_SOUND_MAX];
	memset(sums, 0, sizeof(sums));
	unsigned const n = segaSoundFrame(0, TICKS_FRAME, sums, 0);
	if (!board.loud) {
		memset(sums, 0, 2 * n * sizeof(sums[0]));
	}
	arcSoundFinish(sums, n);
	int64_t const cycles = arcClockFrame(&clock_, TICKS_FRAME);
	for (unsigned i = 0; i < PROCESSORS; i++) {
		arc68kFrame(&cpu[i], cycles);
	}
	if (hw.link) {
		arcZ80Frame(&linkCpu, arcClockFrame(&linkClock, TICKS_FRAME));
	}
}

static void mode(void) {
}

const struct ArcBoard yBoard = { "Sega Y Board", load, unload, power, frame, mode };
