/* Copyright (c) Luca Elia, Bryan McPhail, Ernesto Corvi, Andrew Prime, Zsolt Vasvari, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's snk/midas.cpp, snk/neogeo_spr.cpp and devices/machine/ticket.cpp (BSD-3-Clause). */

// Andamiro's boards of 1999 and 2000: a Neo Geo made anew, with a 68000 alone, tiles of 256 colors, a zoom table that the program writes, a YMZ280B and a
// 93C46. The picture is 381 columns of up to 32 tiles, of which 96 count on a line, under a map of letters. Two PIC12C508s watch over livequiz: how they are
// wired isn't known, so the program's question to them is left out, as in MAME. hammer has a sensor for where its cushion is hit, and gives prizes and tickets.

#include "midas.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "../eeprom.h"
#include "../ymz280b.h"

enum {
	HERTZ = 24000000, DOT = 4, DOTS = 384, LINES = 264, TICKS_LINE = DOT * DOTS, TICKS_FRAME = TICKS_LINE * LINES,  // a tick is one of the crystal's
	WIDTH = 320, HEIGHT = 224, TOP = 16, BLANK_LINES = 40, VOICE_HERTZ = 16934400,
	HUES = 0x10000, ZOOMS = 0x10000, WORK = 0x40000, WORK_AT = 0xE00000, WATCHED = 0x8000, WATCHED_HUES = 0x2000,
};
enum VideoPlace { TILES, LETTERS = 0x7000, SIZES = 0x8000, ROWS = 0x8200, COLUMNS = 0x8400, VIDEO = 0x8800 };
enum { PRIZES = 3 };                              // two motors that push out a prize, and one for tickets
struct Motor {
	int64_t next;                                 // when its switch changes, in ticks from the frame's start
	uint8_t runs, gone;                           // whether it runs, and whether something has gone past the switch
	uint8_t spare[6];
};
static struct {
	struct Arc68k cpu;
	struct ArcClock clock, voiceClock;
	struct Motor motors[PRIZES];
	struct Ymz280b voice;
	uint16_t video[VIDEO], shown[VIDEO];          // the video memory, and as it was when the frame began
	uint16_t videoAt, videoStep;
	uint16_t ram[2][WORK / 2], colors[2 * HUES];
	uint16_t zooms[ZOOMS];
	uint8_t picture;                              // which one of eight that a tile goes through by itself
	uint8_t late;
	uint8_t spare[2];
} board;
enum Port { SWITCHES, SERVICE, SECOND, STARTS, START, THIRD, SENSOR_X, SENSOR_Y, PORTS };
static struct {
	bool hammer;
	const uint32_t* port[PORTS];
	const uint8_t *tiles, *letters;
	uint32_t tilesMask;
	struct Ymz280bRom samples;
	uint64_t spread[256];                         // eight dots, each of which has one bit of a byte
} hw;
static struct Eeprom eeprom;
static struct Arc68kBus bus;
static struct ArcStream voice;
static unsigned drawn;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static int32_t microseconds(uint64_t ticks) {
	return (int32_t) (ticks / (HERTZ / 1000000));
}

static void voiceTo(uint64_t ticks) {
	ymz280bTo(&board.voice, &hw.samples, arcCycles(&board.voiceClock, ticks), &voice);
}

// --- The picture ---

static uint32_t hue(unsigned n) {
	return (uint32_t) (board.colors[2 * n] & 0xFF) << 16 | board.colors[2 * n + 1];
}

