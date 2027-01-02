/* Copyright (c) Aaron Giles, Philip Bennett
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's itech/itech8.cpp, itech/itech8_v.cpp, itech/itech8_m.cpp and video/tlc34076.cpp (BSD-3-Clause). */

#include "itech8.h"
#include "itech.h"
#include "sensors.h"
#include "../pia.h"
#include "../ticket.h"
#include "../via6522.h"
#include "../konami/small.h"

#include <string.h>

// A family of boards of 1989 to 1992: a 6809 (a 6309, a 68000), 256 KB of video memory with a TMS34061 that a blitter fills from its own ROMs, 256
// colors in a TLC34076 or 32 in two TMS34070s, and a second 6809 for a YM2203, a YM2608 or a YM3812 and an MSM6295.
//
// The picture's shape is what the programs give the TMS34061: 382 of its clocks a line on the narrow boards, 255 on the wide ones, whose clocks are two
// dots each, and 263 lines. The clocks themselves are taken from the crystals, 6 and 8 million dots a second. MAME has 512 x 263 at 60 Hz for all.
enum { NARROW_HERTZ = 6000000, NARROW_DOTS = 382, WIDE_HERTZ = 8000000, WIDE_DOTS = 510, LINES = 263, SEEN = 240 };
enum { MAME_DOTS = 512, MAME_HERTZ = 60 * MAME_DOTS * LINES, MAME_STRIP = 32 };
enum { CPU_HERTZ = 2000000, FAST_HERTZ = 3000000, BLIT_HERTZ = 3000000, SOUND_HERTZ = 4000000 };
enum { MAIN, AUDIO, SUB };                                   // the processors
enum { P_40, P_60, P_80, P_C, P_D, P_E, P_F, P_161, P_165 = P_161 + 4, P_FAKE_X, P_FAKE_Y, P_1, P_2 };  // ports
enum { GROM, PAGE, COMMAND, PINS, BANK, SCROLL, COLORS_FROM, LET_GO, ADDRESS, BLITTER };  // small.registers; the last is sixteen of them
enum { FROM_HIGH, FROM_LOW, FLAGS, START, WIDTH, HEIGHT, MASK, OUTPUT, X_START, Y_COUNT, X_STOP, Y_SKIP, ANALOG };  // the blitter's
enum { TRANSPARENT = 0x10, PACKED = 0x08, Y_FLIP = 0x04, X_FLIP = 0x02, SHIFTED = 0x01, BY_NIBBLES = 0x40 };
enum { KEPT_SIZE = 0x4000, OTHER = KEPT_SIZE, OTHER_SIZE = 0x800, RAM_ALL = OTHER + OTHER_SIZE };  // small.ram
enum { VIDEO_SIZE = 0x40000, HALF = 0x20000, ROW_SIZE = 0x100, BANK_SIZE = 0x4000, BLACK = 0x100 };
enum { MOVES, BLITTED, TIMES };                              // alarms: the TMS34061's, the blitter's and the 6522's
enum { TICKETS = 5 };                                        // the dispenser's switch stays for a fifth of a second
enum { MAME_STOPS = 0x13A };                                 // where the Z80's program ends

enum Kind { TWO_LAYERS, TWO_PAGES, WIDE_PAGES, FOUR_BITS };
struct Wiring {
	uint8_t picture;                                         // enum Kind
	bool low;                                                // the registers are at 1100 and the TMS34061 at 0000, not at 0100 and 1000
	bool other;                                              // the board of gtg2, with an order of its own
	bool sensors, strips;                                    // a Z80 looks at a ball; and MAME draws in strips
	uint8_t special;                                         // where the main program sees the sound program's lowest pin: 1, on rimrockn 2, 0 nowhere
	uint8_t inverted;                                        // what turns the bank over
	bool byRegister;                                         // the bank is chosen at A0
	bool wide;                                               // a 68000
	uint8_t timer;                                           // on the sound board: a 6821, a 6522
};
enum { NO_TIMER, HAS_PIA, HAS_VIA };

static struct {
	struct Tms34061 tms;
	struct ArcTicket ticket;
	struct Sensors sensors;
	struct Pia pia;
	struct Via6522 via;
	int64_t begun;                                           // the blitter: when
	uint32_t from, to;                                       // where it reads and writes
	int32_t width, rows;                                     // of what is drawn; and all of its rows
	int32_t first, last;                                     // the rows of these that are drawn
	int32_t skip[2];
	int32_t row;                                             // the next one
	int8_t way;                                              // to the right or to the left
	uint8_t runs, run, same;                                 // of the packed pictures: how many are left, whether they are all different, and the one
	uint8_t busy, met;                                       // it is at work; its interrupt waits
	uint8_t music, spare;                                    // the FM chip's interrupt
	uint8_t color[4];                                        // the RAMDAC: what it has taken of a color, how many, and which it gives next
	uint8_t mask, address, given, spares[5];
	uint8_t dac[0x100][4];
	uint32_t palette[BLACK + 1];
	uint8_t spare2[4];
	uint8_t video[VIDEO_SIZE], latched[VIDEO_SIZE];
} board;
static struct {
	const struct Wiring* w;
	const uint8_t* pictures;
	uint32_t size;
	bool balls;                                              // stratabs: the Z80 looks at a trackball
	bool mux;                                                // two players' levers, of which one is switched to the port
} hw;

