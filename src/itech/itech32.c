/* Copyright (c) Aaron Giles, Brian Troha
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's itech/itech32.cpp and itech/itech32_v.cpp (BSD-3-Clause). */

#include "itech32.h"
#include "it42.h"
#include "../es5506.h"
#include "../m48t35.h"
#include "../via6522.h"
#include "../konami/small.h"

#include <string.h>

// Incredible Technologies' boards of 1992 to 2002: a 68000 or a 68EC020, the IT42 with one or two planes, 32,768 colors, and a 6809 with an ES5506.
//
// The dot clock is 8 MHz, and the programs ask for 508 dots a line and for 262 or 286 lines. Someone has measured 15.657 kHz and 59.7612 Hz, which are 511
// dots and 262 lines: the chip adds three. MAME has 508, and 262 lines until the program has said otherwise.
enum { DOT_HERTZ = 8000000, DOTS = 511, MAME_DOTS = 508, LINES = 262, TALL_LINES = 286, WIDTH = 384, SEEN = 240, TALL_SEEN = 256 };
enum { CPU_HERTZ = 12000000, FAST_HERTZ = 25000000, SOUND_HERTZ = 16000000, AUDIO_HERTZ = SOUND_HERTZ / 8 };
enum { MAIN, AUDIO };                                        // the processors
enum { P_1, P_2, P_3, P_4, P_DIPS, P_EXTRA, P_SYSTEM, P_X_1, P_X_2, P_Y_1, P_Y_2, P_GUN_X_1, P_GUN_X_2, P_GUN_Y_1, P_GUN_Y_2 };  // ports
enum { SOUND_BANK, FIRST, SECOND, WAITS, SPECIAL, BRIGHT, THIRD };  // small.registers: the sound commands and which of them wait; and the below
enum { OTHER_SIZE = 0x2000, RAM_ALL = OTHER_SIZE };          // small.ram: the sound board's
enum { KEPT_SIZE = 0x20000, WORK_SIZE = 0x8000, COLORS_SIZE = 0x20000, CALENDAR = 0x800, VECTORS = 0x80 };
enum { LINE_COMES, TIMES };                                  // alarms: the IT42's line, and the sound board's 6522 or its 240 a second
enum { BEATS = 240 };
enum { DARKEST = 0x60 };                                     // timekill's register for the light: this is as bright as the colors are
enum { DOG_SECONDS = 3 };
enum { BANK_SIZE = 0x4000, BANKS = 0x10000 };

enum Map { TIMEKILL, BLOODSTM, FAST };
enum Balls { NO_BALLS, BALL, BALLS, BALLS_4, BALL_S, BALL_8, BALLS_JOINED };  // how the trackballs are read
struct Wiring {
	uint8_t map;                                             // enum Map
	uint8_t balls;                                           // enum Balls
	uint8_t planes;
	bool swapped;                                            // the planes' colors are written the other way round
	uint16_t answers;                                        // what the security chip says at 680002, where that isn't a byte of the RAM
	uint16_t asked;                                          // that byte
	bool calendar;                                           // an M48T02
	bool guns;                                               // shoottv
	bool both;                                               // pubball: the colors are at the longword's second byte too
};

static struct {
	struct Es5506 chip;
	struct Via6522 via;
	struct M48t35 clock;
	int64_t looked[2];                                       // when each trackball was
	int32_t place[2][2];
	uint8_t ball[2];
	uint8_t spare[2];
	uint32_t owed;                                           // the sound chip's clocks towards its next sample
	uint16_t kept[KEPT_SIZE / 2];                            // battery memory: on the 68000's boards all there is
	uint16_t work[WORK_SIZE / 2];
	uint16_t colors[COLORS_SIZE / 2];
	uint8_t calendar[CALENDAR];
	struct It42 picture;
} board;
static struct {
	const struct Wiring* w;
	struct It42Wiring video;
	struct Es5506Rom voices[ES5506_ROMS];
	unsigned rated;                                          // the clocks of a sample that the stream goes by
	uint32_t keptSize;
	uint32_t shown[WIDTH * TALL_SEEN];                       // the lines so far
} hw;

static bool tall(void) {
	return smallHw.machine->lines == TALL_LINES;
}

// --- Interrupts ---

