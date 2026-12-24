/* Copyright (c) Aaron Giles, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/artmagic.cpp and misc/artmagic_v.cpp (BSD-3-Clause). */

// Art & Magic's boards of 1993 and 1994: a 68000, a TMS34010 for the picture with a page of video memory to draw into and one to show, a chip that puts
// objects out of a scrambled ROM there, and one that the program asks for sums, bit by bit

#include "artmagic.h"
#include "../cpu34010.h"
#include "../oki6295.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 100000000, CPU_HERTZ = 12500000, VIDEO_HERTZ = 5000000, DOT_TICKS = 15, OKI_TICKS = 75,
	SLICE = BASE_HERTZ / 6000,                     // how far the processors run in turn; what the 68000 does to the other is on time whatever this is
	DOTS = 512, LINES = 512, WIDTH = 320, HEIGHT = 256, LINE_DOTS = 428, PICTURE_LINES = 313,  // as its program sets the picture up
	PAGES = 2, PAGE = 0x20000, ROW = 0x200, VIDEO_RAM = 0x40000, RAM = 0x80000, KEPT = 0x800,  // words; and bytes for the last two
	WRITTEN = BASE_HERTZ / 1000000,                // the EEPROM takes a microsecond, in which its highest bit is the other way round
	OKI_BANK = 0x40000,
};
enum Kind { FIRST, SECOND, THIRD, KINDS };         // which sums the guard does, and how the objects are scrambled

static struct {
	struct Arc68k cpu;
	struct Arc34010 video;
	struct Arc34010Screen screen;
	struct ArcClock clock, videoClock, okiClock;
	struct Oki6295 oki;
	int64_t written;                               // until when the EEPROM is busy
	uint16_t ram[RAM / 2], pages[PAGES][PAGE], videoRam[VIDEO_RAM];
	uint16_t object[8];                            // the registers of the chip that draws
	uint16_t control[2];
	uint8_t shades[3][256];                        // red, green and blue, six bits each
	uint8_t ramdac[16], three[3], readPart, writePart;
	uint8_t page;                                  // which is shown
	uint8_t asks, strange;                         // the TMS34010's interrupt, and one that nobody knows the source of
	uint8_t late;
	uint16_t guardSaved;
	uint32_t seed;
	uint8_t guardIn[16], guardOut[16], guardTaken, guardGiven, guardBits, guardBit;
	uint8_t spare[2];
} board;
static uint8_t kept[KEPT];
static struct {
	enum Kind kind;
	const uint32_t* port[8];
	uint32_t oki, eeprom;                          // where they are
	const struct ArcMemory* objects;
	uint16_t scramble[16];                         // of four dots, by the one before them
	struct Oki6295Rom samples;
} hw;
static struct Arc68kBus bus;
static struct Arc34010Bus videoBus;
static struct ArcStream said;
static struct Arc34010Screen usual;
static uint32_t colors[256], raw[LINES][DOTS];
static int64_t reached;                            // how far the frame has got

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The picture's colors: a TLC34076 ---

enum { WRITE_AT, SHADE, MASK, READ_AT, GENERAL = 8, CLOCK_IN, CLOCK_OUT, DOTS_PORT, PAGE_OF, TEST = 14, RESET };

static void colorSet(unsigned i) {
	unsigned rgb = 0;
	for (unsigned n = 0; n < 3; n++) {
		unsigned const level = (i & board.ramdac[MASK]) == i ? board.shades[n][i] & 63 : 0;
		rgb = rgb << 8 | level << 2 | level >> 4;
	}
	colors[i] = rgb;
}

static void colorsSet(void) {
	for (unsigned i = 0; i < 256; i++) {
		colorSet(i);
	}
}

static void ramdacReset(void) {
	static uint8_t const first[16] = { [MASK] = 0xFF, [GENERAL] = 3, [CLOCK_OUT] = 0x3F, [DOTS_PORT] = 0x2D };
	for (unsigned i = MASK; i < 16; i++) {
		board.ramdac[i] = i == MASK || (i >= GENERAL && i != 13) ? first[i] : board.ramdac[i];
	}
	colorsSet();
}