static int64_t fifth(void) {                                 // of a second, in the picture's dots
	return smallHw.hertz / TICKETS;
}

// --- Interrupts ---

static void blitAsks(bool on) {
	board.met = on;
	if (!hw.w->wide) {
		smallFirq(MAIN, on);
		return;
	}
	if (arcMameLike) {
		smallLevel(MAIN, 3, false);                          // (takes back the blank's, if it still waits)
	}
	smallLevel(MAIN, 2, on);
}

static void videoAsks(bool on) {
	if (!hw.w->wide) {
		smallIrq(MAIN, on);
	}
}

static const struct ItechVideo narrow = { &board.tms, { board.video, board.latched, VIDEO_SIZE }, MOVES, 1, 0, videoAsks };
static const struct ItechVideo broad = { &board.tms, { board.video, board.latched, VIDEO_SIZE }, MOVES, 2, 0, videoAsks };

static const struct ItechVideo* video(void) {
	return hw.w->picture == TWO_LAYERS || hw.w->picture == TWO_PAGES ? &narrow : &broad;
}

static void videoMeets(void) {
	itechVideoMet(video());
}

// --- The blitter ---

static uint8_t source(void) {
	return hw.pictures[board.from++ % hw.size];
}

static void runBegins(void) {
	board.runs = source();
	board.run = board.runs & 0x80, board.runs &= 0x7F;
	if (!board.run) {
		board.same = source();
	}
}

static uint8_t next(bool packed) {
	if (!packed) {
		return source();
	}
	if (!board.runs) {
		runBegins();
	}
	board.runs--;
	if (board.run) {
		board.same = source();
	}
	return board.same;
}

static void pass(bool packed, int count) {
	if (!packed) {
		board.from += (uint32_t) count;
		return;
	}
	while (count > 0) {
		if (!board.runs) {
			runBegins();
		}
		int const most = count < board.runs ? count : board.runs;
		count -= most;
		board.runs = (uint8_t) (board.runs - most);
		board.from += board.run ? (uint32_t) most : 0;
	}
}

static void put(uint32_t at, uint8_t which, uint8_t dot, uint8_t color) {
	board.video[at] = (uint8_t) ((board.video[at] & ~which) | (dot & which));
	board.latched[at] = (uint8_t) ((board.latched[at] & ~which) | (color & which));
}

// Its rows go to and fro, on the screen as in the ROMs
static void blitRow(void) {
	const uint8_t* const r = small.registers + BLITTER;
	bool const packed = r[FLAGS] & PACKED, turned = (r[FLAGS] & X_FLIP) && (r[OUTPUT] & BY_NIBBLES), shifted = r[FLAGS] & SHIFTED;
	uint8_t const upper = r[OUTPUT] & BY_NIBBLES ? 0xF0 : 0xFF, lower = r[OUTPUT] & BY_NIBBLES ? 0x0F : 0xFF, color = board.tms.latch;
	int const odd = board.row & 1;
	if (board.row < board.first) {
		int const all = board.width + board.skip[0] + board.skip[1];
		board.to += (uint32_t) (board.way * all);
		pass(packed, all);
	} else if (board.row < board.last) {
		board.to += (uint32_t) (board.way * board.skip[odd]);
		pass(packed, board.skip[odd]);
		for (int x = 0; x < board.width; x++) {
			uint8_t dots = next(packed);
			dots = (uint8_t) ((turned ? dots >> 4 | dots << 4 : dots) & r[MASK]);
			board.to &= VIDEO_SIZE - 1;
			bool const all = !(r[FLAGS] & TRANSPARENT);
			if (all || (dots & upper)) {
				put(board.to, shifted ? 0x0F : 0xF0, shifted ? dots >> 4 : dots, shifted ? color >> 4 : color);
			}
			if (all || (dots & lower)) {
				put((board.to + shifted) & (VIDEO_SIZE - 1), shifted ? 0xF0 : 0x0F, (uint8_t) (shifted ? dots << 4 : dots), (uint8_t) (shifted ? color << 4 : color));
			}
			board.to += (uint32_t) board.way;
		}
		board.to += (uint32_t) (board.way * board.skip[!odd]);
		pass(packed, board.skip[!odd]);
	}
	board.to = (board.to - (uint32_t) board.way + (uint32_t) (r[FLAGS] & Y_FLIP ? -ROW_SIZE : ROW_SIZE)) & (VIDEO_SIZE - 1);
	board.way = (int8_t) -board.way;
	board.row++;
}

static void blitTo(int64_t now) {                            // the rows that are done by then
	if (!board.busy || board.row >= board.rows) {
		return;
	}
	int64_t const clocks = (now - board.begun) * BLIT_HERTZ / smallHw.hertz, each = small.registers[BLITTER + WIDTH] ? small.registers[BLITTER + WIDTH] : 1;
	while (board.row < board.rows && (arcMameLike || (board.row + 1) * each <= clocks)) {
		blitRow();
	}
}

static void blitEnds(void) {
	while (board.row < board.rows) {
		blitRow();
	}
	board.busy = 0;
	blitAsks(true);
}