static void videoAsks(void) {
	uint8_t const asks = it42Asks(&board.picture);
	smallLevel(MAIN, 2, asks & IT42_ASKS_DONE);
	smallLevel(MAIN, 3, asks & IT42_ASKS_LINE);
}

static void lineTimed(void) {
	unsigned const line = (board.picture.registers[IT42_LINE] + smallHw.lines - smallHw.blank) % smallHw.lines;
	int64_t const frame = (int64_t) smallHw.dots * smallHw.lines, now = (int64_t) smallNow();
	int64_t at = (int64_t) line * smallHw.dots;
	while (at <= now) {
		at += frame;
	}
	smallAlarm(LINE_COMES, at);
}

static void lineComes(void) {
	lineTimed();
	board.picture.registers[IT42_ACKNOWLEDGE] |= IT42_ASKS_LINE;
	videoAsks();
}

// --- The controls ---

static uint8_t special(void) {                               // turns over with each look while the sound program hasn't taken its command yet
	smallTo(AUDIO);
	small.registers[SPECIAL] ^= small.registers[WAITS] & 1;
	return small.registers[SPECIAL];
}

static uint16_t dips(void) {
	uint32_t const data = *smallHw.port[P_DIPS];
	uint16_t const lines = (uint16_t) ((smallLine() >= smallHw.blank ? 0x04 : 0) | special() << 3);
	return (uint16_t) ((hw.w->map == FAST && !hw.w->guns ? data >> 16 : data) ^ lines);
}

static int nearer(int from, int to) {                        // a ball's counter follows it by seven at most
	int by = to - from;
	by = by < -0x80 ? by + 0x100 : by > 0x80 ? by - 0x100 : by;
	return (from + (by > 7 ? 7 : by < -7 ? -7 : by)) & 0xFF;
}

static uint8_t ballCounted(unsigned n) {
	int64_t const now = (int64_t) smallNow();
	if (now - board.looked[n] > smallHw.dots) {              // (two halves of a reading say the same)
		board.place[n][0] = nearer(board.place[n][0], smallPort(P_X_1 + n));
		board.place[n][1] = nearer(board.place[n][1], smallPort(P_Y_1 + n));
		board.ball[n] = (uint8_t) ((board.place[n][0] & 15) | (board.place[n][1] & 15) << 4);
	}
	board.looked[n] = now;
	return board.ball[n];
}

static uint8_t ballRead(unsigned n) {
	return (uint8_t) ((smallPort(P_X_1 + n) & 15) | (smallPort(P_Y_1 + n) & 15) << 4);
}

// --- The main processor ---

static void color(unsigned plane, uint8_t data) {
	board.picture.color[plane ^ hw.w->swapped] = (uint16_t) ((data & 0x7F) << 8);
}

static void planes(uint8_t data) {
	board.picture.enabled[0] = !(data & 2), board.picture.enabled[1] = !(data & 4);
}

static void command(uint8_t data) {
	smallTo(AUDIO);
	bool const later = hw.w->map == FAST && (small.registers[WAITS] & 1);  // (there is a second place on these boards)
	small.registers[later ? SECOND : FIRST] = data;
	small.registers[WAITS] |= later ? 2 : 1;
	smallIrq(AUDIO, true);
}

static void videoWrite(unsigned at, uint16_t data, uint16_t mask) {
	it42Write(&board.picture, &hw.video, at, data, mask);
	if (at == IT42_LINE) {
		lineTimed();
	} else if (at == IT42_ACKNOWLEDGE || at == IT42_COMMAND || at == IT42_ENABLE) {
		videoAsks();
	} else if (at >= IT42_LINES && at <= IT42_ACROSS_BLANK_END && it42Shaped(&board.picture) && board.picture.registers[IT42_LINES] == TALL_LINES && tall()) {
		smallTimed();
	}
}

static uint8_t* byteOf(uint16_t* words, uint32_t at) {       // (they are in this machine's order)
	return (uint8_t*) words + (at ^ 1);
}

static uint8_t calendarRead(uint32_t at) {
	return m48t35Read(&board.clock, board.calendar, CALENDAR, (uint16_t) at);
}

static uint16_t timekillRead(uint32_t at, uint16_t mask) {
	(void) mask;
	if (at >= 0x080000 && at < 0x080080) {
		return it42Read(&board.picture, (at & 0x7F) >> 1);
	}
	switch (at) {
	case 0x040000: return (uint16_t) *smallHw.port[P_1];
	case 0x048000: return (uint16_t) *smallHw.port[P_2];
	case 0x050000: return (uint16_t) *smallHw.port[P_SYSTEM];
	case 0x058000: return dips();
	default: return 0;
	}
}