// A line of a tile. Each half has a byte for each of its dots' eight bits, the left one's behind the right one's.
static void rowDraw(uint32_t* line, uint32_t code, unsigned row, uint16_t look, int x, unsigned zoom) {
	enum { ACROSS = 16, TILE = 256, LEFT_HALF = 128 };
	// Which of a tile's dots are left at each of 16 widths
	static const uint16_t kept[16] = {
		0x0080, 0x0880, 0x0888, 0x2888, 0x288A, 0x2A8A, 0x2AAA, 0xAAAA, 0xAAEA, 0xBAEA, 0xBAEB, 0xBBEB, 0xBBEF, 0xFBEF, 0xFBFF, 0xFFFF
	};
	size_t const at = (size_t) (code & hw.tilesMask) * TILE + row * 8;
	uint64_t halves[2] = { 0, 0 };
	for (unsigned bit = 0; bit < 8; bit++) {
		halves[0] |= hw.spread[hw.tiles[at + LEFT_HALF + bit]] << bit, halves[1] |= hw.spread[hw.tiles[at + bit]] << bit;
	}
	for (unsigned i = 0; i < ACROSS; i++) {
		if (kept[zoom] << i & 0x8000) {
			unsigned const from = look & 1 ? ACROSS - 1 - i : i, dot = halves[from >> 3] >> 8 * (from & 7) & 0xFF;
			if (dot && x >= 0 && x < WIDTH) {
				line[x] = hue((look & 0xFF00) | dot);
			}
			x++;
		}
	}
}

static bool isOnLine(unsigned line, unsigned y, unsigned rows) {
	return !rows || rows >= 0x20 || ((line - y) & 0x1FF) < rows * 16;
}

// The columns that count on a line: the first 96 that are on it
static unsigned columnsFind(unsigned line, uint16_t* found) {
	enum { ALL = 381, MOST = 96, CHAINED = 0x40 };
	unsigned y = 0, rows = 0, count = 0;
	for (unsigned n = 0; n < ALL && count < MOST; n++) {
		uint16_t const where = board.shown[ROWS + n];
		if (!(where & CHAINED)) {
			y = 0x200 - (where >> 7), rows = where & 0x3F;
		}
		if (rows && isOnLine(line, y, rows)) {
			found[count++] = (uint16_t) n;
		}
	}
	while (count && !found[count - 1]) {
		count--;
	}
	for (unsigned i = count; i < MOST; i++) {
		found[i] = 0;
	}
	return count < MOST ? count + 1 : MOST;       // (where the list ends early, the chip goes on with the first column)
}

static void columnsDraw(unsigned line, uint32_t* to) {
	enum { CHAINED = 0x40, UNSEEN = 0x140, WRAPS = 0x1F0, FLIP_Y = 2, FOUR_PICTURES = 4, EIGHT_PICTURES = 8 };
	uint16_t found[96];
	unsigned const count = columnsFind(line, found);
	unsigned x = 0, y = 0, rows = 0, high = 0, wide = 0;
	for (unsigned i = 0; i < count; i++) {
		unsigned const n = found[i];
		uint16_t const where = board.shown[ROWS + n], size = board.shown[SIZES + n];
		if (where & CHAINED) {
			x = (x + wide + 1) & 0x1FF;
		} else {
			y = 0x200 - (where >> 7), x = board.shown[COLUMNS + n] >> 7, high = size & 0xFF, rows = where & 0x3F;
		}
		wide = size >> 8 & 15;
		if ((x >= UNSEEN && x <= WRAPS) || !isOnLine(line, y, rows)) {
			continue;
		}
		unsigned const down = (line - y) & 0x1FF;
		unsigned at = down & 0xFF;
		bool lower = down >> 8;
		at = lower ? at ^ 0xFF : at;
		if (rows > 0x20) {                        // the column begins again and again, every other time upside down
			at %= (high + 1) << 1;
			if (at > high) {
				at = ((high + 1) << 1) - 1 - at, lower = !lower;
			}
		}
		unsigned const zoomed = board.zooms[high << 8 | at];
		unsigned const row = (zoomed & 15) ^ (lower ? 15 : 0), tile = (zoomed >> 4 & 15) ^ (lower ? 31 : 0);
		uint16_t const* const cell = &board.shown[TILES + (n << 6 | tile << 1)];
		uint16_t const look = cell[1];
		uint32_t code = ((uint32_t) (look & 0xF0) << 12) | cell[0];
		code = look & EIGHT_PICTURES ? (code & ~7u) | (board.picture & 7) : look & FOUR_PICTURES ? (code & ~3u) | (board.picture & 3) : code;
		rowDraw(to, code, look & FLIP_Y ? row ^ 15 : row, look, x > WRAPS ? (int) x - 0x200 : (int) x, wide);
	}
}

