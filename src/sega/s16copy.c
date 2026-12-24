/* Copyright (c) Nicola Salmoria, Phil Stroffolino, Mirko Buffoni, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/system16.cpp, sega/system16_v.cpp and sega/sega16sp.cpp (BSD-3-Clause). */

// Copies of Sega's System 16 and System 18 boards, which do without Sega's chips: what the scrolling chip reads from the text's RAM there is in
// registers here, at other addresses on each, and the ones after System 16A have two small maps that the program fills with what is to be seen.
// The sound's half is another one too on most.

#include "s16copy.h"
#include "s16video.h"
#include "upd7759.h"
#include "../capcom/capsound.h"

#include "opn.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OPN_NAME(x) copyOpn##x
#define OPN_YM3438 1
#include "opn.inc"

enum {
	TICKS_FRAME = 500000, RAM = 0x10000, OWN = 0x4000, MAP_WORDS = 0x800, MORE_COLORS = 0x1800, PLACES = 40, AREAS = 12,
	Z80_HERTZ = 4000000, SPEECH_STEP = 16, SPEECH_WINDOW = 0x6000, VOICE_BANK = 0x4000, OPN_STEP = 144, OPN_BUSY = 192, OPN_HERTZ = 8000000,
	WIDE_SOUND_RAM = 0x2000, MIX_HERTZ = 48000,
};
enum Kind { MAPS, PAGES, LATER };                      // the two small maps; the 16 pages and registers; and System 18's
enum Sound { MUSIC, SPEECH, DATSU, TWO_FM, TWO_FM_SLOW, OPN2, OPN2_MOVED, VOICES };
enum Port { P1, P2, P3, P4, SERVICE, DSW1, DSW2, COINAGE, PORTS, JOINED = PORTS, PADS, PADS_LAST = PADS + 2 };  // (from JOINED on: see padsRead)
enum Side { FRONT, BACK };
enum Memory { ROM_, WORK, WIDE, TILES, SHOWN, TEXT, OBJECTS, SHADES };  // (wide: the work RAM with 48 KiB more before it)

struct Area {                                          // of the 68000's memory
	uint32_t from, to;
	enum Memory what;
};
struct Place {                                         // and a register or port there
	uint32_t at;
	void (*write)(unsigned which, uint16_t data, uint16_t mask);
	uint8_t which;
	int8_t port;
};
struct Machine {
	char name[14];
	uint8_t kind, sound;
	uint8_t across;                                    // where an object's place 0 is
	int8_t down;
	bool banked;                                       // the objects' banks are chosen by lines of their own
	uint8_t order[8];                                  // MAPS: which words of an object are its height, place, pitch, start and look
	uint32_t hertz, rate;                              // the 68000's clock, and thousandths of a picture a second
	struct Area areas[AREAS];
	struct Place places[PLACES];
};

static struct {
	struct CapSound sound;
	struct Arc68k cpu;
	struct ArcClock clock, speechClock, opnClock;
	struct S16Video video;
	uint16_t maps[2][MAP_WORDS], moreShades[MORE_COLORS];
	struct Upd7759 speech;
	struct Opn opn[2];
	int64_t speechAt, opnAt, busy[2];                  // how far those have run in clocks of their own, and until when an FM chip says it is busy
	uint16_t pageLines[4], frontPages[4], backPages[4];
	int32_t scroll[2][2];                              // MAPS: the two layers', across and down
	uint16_t chosen;
	uint16_t pads[3];                                  // the four players' buttons as they were read last, put together otherwise
	uint8_t command, soundBank;
	uint8_t late;
	uint8_t spare[7];
} board;
static uint16_t ram[RAM / 2];
static uint8_t wideSoundRam[RAM - OWN];                // (only the first 8 KiB; as long as what it is watched as)
static struct {
	const struct Machine* m;
	const uint32_t* port[PORTS];
	struct CapSoundWiring wiring;
	struct S16Rom graphics;
	const uint8_t* soundProgram;
	uint32_t soundSize;
	uint8_t* voices;
	uint32_t base;                                     // ticks a second
	int8_t back, front;                                // MAPS: lines that the layers are lower
	bool four;                                         // the board for four players
} hw;
static struct Arc68kBus bus;
static struct ArcStream speechStream, opnStream;

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The sound: a µPD7759, which the Z80 feeds, or two YM3438s ---

static bool speaks(void) {
	return hw.m->sound == SPEECH;
}

static bool opn2(void) {
	return hw.m->sound == OPN2 || hw.m->sound == OPN2_MOVED;
}

static void speechTo(int64_t clock) {
	struct Upd7759* const u = &board.speech;
	for (;;) {
		bool const busy = upd7759Busy(u);
		int64_t const room = clock - board.speechAt, step = busy && u->left < room ? u->left : room;
		int64_t const n = (board.speechAt + step) / SPEECH_STEP - board.speechAt / SPEECH_STEP;
		int32_t const level = busy ? u->sample * 128 : 0;
		for (int64_t i = 0; i < n; i++) {
			arcStreamAdd(&speechStream, level, level);
		}
		board.speechAt += step;
		if (!busy) {
			return;
		}
		u->left -= (int32_t) step;
		if (u->left > 0) {
			return;
		}
		if (upd7759Step(u)) {
			capSoundNmi();  // it wants its next byte
		}
	}
}

static int64_t speechNext(void) {
	return upd7759Busy(&board.speech) ? (int64_t) arcTicks(&board.speechClock, board.speechAt + board.speech.left) : INT64_MAX;
}

static void speechDue(uint64_t ticks) {
	speechTo(arcCycles(&board.speechClock, ticks));
}

static void speechHeard(uint64_t ticks, int32_t* sums, unsigned n) {
	speechTo(arcCycles(&board.speechClock, ticks));
	arcStreamMix(&speechStream, sums, n);
	board.speechAt -= arcClockFrame(&board.speechClock, ticks);
}