static void blitBegins(void) {
	const uint8_t* const r = small.registers + BLITTER;
	const uint16_t* const t = board.tms.registers;
	enum { READY = 4, MAME_READY = 12 };                     // clocks before the first byte; MAME's measured table fits the first number
	board.to = (t[TMS34061_XY] | (uint32_t) (t[TMS34061_XY_OFFSET] & 0x300) << 8) & (VIDEO_SIZE - 1);
	board.from = ((uint32_t) small.registers[GROM] << 16 | (uint32_t) r[FROM_HIGH] << 8 | r[FROM_LOW]) + (r[FLAGS] & PACKED ? 2 : 0);
	board.runs = board.run = board.same = 0;
	board.way = r[FLAGS] & X_FLIP ? -1 : 1;
	int const left = r[X_START], right = r[WIDTH] <= r[X_STOP] ? 0 : r[WIDTH] - 1 - r[X_STOP];
	board.skip[0] = board.way < 0 ? right : left, board.skip[1] = board.way < 0 ? left : right;
	board.width = r[WIDTH] - left - right;
	bool const up = r[FLAGS] & Y_FLIP;
	unsigned const count = up ? r[Y_SKIP] : r[Y_COUNT], rest = up ? r[Y_COUNT] : r[Y_SKIP];
	board.first = r[HEIGHT] <= count ? 0 : (int) (r[HEIGHT] - count);
	board.last = board.rows = r[HEIGHT];
	board.last -= rest > 1 ? (int) rest - 1 : 0;
	board.row = 0, board.begun = (int64_t) smallNow(), board.busy = 1;
	int64_t const clocks = r[WIDTH] * r[HEIGHT] + (arcMameLike ? MAME_READY : READY);
	smallAlarm(BLITTED, board.begun + (clocks * smallHw.hertz + BLIT_HERTZ - 1) / BLIT_HERTZ);
	blitTo(board.begun);
}

static uint8_t blitRead(unsigned at) {
	if (at >= ANALOG) {
		const uint32_t* const port = smallHw.port[P_C + (at - ANALOG)];
		return port == arcPort("") ? 0 : (uint8_t) *port;
	}
	if (at == START) {
		blitAsks(false);
		return (uint8_t) ((small.registers[BLITTER + START] & 0x7F) | board.busy << 7);
	}
	return small.registers[BLITTER + at];
}

static void blitWrite(unsigned at, uint8_t data) {
	if (board.busy) {
		blitTo((int64_t) smallNow());
	}
	if (at == START && !arcMameLike) {                       // (nothing says what a new one does to one that is under way: it is finished here)
		while (board.busy && board.row < board.rows) {
			blitRow();
		}
	}
	small.registers[BLITTER + at] = data;
	if (at == START) {
		blitBegins();
	}
}

// --- The colors ---

static uint32_t seenColor(unsigned n) {
	const uint8_t* const c = board.dac[n];
	return n & ~(unsigned) board.mask ? 0 : ((c[0] & 63u) * 65 >> 4) << 16 | ((c[1] & 63u) * 65 >> 4) << 8 | (c[2] & 63u) * 65 >> 4;
}

static void colorsShow(void) {
	memcpy(smallHw.colors, board.palette, sizeof(board.palette));
}

static void colorsSet(void) {
	for (unsigned n = 0; n < BLACK; n++) {
		board.palette[n] = seenColor(n);
	}
	colorsShow();
}

static void dacWrite(unsigned at, uint8_t data) {
	switch (at) {
	case 0: board.address = data, board.color[3] = 0; break;
	case 1:
		board.color[board.color[3]++] = data;
		if (board.color[3] == 3) {
			memcpy(board.dac[board.address], board.color, 3);
			smallHw.colors[board.address] = board.palette[board.address] = seenColor(board.address);
			board.address++, board.color[3] = 0;
		}
		break;
	case 2:
		board.mask = data;
		colorsSet();
		break;
	case 3: small.registers[ADDRESS] = data, board.given = 0; break;
	case 15:
		board.mask = 0xFF;
		colorsSet();
		break;
	default: break;
	}
}

static uint8_t dacRead(unsigned at) {
	switch (at) {
	case 0: return board.address;
	case 1: {
		uint8_t const data = board.dac[small.registers[ADDRESS]][board.given++];
		if (board.given == 3) {
			board.given = 0, small.registers[ADDRESS]++;
		}
		return data;
	}
	case 2: return board.mask;
	case 3: return small.registers[ADDRESS];
	default: return 0;
	}
}

// grmatch's two TMS34070s take their sixteen colors each from the picture's own first bytes
static void colorsTake(void) {
	uint32_t const start = (tms34061Start(&board.tms, VIDEO_SIZE) & 0xFFFF) | small.registers[SCROLL];
	for (unsigned n = 0; n < 32; n++) {
		uint32_t const at = (n / 16 * HALF + start + n % 16 * 2) & (VIDEO_SIZE - 1);
		uint8_t const red = board.video[at] & 15, rest = board.video[(at + 1) & (VIDEO_SIZE - 1)];
		smallHw.colors[n] = board.palette[n] = red * 0x110000u | (rest >> 4) * 0x1100u | (rest & 15u) * 0x11u;
	}
}

// --- The Z80 ---

static void sensorsControl(uint8_t data) {
	struct Sensors* const s = &board.sensors;
	smallTo(SUB);
	if (arcMameLike) {                                       // MAME lets it be reset only where its program ends, since it hasn't bit 5
		if ((data & 0x10) || small.z80[SUB].cpu.pc == MAME_STOPS) {
			smallHold(SUB, !(data & 0x10));
			s->waits |= (data & 0x10) && !(s->control & 0x10);
		}
	} else {
		smallHold(SUB, !(data & 0x10));
		s->waits |= (data & 0x10) && !(s->control & 0x10);
		s->maySend |= !(data & 0x20);
	}
	s->control = data;
}