static void lettersDraw(unsigned line, uint32_t* to) {
	enum { ROW = 0x20 };
	static const uint8_t pairs[4] = { 0x10, 0x18, 0x00, 0x08 };
	for (unsigned column = 0; column < WIDTH / 8; column++) {
		uint16_t const look = board.shown[LETTERS + column * ROW + (line >> 3)];
		uint32_t const at = (look & 0xFFFu) << 5 | (line & 7);
		for (unsigned i = 0; i < 4; i++) {
			const uint8_t* const from = &hw.letters[2 * (at + pairs[i])];
			unsigned const dots[2] = { (from[0] & 15u) | (from[1] & 15u) << 4, from[0] >> 4 | (from[1] & 0xF0u) };
			for (unsigned k = 0; k < 2; k++) {
				if (dots[k]) {
					to[8 * column + 2 * i + k] = hue((unsigned) look >> 12 << 8 | dots[k]);
				}
			}
		}
	}
}

// The lines that are over at a time, with the colors that they have then
static void linesTo(uint64_t ticks) {
	if (arcPictureSkipped) {
		return;
	}
	unsigned const lines = (unsigned) (ticks / TICKS_LINE), last = lines < BLANK_LINES ? 0 : lines - BLANK_LINES;
	for (; drawn < last && drawn < HEIGHT; drawn++) {
		uint32_t* const to = arcPicture + drawn * WIDTH;
		memset(to, 0, WIDTH * sizeof(to[0]));
		columnsDraw(drawn + TOP, to);
		lettersDraw(drawn + TOP, to);
	}
}

// --- hammer's motors ---

static const int64_t periods[PRIZES] = { INT64_C(5) * HERTZ, INT64_C(5) * HERTZ, HERTZ / 5 };  // from one change of a switch to the next

static void motorTo(unsigned n, int64_t ticks) {
	struct Motor* const m = &board.motors[n];
	for (; m->runs && m->next <= ticks; m->next += periods[n]) {
		m->gone ^= 1;
	}
}

static void motorsWrite(uint8_t data) {
	static const uint8_t bits[PRIZES] = { 0x01, 0x02, 0x10 };
	int64_t const now = (int64_t) nowTicks();
	for (unsigned n = 0; n < PRIZES; n++) {
		struct Motor* const m = &board.motors[n];
		bool const on = data & bits[n];
		motorTo(n, now);
		if (on != m->runs) {
			m->gone = on ? 0 : m->gone, m->runs = on;
			m->next = now + periods[n];
		}
	}
}

// Whether the cushion is hit, and what the motors' switches say
static uint16_t hammerRead(void) {
	enum { FIRST = 0x01, SECOND_PRIZE = 0x02, TICKET = 0x10 };
	int64_t const now = (int64_t) nowTicks();
	for (unsigned n = 0; n < PRIZES; n++) {
		motorTo(n, now);
	}
	unsigned const gone = (board.motors[0].gone ? FIRST : 0) | (board.motors[1].gone ? SECOND_PRIZE : 0) | (board.motors[2].gone ? TICKET : 0);
	return (uint16_t) ((*hw.port[THIRD] | FIRST | SECOND_PRIZE | TICKET) & ~gone);
}

static uint16_t sensorRead(void) {
	enum { MISSED = 0x80 };
	return *hw.port[THIRD] & MISSED ? 0xFFFF : (uint16_t) (*hw.port[SENSOR_Y] << 8 | (*hw.port[SENSOR_X] & 0xFF));
}

// --- The 68000's bus ---

static void videoPlace(uint16_t at) {
	board.videoAt = at & 0x8000 ? at & 0x87FF : at;
}

static void videoWrite(unsigned at, uint16_t data, uint16_t mask) {
	if (!(mask & 0xFF00)) {
		return;                                   // (a lower byte alone isn't taken, and an upper one is taken for both)
	}
	data = mask == 0xFF00 ? (uint16_t) ((data & 0xFF00) | data >> 8) : data;
	if (at == 0) {
		videoPlace(data);
	} else if (at == 1) {
		board.video[board.videoAt] = data;
		videoPlace((uint16_t) ((board.videoAt & 0x8000) | ((board.videoAt + board.videoStep) & 0x7FFF)));
	} else if (at == 2) {
		board.videoStep = data;
	}
}