static void opnTo(int64_t clock) {
	while (board.opnAt + OPN_STEP <= clock) {
		int16_t a[2], b[2];
		copyOpnClock(&board.opn[0], a);
		copyOpnClock(&board.opn[1], b);
		arcStreamAdd(&opnStream, a[0] + b[0], a[1] + b[1]);
		board.opnAt += OPN_STEP;
	}
}

static void opnHeard(uint64_t ticks, int32_t* sums, unsigned n) {
	opnTo(arcCycles(&board.opnClock, ticks));
	arcStreamMix(&opnStream, sums, n);
	int64_t const past = arcClockFrame(&board.opnClock, ticks);
	board.opnAt -= past;
	for (unsigned i = 0; i < 2; i++) {
		board.busy[i] = board.busy[i] > past ? board.busy[i] - past : 0;
	}
}

static uint8_t opnRead(unsigned n) {
	int64_t const clock = arcCycles(&board.opnClock, capSoundNow());
	opnTo(clock);
	return (uint8_t) ((copyOpnReadStatus(&board.opn[n]) & 3) | (clock < board.busy[n] ? 0x80 : 0));
}

static void opnWrite(unsigned n, unsigned port, uint8_t data) {
	int64_t const clock = arcCycles(&board.opnClock, capSoundNow());
	opnTo(clock);
	copyOpnWrite(&board.opn[n], port, data);
	board.busy[n] = port & 1 ? clock + OPN_BUSY : board.busy[n];
}

// What the Z80 has from 8000 on
static void soundBankSet(void) {
	uint8_t const bank = board.soundBank;
	uint32_t at = 0, size = VOICE_BANK;
	switch (hw.m->sound) {
	case SPEECH:
		size = SPEECH_WINDOW, at = 0x10000 + bank * VOICE_BANK % (hw.soundSize - 0x10000);
		break;
	case DATSU:
		at = bank == 8 ? 0u : bank < 5 ? 0x18000u + bank * VOICE_BANK : hw.soundSize;
		break;
	case TWO_FM: case TWO_FM_SLOW:
		at = ((bank & 7) ^ 6u) * VOICE_BANK;
		capSoundPairReset((uint8_t) (2 | (bank >> 3 & 1)));  // (the second MSM5205 isn't there)
		break;
	case OPN2:
		at = bank < 4 ? 0x18000u + bank * VOICE_BANK : hw.soundSize;
		break;
	case OPN2_MOVED:
		at = hw.soundSize;
		break;
	default:
		return;
	}
	uint32_t const there = at < hw.soundSize ? hw.soundSize - at : 0;
	capSoundMap(0x8000, (uint16_t) (0x8000 + size - 1), NULL);
	if (there) {
		capSoundMap(0x8000, (uint16_t) (0x8000 + (there < size ? there : size) - 1), hw.soundProgram + at);
	}
}

static uint8_t soundRead(uint16_t at) {
	switch (hw.m->sound) {
	case OPN2:
		return (at & 0xFFFC) == 0xCC00 ? opnRead(0) : (at & 0xFFFC) == 0xD000 ? opnRead(1) : at < 0xC000 ? 0xFF : 0;
	case OPN2_MOVED:
		return (at & 0xFFFC) == 0xC000 ? opnRead(0) : (at & 0xFFFC) == 0xC400 ? opnRead(1) : at < 0xC000 ? 0xFF : 0;
	case DATSU:
		return at < 0xC000 ? 0x80 : 0;
	case TWO_FM: case TWO_FM_SLOW:
		return at < 0xC000 ? 0xFF : 0;
	case VOICES:
		return 0;
	default:                                           // the two read the command as a port and there
		return at == 0xE800 ? board.command : 0;
	}
}

static uint8_t turned(uint8_t data) {                  // the high half comes first
	return (uint8_t) (data << 4 | data >> 4);
}

static void soundWrite(uint16_t at, uint8_t data) {
	uint8_t const before = board.soundBank;
	switch (hw.m->sound) {
	case SPEECH:
		if (at == 0x140) {
			// (In this order: with both going low at once nothing is to start.)
			speechTo(arcCycles(&board.speechClock, capSoundNow()));
			upd7759Md(&board.speech, !(data & 0x80));
			upd7759Reset(&board.speech, data & 0x40);
			board.soundBank = data;
		} else if (at == 0x180) {
			speechTo(arcCycles(&board.speechClock, capSoundNow()));
			board.speech.fifo = data;
		}
		break;
	case DATSU:
		board.soundBank = at == 0xE000 ? data : board.soundBank;
		if (at == 0xF000) {
			capSoundPair(0, turned(data));
		}
		break;
	case TWO_FM: case TWO_FM_SLOW:
		board.soundBank = at == 0xF000 ? data : board.soundBank;
		if (at == 0xEC00) {
			capSoundPair(0, data);
		}
		break;
	case OPN2:
		board.soundBank = at == 0xD400 ? data : board.soundBank;
		if (at == 0xC800) {
			capSoundPair(0, data);
		} else if ((at & 0xFFFC) == 0xCC00 || (at & 0xFFFC) == 0xD000) {
			opnWrite(at >= 0xD000, at & 3, data);
		}
		break;
	case OPN2_MOVED:
		if ((at & 0xFBFC) == 0xC000) {
			opnWrite(at >> 10 & 1, at & 3, data);
		}
		break;
	case VOICES:
		if (at == 0x9000) {
			capSoundOkiBank((data & 7) * 0x10000u);
		}
		break;
	default:
		break;
	}
	if (board.soundBank != before) {
		soundBankSet();
	}
}