static void timekillWrite(uint32_t at, uint16_t data, uint16_t mask) {
	bool const lower = mask & 0x00FF;
	if (at >= 0x080000 && at < 0x080080) {
		videoWrite((at & 0x7F) >> 1, data, mask);
		return;
	}
	if (at == 0x060000 || at == 0x060002) {                  // (either byte)
		uint8_t const value = (uint8_t) (lower ? data : data >> 8);
		board.picture.enabled[0] = !(value & 0x20), board.picture.enabled[1] = !(value & 0x80);
		board.picture.color[0] = (uint16_t) ((value & 0x0F) << 8);
	} else if (at == 0x068000 || at == 0x068002) {
		uint8_t const value = (uint8_t) (lower ? data : data >> 8);
		board.picture.color[1] = (uint16_t) ((value & 0xF0) << 4 | 0x1000);
	}
	switch (at) {
	case 0x050000: small.registers[BRIGHT] = lower ? (uint8_t) data : small.registers[BRIGHT]; break;
	case 0x058000: smallWatchdog(); break;
	case 0x078000:
		if (lower) {
			command((uint8_t) data);
		}
		break;
	case 0x0A0000: smallLevel(MAIN, 1, false); break;
	default: break;
	}
}

static uint16_t bloodstmRead(uint32_t at, uint16_t mask) {
	(void) mask;
	if (at >= 0x500000 && at < 0x500100) {
		return it42Read(&board.picture, (at & 0xFF) >> 2);
	}
	switch (at) {
	case 0x080000: return (uint16_t) *smallHw.port[P_1];
	case 0x100000: return (uint16_t) *smallHw.port[P_2];
	case 0x180000: return (uint16_t) *smallHw.port[P_3];
	case 0x200000: return (uint16_t) *smallHw.port[P_4];
	case 0x280000: return dips();
	case 0x680000: return hw.w->balls ? ballRead(0) : 0;
	case 0x680040: return hw.w->balls == BALLS ? ballRead(1) : 0;
	case 0x680080: return hw.w->balls ? board.kept[0x111C / 2] : 0;
	case 0x780000: return (uint16_t) *smallHw.port[P_EXTRA];
	default: return 0;
	}
}

static void bloodstmWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (at >= 0x500000 && at < 0x500100) {
		videoWrite((at & 0xFF) >> 2, data, mask);
		return;
	}
	if (at >= 0x580000 && at < 0x5A0000) {                   // (the test writes the lower byte of a color's second word, the game the upper one)
		if (!(mask & 0x00FF) && (at & 2)) {
			data >>= 8, mask >>= 8;
		}
		uint16_t* const to = &board.colors[(at - 0x580000) / 2];
		*to = (uint16_t) ((*to & ~mask) | (data & mask));
		return;
	}
	bool const lower = mask & 0x00FF;
	switch (at) {
	case 0x080000: smallLevel(MAIN, 1, false); break;
	case 0x200000: case 0x400000: smallWatchdog(); break;
	case 0x300000: case 0x380000:
		if (lower) {
			color(at == 0x380000, (uint8_t) data);
		}
		break;
	case 0x480000:
		if (lower) {
			command((uint8_t) data);
		}
		break;
	case 0x700000:
		if (lower) {
			planes((uint8_t) data);
		}
		break;
	default: break;
	}
}

// The 68EC020's longwords
static uint32_t gunsRead(uint32_t at) {
	switch (at) {
	case 0x080000: return *smallHw.port[P_1] << 16;
	case 0x100000: return *smallHw.port[P_2] << 16;
	case 0x180000: return *smallHw.port[P_3] << 16;
	case 0x190000: return (*smallHw.port[P_GUN_X_1] & 0xFF) << 16;
	case 0x190800: return (*smallHw.port[P_GUN_X_1] & 0xFF00) << 8;
	case 0x191000: return (*smallHw.port[P_GUN_Y_1] & 0xFF) << 16;
	case 0x192000: return (*smallHw.port[P_GUN_X_2] & 0xFF) << 16;
	case 0x192800: return (*smallHw.port[P_GUN_X_2] & 0xFF00) << 8;
	case 0x193000: return (*smallHw.port[P_GUN_Y_2] & 0xFF) << 16;
	case 0x200000: return ~0u;
	case 0x183000: smallLevel(MAIN, 6, false); break;
	default:
		if (at >= 0x183800 && at < 0x188004) {
			smallLevel(MAIN, 5, false);
		}
		break;
	}
	return 0;
}