static uint16_t serviceRead(void) {
	enum { EEPROM = 0x08 };
	return (uint16_t) ((*hw.port[SERVICE] & ~(uint32_t) EEPROM) | (eepromOut(&eeprom, microseconds(nowTicks())) ? EEPROM : 0));
}

static uint16_t readOther(uint32_t a, uint16_t mask) {
	switch (a & 0xFFFFFE) {
	case 0x900000: return (uint16_t) *hw.port[SWITCHES];
	case 0x920000: return serviceRead();
	case 0x940000: return (uint16_t) *hw.port[SECOND];
	case 0x980000: return (uint16_t) *hw.port[STARTS];
	case 0xB00000: case 0xB20000: case 0xB40000: case 0xB60000: return 0xFFFF;
	case 0xB80008: case 0xB8000A:
		if (!(mask & 0xFF)) {
			return 0;
		}
		voiceTo(nowTicks());
		return ymz280bRead(&board.voice, &hw.samples, a >> 1 & 1);
	case 0xBA0000: return (uint16_t) *hw.port[START];
	case 0xBC0000: return hw.hammer ? hammerRead() : (uint16_t) *hw.port[THIRD];
	case 0xBC0004: return hw.hammer ? sensorRead() : 0;
	default: return a >> 17 == 0xD00000 >> 17 ? board.zooms[a >> 1 & (ZOOMS - 1)] : 0;
	}
}

static void writeOther(uint32_t a, uint16_t data, uint16_t mask) {
	enum { SELECT = 1, CLOCK = 2, IN = 4 };
	if (a >> 18 == 0xA00000 >> 18 || a >> 17 == 0xD00000 >> 17) {
		uint16_t* const word = a >> 18 == 0xA00000 >> 18 ? &board.colors[a >> 1 & (2 * HUES - 1)] : &board.zooms[a >> 1 & (ZOOMS - 1)];
		uint16_t const now = (uint16_t) ((*word & ~mask) | (data & mask));
		if (now != *word) {
			linesTo(nowTicks());
			*word = now;
		}
	} else if (a >= 0x9C0000 && a < 0x9C0006) {
		videoWrite(a >> 1 & 3, data, mask);
	} else if ((a & 0xFFFFFE) == 0x9A0000 && mask & 0xFF) {
		eepromSet(&eeprom, data & SELECT, data & CLOCK, data & IN, microseconds(nowTicks()));
	} else if (((a & 0xFFFFFE) == 0xB80008 || (a & 0xFFFFFE) == 0xB8000A) && mask & 0xFF) {
		voiceTo(nowTicks());
		ymz280bWrite(&board.voice, &hw.samples, a >> 1 & 1, (uint8_t) data);
	} else if (hw.hammer && (a & 0xFFFFFE) == 0xBC0002 && mask & 0xFF) {
		motorsWrite((uint8_t) data);
	}
}