static uint8_t sensorsSent(void) {
	smallTo(SUB);
	board.sensors.maySend |= arcMameLike;
	return board.sensors.sent;
}

static uint8_t subIn(uint16_t port) {
	return port & 0xFF ? 0 : !arcMameLike && hw.balls ? sensorsWheels(&board.sensors) : sensorsRead(&board.sensors);
}

static void subOut(uint16_t port, uint8_t data) {
	if (!(port & 0xFF)) {
		board.sensors.sent = data, board.sensors.maySend = 0;
	}
}

static void sensorsPicture(void) {
	sensorsLook(&board.sensors, (int8_t) smallPort(P_FAKE_X), (int8_t) smallPort(P_FAKE_Y));
}

// --- The main processor ---

static void mapSet(void);

static uint8_t special(void) {
	smallTo(AUDIO);
	return small.registers[PINS] & 1;
}

static void page(uint8_t data) {
	smallDraw();
	small.registers[PAGE] = data;
}

static void command(uint8_t data) {
	smallTo(AUDIO);
	small.registers[COMMAND] = data;
	smallIrq(AUDIO, true);
}

static void bank(uint8_t data) {
	small.registers[BANK] = data;
	mapSet();
}

static uint8_t registerRead(unsigned at) {
	if (at >= 0xC0 && at < 0xE0) {
		return hw.w->sensors && at == 0xCF ? board.sensors.control : blitRead((at >> 1) & 15);
	}
	if (hw.w->byRegister && at > 0x60 && at < 0x66) {
		return smallPort(P_161 + (at - 0x61));
	}
	switch (at) {
	case 0x40: return (uint8_t) (smallPort(P_40) | (hw.w->special == 1 ? special() : 0));
	case 0x60: {
		uint8_t const data = smallPort(P_60);
		return hw.mux ? (uint8_t) ((data & 0xE0) | (smallPort(P_1) & smallPort(P_2) & 0x1F)) : (uint8_t) (data | (hw.w->special == 2 ? special() << 7 : 0));
	}
	case 0x80: return hw.w->sensors ? sensorsSent() : smallPort(P_80);
	default: return 0;
	}
}

static void registerWrite(unsigned at, uint8_t data) {
	bool const four = hw.w->picture == FOUR_BITS;
	if (at >= 0xC0 && at < 0xE0) {
		if (hw.w->sensors && at == 0xCF) {
			sensorsControl(data);
			return;
		}
		if ((at >> 1 & 15) == OUTPUT && !hw.w->byRegister) {
			bank((data >> 5 & 1) ^ hw.w->inverted);
		}
		blitWrite(at >> 1 & 15, data);
		return;
	}
	if (at >= 0xE0) {
		if (!four) {
			dacWrite(at >> 1 & 15, data);
		}
		return;
	}
	switch (at) {
	case 0x20: command(data); break;
	case 0x40: small.registers[GROM] = data; break;
	case 0x60:
		if (four) {
			small.registers[COLORS_FROM] = data;
		} else {
			page(data);
		}
		break;
	case 0x80:
		if (four) {
			smallDraw();
			small.registers[SCROLL] = data;
		} else {
			board.tms.latch = data;
		}
		break;
	case 0xA0:
		if (hw.w->byRegister) {
			bank(data & 3);
		}
		break;
	default: break;
	}
}

// gtg2's board has the same registers in another order, and the sound's data lines too
static uint8_t otherRead(unsigned at) {
	switch (at) {
	case 0x00: return registerRead(0x40);
	case 0x20: return registerRead(0x60);
	case 0x40: return registerRead(0x80);
	default: return at >= 0x80 && at < 0xA0 ? registerRead(at + 0x40) : 0;
	}
}

static void otherWrite(unsigned at, uint8_t data) {
	if (at >= 0x40 && at < 0x60) {
		registerWrite(at + 0xA0, data);
	} else if (at >= 0x80 && at < 0xA0) {
		registerWrite(at + 0x40, data);
	} else if (at == 0x20) {
		registerWrite(0x60, data);
	} else if (at == 0x60) {
		registerWrite(0x40, data);
	} else if (at == 0xC0) {
		command((uint8_t) ((data & 0x80) >> 7 | (data & 0x5D) << 1 | (data & 0x20) >> 3 | (data & 0x02) << 5));
	} else if (at == 0xE0) {
		registerWrite(0x80, data);
	}
}

static uint8_t videoRead(unsigned at) {
	blitTo((int64_t) smallNow());
	return itechVideoRead(video(), at >> 9 & 7, 0xFF, at & 0xFF);
}

static void videoWrite(unsigned at, uint8_t data) {
	blitTo((int64_t) smallNow());
	itechVideoWrite(video(), at >> 9 & 7, 0xFF, at & 0xFF, data);
}

static uint8_t mainRead(uint16_t at) {
	unsigned const chip = hw.w->low ? 0x0000 : 0x1000, registers = hw.w->low ? 0x1100 : 0x0100;
	if ((at & 0xF000) == chip && (at & 0xFF00) != registers) {
		return videoRead(at & 0xFFF);
	}
	return (at & 0xFF00) != registers ? 0 : hw.w->other ? otherRead(at & 0xFF) : registerRead(at & 0xFF);
}