static uint32_t twice(uint8_t data) {
	return data * 0x10001u;
}

static uint32_t fastRead(uint32_t at, uint32_t mask) {
	at &= 0xFFFFFC;
	uint8_t const balls = hw.w->balls;
	if (at >= 0x500000 && at < 0x500100) {
		uint32_t const data = it42Read(&board.picture, (at & 0xFF) >> 2);
		return data << 16 | data;
	}
	if (hw.w->calendar && at >= 0x681000 && at < 0x681800) {
		uint32_t data = 0;
		for (unsigned i = 0; i < 4; i++) {
			data = data << 8 | calendarRead((at & 0x7FF) + i);
		}
		return data;
	}
	if (at == 0x280000) {
		return (uint32_t) dips() << 16 | (hw.w->guns ? 0 : *smallHw.port[P_DIPS] & 0xFFFF);
	}
	if (at == 0x680000) {
		return (uint32_t) (hw.w->answers ? hw.w->answers : hw.w->asked ? *byteOf(board.work, hw.w->asked) : 0) << 8;
	}
	if (hw.w->guns) {
		return gunsRead(at);
	}
	switch (at) {
	case 0x080000: return *smallHw.port[P_1];
	case 0x100000: return *smallHw.port[P_2];
	case 0x180000: return *smallHw.port[P_3];
	case 0x180800: return balls == BALLS_4 ? twice(ballCounted(0)) : 0;
	case 0x181000: return balls == BALLS_4 ? twice(ballCounted(1)) : 0;
	case 0x200000:
		if (balls == BALLS_JOINED) {
			uint32_t const first = twice(ballCounted(0));
			return first | twice(ballCounted(1)) << 8;
		}
		return balls != BALL_8 ? *smallHw.port[P_4] : (*smallHw.port[P_4] & 0xFFFF0000) | (uint32_t) smallPort(P_Y_1) << 8 | smallPort(P_X_1);
	case 0x200200: return balls == BALL_S ? twice(ballCounted(0)) : 0;
	default: (void) mask; return 0;
	}
}

static void fastWrite(uint32_t at, uint32_t data, uint32_t mask) {
	at &= 0xFFFFFC;
	if (at >= 0x500000 && at < 0x500100) {                   // (both halves are the same register)
		if (mask & 0xFFFF0000) {
			videoWrite((at & 0xFF) >> 2, (uint16_t) (data >> 16), (uint16_t) (mask >> 16));
		}
		if (mask & 0x0000FFFF) {
			videoWrite((at & 0xFF) >> 2, (uint16_t) data, (uint16_t) mask);
		}
		return;
	}
	if (hw.w->calendar && at >= 0x681000 && at < 0x681800) {
		for (unsigned i = 0; i < 4; i++) {
			unsigned const shift = 24 - 8 * i;
			if (mask >> shift & 0xFF) {
				m48t35Write(&board.clock, board.calendar, CALENDAR, (uint16_t) ((at & 0x7FF) + i), (uint8_t) (data >> shift));
			}
		}
		return;
	}
	switch (at) {
	case 0x080000: smallLevel(MAIN, 1, false); break;
	case 0x300000: case 0x380000:
		if (hw.w->both && (mask & 0x00FF0000)) {
			color(at == 0x380000, (uint8_t) (data >> 16));
		}
		if (mask & 0x000000FF) {
			color(at == 0x380000, (uint8_t) data);
		}
		break;
	case 0x400000: smallWatchdog(); break;
	case 0x480000:
		if (mask & 0x00FF0000) {
			command((uint8_t) (data >> 16));
		}
		break;
	case 0x700000:
		if (mask & 0x0000FF00) {
			unsigned most = hw.video.size >> 24;
			most = most == 2 ? 3 : most;
			planes((uint8_t) (data >> 8));
			board.picture.bank = (data >> 14 & most) << 24;
		}
		break;
	default: break;
	}
}

// --- The sound board ---