static void soundWire(void) {
	struct CapSoundWiring* const w = &hw.wiring;
	*w = (struct CapSoundWiring) {
		.chips = CAPSOUND_OPM, .hertz = Z80_HERTZ, .chipHertz = Z80_HERTZ, .programEnd = 0x7FFF, .ram = 0xF800, .latches = 1, .latch = { 0x1C0 }, .chip = { 0x100 },
		.ports = true, .stereo = true, .fm = 0.32, .read = soundRead, .write = soundWrite,
	};
	switch (hw.m->sound) {
	case SPEECH:
		w->next = speechNext, w->due = speechDue, w->heard = speechHeard;
		break;
	case DATSU:
		w->latch[0] = 0xE800, w->pair = CAPSOUND_PAIR, w->pairHertz = 220000, w->pairGain = 0.80;
		break;
	case TWO_FM: case TWO_FM_SLOW:
		w->chips = CAPSOUND_OPN, w->ports = false, w->chip[0] = 0xE000, w->chip[1] = 0xE400, w->latch[0] = 0xE800, w->waits = true, w->fm = 0.80, w->psg = 0.50;
		w->pair = CAPSOUND_PAIR_PICKED, w->pairHertz = hw.m->sound == TWO_FM ? 384000 : 192000, w->pairGain = 0.80;
		break;
	case OPN2: case OPN2_MOVED:
		w->chips = CAPSOUND_NONE, w->ports = false, w->chip[0] = 0, w->hertz = OPN_HERTZ, w->chipHertz = MIX_HERTZ, w->latch[0] = hw.m->sound == OPN2 ? 0xC400 : 0xC000;
		w->ram = 0xE000, w->more = wideSoundRam, w->moreSize = WIDE_SOUND_RAM, w->heard = opnHeard;
		w->pair = CAPSOUND_PAIR, w->pairHertz = 200000, w->pairGain = 0.80;
		break;
	case VOICES:
		w->chips = CAPSOUND_OKI, w->ports = false, w->chip[0] = 0x9800, w->chipHertz = 1000000, w->latch[0] = 0xA000, w->waits = true, w->ram = 0x8000, w->oki = 1.0;
		w->voices = (struct Oki6295Rom) { hw.voices, 0x100000, 0x30000 };
		break;
	default:
		break;
	}
}

// --- The 68000's registers ---

static void commandSend(unsigned which, uint16_t data, uint16_t mask) {
	(void) which;
	if (mask & 0xFF) {
		capSoundTo(now());
		board.command = (uint8_t) data;
		capSoundWrite(0, board.command);
		if (!hw.wiring.waits) {
			capSoundIrq();
		}
	}
}

static void lampsSet(unsigned which, uint16_t data, uint16_t mask) {  // the coin counters, the lamps and the picture's switch
	board.video.shown = mask & 0xFF ? data >> which & 1 : board.video.shown;
}

static void pagesSet(unsigned side, uint16_t data) {   // (the first is top left here, and at the lowest bits where the layers are drawn)
	board.video.pages[side] = (uint16_t) (data >> 12 | (data >> 4 & 0xF0) | (data << 4 & 0xF00) | data << 12);
}

static void rightSet(unsigned side, int right) {       // which dot of the layer is at the left
	board.video.across[side] = (uint16_t) ((0xC0 - right) & 0x3FF);
}

static void tileBanks(unsigned data) {
	board.video.tileBank[0] = data >> 4 & 15, board.video.tileBank[1] = data & 15;
}

static void pagesWrite(unsigned side, uint16_t data, uint16_t mask) {
	(void) mask;
	pagesSet(side, data);
}

static void downWrite(unsigned side, uint16_t data, uint16_t mask) {
	(void) mask;
	board.video.down[side] = (uint16_t) (((data & 0xFF) - 256) & 0x1FF);
}

static void rightWrite(unsigned side, uint16_t data, uint16_t mask) {
	(void) mask;
	rightSet(side, (data & 0x1FF) + (side == FRONT ? 0x203 : 0x201) - 320);
}

static void rightBankWrite(unsigned side, uint16_t data, uint16_t mask) {
	tileBanks(data >> 14);
	rightWrite(side, data, mask);
}

// The pages in four registers with half a byte for each layer (Datsu's)
static void quartersWrite(unsigned which, uint16_t data, uint16_t mask) {
	uint16_t* const p = board.pageLines;
	p[which] = (uint16_t) ((p[which] & ~mask) | (data & mask));
	pagesSet(FRONT, (uint16_t) ((p[0] & 0xF0) | (p[1] & 0xF0) >> 4 | (p[2] & 0xF0) << 8 | (p[3] & 0xF0) << 4));
	pagesSet(BACK, (uint16_t) ((p[0] & 15) << 4 | (p[1] & 15) | (p[2] & 15) << 12 | (p[3] & 15) << 8));
}

// The same with the four in another order, and everything a bit elsewhere
static void lateWrite(unsigned which, uint16_t data, uint16_t mask) {
	(void) mask;
	struct S16Video* const v = &board.video;
	switch (which) {
	case 0: case 2:
		v->down[which ? FRONT : BACK] = (uint16_t) ((data + 1 - 256) & 0x1FF);
		break;
	case 1: case 3:
		rightSet(which == 3 ? FRONT : BACK, -320 - ((~data & 0x3FF) + (which == 3 ? 4 : 2)));
		break;
	default: {
		unsigned const shift = 4 * (which - 4);
		v->pages[BACK] = (uint16_t) ((v->pages[BACK] & ~(15u << shift)) | (data & 15u) << shift);
		v->pages[FRONT] = (uint16_t) ((v->pages[FRONT] & ~(15u << shift)) | (data >> 4 & 15u) << shift);
	} }
}