static uint8_t ramdacRead(unsigned n) {
	if (n != SHADE) {
		return board.ramdac[n];
	}
	for (unsigned i = 0; i < 3 && !board.readPart; i++) {
		board.three[i] = board.shades[i][board.ramdac[READ_AT]];
	}
	uint8_t const data = board.three[board.readPart];
	board.readPart = (uint8_t) ((board.readPart + 1) % 3);
	board.ramdac[READ_AT] = (uint8_t) (board.ramdac[READ_AT] + !board.readPart);
	return data;
}

static void ramdacWrite(unsigned n, uint8_t data) {
	board.ramdac[n] = data;
	if (n == WRITE_AT) {
		board.writePart = 0;
	} else if (n == READ_AT) {
		board.readPart = 0;
	} else if (n == MASK) {
		colorsSet();
	} else if (n == RESET) {
		ramdacReset();
	} else if (n == SHADE) {
		board.three[board.writePart++] = data;
		if (board.writePart == 3) {
			for (unsigned i = 0; i < 3; i++) {
				board.shades[i][board.ramdac[WRITE_AT]] = board.three[i];
			}
			colorSet(board.ramdac[WRITE_AT]);
			board.writePart = 0, board.ramdac[WRITE_AT]++;
		}
	}
}

// --- The chip that draws objects ---

// Its ROM has four dots to a word, each of which is scrambled by the one before it. A line's first dot has none: other bits stand in for it, and for the
// object's very first those come from its registers. (Bits 0 and 2 are the first and the last boards', 1 and 3 the second's: which count is up to
// the scramble.)
static unsigned lineFirst(unsigned line, uint32_t from, unsigned word) {
	if (line) {
		return 12 ^ (word >> 8 & 4) ^ (word >> 12 & 5) ^ (word >> 8 & 8) ^ (word >> 12 & 10);
	}
	unsigned const corner = hw.kind == THIRD ? from >> 3 & 4 : (from + 1) >> 4 & 4;
	return (board.object[7] & 1) ^ corner ^ (board.object[7] >> 9 & 2) ^ (from >> 10 & 8);
}

static uint16_t objectWord(uint32_t at) {
	at = at * 2 & (hw.objects->size - 1);
	return (uint16_t) (hw.objects->data[at] | hw.objects->data[at + 1] << 8);
}

// Lines and dots are left out by two masks, which makes it smaller: of every two lines the first, and of four dots the first and the third
static void objectDraw(void) {
	uint16_t* const page = board.pages[!board.page];
	const uint16_t* const o = board.object;
	uint32_t from = (o[1] & 0xFFu) << 16 | o[0];
	unsigned const color = o[1] >> 4 & 0xF0, wide = (o[7] & 0xFF) + 1u, high = (o[7] >> 8) + 1u;
	bool const plain = high == 1 && hw.kind == THIRD;
	int y = (int16_t) o[3];
	for (unsigned line = 0; line < high; line++, from += wide) {
		if (!(line & 1) && (o[6] >> 8) << (line / 2 & 7) & 0x80) {
			continue;
		}
		int const row = y++;
		if (row < 0 || row >= 256) {
			continue;
		}
		unsigned last = lineFirst(line, o[0], objectWord(from));
		int x = (int16_t) o[2];
		for (unsigned i = 0; i < wide && x < 508; i++) {
			unsigned const word = objectWord(from + i), left = (o[6] & 0xFF) << (i * 2 & 7);
			for (unsigned dot = 0; dot < 4; dot++) {
				last = (plain ? word : word ^ hw.scramble[last]) >> 4 * dot & 15;
				if (!(dot & 1) && left & 0x80 >> dot / 2) {
					continue;
				}
				if (last && x >= 0 && x < DOTS) {
					page[row * DOTS + x] = (uint16_t) (color | last);
				}
				x++;
			}
		}
	}
}