static void taken(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- Loading ---

static void clocksSet(void) {
	enum { HAMMER_HERTZ = 14000000 };
	board.clock.hertz = (uint64_t) (hw.hammer ? HAMMER_HERTZ : HERTZ / 2) * arcCpuPercent / 100, board.voiceClock.hertz = VOICE_HERTZ;
	board.clock.base = board.voiceClock.base = HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= HERTZ, board.voiceClock.rest %= HERTZ;
	board.videoAt = board.videoAt & 0x8000 ? board.videoAt & 0x87FF : board.videoAt;
	board.picture &= 7, board.late &= 1;
	for (unsigned n = 0; n < PRIZES; n++) {
		struct Motor* const m = &board.motors[n];
		m->runs &= 1, m->gone &= 1, m->next = m->next < 0 || m->next > INT64_C(5) * HERTZ ? 0 : m->next;
	}
	arc68kLoaded(&board.cpu);
	ymz280bLoaded(&board.voice);
	arcStreamLoaded(&voice);
}

static void eepromStateLoaded(void) {
	eepromLoaded(&eeprom);
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	enum { ASKS_THE_PICS = 0x13345A, RETURN = 0x4E75 };
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const tiles = arcMemory("sprites"), *const letters = arcMemory("tiles"), *const samples = arcMemory("ymz");
	bool const quiz = !strcmp(arcGame.set->machine, "livequiz"), known = quiz || !strcmp(arcGame.set->machine, "hammer");
	memset(&hw, 0, sizeof(hw));
	if (!known || !program || program->size < 0x200000 || !tiles || tiles->size < 0x800000 || !letters || letters->size < 0x40000 || !samples) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	arcWordsToHost(program->data, program->size);
	if (quiz) {
		((uint16_t*) (void*) program->data)[ASKS_THE_PICS / 2] = RETURN;
	}
	hw.hammer = !quiz;
	hw.tiles = tiles->data, hw.tilesMask = (tiles->size < 0x1000000 ? 0x800000 : 0x1000000) / 256 - 1, hw.letters = letters->data;
	hw.samples = (struct Ymz280bRom) { samples->data, (uint32_t) samples->size, NULL };
	for (unsigned i = 0; i < 256; i++) {
		for (unsigned bit = 0; bit < 8; bit++) {
			hw.spread[i] |= (uint64_t) (i >> bit & 1) << 8 * bit;
		}
	}
	static const char* const tags[2][PORTS] = {
		{ "DSW_PLAYER1", "SERVICE", "PLAYER2", "START", "START3", "PLAYER3", "", "" }, { "DSW", "SERVICE", "IN0", "TILT", "IN1", "HAMMER", "SENSORX", "SENSORY" },
	};
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[hw.hammer][i]);
	}
	bus = (struct Arc68kBus) { .readOther = readOther, .writeOther = writeOther, .acknowledge = taken };
	arc68kMap(&bus, 0, 0x1FFFFF, program->data, NULL);
	arc68kMap(&bus, 0xA00000, 0xA3FFFF, board.colors, NULL);
	arc68kMap(&bus, 0xA40000, 0xA7FFFF, board.ram[0], board.ram[0]);
	arc68kMap(&bus, WORK_AT, WORK_AT + WORK - 1, board.ram[1], board.ram[1]);
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.soundRate = (double) VOICE_HERTZ / YMZ280B_SAMPLE;
	memset(eeprom.data, 0xFF, sizeof(eeprom.data));
	arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(&eeprom, offsetof(struct Eeprom, data), eepromStateLoaded);
	arcStreamPart(&voice);
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(&board.ram[1][WATCHED / 2]), WATCHED, WORK_AT + WATCHED };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.colors, WATCHED_HUES, 0xA00000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.video, sizeof(board.video), 0 };
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc68kPower(&board.cpu, &bus);
	eepromPower(&eeprom, EEPROM_WORDS);
	ymz280bPower(&board.voice);
	arcStreamSet(&voice, arcOutput.soundRate, arcOutput.soundRate, 0.8 * YMZ280B_GAIN);
	board.late = arcMameLike;                     // (MAME's first blank asks for nothing)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		memcpy(board.shown, board.video, sizeof(board.shown));
		arc68kIrq(&board.cpu, 1);
	}
	board.late = 0, board.picture = (board.picture + 1) & 7;
	drawn = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	linesTo(TICKS_FRAME);
	voiceTo(TICKS_FRAME);
	unsigned const n = voice.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&voice, sums, n);
	for (unsigned i = 0; i < n && hw.hammer; i++) {   // (it has one speaker)
		sums[2 * i] = sums[2 * i + 1] = sums[2 * i] + sums[2 * i + 1];
	}
	arcSoundFinish(sums, n);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	ymz280bFrame(&board.voice, arcClockFrame(&board.voiceClock, TICKS_FRAME));
	eepromFrame(&eeprom, microseconds(TICKS_FRAME));
	for (unsigned n = 0; n < PRIZES; n++) {
		motorTo(n, TICKS_FRAME);
		board.motors[n].next = board.motors[n].runs ? board.motors[n].next - TICKS_FRAME : 0;
	}
}

static void mode(void) {
}

const struct ArcBoard midasBoard = { "Andamiro's Midas", load, unload, power, frame, mode };