static void soundRun(struct ArcStream* to, int64_t clocks) {
	unsigned each = es5506Clocks(&board.chip);
	if (hw.rated != each) {
		hw.rated = each;
		arcStreamRate(to, (double) SOUND_HERTZ / each, arcOutput.soundRate);
	}
	for (board.owed += (uint32_t) clocks; board.owed >= each; board.owed -= each) {
		int32_t out[2 * ES5506_PAIRS];
		es5506Sample(&board.chip, hw.voices, out);
		arcStreamAdd(to, out[1], out[0]);                    // (the speakers are the other way round)
	}
}

static int64_t viaNow(void) {                                // its clock is the processor's
	return (int64_t) (smallCycles(AUDIO) - small.gone[AUDIO]);
}

static void viaTimed(void) {
	int64_t const next = via6522Next(&board.via);
	smallAlarm(TIMES, next < INT64_MAX / 4 ? (int64_t) arcTicks(&small.clock[AUDIO], next) : SMALL_NEVER);
	smallFirq(AUDIO, via6522Asks(&board.via));
}

static const struct Via6522Bus viaBus = { NULL, NULL, NULL };  // (its pins drive a ticket machine and a coin counter, which no program looks at)

static void beatTimed(int64_t from) {                        // the next of the 240 a second
	small.registers[THIRD] = (uint8_t) ((small.registers[THIRD] + smallHw.hertz % BEATS) % BEATS);
	smallAlarm(TIMES, from + smallHw.hertz / BEATS + (small.registers[THIRD] < smallHw.hertz % BEATS));
}

static void timeComes(void) {
	if (hw.w->map == FAST) {
		beatTimed((int64_t) smallNow());
		smallFirq(AUDIO, true);
	} else {
		via6522To(&board.via, &viaBus, arcCycles(&small.clock[AUDIO], smallNow()));
		viaTimed();
	}
}

static uint8_t taken(unsigned second) {
	small.registers[WAITS] &= (uint8_t) ~(1u << second);
	smallIrq(AUDIO, small.registers[WAITS]);
	return small.registers[FIRST + second];
}

static uint8_t audioRead(uint16_t at) {
	bool const fast = hw.w->map == FAST;
	if (at >= 0x0800 && at < 0x08C0 && !(at & 0x40)) {
		smallSoundTo(0);
		return es5506Read(&board.chip, at & 0x3F, 0);
	}
	if (at == 0x0400) {
		return taken(fast);
	}
	if (fast) {
		return at == 0x0000 ? taken(0) : at == 0x1800 ? (uint8_t) (small.registers[WAITS] << 7) : 0;
	}
	if (at >= 0x1400 && at < 0x1410) {
		uint8_t const data = via6522Read(&board.via, &viaBus, at & 15, viaNow());
		viaTimed();
		return data;
	}
	return 0;
}

static void mapSet(void);

static void audioWrite(uint16_t at, uint8_t data) {
	if (at >= 0x0800 && at < 0x08C0 && !(at & 0x40)) {
		smallSoundTo(0);
		es5506Write(&board.chip, at & 0x3F, data);
	} else if (at == 0x0C00) {
		small.registers[SOUND_BANK] = data;
		mapSet();
	} else if (hw.w->map == FAST) {
		if (at == 0x1400) {
			smallFirq(AUDIO, false);
		}
	} else if (at >= 0x1400 && at < 0x1410) {
		via6522Write(&board.via, &viaBus, at & 15, data, viaNow());
		viaTimed();
	}
}

// --- The picture ---

static uint32_t seenColor(uint16_t dot) {
	unsigned const at = 2u * (dot & (COLORS_SIZE / 4 - 1));
	if (hw.w->map == TIMEKILL) {                             // green, red, blue; and one light for all
		const uint16_t* const c = &board.colors[at & (0x4000 - 1)];
		unsigned const light = small.registers[BRIGHT];
		uint32_t color = 0;
		uint8_t const parts[3] = { c[0] & 0xFF, c[0] >> 8, c[1] >> 8 };
		for (unsigned i = 0; i < 3; i++) {
			unsigned const part = parts[i] * light / DARKEST;
			color = color << 8 | (part > 0xFF ? 0xFF : part);
		}
		return color;
	}
	const uint16_t* const c = &board.colors[at];
	return (c[0] & 0xFFu) << 16 | (c[0] & 0xFF00u) | (c[1] & 0xFFu);   // BLOODSTM's; the third kind's are in draw()
}