// --- The TMS34010's bus ---

static uint16_t videoRead(uint32_t at) {
	if (at - 0x00800000 < 0x80) {
		return (uint16_t) (0xFFEF | board.page << 4);  // (it is never busy)
	}
	return at - 0x00C00000 < 0x100 ? ramdacRead(at >> 4 & 15) : 0;
}

static void videoWrite(uint32_t at, uint16_t data) {
	if (at - 0x00800000 < 0x80) {
		unsigned const n = at >> 4 & 7;
		board.object[n] = data;
		if (n == 3) {
			objectDraw();
		} else if (n == 4) {
			board.page = data >> 1 & 1;
		}
	} else if (at - 0x00C00000 < 0x100) {
		ramdacWrite(at >> 4 & 15, (uint8_t) data);
	}
}

static uint16_t* rowOf(uint32_t at, unsigned* words) {
	unsigned const n = at >> 22, from = at >> 4 & (PAGE - 1);
	*words = PAGE - from < ROW ? PAGE - from : ROW;
	return n < PAGES && !(at & 0x200000) ? &board.pages[n][from] : NULL;
}

static void rowRead(uint32_t at, uint16_t* row) {
	unsigned words;
	const uint16_t* const from = rowOf(at, &words);
	if (from) {
		memcpy(row, from, 2 * words);
	}
}

static void rowWrite(uint32_t at, const uint16_t* row) {
	unsigned words;
	uint16_t* const to = rowOf(at, &words);
	if (to) {
		memcpy(to, row, 2 * words);
	}
}

static void lineDraw(const struct Arc34010Line* line) {
	if (line->line >= LINES) {
		return;
	}
	uint32_t* const to = raw[line->line];
	unsigned words, column = line->column * 2u;
	const uint16_t* const row = rowOf((uint32_t) line->row << 12 & 0x7FF000, &words);
	int const right = line->right < DOTS ? line->right : DOTS;
	memset(to, 0, sizeof(raw[0]));
	for (int x = line->left; x < right && line->on && row; x++) {
		to[x] = colors[row[column++ & (ROW - 1)] & 0xFF];
	}
}

static void interrupts(void) {
	arc68kIrq(&board.cpu, board.strange ? 5 : board.asks ? 4 : 0);
}

static void asked(bool high) {
	board.asks = high;
	interrupts();
}

static void videoTo(int64_t ticks) {
	arc34010Run(&board.video, &videoBus, arcCycles(&board.videoClock, (uint64_t) ticks));
}

// --- The guard: a byte with a command, its numbers, and then what it has made of them ---

static unsigned guardWord(unsigned n) {
	return board.guardIn[n] | (unsigned) board.guardIn[n + 1] << 8;
}

static void guardAnswer(uint32_t number, unsigned bytes) {
	for (unsigned i = 0; i < bytes; i++) {
		board.guardOut[i] = (uint8_t) (number >> 8 * i);
	}
	board.guardGiven = 0;
}

static uint16_t scaled(unsigned a, unsigned b, unsigned by, unsigned more) {  // (a - b) * by / 65536 + more
	uint16_t const apart = (uint16_t) (a - b);
	bool const below = apart & 0x8000;
	uint16_t const size = (uint16_t) ((below ? 0x10000u - apart : apart) * by >> 16);
	return (uint16_t) ((below ? 0x10000u - size : size) + more);
}

static uint8_t anything(void) {                    // as MAME gives numbers by chance
	board.seed = 1664525 * (board.seed ? board.seed : 0x9D14ABD7) + 1013904223;
	return (uint8_t) (board.seed >> 16 | board.seed << 16);
}