static void mainWrite(uint16_t at, uint8_t data) {
	unsigned const chip = hw.w->low ? 0x0000 : 0x1000, registers = hw.w->low ? 0x1100 : 0x0100;
	if ((at & 0xF000) == chip && (at & 0xFF00) != registers) {
		videoWrite(at & 0xFFF, data);
	} else if ((at & 0xFF00) == registers && hw.w->other) {
		otherWrite(at & 0xFF, data);
	} else if ((at & 0xFF00) == registers) {
		registerWrite(at & 0xFF, data);
	}
}

// --- ninclown's 68000 ---

static uint8_t byteRead(uint32_t at) {
	if ((at & 0xFFF000) == 0x110000) {
		return videoRead(at & 0xFFF);
	}
	return at >= 0x100300 && at < 0x100320 ? blitRead((at & 0x1F) >> 1) : at >= 0x100380 && at < 0x100400 && !(at & 1) ? dacRead((at - 0x100380) >> 5) : 0;
}

static void byteWrite(uint32_t at, uint8_t data) {
	if ((at & 0xFFF000) == 0x110000) {
		videoWrite(at & 0xFFF, data);
	} else if (at >= 0x100300 && at < 0x100320) {
		blitWrite((at & 0x1F) >> 1, data);
	} else if (at >= 0x100380 && at < 0x100400 && !(at & 1)) {
		dacWrite((at - 0x100380) >> 5, data);
	}
	switch (at) {
	case 0x100080: command(data); break;
	case 0x100100: small.registers[GROM] = data; break;
	case 0x100180: page((uint8_t) ~data); break;
	case 0x100240: board.tms.latch = data; break;
	default: break;
	}
}

static uint16_t wideRead(uint32_t at, uint16_t mask) {
	at &= 0xFFFFFE;
	if (at >= 0x040000 && at < 0x080000) {
		return 0xD840;
	}
	switch (at) {
	case 0x100100: return (uint16_t) *smallHw.port[P_40];
	case 0x100180: return (uint16_t) *smallHw.port[P_60];
	case 0x100280: return (uint16_t) *smallHw.port[P_80];
	default: break;
	}
	uint16_t const upper = mask & 0xFF00 ? (uint16_t) (byteRead(at) << 8) : 0;
	return (uint16_t) (upper | (mask & 0x00FF ? byteRead(at + 1) : 0));
}

static void wideWrite(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE;
	if (mask & 0xFF00) {
		byteWrite(at, (uint8_t) (data >> 8));
	}
	if (mask & 0x00FF) {
		byteWrite(at + 1, (uint8_t) data);
	}
}

// --- The sound board ---

static bool ticketOut(void) {
	return arcTicketOut(&board.ticket, (int64_t) smallNow(), fifth());
}

static void pinsAre(uint8_t data, unsigned motor) {          // bit 0 goes to the main program, 5 and 6 to the coin counter and a lamp
	small.registers[PINS] = data;
	arcTicketMotor(&board.ticket, (int64_t) smallNow(), fifth(), data >> motor & 1);
}

static void musicPins(unsigned port, uint8_t data) {
	if (port) {
		pinsAre(data, 7);
	}
}

// The programs read the dispenser's switch at the highest pin of port B. (MAME gives it to the lowest, or to none.)
static uint8_t timerIn(unsigned port) {
	if (!port) {
		return arcMameLike && hw.w->timer == HAS_PIA ? 0x00 : 0xFF;
	}
	return arcMameLike ? hw.w->timer == HAS_VIA ? 0xFF : !ticketOut() : ticketOut() ? 0x7F : 0xFF;
}

static void timerOut(unsigned port, uint8_t data, uint8_t driven) {
	if (port) {
		pinsAre(data & driven, 4);
	}
}

static const struct PiaBus piaBus = { .in = timerIn, .out = timerOut };
static const struct Via6522Bus viaBus = { .in = timerIn, .out = timerOut };

static void audioAsks(void) {
	smallFirq(AUDIO, board.music || (hw.w->timer == HAS_VIA && via6522Asks(&board.via)));
}

static void musicAsks(bool on) {
	board.music = on;
	audioAsks();
}

static int64_t viaNow(void) {                                // its clock is the processor's
	return (int64_t) (smallCycles(AUDIO) - small.gone[AUDIO]);
}

static void viaTimed(void) {
	int64_t const next = via6522Next(&board.via);
	smallAlarm(TIMES, next < INT64_MAX / 4 ? (int64_t) arcTicks(&small.clock[AUDIO], next) : SMALL_NEVER);
	audioAsks();
}

static void viaMeets(void) {
	via6522To(&board.via, &viaBus, arcCycles(&small.clock[AUDIO], smallNow()));
	viaTimed();
}

static uint8_t audioRead(uint16_t at) {
	bool const four = hw.w->picture == FOUR_BITS;
	if (at == (four ? 0x2000 : 0x1000)) {
		smallIrq(AUDIO, false);
		return small.registers[COMMAND];
	}
	if (four) {
		return (at & 0xFFFC) == 0x4000 ? smallSoundRead(0, at & 3) : 0;
	}
	if ((at & 0xFFFC) == 0x2000 && (hw.w->timer == NO_TIMER || !(at & 2))) {
		return smallSoundRead(0, at & 1);
	}
	if (at == 0x4000) {
		return smallSoundRead(1, 0);
	}
	if ((at & 0xFFFC) == 0x5000 && hw.w->timer == HAS_PIA) {
		return piaRead(&board.pia, &piaBus, at & 3);
	}
	if ((at & 0xFFF0) == 0x5000 && hw.w->timer == HAS_VIA) {
		uint8_t const data = via6522Read(&board.via, &viaBus, at & 15, viaNow());
		viaTimed();
		return data;
	}
	return 0;
}