// And with four registers for each layer, inverted
static void invertedWrite(unsigned which, uint16_t data, uint16_t mask) {
	uint16_t* const p = which & 4 ? board.backPages : board.frontPages;
	p[which & 3] = (uint16_t) ((p[which & 3] & ~mask) | (data & mask));
	pagesSet(which & 4 ? BACK : FRONT, (uint16_t) ~((p[1] & 15) | (p[0] & 15) << 4 | (p[3] & 15) << 8 | (p[2] & 15) << 12));
}

static void downPlus(unsigned side, uint16_t data, uint16_t mask) {
	(void) mask;
	board.video.down[side] = (uint16_t) (((data & 0xFF) + 1 - 256) & 0x1FF);
}

static void rightPlus(unsigned side, uint16_t data, uint16_t mask) {
	(void) mask;
	if (side == FRONT) {
		tileBanks(data >> 14);
	}
	rightSet(side, (((data & 0x1FF) + (side == FRONT ? 0x1F6 : 0x1F4)) & 0x3FF) - 320);
}

static void mapsScroll(unsigned which, uint16_t data, uint16_t mask) {
	(void) mask;
	board.scroll[which >> 1][which & 1] = data;
}

static void mapsChoose(unsigned which, uint16_t data, uint16_t mask) {
	(void) which;
	board.chosen = (uint16_t) ((board.chosen & ~mask) | (data & mask));
}

static void banksWrite(unsigned which, uint16_t data, uint16_t mask) {  // System 18's
	(void) which;
	if (mask & 0xFF) {
		board.video.tileBank[0] = data & 15, board.video.tileBank[1] = data >> 4 & 15;
	}
}

// --- The machines ---

#define IN(at, port) { at, NULL, 0, port }
#define OUT(at, write, which) { at, write, which, -1 }
#define BOTH(at, port, write, which) { at, write, which, port }

#define MAPS_REGISTERS OUT(0xC46000, mapsScroll, 1), OUT(0xC46002, mapsScroll, 0), OUT(0xC46004, mapsScroll, 3), OUT(0xC46006, mapsScroll, 2), OUT(0xC46008, mapsChoose, 0)
#define DATSU_REGISTERS(at) OUT(at, downWrite, FRONT), OUT(at + 0x10, downWrite, BACK), OUT(at + 0x18, rightWrite, BACK), \
	OUT(at + 0x20, quartersWrite, 0), OUT(at + 0x22, quartersWrite, 1), OUT(at + 0x24, quartersWrite, 2), OUT(at + 0x26, quartersWrite, 3)
#define PLUS_REGISTERS OUT(0xC44000, downPlus, FRONT), OUT(0xC44008, rightPlus, FRONT), OUT(0xC44010, downPlus, BACK), OUT(0xC44018, rightPlus, BACK), \
	OUT(0xC44020, invertedWrite, 4), OUT(0xC44022, invertedWrite, 5), OUT(0xC44024, invertedWrite, 6), OUT(0xC44026, invertedWrite, 7), \
	OUT(0xC44060, invertedWrite, 0), OUT(0xC44062, invertedWrite, 1), OUT(0xC44064, invertedWrite, 2), OUT(0xC44066, invertedWrite, 3)
#define USUAL_MEMORY(end) { 0, end, ROM_ }, { 0x400000, 0x40FFFF, TILES }, { 0x410000, 0x410FFF, TEXT }, { 0x440000, 0x440FFF, OBJECTS }, { 0x840000, 0x840FFF, SHADES }, { 0xFFC000, 0xFFFFFF, WORK }