static void guardThinks(void) {
	enum Kind const kind = hw.kind;
	unsigned const have = board.guardTaken;
	unsigned most = 0;                             // after so many bytes the next command comes
	switch (board.guardIn[0]) {
	case 0:
		if (kind != THIRD) {
			board.guardOut[0] = anything();
		}
		break;
	case 1:
		most = kind == SECOND ? 7 : 11;
		if (kind == SECOND && have == 5) {
			guardAnswer(scaled(guardWord(1), guardWord(3), 0x4000, 0x00A0), 2);
		} else if (kind == FIRST && have == 9) {
			guardAnswer(scaled(guardWord(1), guardWord(3), guardWord(5), guardWord(7)), 2);
		} else if (kind == THIRD && have == 9) {
			guardAnswer(scaled(guardWord(1), guardWord(3), guardWord(7), guardWord(5)), 2);
		}
		break;
	case 2:
		most = kind == FIRST ? 11 : kind == THIRD ? 4 : 0;
		if (kind == FIRST && have == 7) {
			guardAnswer(guardWord(1) * guardWord(1) * (guardWord(3) / 2), 4);
		} else if (kind == THIRD && have == 3) {
			guardAnswer(0xA5, 1);
		}
		break;
	case 3:
		most = 3;
		if (have == 1) {
			guardAnswer(board.guardSaved, 2);
		}
		break;
	case 4:
		if (have != 3) {
			return;
		}
		board.guardSaved = (uint16_t) guardWord(1);
		break;
	default: break;
	}
	if (!most) {
		board.guardTaken = board.guardGiven = 0;
	} else if (have >= most) {
		board.guardTaken = 0;
	}
}

static void guardBit(unsigned bit) {
	uint8_t *const in = &board.guardIn[board.guardTaken & 15], *const out = &board.guardOut[board.guardGiven & 15];
	*in = (uint8_t) (*in << 1 | bit);
	board.guardBit = *out & 1, *out >>= 1;
	if (++board.guardBits == 8) {
		board.guardTaken = (board.guardTaken + 1) & 15, board.guardGiven = (board.guardGiven + 1) & 15, board.guardBits = 0;
		guardThinks();
	}
}

// --- The 68000's bus ---

static void okiTo(uint64_t ticks) {
	oki6295To(&board.oki, &hw.samples, arcCycles(&board.okiClock, ticks), &said);
}

static uint16_t portRead(unsigned n) {
	uint16_t const data = hw.port[n] ? (uint16_t) *hw.port[n] : 0;
	if (n == 5) {
		return (data & ~3u) | board.guardBit;
	}
	// The first game reads its sticks in one interrupt's routine and waits there for another, of level 5, that lets it go on. What gives it isn't known:
	// it comes when that one instruction (MOVE.W (A0),D3) looks at the first port.
	uint32_t const pc = arc68kPc();
	if (!n && hw.kind == FIRST && (pc - 0x18C0 <= 4 || pc - 0x18E2 <= 4)) {
		board.strange = 1;
		interrupts();
	}
	return data;
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	at &= 0xFFFFFE;
	if (at - 0x300000 < 16) {
		return portRead(at >> 1 & 7);
	} else if (at - 0x380000 < 8) {
		videoTo((int64_t) now());
		return arc34010HostRead(&board.video, &videoBus, at >> 1 & 3);
	} else if (at == hw.oki && mask & 0xFF) {
		okiTo(now());
		return oki6295Read(&board.oki);
	} else if (at - hw.eeprom < 0x1000 && mask & 0xFF) {
		uint8_t const data = kept[at >> 1 & (KEPT - 1)];
		return (int64_t) now() < board.written ? ~data & 0x80 : data;
	}
	return 0;
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE;
	if (at - 0x300000 < 4) {
		uint16_t* const to = &board.control[at >> 1 & 1];
		*to = (uint16_t) ((*to & ~mask) | (data & mask));
		if (at == 0x300000 && !(data & 1)) {
			okiTo(now());
			board.oki.bank = (data >> 4 & 1) * OKI_BANK & (hw.samples.size - 1);
		}
	} else if (at - 0x300004 < 4) {
		guardBit(at >> 1 & 1);
	} else if (at - 0x380000 < 8) {
		videoTo((int64_t) now());
		arc34010HostWrite(&board.video, &videoBus, at >> 1 & 3, data, mask);
	} else if (at == hw.oki && mask & 0xFF) {
		okiTo(now());
		oki6295Write(&board.oki, &hw.samples, (uint8_t) data);
	} else if (at - hw.eeprom < 0x1000 && mask & 0xFF) {
		kept[at >> 1 & (KEPT - 1)] = (uint8_t) data;
		board.written = (int64_t) now() + WRITTEN;
	}
}