static void audioWrite(uint16_t at, uint8_t data) {
	if (hw.w->picture == FOUR_BITS) {
		if ((at & 0xFFFC) == 0x4000) {
			smallSoundWrite(0, at & 3, data);
		}
	} else if ((at & 0xFFFC) == 0x2000 && (hw.w->timer == NO_TIMER || !(at & 2))) {
		smallSoundWrite(0, at & 1, data);
	} else if (at == 0x4000) {
		smallSoundWrite(1, 0, data);
	} else if ((at & 0xFFFC) == 0x5000 && hw.w->timer == HAS_PIA) {
		piaWrite(&board.pia, &piaBus, at & 3, data);
	} else if ((at & 0xFFF0) == 0x5000 && hw.w->timer == HAS_VIA) {
		via6522Write(&board.via, &viaBus, at & 15, data, viaNow());
		viaTimed();
	}
}

// --- The picture ---

static void line(unsigned n) {
	if (arcMameLike && hw.w->sensors && !small.registers[LET_GO]) {
		small.registers[LET_GO] = 1;
		smallHold(SUB, false);                               // (nothing holds it in MAME)
	}
	if (n == smallHw.blank) {
		if (hw.w->wide) {
			smallLevelOnce(MAIN, 3);
		} else {
			smallNmi(MAIN, true);
			smallNmi(MAIN, false);
		}
		if (hw.balls && !arcMameLike) {
			sensorsRoll(&board.sensors, -(int8_t) smallPort(P_D), -(int8_t) smallPort(P_C));
		} else if (hw.w->sensors && !arcMameLike) {
			sensorsPicture();
		}
	}
	if (hw.w->picture == FOUR_BITS && (small.registers[COLORS_FROM] & 0x80) && (arcMameLike || !n)) {
		colorsTake();
	}
	if (n < smallHw.blank && !arcMameLike) {
		blitTo((int64_t) smallNow());
		smallDrawTo(n + 1);                                  // (a line's memory is read in the blank before it)
	} else if (n < smallHw.blank && hw.w->strips && !(n % MAME_STRIP)) {
		smallDrawTo(n + 1);
	}
}

static void show(struct KonamiPicture* p) {
	struct KonamiClip const c = konamiClip(p);
	uint32_t const start = tms34061Start(&board.tms, VIDEO_SIZE) & 0xFFFF;
	uint32_t const page = small.registers[PAGE] & 0x80 ? HALF : 0;
	bool const blank = tms34061Blank(&board.tms);
	if (blank) {
		konamiPictureFill(p, BLACK);
	} else {
		konamiPictureUnmark(p);
	}
	for (int y = blank ? c.bottom : c.top; y < c.bottom; y++) {
		uint16_t* const dots = p->dots + (y - p->top) * p->width;
		uint32_t const row = start + (uint32_t) y * ROW_SIZE;
		switch (hw.w->picture) {
		case TWO_LAYERS:
			for (int x = 0; x < p->width; x++) {
				uint8_t const front = board.video[(row + (uint32_t) (x + p->left)) & (VIDEO_SIZE - 1)] & 15;
				dots[x] = front ? front : board.video[(HALF + row + (uint32_t) (x + p->left)) & (VIDEO_SIZE - 1)];
			}
			break;
		case TWO_PAGES:
			for (int x = 0; x < p->width; x++) {
				dots[x] = board.video[(page + row + (uint32_t) (x + p->left)) & (VIDEO_SIZE - 1)];
			}
			break;
		case WIDE_PAGES:
			for (int x = 0; x < p->width; x++) {
				unsigned const across = (unsigned) (x + p->left), shift = across & 1 ? 0 : 4;
				uint32_t const at = ((page ^ HALF) + row + across / 2) & (VIDEO_SIZE - 1);
				dots[x] = (uint16_t) ((board.latched[at] >> shift & 15) << 4 | (board.video[at] >> shift & 15));
			}
			break;
		default:
			for (int x = 0; x < p->width; x++) {
				unsigned const across = (unsigned) (x + p->left), shift = across & 1 ? 0 : 4;
				uint32_t const at = ((row | small.registers[SCROLL]) + across / 2) & 0xFFFF;
				unsigned const front = board.video[at] >> shift & 15;
				dots[x] = (uint16_t) (front ? front : 16u + (board.video[HALF + at] >> shift & 15u));
			}
			break;
		}
	}
	if (arcMameLike && hw.w->sensors) {
		sensorsPicture();
	}
}

// --- Loading ---

static const struct SmallMachine machines[];
static const struct Wiring wirings[];

static void loaded(void) {
	arcTicketLoaded(&board.ticket);
	piaLoaded(&board.pia);
	via6522Loaded(&board.via);
	sensorsLoaded(&board.sensors);
	board.way = board.way < 0 ? -1 : 1, board.busy &= 1, board.met &= 1, board.music &= 1;
	board.color[3] = (uint8_t) (board.color[3] % 3), board.given = (uint8_t) (board.given % 3);
	board.to &= VIDEO_SIZE - 1;
	board.rows = board.rows < 0 || board.rows > 0xFF ? 0 : board.rows, board.row = board.row < 0 ? 0 : board.row;
	board.width = board.width > 0xFF ? 0xFF : board.width;
	board.skip[0] &= 0x1FF, board.skip[1] &= 0x1FF;
	colorsShow();
}