static struct Machine const machines[] = {
	{ "shinobi_datsu", MAPS, TWO_FM, 72, -1, false, { 0, 1, 2, 3, 4, 5, 6, 7 }, 10000000, 60000,
		{ { 0, 0x03FFFF, ROM_ }, { 0x400000, 0x40FFFF, TILES }, { 0x410000, 0x410FFF, TEXT }, { 0x411000, 0x412FFF, SHOWN }, { 0x440000, 0x440FFF, OBJECTS },
			{ 0x840000, 0x840FFF, SHADES }, { 0xFFC000, 0xFFFFFF, WORK } },
		{ IN(0xC41000, SERVICE), IN(0xC41002, P1), IN(0xC41006, P2), IN(0xC42000, DSW1), IN(0xC42002, DSW2), OUT(0xC42006, commandSend, 0), MAPS_REGISTERS } },
	{ "passshtb", MAPS, SPEECH, 72, -1, false, { 1, 0, 3, 2, 5, 4, 7, 6 }, 10000000, 60000,
		{ { 0, 0x01FFFF, ROM_ }, { 0x400000, 0x407FFF, TILES }, { 0x409000, 0x40AFFF, SHOWN }, { 0x410000, 0x410FFF, TEXT }, { 0x440000, 0x440FFF, OBJECTS },
			{ 0x840000, 0x840FFF, SHADES }, { 0xFFC000, 0xFFFFFF, WORK } },
		{ OUT(0xC40000, lampsSet, 5), IN(0xC41000, SERVICE), IN(0xC41002, P1), IN(0xC41004, P2), IN(0xC42000, DSW2), IN(0xC42002, DSW1), OUT(0xC42006, commandSend, 0),
			MAPS_REGISTERS } },
	{ "passsht4b", MAPS, TWO_FM_SLOW, 72, -1, false, { 1, 0, 3, 2, 5, 4, 7, 6 }, 10000000, 60000,
		{ { 0, 0x01FFFF, ROM_ }, { 0x400000, 0x407FFF, TILES }, { 0x409000, 0x40AFFF, SHOWN }, { 0x410000, 0x410FFF, TEXT }, { 0x440000, 0x440FFF, OBJECTS },
			{ 0x840000, 0x840FFF, SHADES }, { 0xFFC000, 0xFFFFFF, WORK } },
		{ IN(0xC41000, JOINED), IN(0xC41002, PADS), IN(0xC41004, PADS + 1), IN(0xC41006, PADS + 2), IN(0xC42000, DSW2), IN(0xC42002, DSW1), OUT(0xC42006, commandSend, 0),
			IN(0xC43000, P1), IN(0xC43002, P2), IN(0xC43004, P3), IN(0xC43006, P4), OUT(0xC4600A, lampsSet, 5), MAPS_REGISTERS } },
	{ "wb3bb", MAPS, MUSIC, 72, 0, false, { 4, 0, 5, 1, 6, 2, 7, 3 }, 10000000, 60000,
		{ { 0, 0x03FFFF, ROM_ }, { 0x400000, 0x407FFF, TILES }, { 0x409000, 0x40AFFF, SHOWN }, { 0x410000, 0x410FFF, TEXT }, { 0x440000, 0x440FFF, OBJECTS },
			{ 0x840000, 0x840FFF, SHADES }, { 0xFF0000, 0xFFFFFF, WIDE } },
		{ OUT(0xC40000, lampsSet, 5), IN(0xC41000, SERVICE), IN(0xC41002, P1), IN(0xC41004, P2), IN(0xC42000, DSW2), IN(0xC42002, DSW1), OUT(0xC42006, commandSend, 0),
			MAPS_REGISTERS } },
	{ "dduxbl", PAGES, MUSIC, 77, 0, true, { 0 }, 10000000, 60000, { USUAL_MEMORY(0x0BFFFF) },
		{ OUT(0xC40000, lampsSet, 5), OUT(0xC40006, commandSend, 0), IN(0xC41000, SERVICE), IN(0xC41002, P1), IN(0xC41004, P2), IN(0xC42000, DSW2), IN(0xC42002, DSW1),
			OUT(0xC46008, rightWrite, FRONT), DATSU_REGISTERS(0xC46000) } },
	{ "eswatbl", PAGES, SPEECH, 65, 0, false, { 0 }, 10000000, 60000, { USUAL_MEMORY(0x07FFFF) },
		{ OUT(0x418000, downWrite, BACK), OUT(0x418008, rightWrite, BACK), OUT(0x418010, downWrite, FRONT), OUT(0x418018, rightBankWrite, FRONT), OUT(0x418020, pagesWrite, BACK),
			OUT(0x418028, pagesWrite, FRONT), OUT(0xC40000, lampsSet, 5), IN(0xC41000, SERVICE), IN(0xC41002, P1), IN(0xC41006, P2), IN(0xC42000, DSW2), IN(0xC42002, DSW1),
			OUT(0xC42006, commandSend, 0) } },
	{ "eswatbl2", PAGES, TWO_FM, 68, 0, false, { 0 }, 10000000, 60000,
		{ { 0, 0x07FFFF, ROM_ }, { 0x200000, 0x200FFF, OBJECTS }, { 0x400000, 0x40FFFF, TILES }, { 0x410000, 0x410FFF, TEXT }, { 0x840000, 0x840FFF, SHADES }, { 0xFFC000, 0xFFFFFF, WORK } },
		{ BOTH(0xC40000, DSW2, lampsSet, 5), IN(0xC40002, DSW1), OUT(0xC40006, commandSend, 0), IN(0xC41000, SERVICE), IN(0xC41002, P1), IN(0xC41004, P2), IN(0xC42000, DSW2),
			IN(0xC42002, DSW1), PLUS_REGISTERS } },
	{ "goldnaxeb2", PAGES, TWO_FM, 68, 0, false, { 0 }, 10000000, 60000,
		{ { 0, 0x0BFFFF, ROM_ }, { 0x100000, 0x10FFFF, TILES }, { 0x110000, 0x110FFF, TEXT }, { 0x140000, 0x143FFF, SHADES }, { 0x200000, 0x200FFF, OBJECTS }, { 0xFFC000, 0xFFFFFF, WORK } },
		{ IN(0xC40000, DSW2), IN(0xC40002, DSW1), IN(0xC41000, SERVICE), IN(0xC41002, P1), IN(0xC41004, P2), OUT(0xFE0006, commandSend, 0), PLUS_REGISTERS } },
	{ "tetrisbl", PAGES, MUSIC, 77, 0, true, { 0 }, 10000000, 60000, { USUAL_MEMORY(0x03FFFF) },
		{ OUT(0x418000, downWrite, FRONT), OUT(0x418008, rightWrite, FRONT), OUT(0x418010, downWrite, BACK), OUT(0x418018, rightWrite, BACK), OUT(0x418020, pagesWrite, FRONT),
			OUT(0x418028, pagesWrite, BACK), OUT(0xC40000, lampsSet, 5), IN(0xC41000, SERVICE), IN(0xC41002, P1), IN(0xC41006, P2), IN(0xC42000, DSW2), IN(0xC42002, DSW1),
			OUT(0xC42006, commandSend, 0) } },
	{ "altbeastbl", PAGES, TWO_FM_SLOW, 77, 0, true, { 0 }, 10000000, 60000, { USUAL_MEMORY(0x03FFFF) },
		{ OUT(0x418000, lateWrite, 0), OUT(0x418008, lateWrite, 1), OUT(0x418010, lateWrite, 2), OUT(0x418018, lateWrite, 3), OUT(0x418020, lateWrite, 4), OUT(0x418022, lateWrite, 5),
			OUT(0x418024, lateWrite, 6), OUT(0x418026, lateWrite, 7), OUT(0xC40000, lampsSet, 5), IN(0xC41000, SERVICE), IN(0xC41002, P1), IN(0xC41006, P2), IN(0xC42000, DSW2),
			IN(0xC42002, DSW1), OUT(0xC42006, commandSend, 0) } },
	{ "tturfbl", PAGES, DATSU, 82, 0, true, { 0 }, 10000000, 60000,
		{ { 0, 0x03FFFF, ROM_ }, { 0x200000, 0x203FFF, WORK }, { 0x300000, 0x300FFF, OBJECTS }, { 0x400000, 0x40FFFF, TILES }, { 0x410000, 0x410FFF, TEXT }, { 0x500000, 0x500FFF, SHADES } },
		{ BOTH(0x600000, DSW2, lampsSet, 5), IN(0x600002, DSW1), OUT(0x600006, commandSend, 0), IN(0x601000, SERVICE), IN(0x601002, P1), IN(0x601004, P2), IN(0x602000, DSW2),
			IN(0x602002, DSW1), OUT(0xC46008, rightWrite, FRONT), DATSU_REGISTERS(0xC46000) } },
	{ "bayrouteb2", PAGES, DATSU, 82, 0, true, { 0 }, 10000000, 60000,
		{ { 0, 0x0BFFFF, ROM_ }, { 0x500000, 0x503FFF, WORK }, { 0x600000, 0x600FFF, OBJECTS }, { 0x700000, 0x70FFFF, TILES }, { 0x710000, 0x710FFF, TEXT }, { 0x800000, 0x800FFF, SHADES } },
		{ IN(0x900000, DSW1), IN(0x900002, DSW2), OUT(0x900006, commandSend, 0), BOTH(0x901000, SERVICE, lampsSet, 5), IN(0x901002, P1), IN(0x901006, P2),
			OUT(0x718008, rightBankWrite, FRONT), DATSU_REGISTERS(0x718000) } },
	{ "shdancbl", LATER, OPN2, 64, 0, false, { 0 }, 10000000, 60000, { USUAL_MEMORY(0x07FFFF) },
		{ IN(0xC40000, COINAGE), IN(0xC40002, DSW1), OUT(0xC40006, commandSend, 0), IN(0xC41000, SERVICE), IN(0xC41002, P1), IN(0xC41004, P2) } },
	{ "shdancbla", LATER, OPN2_MOVED, 64, 0, false, { 0 }, 10000000, 60000, { USUAL_MEMORY(0x07FFFF) },
		{ IN(0xE40000, COINAGE), IN(0xE40002, DSW1), OUT(0xE40006, commandSend, 0), IN(0xE41000, SERVICE), IN(0xE41002, P1), IN(0xE41004, P2) } },
	{ "bloxeedbl", PAGES, VOICES, 64, 0, false, { 0 }, 12000000, 58271, { USUAL_MEMORY(0x01FFFF) },
		{ OUT(0x418000, downWrite, BACK), OUT(0x418008, rightWrite, BACK), OUT(0x418010, downWrite, FRONT), OUT(0x418018, rightBankWrite, FRONT), OUT(0x418020, pagesWrite, BACK),
			OUT(0x418028, pagesWrite, FRONT), IN(0xC40000, P1), IN(0xC40002, P2), IN(0xC41000, SERVICE), IN(0xC41002, DSW2), IN(0xC41004, DSW1) } },
	{ "mwalkbl", LATER, VOICES, 64, 0, false, { 0 }, 12000000, 58271, { USUAL_MEMORY(0x07FFFF) },
		{ IN(0xC40000, COINAGE), IN(0xC40002, DSW1), OUT(0xC40006, commandSend, 0), IN(0xC41000, SERVICE), IN(0xC41002, P1), IN(0xC41004, P2), IN(0xC41006, P3),
			OUT(0xC46600, lampsSet, 1), OUT(0xC46800, banksWrite, 0) } },
};