static void acknowledge(int level) {
	if (level == 5) {
		board.strange = 0;
		interrupts();
	}
}

// --- Loading ---

static void clocksSet(void) {
	uint64_t const rests[3] = { board.clock.rest, board.videoClock.rest, board.okiClock.rest };
	arcClockSet(&board.clock, CPU_HERTZ, BASE_HERTZ);
	arcClockSet(&board.videoClock, VIDEO_HERTZ, BASE_HERTZ);
	arcClockSet(&board.okiClock, 1, OKI_TICKS * oki6295Clocks(false));
	board.clock.rest = rests[0] % board.clock.base, board.videoClock.rest = rests[1] % board.videoClock.base, board.okiClock.rest = rests[2] % board.okiClock.base;
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	arc34010Loaded(&board.video, &videoBus);
	arc34010ScreenLoaded(&board.screen, &usual);
	oki6295Loaded(&board.oki);
	board.oki.bank &= OKI_BANK & (hw.samples.size - 1);
	arcStreamLoaded(&said);
	board.readPart %= 3, board.writePart %= 3, board.page &= 1, board.asks &= 1, board.strange &= 1, board.late &= 1;
	board.guardTaken &= 15, board.guardGiven &= 15, board.guardBits &= 7, board.guardBit &= 1;
	colorsSet();
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[8] = { "300000", "300002", "300004", "300006", "300008", "30000a", "30000c", "30000e" };
	static const char* const kinds[KINDS] = { "artmagic", "cheesech", "stonebal" };
	static uint16_t const scrambles[2][5] = { { 0x0462, 0x0011, 0x2200, 0x4004, 0x0880 }, { 0x0891, 0x1100, 0x0022, 0x0440, 0x8008 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const objects = arcMemory("gfx"), *const voices = arcMemory("oki"), *const first = arcMemory("eeprom");
	memset(&hw, 0, sizeof(hw));
	hw.kind = KINDS;
	for (unsigned i = 0; i < KINDS; i++) {
		hw.kind = strcmp(arcGame.set->machine, kinds[i]) ? hw.kind : (enum Kind) i;
	}
	if (hw.kind == KINDS || !program || program->size < 0x80000 || !objects || objects->size < 2 || objects->size & (objects->size - 1) || !voices
			|| voices->size < OKI_BANK) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < 8; i++) {
		hw.port[i] = i < 6 || hw.kind == THIRD ? arcPort(tags[i]) : NULL;
	}
	for (unsigned i = 0; i < 16; i++) {
		const uint16_t* const s = scrambles[hw.kind == SECOND];
		hw.scramble[i] = (uint16_t) (s[0] ^ (i & 1 ? s[1] : 0) ^ (i & 2 ? s[2] : 0) ^ (i & 4 ? s[3] : 0) ^ (i & 8 ? s[4] : 0));
	}
	hw.objects = objects;
	hw.samples = (struct Oki6295Rom) { voices->data, (uint32_t) voices->size, 0 };
	hw.oki = hw.kind == THIRD ? 0x340000 : 0x360000, hw.eeprom = hw.kind == THIRD ? 0x280000 : 0x240000;
	arcWordsToHost(program->data, program->size);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0x000000, 0x07FFFF, program->data, NULL);
	if (hw.kind == THIRD) {
		arc68kMap(&bus, 0x200000, 0x27FFFF, board.ram, board.ram);
	} else {
		arc68kMap(&bus, 0x220000, 0x23FFFF, board.ram, board.ram);
	}
	memset(&videoBus, 0, sizeof(videoBus));
	videoBus.readOther = videoRead, videoBus.writeOther = videoWrite, videoBus.rowRead = rowRead, videoBus.rowWrite = rowWrite;
	videoBus.draw = lineDraw, videoBus.host = asked, videoBus.clock = &board.videoClock, videoBus.videoTicks = DOT_TICKS, videoBus.dots = 1, videoBus.halted = true;
	arc34010Map(&videoBus, 0x00000000, 0x001FFFFF, board.pages[0], board.pages[0]);
	arc34010Map(&videoBus, 0x00400000, 0x005FFFFF, board.pages[1], board.pages[1]);
	if (hw.kind == THIRD) {
		arc34010Map(&videoBus, 0xFFC00000, 0xFFFFFFFF, board.videoRam, board.videoRam);
	} else {
		arc34010Map(&videoBus, 0xFFE00000, 0xFFFFFFFF, board.videoRam, board.videoRam);
	}
	arc34010ScreenSet(&usual, DOT_TICKS * LINE_DOTS, LINE_DOTS, 0, WIDTH, PICTURE_LINES, 0, HEIGHT);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / (DOT_TICKS * LINE_DOTS * PICTURE_LINES);
	arcOutput.soundRate = (double) BASE_HERTZ / OKI_TICKS / oki6295Clocks(false);
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, RAM, 0x200000 };  // (a quarter of it on the first two)
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.pages, sizeof(board.pages), 0 };
	arcWatched[2] = (struct ArcWork) { kept, KEPT, 0x240000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&said);
	memset(kept, 0xFF, sizeof(kept));
	if (first && first->size == sizeof(kept)) {
		memcpy(kept, first->data, sizeof(kept));
	}
	arcKept = (struct ArcKept) { kept, sizeof(kept) };
	return true;
}