static bool boardLoad(void) {
	const struct ArcMemory* const pictures = arcMemory("grom");
	hw.w = &wirings[smallHw.machine - machines];
	hw.pictures = pictures ? pictures->data : NULL, hw.size = pictures ? (uint32_t) pictures->size : 0;
	hw.balls = !strcmp(arcGame.wiredAs->name, "stratabs");
	hw.mux = smallHw.port[P_1] != arcPort("");
	unsigned const kept = hw.w->wide ? KEPT_SIZE : KEPT_SIZE / 2;
	if (!hw.size || !smallRom(MAIN, 0, hw.w->wide ? 0x40000 : hw.w->byRegister ? 0x10000 : 0x8000) || !smallRom(AUDIO, 0, 0x10000)
			|| (hw.w->sensors && !smallRom(SUB, 0, 0x800))) {
		return false;
	}
	memset(small.ram, 0xFF, kept);
	arcKept = (struct ArcKept) { small.ram, kept };
	arcWatched[0] = (struct ArcWork) { small.ram, KEPT_SIZE, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + OTHER, OTHER_SIZE, 0 };
	arcWork = (struct ArcWork) { small.ram, kept, hw.w->wide ? 0 : 0x2000 };
	arcStatePart(&board, sizeof(board), NULL);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	tms34061Power(&board.tms);
	piaPower(&board.pia);
	via6522Power(&board.via);
	sensorsPower(&board.sensors);
	board.mask = 0xFF, board.way = 1;
	colorsSet();
}

static void reset(void) {
	small.registers[PAGE] = 0xC0, small.registers[BANK] = hw.w->inverted;
	if (hw.w->timer == HAS_PIA) {
		piaReset(&board.pia, &piaBus);
	} else if (hw.w->timer == HAS_VIA) {
		via6522Reset(&board.via, &viaBus);
	}
	small.registers[PINS] = 0;
}

static void mapSet(void) {
	uint8_t* const other = small.ram + OTHER;
	if (hw.w->wide) {
		memcpy(small.ram, smallRom(MAIN, 0, 8), 8);          // (its first two vectors are the ROM's)
		smallMap16(MAIN, 0x000000, 0x003FFF, small.ram, small.ram);
		smallMap16(MAIN, 0x004000, 0x03FFFF, smallRom(MAIN, 0x4000, 0x3C000), NULL);
	} else {
		uint32_t const size = smallHw.romSize[MAIN];
		smallMap(MAIN, 0x2000, 0x3FFF, small.ram, small.ram);
		smallMap(MAIN, 0x4000, 0x7FFF, smallRom(MAIN, small.registers[BANK] * BANK_SIZE, BANK_SIZE), NULL);
		smallMap(MAIN, 0x8000, 0xFFFF, smallRom(MAIN, size - 0x8000, 0x8000), NULL);
	}
	if (hw.w->sensors) {
		smallMap(SUB, 0x0000, 0x07FF, smallRom(SUB, 0, 0x800), NULL);
	}
	unsigned const at = hw.w->picture == FOUR_BITS ? 0x6000 : 0x3000;
	smallMap(AUDIO, at, at + OTHER_SIZE - 1, other, other);
	smallMap(AUDIO, 0x8000, 0xFFFF, smallRom(AUDIO, 0x8000, 0x8000), NULL);
}

#define SAMPLES { .kind = SMALL_S_OKI, .hertz = 1000000, .pin7 = true, .gain = 0.75, .rom = "oki" }, { .kind = SMALL_S_END }
static const struct SmallChip withOpn[] = {
	{ .kind = SMALL_S_OPN, .hertz = SOUND_HERTZ, .gain = 0.07, .music = 0.75, .out = musicPins, .asks = musicAsks }, SAMPLES,
};
static const struct SmallChip withOpl[] = {
	{ .kind = SMALL_S_OPL, .hertz = SOUND_HERTZ, .gain = 0.75, .asks = musicAsks }, SAMPLES,
};
static const struct SmallChip withOpna[] = {
	{ .kind = SMALL_S_OPNA, .hertz = 2 * SOUND_HERTZ, .gain = 0.75, .music = 0.75, .rom = "ymsnd", .out = musicPins, .asks = musicAsks }, { .kind = SMALL_S_END },
};

#define ALL .mameHertz = MAME_HERTZ, .mameLines = LINES, .mameLine = MAME_DOTS, .lines = LINES, .first = 0, .seen = SEEN, .ram = RAM_ALL, .load = boardLoad, \
	.power = power, .reset = reset, .map = mapSet, .loaded = loaded, .line = line, .alarms = { videoMeets, blitEnds, viaMeets }, .show = show, .soundRate = 48000, \
	.ports = { "40", "60", "80", "AN_C", "AN_D", "AN_E", "AN_F", "161", "162", "163", "164", "165", "FAKEX", "FAKEY", "P1", "P2" }