// Four players on a board for two: the coins' port has their starts too, and as it is read the other three get what was pressed.
static uint16_t padsRead(enum Port port) {
	if (port != JOINED) {
		return board.pads[port - PADS];
	}
	uint32_t const pad[4] = { *hw.port[P1], *hw.port[P2], *hw.port[P3], *hw.port[P4] };
	uint32_t service = *hw.port[SERVICE], buttons = 0xFF;
	for (unsigned i = 0; i < 4; i++) {
		service &= pad[i] & 0x40 ? ~0u : ~(0xFFFFFF00u | 0x10u << i);
		buttons &= ~((!(pad[i] & 0x10) | !(pad[i] & 0x80) ? 1u : 0) << 2 * i | (!(pad[i] & 0x20) | !(pad[i] & 0x80) ? 2u : 0) << 2 * i);
	}
	board.pads[0] = (uint16_t) buttons;
	board.pads[1] = (uint16_t) (pad[1] << 4 | (pad[3] & 15)), board.pads[2] = (uint16_t) (pad[0] << 4 | (pad[2] & 15));
	return (uint16_t) service;
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0xFFFFFE;
	for (const struct Place* p = hw.m->places; p->at; p++) {
		if (p->at == at && p->port >= 0) {
			return p->port < PORTS ? (uint16_t) *hw.port[p->port] : padsRead((enum Port) p->port);
		}
	}
	return 0;
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE, data &= mask;
	for (const struct Place* p = hw.m->places; p->at; p++) {
		if (p->at == at && p->write) {
			p->write(p->which, data, mask);
			return;
		}
	}
}