static void draw(unsigned line) {
	uint16_t dots[WIDTH];
	uint32_t* const to = hw.shown + line * WIDTH;
	it42Line(&board.picture, &hw.video, line, dots, WIDTH);
	if (hw.w->map == FAST) {
		for (unsigned x = 0; x < WIDTH; x++) {
			const uint16_t* const c = &board.colors[2u * (dots[x] & (COLORS_SIZE / 4 - 1))];
			to[x] = (c[0] & 0xFFu) << 16 | c[1];
		}
		return;
	}
	for (unsigned x = 0; x < WIDTH; x++) {
		to[x] = seenColor(dots[x]);
	}
}

static void paint(uint32_t* picture) {
	unsigned const seen = tall() ? TALL_SEEN : SEEN;
	for (unsigned line = 0; line < seen && arcMameLike; line++) {
		draw(line);
	}
	memcpy(picture, hw.shown, seen * WIDTH * sizeof(*picture));
}

static void line(unsigned n) {
	if (n == smallHw.blank && !hw.w->guns) {
		smallLevel(MAIN, 1, true);
	}
	if (hw.w->guns && !(n & 15)) {                           // (MAME's guess: between these its program reads the two guns)
		smallLevel(MAIN, n & 16 ? 6 : 5, true);
	}
	if (n < smallHw.blank && !arcMameLike) {
		draw(n);
	}
}

// --- Loading ---

static const struct SmallMachine machines[];
static const struct Wiring wirings[];

static void loaded(void) {
	es5506Loaded(&board.chip);
	via6522Loaded(&board.via);
	it42Loaded(&board.picture);
	board.owed %= 512;
	hw.rated = 0;
}

// What an empty battery memory holds is chance: here as in MAME
static void keptFill(uint32_t from) {
	uint32_t seed = 0x9D14ABD7;
	for (uint32_t i = from; i < hw.keptSize; i++) {
		seed = 1664525 * seed + 1013904223;
		((uint8_t*) board.kept)[hw.w->map == FAST ? i ^ 2 : i] = (uint8_t) (seed >> 16);
	}
}

static bool boardLoad(void) {
	static const char* const names[ES5506_ROMS] = { "ensoniq.0", "ensoniq.1", "ensoniq.2", "ensoniq.3" };
	const struct ArcMemory* const pictures = arcMemory("grom");
	hw.w = &wirings[smallHw.machine - machines];
	if (!pictures || !pictures->size || !smallRom(MAIN, 0, hw.w->map == FAST ? 0x400000 : 0x80000) || !smallRom(AUDIO, 0, BANKS + BANK_SIZE)) {
		return false;
	}
	hw.video = (struct It42Wiring) { pictures->data, (uint32_t) pictures->size, hw.w->planes, hw.w->map == TIMEKILL ? 512 : 1024 };
	for (unsigned i = 0; i < ES5506_ROMS; i++) {
		const struct ArcMemory* const from = arcMemory(names[i]);
		hw.voices[i] = (struct Es5506Rom) { NULL, 0 };
		if (from) {
			arcWordsToHost(from->data, from->size);
			hw.voices[i] = (struct Es5506Rom) { (const uint16_t*) (const void*) from->data, (uint32_t) (from->size / 2) };
		}
	}
	hw.keptSize = hw.w->map == TIMEKILL ? 0x4000 : hw.w->map == BLOODSTM ? 0x10000 : KEPT_SIZE;
	memset(&board, 0, sizeof(board));
	memset(board.calendar, 0xFF, sizeof(board.calendar));
	keptFill(hw.w->map == FAST ? 0 : VECTORS);
	arcKept = (struct ArcKept) { (uint8_t*) board.kept, hw.keptSize };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) board.kept, KEPT_SIZE, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram, OTHER_SIZE, 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.colors, COLORS_SIZE, 0 };
	arcWork = (struct ArcWork) { ARC_BIG(board.kept), hw.keptSize, 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.work, WORK_SIZE, 0 };
	if (hw.w->map == FAST) {
		arcWork = (struct ArcWork) { ARC_BIG(board.work), WORK_SIZE, 0 };
	}
	arcStatePart(&board, sizeof(board), NULL);
	return true;
}