#define SMALL_ONE ALL, .hertz = NARROW_HERTZ, .dots = NARROW_DOTS, .left = 0, .width = 256
#define LARGE(from, to) ALL, .hertz = WIDE_HERTZ, .dots = WIDE_DOTS, .left = from, .width = (to) - (from) + 1
#define PROGRAM(speed) { SMALL_6809, speed, "maincpu", mainRead, mainWrite, NULL, NULL, false }
#define SOUND { SMALL_6809, CPU_HERTZ, "soundcpu", audioRead, audioWrite, NULL, NULL, false }
#define EYES { SMALL_Z80, 4000000, "sub", NULL, NULL, subIn, subOut, true }
// In the same order: what small makes of them, and how they are wired
static const struct SmallMachine machines[] = {
	{ SMALL_ONE, .name = "wfortune", .chips = withOpn, .cpus = { PROGRAM(CPU_HERTZ), SOUND } },
	{ LARGE(0, 399), .name = "grmatch", .chips = withOpna, .cpus = { PROGRAM(CPU_HERTZ), SOUND } },
	{ SMALL_ONE, .name = "stratab_hi", .chips = withOpn, .cpus = { PROGRAM(CPU_HERTZ), SOUND } },
	{ SMALL_ONE, .name = "stratab_hi", .init = "invbank", .chips = withOpn, .cpus = { PROGRAM(CPU_HERTZ), SOUND } },
	{ SMALL_ONE, .name = "stratab_lo", .chips = withOpn, .cpus = { PROGRAM(CPU_HERTZ), SOUND } },
	{ SMALL_ONE, .name = "slikshot_hi", .chips = withOpn, .cpus = { PROGRAM(CPU_HERTZ), SOUND, EYES } },
	{ SMALL_ONE, .name = "slikshot_lo", .chips = withOpn, .cpus = { PROGRAM(CPU_HERTZ), SOUND, EYES } },
	{ SMALL_ONE, .name = "slikshot_lo_noz80", .chips = withOpn, .cpus = { PROGRAM(CPU_HERTZ), SOUND } },
	{ LARGE(0, 375), .name = "hstennis_hi", .chips = withOpl, .cpus = { PROGRAM(CPU_HERTZ), SOUND } },
	{ LARGE(16, 389), .name = "hstennis_hi", .init = "arligntn", .chips = withOpl, .cpus = { PROGRAM(CPU_HERTZ), SOUND } },
	{ LARGE(18, 367), .name = "hstennis_lo", .chips = withOpl, .cpus = { PROGRAM(CPU_HERTZ), SOUND } },
	{ LARGE(8, 375), .name = "hstennis_lo", .init = "neckneck", .chips = withOpl, .cpus = { PROGRAM(CPU_HERTZ), SOUND } },
	{ LARGE(24, 375), .name = "rimrockn", .chips = withOpl, .cpus = { PROGRAM(FAST_HERTZ), SOUND } },
	{ LARGE(64, 423), .name = "ninclown", .chips = withOpl,
		.cpus = { { .kind = SMALL_68000, .hertz = 12000000, .rom = "maincpu", .read16 = wideRead, .write16 = wideWrite }, SOUND } },
	{ SMALL_ONE, .name = "gtg2", .chips = withOpl, .cpus = { PROGRAM(CPU_HERTZ), SOUND } },
	{ SMALL_ONE, .name = "gtg2", .init = "invbank", .chips = withOpl, .cpus = { PROGRAM(CPU_HERTZ), SOUND } },
};
static const struct Wiring wirings[] = {
	{ .picture = TWO_LAYERS, .special = 1 },
	{ .picture = FOUR_BITS, .special = 1 },
	{ .picture = TWO_LAYERS, .special = 1 },
	{ .picture = TWO_LAYERS, .special = 1, .inverted = 1 },
	{ .picture = TWO_LAYERS, .special = 1, .low = true },
	{ .picture = TWO_PAGES, .special = 1, .sensors = true },
	{ .picture = TWO_PAGES, .special = 1, .low = true, .sensors = true, .strips = true },
	{ .picture = TWO_PAGES, .special = 1, .low = true },
	{ .picture = WIDE_PAGES, .special = 1, .timer = HAS_PIA },
	{ .picture = WIDE_PAGES, .special = 1, .timer = HAS_PIA, .inverted = 1 },
	{ .picture = WIDE_PAGES, .special = 1, .timer = HAS_PIA, .low = true },
	{ .picture = WIDE_PAGES, .special = 1, .timer = HAS_PIA, .low = true },
	{ .picture = WIDE_PAGES, .special = 2, .timer = HAS_VIA, .byRegister = true },
	{ .picture = WIDE_PAGES, .timer = HAS_VIA, .wide = true },
	{ .picture = TWO_LAYERS, .timer = HAS_VIA, .other = true },
	{ .picture = TWO_LAYERS, .timer = HAS_VIA, .other = true, .inverted = 1 },
};
_Static_assert(sizeof(wirings) / sizeof(wirings[0]) == sizeof(machines) / sizeof(machines[0]), "a wiring for each machine");

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

static void frame(void) {
	uint64_t const gone = small.gone[AUDIO];
	int64_t const ticks = (int64_t) smallHw.dots * smallHw.lines;
	smallFrame();
	arcTicketFrame(&board.ticket, ticks);
	board.begun -= board.busy ? ticks : 0;
	if (hw.w->timer == HAS_VIA) {
		via6522Frame(&board.via, (int64_t) (small.gone[AUDIO] - gone));
	}
}

const struct ArcBoard itech8Board = { "Incredible Technologies' 8-bit board", load, smallUnload, smallPower, frame, smallMode };