// --- Running ---

static void power(void) {
	static double const gains[KINDS] = { 0.65, 1.0, 0.45 };
	memset(&board, 0, sizeof(board));
	memset(raw, 0, sizeof(raw));
	clocksSet();
	arc68kPower(&board.cpu, &bus);
	arc34010Power(&board.video, &videoBus);
	board.screen = usual;
	ramdacReset();
	oki6295Power(&board.oki, false);
	arcStreamSet(&said, arcOutput.soundRate, arcOutput.soundRate, 16 * gains[hw.kind]);
}

static void runTo(int64_t ticks) {
	while (reached < ticks) {
		reached = ticks - reached > SLICE ? reached + SLICE : ticks;
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, (uint64_t) reached));
		videoTo(reached);
	}
}

static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	reached = 0;
	int64_t const length = arc34010Picture(&board.video, &videoBus, &board.screen, runTo);
	const struct Arc34010Screen* const s = &board.screen;
	int const right = s->right < DOTS ? s->right : DOTS - 1, bottom = s->bottom < LINES ? s->bottom : LINES - 1;
	arcOutput.width = right - s->left + 1, arcOutput.height = bottom - s->top + 1;
	for (int y = s->top; y <= bottom; y++) {
		memcpy(arcPicture + (y - s->top) * arcOutput.width, raw[y] + s->left, (size_t) arcOutput.width * sizeof(uint32_t));
	}
	int64_t const samples = arcClockFrame(&board.okiClock, (uint64_t) length);
	oki6295To(&board.oki, &hw.samples, samples, &said);
	unsigned const n = said.count ? said.count - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&said, sums, n);
	arcSoundFinish(sums, n);
	oki6295Frame(&board.oki, samples);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, (uint64_t) length));
	arc34010Frame(&board.video, arcClockFrame(&board.videoClock, (uint64_t) length), length);
	board.written -= board.written > length ? length : board.written;
}

static void mode(void) {
}

const struct ArcBoard artmagicBoard = { "Art & Magic's boards", load, unload, power, frame, mode };