static void acknowledge(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- The picture ---

// The two small maps as the pages and registers of System 16B's
static const struct S16Video* mapsAsPages(void) {
	static struct S16Video shown;
	unsigned const chosen = board.chosen & 0xFF, front = chosen == 0x12;
	memcpy(shown.tile, board.maps, sizeof(board.maps));
	memcpy(shown.text, board.video.text, 0xE00);       // (what is after the 28 rows isn't for these boards)
	shown.tileBank[0] = 0, shown.tileBank[1] = 1;
	shown.shown = chosen == 0x12 || chosen == 0x21;
	shown.pages[FRONT] = front ? 0x1111 : 0, shown.pages[BACK] = front ? 0 : 0x1111;
	int right[2] = { board.scroll[0][0] + (front ? 190 : 187), board.scroll[1][0] + 187 };
	int down[2] = { board.scroll[0][1] + hw.back, board.scroll[1][1] + hw.front + (front ? 0 : 1) };
	if (hw.four) {
		shown.shown = front;
		right[0] = (board.scroll[0][0] ^ 7) + 3, right[1] = (board.scroll[1][0] ^ 7) + 5;
		down[0] = board.scroll[0][1] + 32, down[1] = board.scroll[1][1] + 32;
	}
	for (unsigned i = 0; i < 2; i++) {
		shown.across[i] = (uint16_t) ((0xC0 - right[i]) & 0x3FF), shown.down[i] = (uint16_t) (down[i] & 0x1FF);
	}
	return &shown;
}

// MAME's way: the objects are over everything.
static void plainLine(const struct S16Video* v, unsigned y, uint16_t* o) {
	uint8_t over[S16_WIDTH];
	const uint16_t* const things = s16Dots(y);
	bool const nothing = hw.m->kind != MAPS && !v->shown;
	for (unsigned x = 0; x < S16_WIDTH; x++) {
		o[x] = nothing && hw.m->kind == PAGES ? 0 : 0xFFFF;
	}
	if (nothing) {
		return;
	} else if (v->shown) {
		s16Layer(v, &hw.graphics, BACK, y, true, o, over);
		s16Layer(v, &hw.graphics, FRONT, y, false, o, over);
		s16Text(v, &hw.graphics, y, 4, o, over);
	}
	for (unsigned x = 0; x < S16_WIDTH; x++) {
		if (things[x] != 0xFFFF) {
			o[x] = (things[x] & 0x3F0) != 0x3F0 ? 0x400 | (things[x] & 0x3FF) : o[x] == 0xFFFF ? o[x] : o[x] + S16_COLORS;
		}
	}
}

static void show(void) {
	static uint16_t picture[S16_WIDTH * S16_HEIGHT];
	uint16_t rows[64], *const table = board.video.text + 0xF80 / 2;
	struct S16Video* const v = &board.video;
	if (hw.m->kind == MAPS) {
		s16CopySprites(v, &hw.graphics, hw.m->order);
	} else if (v->shown) {
		s16Sprites(v, &hw.graphics);
	}
	if (hw.m->kind == LATER && !arcMameLike) {
		s16VideoLatch(v);
	} else if (hw.m->kind == LATER) {                  // (MAME doesn't have these scroll yet)
		rightSet(FRONT, 0), rightSet(BACK, 0);
		v->down[FRONT] = v->down[BACK] = v->pages[FRONT] = v->pages[BACK] = 0;
	}
	const struct S16Video* const from = hw.m->kind == MAPS ? mapsAsPages() : v;
	if (!arcMameLike) {
		s16Lines(from, &hw.graphics, NULL, 0, S16_HEIGHT, picture);
	} else {
		memcpy(rows, table, sizeof(rows));
		memset(table, 0, sizeof(rows));                // no rows with places of their own
		for (unsigned y = 0; y < S16_HEIGHT; y++) {
			plainLine(from, y, picture + y * S16_WIDTH);
		}
		memcpy(table, rows, sizeof(rows));
	}
	s16Show(picture, board.video.color, S16_COLORS);
}

// --- Loading ---

static void clocksSet(void) {
	uint64_t const rests[3] = { board.clock.rest, board.speechClock.rest, board.opnClock.rest };
	arcClockSet(&board.clock, (uint64_t) hw.m->hertz * arcCpuPercent / 100, hw.base);
	arcClockSet(&board.speechClock, UPD7759_CLOCK, hw.base);
	arcClockSet(&board.opnClock, OPN_HERTZ, hw.base);
	board.clock.rest = rests[0] % hw.base, board.speechClock.rest = rests[1] % hw.base, board.opnClock.rest = rests[2] % hw.base;
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	upd7759Loaded(&board.speech);
	board.speechAt = board.speechAt < -10000 || board.speechAt > 10000 ? 0 : board.speechAt;
	board.opnAt = board.opnAt < -100000 || board.opnAt > 100000 ? 0 : board.opnAt;
	if (opn2()) {
		copyOpnLoaded(&board.opn[0]);
		copyOpnLoaded(&board.opn[1]);
		arcStreamLoaded(&opnStream);
	}
	if (speaks()) {
		arcStreamLoaded(&speechStream);
	}
	s16VideoLoaded(&board.video);
	capSoundLoaded();
	soundBankSet();
	board.late &= 1;
}

static void unload(void) {
	free(hw.voices);
	free(hw.graphics.tiles);
	memset(&hw, 0, sizeof(hw));
}

static void areaMap(const struct Area* a, uint8_t* program) {
	void* const to = a->what == ROM_ ? program : a->what == WORK ? (uint8_t*) ram + RAM - OWN : a->what == WIDE ? (void*) ram : a->what == TILES ? board.video.tile
		: a->what == SHOWN ? board.maps : a->what == TEXT ? board.video.text : a->what == OBJECTS ? board.video.sprite : (void*) board.video.color;
	uint32_t const end = a->what == SHADES ? a->from + 2 * S16_COLORS - 1 : a->to;
	arc68kMap(&bus, a->from, end, to, a->what == ROM_ ? NULL : to);
	if (end < a->to) {
		arc68kMap(&bus, end + 1, a->to, board.moreShades, board.moreShades);
	}
}

static uint32_t placeOf(enum Memory what) {
	for (const struct Area* a = hw.m->areas; a->to; a++) {
		if (a->what == what) {
			return a->from;
		}
	}
	return 0;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "P3", "P4", "SERVICE", "DSW1", "DSW2", "COINAGE" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const tiles = arcMemory("tiles"), *const objects = arcMemory("sprites"), *const sound = arcMemory("soundcpu");
	const struct ArcMemory* const voices = arcMemory("oki");
	const char* const init = arcGame.set->init;
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(*machines); i++) {
		hw.m = strcmp(machines[i].name, arcGame.set->machine) ? hw.m : &machines[i];
	}
	bool fine = hw.m && program && program->size > hw.m->areas[0].to && tiles && objects && sound && sound->size >= 0x10000;
	if (fine && hw.m->sound == VOICES) {
		hw.voices = calloc(1, 0x100000);
		fine = hw.voices && voices && voices->size <= 0x100000;
		if (fine) {
			memcpy(hw.voices, voices->data, voices->size);
		}
	}
	hw.graphics.bankShift = 12;
	if (!fine || (hw.m->sound == SPEECH && sound->size <= 0x10000) || !s16Tiles(&hw.graphics, tiles->data, (uint32_t) tiles->size)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	arcWordsToHost(program->data, program->size);
	if (!strcmp(init, "bloxeedbl")) {                  // (its guard, a P8749H, was never dumped; as MAME goes round it)
		uint16_t* const words = (uint16_t*) (void*) program->data;
		words[0x508 / 2] = 0x6100, words[0x50A / 2] = 0x020A;
	}
	arcWordsToHost(objects->data, objects->size);
	hw.graphics.sprites = (const uint16_t*) (const void*) objects->data;
	hw.graphics.spriteBanks = (uint32_t) (objects->size / (hw.m->kind == MAPS ? 0x10000 : 0x20000));
	hw.graphics.spriteWords = S16_SPRITE_WORDS;
	hw.graphics.spriteLeft = -hw.m->across, hw.graphics.spriteTop = -hw.m->down;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.back = !strcmp(init, "passsht") ? 3 : !strcmp(init, "wb3bbl") ? 2 : 0, hw.front = !strcmp(init, "wb3bbl") ? 2 : 0;
	hw.four = !strcmp(hw.m->name, "passsht4b");
	hw.soundProgram = sound->data, hw.soundSize = (uint32_t) sound->size;
	if (!strcmp(init, "bayrouteb2") || !strcmp(init, "tturfbl") || !strcmp(init, "shdancbl")) {
		memcpy(sound->data, sound->data + 0x10000, 0x8000);  // where the Z80 has its program from
	}
	hw.base = hw.m->rate * (TICKS_FRAME / 1000);
	soundWire();
	capSoundWire(&board.sound, &hw.wiring, sound->data, hw.base);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	for (const struct Area* a = hw.m->areas; a->to; a++) {
		areaMap(a, program->data);
	}
	bool const wide = placeOf(WIDE) != 0;
	arcOutput.width = S16_WIDTH, arcOutput.height = S16_HEIGHT;
	arcOutput.frameRate = hw.m->rate / 1000.0;
	arcOutput.soundRate = capSoundRate();
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) ram + RAM - OWN, OWN, wide ? 0xFFC000 : placeOf(WORK) };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.video.tile, 2 * S16_TILE_WORDS, placeOf(TILES) };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.video.text, 2 * S16_TEXT_WORDS, placeOf(TEXT) };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.video.sprite, 2 * S16_SPRITE_WORDS, placeOf(OBJECTS) };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.video.color, 2 * S16_COLORS, placeOf(SHADES) };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.maps, sizeof(board.maps), placeOf(SHOWN) };
	arcWatched[6] = (struct ArcWork) { opn2() ? wideSoundRam + WIDE_SOUND_RAM - CAPSOUND_RAM : board.sound.ram, CAPSOUND_RAM, 0xF800 };
	arcWatched[7] = opn2() ? (struct ArcWork) { wideSoundRam, RAM - OWN, 0xE000 } : (struct ArcWork) { (uint8_t*) ram, RAM - OWN, 0xFF0000 };
	arcStatePart((uint8_t*) ram + (wide ? 0 : RAM - OWN), wide ? RAM : OWN, NULL);
	if (opn2()) {
		arcStatePart(wideSoundRam, WIDE_SOUND_RAM, NULL);
		arcStreamPart(&opnStream);
	}
	if (speaks()) {
		arcStreamPart(&speechStream);
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	// The lines of the objects' ROMs, on the boards that have one each: 255 for none
	static uint8_t const lines[16] = { 0, 255, 255, 255, 255, 255, 255, 3, 255, 255, 255, 2, 255, 1, 0, 255 };
	memset(&board, 0, sizeof(board));
	memset(ram, 0, sizeof(ram));
	memset(wideSoundRam, 0, sizeof(wideSoundRam));
	clocksSet();
	s16VideoPower(&board.video);
	board.video.shown = 1;
	for (unsigned i = 0; i < 16; i++) {
		board.video.spriteBank[i] = hw.m->banked ? lines[i] : (uint8_t) i;
	}
	rightSet(FRONT, -320), rightSet(BACK, -320);
	board.video.down[FRONT] = board.video.down[BACK] = 0x100;
	upd7759Power(&board.speech);
	copyOpnPower(&board.opn[0]);
	copyOpnPower(&board.opn[1]);
	capSoundPower();
	arcStreamSet(&speechStream, (double) UPD7759_CLOCK / SPEECH_STEP, arcOutput.soundRate, 0.48);
	arcStreamSet(&opnStream, (double) OPN_HERTZ / OPN_STEP, arcOutput.soundRate, 0.40 * 2 / 3);  // (a channel's most is 8192 here, and a sixth of the whole on the chip)
	capSoundPairReset(2);
	board.soundBank = hw.m->sound == DATSU || hw.m->sound == OPN2 ? 0xFF : 0;  // (none yet)
	soundBankSet();
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		arc68kIrq(&board.cpu, 4);
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	arcSoundFinish(sums, capSoundFrame(TICKS_FRAME, sums));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard s16copyBoard = { "copies of System 16 and 18", load, unload, power, frame, mode };