static void power(void) {
	static uint16_t kept[KEPT_SIZE / 2];                     // what a battery holds stays
	static uint8_t calendar[CALENDAR];
	memcpy(kept, board.kept, sizeof(kept));
	memcpy(calendar, board.calendar, sizeof(calendar));
	memset(&board, 0, sizeof(board));
	memcpy(board.kept, kept, sizeof(kept));
	memcpy(board.calendar, calendar, sizeof(calendar));
	memcpy(hw.w->map == FAST ? board.work : board.kept, smallRom(MAIN, 0, VECTORS), VECTORS);  // (the first bytes of the RAM are the ROM's at a reset)
	es5506Power(&board.chip);
	via6522Power(&board.via);
	it42Power(&board.picture, &hw.video);
	m48t35Set(&board.clock, arcTime());
	hw.rated = 0;
}

static void reset(void) {
	small.registers[BRIGHT] = DARKEST;
	if (hw.w->map == FAST) {
		beatTimed((int64_t) smallNow());
	} else {
		via6522Reset(&board.via, &viaBus);
	}
}

static void mapSet(void) {
	unsigned const bank = small.registers[SOUND_BANK];
	smallMap(AUDIO, 0x2000, 0x3FFF, small.ram, small.ram);
	smallMap(AUDIO, 0x4000, 0x7FFF, smallRom(AUDIO, BANKS + bank * BANK_SIZE, BANK_SIZE), NULL);
	smallMap(AUDIO, 0x8000, 0xFFFF, smallRom(AUDIO, 0x8000, 0x8000), NULL);
	switch (hw.w->map) {
	case TIMEKILL:
		smallMap16(MAIN, 0x000000, 0x003FFF, board.kept, board.kept);
		smallMap16(MAIN, 0x0C0000, 0x0C7FFF, board.colors, board.colors);
		smallMap16(MAIN, 0x100000, 0x17FFFF, smallRom(MAIN, 0, 0x80000), NULL);
		break;
	case BLOODSTM:
		smallMap16(MAIN, 0x000000, 0x00FFFF, board.kept, board.kept);
		smallMap16(MAIN, 0x580000, 0x59FFFF, board.colors, NULL);
		for (unsigned i = 0; i < 16; i++) {
			smallMap16(MAIN, 0x800000 + i * 0x80000, 0x87FFFF + i * 0x80000, smallRom(MAIN, 0, 0x80000), NULL);
		}
		break;
	default:
		smallMap16(MAIN, 0x000000, 0x007FFF, board.work, board.work);
		smallMap16(MAIN, 0x580000, 0x59FFFF, board.colors, board.colors);
		smallMap16(MAIN, 0x600000, 0x61FFFF, board.kept, board.kept);
		smallMap16(MAIN, 0x800000, 0xBFFFFF, smallRom(MAIN, 0, 0x400000), NULL);
		break;
	}
}

static const struct SmallChip chips[] = {
	{ .kind = SMALL_S_OWN, .sides = true, .hertz = SOUND_HERTZ, .clocks = 32 * ES5506_CLOCKS, .run = soundRun, .gain = 1.6 / 16 }, { .kind = SMALL_S_END },
};
#define ALL .hertz = DOT_HERTZ, .dots = DOTS, .mameHertz = DOT_HERTZ, .mameLines = LINES, .left = 0, .width = WIDTH, .first = 0, .ram = RAM_ALL, \
	.dog = DOG_SECONDS * DOT_HERTZ, .load = boardLoad, .power = power, .reset = reset, .map = mapSet, .loaded = loaded, .line = line, \
	.alarms = { lineComes, timeComes }, .paint = paint, .soundRate = 48000, .chips = chips, \
	.ports = { "P1", "P2", "P3", "P4", "DIPS", "EXTRA", "SYSTEM", "TRACKX1", "TRACKX2", "TRACKY1", "TRACKY2", "GUNX1", "GUNX2", "GUNY1", "GUNY2" }
#define USUAL ALL, .mameLine = MAME_DOTS, .lines = LINES, .seen = SEEN
#define TALL ALL, .mameLine = MAME_DOTS, .mameSeen = SEEN, .lines = TALL_LINES, .seen = TALL_SEEN
#define SOUND { SMALL_6809, AUDIO_HERTZ, "soundcpu", audioRead, audioWrite, NULL, NULL, false }
#define SLOW(reads, writes) .cpus = { { .kind = SMALL_68000, .hertz = CPU_HERTZ, .rom = "maindata", .read16 = reads, .write16 = writes }, SOUND }
#define QUICK .cpus = { { .kind = SMALL_68020, .hertz = FAST_HERTZ, .rom = "maindata", .read32 = fastRead, .write32 = fastWrite }, SOUND }
// In the same order: what small makes of them, and how they are wired
static const struct SmallMachine machines[] = {
	{ USUAL, .name = "timekill", SLOW(timekillRead, timekillWrite) },
	{ USUAL, .name = "bloodstm", SLOW(bloodstmRead, bloodstmWrite) },
	{ TALL, .name = "bloodstm", .init = "wcbowl", SLOW(bloodstmRead, bloodstmWrite) },
	{ TALL, .name = "bloodstm", .init = "wcbowlj", SLOW(bloodstmRead, bloodstmWrite) },
	{ USUAL, .name = "sftm", QUICK },                        // init_aama
	{ TALL, .name = "sftm", .init = "sftm", QUICK },
	{ TALL, .name = "sftm", .init = "sftm110", QUICK },
	{ TALL, .name = "sftm", .init = "shufshot", QUICK },
	{ TALL, .name = "sftm", .init = "wcbowln", QUICK },
	{ USUAL, .name = "sftm", .init = "gt3d", QUICK },
	{ USUAL, .name = "sftm", .init = "gt3dl", QUICK },
	{ USUAL, .name = "sftm", .init = "s_ver", QUICK },
	{ USUAL, .name = "sftm", .init = "gt2kp", QUICK },
	{ USUAL, .name = "sftm", .init = "gtclasscp", QUICK },
	{ USUAL, .name = "tourny", QUICK },                      // init_aamat
	{ TALL, .name = "tourny", .init = "wcbowlt", QUICK },
	{ TALL, .name = "shoottv", QUICK },
	{ TALL, .name = "pubball", QUICK },
};
enum { GOLF = 0x112F };
#define GOLFING .map = FAST, .planes = 2, .swapped = true, .asked = GOLF
static const struct Wiring wirings[] = {
	{ .map = TIMEKILL, .planes = 2 },
	{ .map = BLOODSTM, .planes = 1 },
	{ .map = BLOODSTM, .planes = 1, .balls = BALL },
	{ .map = BLOODSTM, .planes = 1, .balls = BALLS },
	{ GOLFING, .balls = BALLS_4 },
	{ .map = FAST, .planes = 1, .asked = 0x7A6A },
	{ .map = FAST, .planes = 1, .asked = 0x7A66 },
	{ .map = FAST, .planes = 1, .asked = 0x111A, .balls = BALLS_4 },
	{ .map = FAST, .planes = 1, .asked = 0x1116, .balls = BALLS_4 },
	{ GOLFING, .balls = BALL_8 },
	{ GOLFING, .balls = BALLS_JOINED },
	{ GOLFING, .balls = BALL_S },
	{ .map = FAST, .planes = 2, .swapped = true, .balls = BALLS_4, .answers = 0x100 },
	{ GOLFING, .balls = BALLS_4, .answers = 0x80 },
	{ GOLFING, .balls = BALLS_4, .calendar = true },
	{ .map = FAST, .planes = 1, .asked = 0x111A, .balls = BALLS_4, .calendar = true },
	{ .map = FAST, .planes = 2, .guns = true, .answers = 0x20 },
	{ .map = FAST, .planes = 2, .balls = BALLS_4, .both = true },
};
_Static_assert(sizeof(wirings) / sizeof(wirings[0]) == sizeof(machines) / sizeof(machines[0]), "a wiring for each machine");

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

static void frame(void) {
	uint64_t const gone = small.gone[AUDIO];
	smallFrame();
	int64_t const ticks = (int64_t) smallHw.dots * smallHw.lines;
	for (unsigned i = 0; i < 2; i++) {
		board.looked[i] -= ticks;
		board.looked[i] = board.looked[i] < -ticks ? -ticks : board.looked[i];
	}
	if (hw.w->map != FAST) {
		via6522Frame(&board.via, (int64_t) (small.gone[AUDIO] - gone));
	}
	m48t35Run(&board.clock, (uint32_t) ticks, smallHw.hertz);
}

const struct ArcBoard itech32Board = { "Incredible Technologies' 32-bit board", load, smallUnload, smallPower, frame, smallMode };
