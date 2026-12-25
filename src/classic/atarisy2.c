/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/atarisy2.cpp, atari/atarisy2_v.cpp and atari/atarisy2.h (BSD-3-Clause). */

// Atari's System 2 of 1984 to 1987: a T-11 (a PDP-11 on one chip) for the program, a 6502 with a YM2151, two POKEYs and a TMS5220C for the sounds, the
// coins and the wheels, and a picture of 512 by 384 dots: a playfield of 128 by 64 tiles, a list of objects and a map of letters.
//
// A SLAPSTIC watches the T-11's addresses. The banks that it picks are not of ROM but of what is seen at 2000: the letters and the objects, or one of the
// two halves of the playfield.

#include "atarisy2.h"

#include "../adc0808.h"
#include "../cpu6502.h"
#include "../cput11.h"
#include "../pokey.h"
#include "../slapstic.h"
#include "../tiles.h"
#include "../tms5220.h"
#include "../ym2151.h"
#include "atarimo.h"
#include "turns.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAIN, SOUND, CPUS };
enum { CRYSTAL = 14318181, TICKS = 10000000 };               // the sounds'; and the T-11's cycles in a second, which the board's times are in
enum {
	WIDTH = 512, HEIGHT = 384, LINES = 416, BLANK = LINES - HEIGHT, LINE = 400, FRAME = LINES * LINE, STRIP = 64, SAMPLES = 800,
	COLORS = 0x100, FIELD_WIDE = 128, FIELD_DOTS = 1024, FIELD_LINES = 512, LETTERS_WIDE = 64, LETTER_COLORS = 64, FIELD_COLORS = 128, CATEGORY = 12,
	RAM = 0x800, LETTERS = 0xC00, OBJECTS = 0x400, FIELD = 0x1000,  // words
	KEPT = 0x200, BANK = 0x2000, BANKED = 0x10000, GUARDED = 0x80, GUARDED_PAGES = 2, OBJECT_PAGE = 0x38,
	ASKS = 40960, PATIENCE = 1048576, ADC_TICKS = 16 * ADC0808_CLOCKS, TALKS = 2000, FINE = 12,
	POKEYS = 2, SPEECH_TICKS = 16, SPEECH_FAST_TICKS = 12, FM_CLOCKS = 2, LEVEL = 65536, TURN = 144,
};
enum What { ENABLE, COMMAND, HOLD, ANSWER, READ };           // what one processor does that the other sees
enum Control { CONTROL_DISCS, CONTROL_STICK, CONTROL_SPINNER };

struct Machine {
	const char* name;
	unsigned guard, space;                                   // its SLAPSTIC; and how much of each 128 KiB of banks there is
	bool hasSpeech, turns;                                   // turns: a stick that goes round and round, with two discs behind it
};
static const struct Machine machines[] = {
	{ "paperboy", 105, 0x8000, true, false }, { "_720", 107, 0x20000, true, true }, { "ssprint", 108, 0x10000, false, false },
	{ "csprint", 109, 0x10000, false, false }, { "apb", 110, 0x20000, true, false },
};
// Units of time, of which each processor's cycle has a whole number. MAME's clocks are whole hertz
struct Pace {
	int32_t cycle[CPUS];
};
static const struct Pace paces[2] = { { { CRYSTAL, 8 * TICKS } }, { { CRYSTAL / 8, TICKS } } };

static struct {
	struct ArcT11 main;
	struct Arc6502 sound;
	int64_t at[CPUS], early;                                 // the clocks at their usual pace, and the part of the 6502's cycle that the frame before left
	int64_t asks, dog;                                       // ticks: when the 6502's interrupt comes next, and when the watchdog loses patience
	int64_t fineUntil;                                       // units: the two run side by side until then
	int64_t speechAt, speechFrom;                            // ticks into a clock of the speech chip's at the tick `speechFrom`
	struct Later later;
	struct Slapstic guard;
	struct Adc0808 adc;
	struct Pokey pokey[POKEYS];
	struct PokeySound pokeySound[POKEYS];
	struct Ym2151 fm;
	struct Tms5220 speech;
	uint16_t ram[RAM], letters[LETTERS], objects[OBJECTS], field[2][FIELD], colors[COLORS];
	uint8_t soundRam[0x1000], kept[KEPT];
	uint16_t across, down;                                   // the scroll registers
	int16_t top, topNext;                                    // the line of the playfield that is seen on line 0; and which will be from the next line 0 on
	uint8_t topWaits, tileBank[2], bank[2];
	uint8_t enable, blankAsks, stripAsks, answerAsks, readAsks;
	uint8_t command, commandWaits, answer, answerWaits;
	uint8_t mix, speechIsFast, pin, fmStands;                // pin: what the 6502 last wrote for its chips' reset
	uint8_t late, scan;                                      // scan: which 64 lines begin next
	int16_t stick[2];                                        // where the stick that goes round was last held, and how often it went round
	int32_t rounds;
	uint32_t spinner, middles;                               // the same for a spinner that stands for it, with its place on the discs
	int32_t place;
} board;

static struct {
	const struct Machine* m;
	struct Pace pace;
	int64_t now, stopped;                                    // of what happens; and the T-11's clock when it was told to stop
	int64_t frame;
	const uint8_t *rom, *soundRom;
	const uint32_t *in[2], *stick[4], *wheel[4], *switches[POKEYS], *control, *fakes[3];
	struct ArcTiles tiles, sprites, letters;
	struct PokeyWiring pokey[POKEYS];
	struct SlapsticWiring guard;
	struct AtariMo objects;
	bool isWatched;
	int drawn;
	struct Turns turns;
} hw;
static struct ArcT11Bus bus, pages;                          // pages: the memory that `bus` has where the SLAPSTIC needn't see what is read
static struct Arc6502Bus soundBus;
static struct ArcStream notes, voices[POKEYS], words, made;
static int running = -1;                                     // the processor that does
static const struct Tms5220Wiring speechWiring = { .kind = TI_5220, .isC = true };
#define NEVER INT64_MAX

// --- Time ---

static int64_t paced(int64_t clock) {
	return arcCpuPercent == 100 ? clock : (clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}
static int64_t unitsNow(void) {                              // of the access under way
	if (running == MAIN) {
		return paced(board.main.clock) * hw.pace.cycle[MAIN];
	}
	int64_t const at = running == SOUND ? paced(board.sound.clock - 1) * hw.pace.cycle[SOUND] - board.early : hw.now;
	return at < 0 ? 0 : at;
}
static int64_t ticksOf(int64_t units) {
	return units / hw.pace.cycle[MAIN];
}
static int64_t unitsOf(int64_t ticks) {
	return ticks == NEVER ? NEVER : ticks * hw.pace.cycle[MAIN];
}
static int lineNow(void) {
	return (int) ((ticksOf(unitsNow()) / LINE + HEIGHT) % LINES);
}
static void later(enum What what, uint8_t data) {            // the one that runs stops, so that the other gets there as well
	laterAdd(&board.later, unitsNow(), what, data);
	if (running == MAIN) {
		hw.stopped = board.main.clock, board.main.held = 1;
	} else if (running == SOUND) {
		arc6502Stop();
	}
}
static void linesSet(void) {
	board.main.lines = (uint8_t) (board.blankAsks << 3 | board.stripAsks << 2 | board.answerAsks << 1 | board.readAsks);
}

// --- Picture ---

static const struct AtariMoWiring objectsWiring = {
	.linked = true, .link = { 0, 0, 0, 0x07F8 }, .tile = { 0, 0x07FF }, .tileHigh = { 7 }, .color = { 0, 0, 0, 0x3000 }, .x = { 0, 0, 0xFFC0 },
	.y = { 0x7FC0 }, .height = { 0, 0x3800 }, .flipX = { 0, 0x4000 }, .priority = { 0, 0, 0, 0xC000 }, .beside = { 0, 0x8000 },
};
static uint16_t dots[HEIGHT][WIDTH], moved[HEIGHT * WIDTH];

static void fieldDraw(int y, uint16_t* to) {                 // with each dot's category above its color
	unsigned const row = (unsigned) (y + board.top) & (FIELD_LINES - 1), left = board.across >> 6;
	const uint16_t* const map = board.field[row >> 8] + (row >> 3 & 31) * FIELD_WIDE;
	uint16_t line[WIDTH + 8];
	for (unsigned x = 0; x < WIDTH + 8; x += 8) {
		uint16_t const word = map[((left + x) & (FIELD_DOTS - 1)) >> 3];
		uint32_t const tile = (uint32_t) board.tileBank[word >> 10 & 1] << 10 | (word & 0x3FF);
		const uint8_t* const from = hw.tiles.dots + tile % hw.tiles.count * 64 + (row & 7) * 8;
		uint16_t const base = (uint16_t) ((~word >> 14 & 3) << CATEGORY | (FIELD_COLORS + (word >> 11 & 7) * 16));
		for (unsigned i = 0; i < 8; i++) {
			line[x + i] = (uint16_t) (base + from[i]);
		}
	}
	memcpy(to, line + (left & 7), WIDTH * sizeof(to[0]));
}
static void lettersDraw(int y, uint16_t* to) {
	const uint16_t* const map = board.letters + (unsigned) (y >> 3) * LETTERS_WIDE;
	for (unsigned x = 0; x < WIDTH; x += 8) {
		uint16_t const word = map[x >> 3];
		const uint8_t* const from = hw.letters.dots + (word & 0x3FFu) % hw.letters.count * 64 + (unsigned) (y & 7) * 8;
		uint16_t const base = (uint16_t) (LETTER_COLORS + (word >> 13) * 4);
		for (unsigned i = 0; i < 8; i++) {
			to[x + i] = from[i] ? (uint16_t) (base + from[i]) : to[x + i];
		}
	}
}
static void drawTo(int line) {                               // with it; nothing in the blank
	int const until = line + 1;
	if (line >= HEIGHT || until <= hw.drawn) {
		return;
	}
	struct ArcCanvas c = { moved, WIDTH, HEIGHT, 0, hw.drawn, WIDTH, until };
	struct AtariMoView const view = { .list = board.objects };
	atariMoDraw(&hw.objects, &view, &c);
	for (int y = hw.drawn; y < until; y++) {
		uint16_t* const to = dots[y];
		const uint16_t* const above = moved + y * WIDTH;
		fieldDraw(y, to);
		for (unsigned x = 0; x < WIDTH; x++) {
			// Where the two priorities say so, an object is only seen before the first eight colors of a tile
			if (above[x] != ATARI_NO_OBJECT && !(((above[x] >> ATARI_PRIORITY) + (to[x] >> CATEGORY)) & 2 && to[x] & 8)) {
				to[x] = (above[x] & ATARI_COLOR) ^ 15;
			} else {
				to[x] &= COLORS - 1;
			}
		}
		lettersDraw(y, to);
	}
	hw.drawn = until;
}
static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	static const uint8_t parts[16] = { 0, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 14, 15, 15 };
	uint32_t colors[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.colors[i];
		unsigned const level = c & 15 ? 115 + (c & 1) * 9 + (c >> 1 & 1) * 17 + (c >> 2 & 1) * 37 + (c >> 3 & 1) * 78 : 0;
		colors[i] = (parts[c >> 12] * level >> 4) << 16 | (parts[c >> 8 & 15] * level >> 4) << 8 | parts[c >> 4 & 15] * level >> 4;
	}
	for (unsigned y = 0, i = 0; y < HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x++, i++) {
			arcPicture[i] = colors[dots[y][x]];
		}
	}
}

static void acrossWrite(uint16_t data) {
	if (data != board.across) {
		drawTo(lineNow());
	}
	board.across = data, board.tileBank[0] = data & 15;
}
static void downWrite(uint16_t data) {
	int const line = lineNow();
	if (data != board.down) {
		drawTo(line);
	}
	if (data & 0x10) {
		board.topNext = (int16_t) (data >> 6), board.topWaits = 1;
	} else {
		board.top = (int16_t) ((data >> 6) - line);
	}
	board.down = data, board.tileBank[1] = data & 15;
}

// --- The T-11's memory ---

static void pagesShow(void) {
	hw.isWatched = slapsticListens(&board.guard, &hw.guard);
	if (hw.isWatched) {
		memset(bus.read, 0, sizeof(bus.read)), memset(bus.write, 0, sizeof(bus.write));
	} else {
		memcpy(bus.read, pages.read, sizeof(bus.read)), memcpy(bus.write, pages.write, sizeof(bus.write));
		memset(bus.read + GUARDED, 0, GUARDED_PAGES * sizeof(bus.read[0]));
	}
}
static void viewSet(void) {
	unsigned const bank = board.guard.bank;
	if (bank == 1) {
		arcT11Map(&pages, 0x2000, 0x3FFF, NULL, NULL);
	} else if (bank) {
		arcT11Map(&pages, 0x2000, 0x3FFF, board.field[bank - 2], board.field[bank - 2]);
	} else {
		arcT11Map(&pages, 0x2000, 0x37FF, board.letters, board.letters);
		arcT11Map(&pages, 0x3800, 0x3FFF, board.objects, board.objects);
		pages.write[OBJECT_PAGE] = NULL;                     // (one word there changes what is seen from this line on)
	}
	pagesShow();
}
static void banksSet(void) {
	for (unsigned n = 0; n < 2; n++) {
		unsigned const at = board.bank[n] * BANK;
		arcT11Map(&pages, (uint16_t) (0x4000 + n * BANK), (uint16_t) (0x4000 + n * BANK + BANK - 1),
			hw.rom + BANKED + (at & ~0x1FFFFu) + (at & (hw.m->space - 1)), NULL);
	}
	pagesShow();
}

static uint16_t boardRead(uint16_t at) {
	switch (at >> 7) {
	case 0x1400 >> 7: return 0xFF00 | adc0808Read(&board.adc);
	case 0x1800 >> 7: case 0x1880 >> 7: case 0x1900 >> 7: case 0x1980 >> 7: case 0x1A00 >> 7: case 0x1A80 >> 7: case 0x1B00 >> 7: case 0x1B80 >> 7:
		return (uint16_t) ((*hw.in[0] & ~0x30u) | board.answerWaits << 4 | board.commandWaits << 5);
	case 0x1C00 >> 7: case 0x1C80 >> 7: case 0x1D00 >> 7: case 0x1D80 >> 7: case 0x1E00 >> 7: case 0x1E80 >> 7: case 0x1F00 >> 7: case 0x1F80 >> 7:
		board.answerAsks = board.answerWaits = 0;
		linesSet();
		return 0xFF00 | board.answer;
	default: return 0xFFFF;
	}
}
static void boardWrite(uint16_t at, uint16_t data, uint16_t mask) {
	bool const isLow = mask & 0xFF;                          // (most of the registers are on this half of the bus only)
	switch (at >> 7) {
	case 0x1400 >> 7: {
		unsigned const n = (data >> 10 & 63) ^ 3;
		board.bank[at >> 1 & 1] = (uint8_t) ((n & 0x30) | (n & 3) << 2 | (n >> 2 & 3));
		banksSet();
		break;
	}
	case 0x1480 >> 7:
		if (isLow) {
			adc0808Start(&board.adc, at >> 1 & 7, ticksOf(unitsNow()), ADC_TICKS);
			hw.stopped = board.main.clock, board.main.held = 1;  // (so that its end is seen)
		}
		break;
	case 0x1580 >> 7:
		if (isLow && (at >> 5 & 3) == 1) {
			later(HOLD, (uint8_t) data);
		} else if (isLow) {
			*(at >> 5 & 3 ? at >> 5 & 1 ? &board.blankAsks : &board.stripAsks : &board.readAsks) = 0;
			linesSet();
		}
		break;
	case 0x1600 >> 7:
		if (isLow) {
			later(ENABLE, (uint8_t) data);
		}
		break;
	case 0x1680 >> 7:
		if (isLow) {
			later(COMMAND, (uint8_t) data);
		}
		break;
	case 0x1700 >> 7: acrossWrite((uint16_t) ((board.across & ~mask) | (data & mask))); break;
	case 0x1780 >> 7: downWrite((uint16_t) ((board.down & ~mask) | (data & mask))); break;
	case 0x1800 >> 7: case 0x1880 >> 7: case 0x1900 >> 7: case 0x1980 >> 7: case 0x1A00 >> 7: case 0x1A80 >> 7: case 0x1B00 >> 7: case 0x1B80 >> 7:
		if (isLow) {
			board.dog = ticksOf(unitsNow()) + PATIENCE;
		}
		break;
	default: break;
	}
}

static void guardSees(uint16_t at) {
	uint8_t const bank = board.guard.bank;
	slapsticSee(&board.guard, &hw.guard, at);
	if (board.guard.bank != bank) {
		viewSet();
	} else if (slapsticListens(&board.guard, &hw.guard) != hw.isWatched) {
		pagesShow();
	}
}
static uint16_t mainRead(uint16_t at, uint16_t mask) {
	(void) mask;
	const uint8_t* const page = pages.read[at >> 8];
	uint16_t data;
	if (page) {
		memcpy(&data, page + (at & 0xFE), 2);
	} else {
		data = boardRead(at);
	}
	guardSees(at);
	return data;
}
static void mainWrite(uint16_t at, uint16_t data, uint16_t mask) {
	uint8_t* const page = pages.write[at >> 8];
	guardSees(at);
	if (page) {
		uint16_t is;
		memcpy(&is, page + (at & 0xFE), 2);
		is = (uint16_t) ((is & ~mask) | (data & mask));
		memcpy(page + (at & 0xFE), &is, 2);
	} else if (at >= 0x3800 && at < 0x3900 && !board.guard.bank) {
		if (at == 0x3806) {
			drawTo(lineNow());
		}
		uint16_t* const to = &board.objects[at >> 1 & 0x7F];
		*to = (uint16_t) ((*to & ~mask) | (data & mask));
	} else {
		boardWrite(at, data & mask, mask);
	}
}

// --- Sound ---

static int64_t soundCycles(int64_t units) {
	return (units + board.early) / hw.pace.cycle[SOUND];
}
static int32_t share(bool first, bool second, bool third) {  // what three resistors to ground leave of a sound: of 100, 47 and 22 kilohms, behind 50
	return (int32_t) (LEVEL * 103400ll / (103400 + first * 51700 + second * 110000 + third * 235000));
}
static void pass(struct ArcStream* to, int32_t level, bool left, bool right) {
	for (uint32_t i = 0; i < made.count; i++) {
		arcStreamAdd(to, left ? (int32_t) ((int64_t) made.left[i] * level / LEVEL) : 0, right ? (int32_t) ((int64_t) made.right[i] * level / LEVEL) : 0);
	}
	made.count = 0;
}
static void notesTo(int64_t units) {
	ym2151To(&board.fm, (units + board.early) * FM_CLOCKS / hw.pace.cycle[SOUND], &made);
	pass(&notes, share(~board.mix & 1, ~board.mix & 2, ~board.mix & 4), true, true);
}
static void voicesTo(int64_t units) {
	for (unsigned n = 0; n < POKEYS; n++) {
		pokeyTo(&board.pokey[n], &board.pokeySound[n], &hw.pokey[n], soundCycles(units), &made);
		pass(&voices[n], share(false, ~board.mix & 8, ~board.mix & 16), !n, n);
	}
}
static int speechTicks(void) {
	return board.speechIsFast ? SPEECH_FAST_TICKS : SPEECH_TICKS;
}
static int64_t speechClocks(int64_t units) {
	return (board.speechAt + ticksOf(units) - board.speechFrom) / speechTicks();
}
static void wordsTo(int64_t units) {
	if (hw.m->hasSpeech) {
		tms5220To(&board.speech, &speechWiring, speechClocks(units), &made);
		pass(&words, share(~board.mix & 32, ~board.mix & 64, ~board.mix & 128), true, true);
	}
}
static void mixWrite(int64_t units, uint8_t data) {
	notesTo(units), voicesTo(units), wordsTo(units);
	board.mix = data;
}
static void speechRate(void) {
	arcStreamRate(&words, (double) TICKS / speechTicks() / TMS5220_CLOCKS, arcOutput.soundRate);
}
static void lampsWrite(int64_t units, uint8_t data) {        // two lamps, and the speech chip's clock
	if (hw.m->hasSpeech && (data >> 5 & 1) != board.speechIsFast) {
		wordsTo(units);
		int64_t const own = speechClocks(units);
		board.speechIsFast = data >> 5 & 1;
		board.speechAt = own * speechTicks(), board.speechFrom = ticksOf(units);
		speechRate();
	}
}
static void speechReset(void) {
	int64_t const at = board.speech.at;
	uint8_t const strobes = board.speech.strobes;
	tms5220Power(&board.speech);
	board.speech.at = at, board.speech.strobes = strobes, board.speech.strobed = 1;
}
static void pinWrite(int64_t units, uint8_t data) {
	if ((data & 1) == board.pin) {
		return;
	}
	board.pin = data & 1;
	if (board.fmStands == board.pin) {
		notesTo(units);
		board.fmStands = !board.pin;
		if (board.pin) {
			ym2151Reset(&board.fm);
		}
	}
	if (board.pin) {
		if (hw.m->hasSpeech) {
			wordsTo(units);
			speechReset();
		}
		mixWrite(units, 0);
	}
}

// --- The 6502's memory ---

// The stick that goes round has two discs behind it: one of 72 teeth, of which each edge counts, and one of two that says where its middle is
static int stepsOf(int x, int y) {                           // in 144ths of a turn from straight ahead, towards x
	static const uint32_t sines[TURN / 4 + 1] = {
		0, 2859, 5712, 8554, 11380, 14185, 16962, 19707, 22415, 25080, 27697, 30261, 32768, 35212, 37590, 39896, 42126, 44275, 46341, 48318, 50203, 51993,
		53684, 55273, 56756, 58131, 59396, 60547, 61584, 62503, 63303, 63983, 64540, 64975, 65287, 65474, 65536,
	};
	uint32_t const wide = (uint32_t) abs(x), high = (uint32_t) abs(y);
	int n = 0;
	if (y >= 0) {
		while (n < TURN / 4 && wide * sines[TURN / 4 - n - 1] >= high * sines[n + 1]) {
			n++;
		}
	} else {                                                 // (towards zero as well, that is up to straight ahead)
		while (n < TURN / 4 && wide * sines[TURN / 4 - n] > high * sines[n]) {
			n++;
		}
		n = TURN / 2 - n;
	}
	return x < 0 ? -n : n;
}
static uint8_t stickRead(unsigned which) {
	int x = (int) *hw.fakes[0] - 128, y = (int) *hw.fakes[1] - 128;
	if (abs(x) <= 32 && abs(y) <= 32) {
		x = board.stick[0], y = board.stick[1];
	}
	bool const wasLeft = board.stick[0] < 0 && board.stick[1] < 0, wasRight = board.stick[0] >= 0 && board.stick[1] < 0;
	board.rounds += (wasRight && x < 0 && y < 0) - (wasLeft && x >= 0 && y < 0);
	board.stick[0] = (int16_t) x, board.stick[1] = (int16_t) y;
	int const steps = stepsOf(x, y);
	if (!which) {                                            // straight ahead, or two steps to either side
		return y > 0 && (uint32_t) abs(x) * 65287 <= (uint32_t) y * 5712 ? 0xFF : 0;
	}
	return (uint8_t) (board.rounds * TURN + steps);
}
static uint8_t spinnerRead(unsigned which) {
	uint32_t const is = *hw.fakes[2] & 0xFFFF, was = board.spinner;
	int way = (int16_t) (is - was);
	if (arcMameLike) {                                       // (which slips where the count begins anew)
		way = was > 0xC000 && is < 0x3FF ? (int) (is - was + 0x10000) : is > 0xC000 && was < 0x3FF ? (int) (was + is) - 0x10000 : (int) (is - was);
	}
	board.spinner = is;
	for (int const step = way < 0 ? -1 : 1; way; way -= step) {
		board.place += step;
		if (board.place < 0 || board.place >= TURN) {
			board.place = board.place < 0 ? TURN - 1 : 0;
		} else if (board.place == 2 || board.place == 3 || board.place == TURN - 3 || board.place == TURN - 2) {
			board.middles += (uint32_t) step;
		}
	}
	return (uint8_t) (which ? is : board.middles);
}
static uint8_t wheelRead(unsigned which) {
	unsigned const control = *hw.control & 3;
	if (which > 1 || !hw.m->turns || control == CONTROL_DISCS) {
		return (uint8_t) *hw.wheel[which];
	}
	return control == CONTROL_STICK ? stickRead(which) : control == CONTROL_SPINNER ? spinnerRead(which) : 0xFF;
}

static uint8_t soundRead(uint16_t at) {
	if (!(at & 0x0800)) {
		return board.kept[at & (KEPT - 1)];
	}
	int64_t const now = unitsNow();
	switch (at >> 4 & 7) {
	case 0: case 3: {
		unsigned const n = at >> 5 & 1;
		voicesTo(now);
		return pokeyBoardRead(&board.pokey[n], &hw.pokey[n], at & 15);
	}
	case 1: return wheelRead(at & 3);
	case 4: {
		uint8_t data = (uint8_t) ((*hw.in[1] & 0xEC) | board.commandWaits | board.answerWaits << 1 | (*hw.in[0] & 0x8000 ? 0x10 : 0));
		if (hw.m->hasSpeech) {
			wordsTo(now);
			data = (uint8_t) ((data & ~4) | (tms5220Ready(&board.speech) ? 0 : 4));
		}
		return data;
	}
	case 5:
		notesTo(now);
		return ym2151Read(&board.fm, at & 1, (now + board.early) * FM_CLOCKS / hw.pace.cycle[SOUND]);
	case 6:
		board.commandWaits = 0;
		later(READ, 0);
		return board.command;
	default: return 0;
	}
}
static void soundWrite(uint16_t at, uint8_t data) {
	if (!(at & 0x0800)) {
		board.kept[at & (KEPT - 1)] = data;
		return;
	}
	int64_t const now = unitsNow();
	switch (at >> 4 & 7) {
	case 0: case 3: {
		unsigned const n = at >> 5 & 1;
		voicesTo(now);
		pokeyBoardWrite(&board.pokey[n], &hw.pokey[n], at & 15, data);
		break;
	}
	case 5:
		if (!board.fmStands) {
			notesTo(now);
			ym2151Write(&board.fm, at & 1, data);
		}
		break;
	case 7:
		switch (at >> 1 & 7) {
		case 0: case 1:
			if (hw.m->hasSpeech) {
				wordsTo(now);
				if (at & 2) {
					tms5220Strobes(&board.speech, (uint8_t) (TMS5220_RS | (at & 1 ? 0 : TMS5220_WS)));
				} else {
					tms5220Write(&board.speech, &speechWiring, data);
				}
			}
			break;
		case 2: later(ANSWER, data); break;
		case 4: board.sound.cpu.irq = 0; break;
		case 5: mixWrite(now, data); break;
		case 6: lampsWrite(now, data); break;
		case 7: pinWrite(now, data); break;
		default: break;                                      // the coin counters
		}
		break;
	default: break;
	}
}

// --- The board ---

static void runMain(int64_t until) {
	running = MAIN;
	arcT11Run(&board.main, &bus, (until * arcCpuPercent + 99) / 100);
	if (board.main.held) {
		board.main.held = 0, board.main.clock = hw.stopped;
	}
	board.at[MAIN] = paced(board.main.clock);
	running = -1;
}
static void runSound(int64_t until) {
	running = SOUND;
	arc6502Run(&board.sound, &soundBus, (until * arcCpuPercent + 99) / 100);
	board.at[SOUND] = paced(board.sound.clock);
	running = -1;
}

static int64_t stripTime(void) {                             // the lines 384 (the blank's first), 0, 64 ... 320
	return !board.scan ? 0 : board.scan > HEIGHT / STRIP ? NEVER : (BLANK + (board.scan - 1) * STRIP) * LINE;
}
static int64_t next(void) {
	int64_t first = stripTime();
	first = board.asks < first ? board.asks : first;
	first = board.dog < first ? board.dog : first;
	first = board.adc.busy && board.adc.done < first ? board.adc.done : first;
	int64_t const units = unitsOf(first), then = laterNext(&board.later);
	return then < units ? then : units;
}

static void hold(bool held) {
	if (board.sound.held && !held) {
		arc6502Reset(&board.sound, &soundBus);
		board.sound.cpu.irq = 0, board.sound.cpu.nmi = false;
		board.asks = arcMameLike ? ticksOf(hw.now) + ASKS : board.asks;  // (MAME counts its time anew from there)
	}
	board.sound.held = held;
	pinWrite(hw.now, 0);
	lampsWrite(hw.now, 0);
}
static void reset(void) {
	arcT11Reset(&board.main);
	slapsticReset(&board.guard, &hw.guard);
	viewSet();
	board.enable = 0;
	hold(true);
	int64_t const now = ticksOf(hw.now);
	board.asks = now + ASKS, board.dog = now + PATIENCE;
}

static void did(const struct LaterOne* one) {
	switch (one->what) {
	case ENABLE: board.enable = one->data; break;
	case COMMAND:
		board.command = one->data;
		if (!board.commandWaits) {
			board.commandWaits = 1;
			board.fineUntil = one->at + unitsOf(TALKS);
			if (!board.sound.held) {
				board.sound.cpu.nmi = true;
				arc6502Seen(&board.sound);
			}
		}
		break;
	case HOLD: hold(one->data & 1); break;
	case ANSWER:
		board.answer = one->data, board.answerWaits = 1;
		board.answerAsks = board.enable >> 1 & 1;
		linesSet();
		break;
	default:
		board.readAsks = board.enable & 1;
		linesSet();
		break;
	}
}
static void strip(void) {
	unsigned const n = board.scan++;
	board.stripAsks = board.enable >> 2 & 1;
	linesSet();
	if (n == 1 && board.topWaits) {
		board.top = board.topNext, board.topWaits = 0;
	}
	if (n > 1) {                                             // (the objects are looked at anew every 64 lines)
		drawTo((int) (n - 1) * STRIP - 1);
	}
}
static void happen(int64_t now) {
	struct LaterOne one;
	hw.now = now;
	for (int64_t at = next(); at <= now; at = next()) {
		if (laterTake(&board.later, at, &one)) {
			did(&one);
		} else if (unitsOf(stripTime()) == at) {
			strip();
		} else if (board.adc.busy && unitsOf(board.adc.done) == at) {
			adc0808Done(&board.adc, board.adc.input < 4 ? (uint8_t) *hw.stick[board.adc.input] : 0xFF);
		} else if (unitsOf(board.dog) == at) {
			reset();
		} else {
			board.asks += ASKS;
			if (!board.sound.held) {
				board.sound.cpu.irq = 1;
				arc6502Seen(&board.sound);
			}
		}
	}
	hw.now = 0;
}

static uint8_t switches0(void) {
	return (uint8_t) *hw.switches[0];
}
static uint8_t switches1(void) {
	return (uint8_t) *hw.switches[1];
}

static void stateLoaded(void) {
	arcT11Loaded(&board.main);
	board.main.held = board.main.vectored = 0, board.main.event = NEVER;
	arc6502Loaded(&board.sound);
	board.sound.event = NEVER;
	board.early = board.early < 0 || board.early >= hw.pace.cycle[SOUND] ? 0 : board.early;
	board.at[MAIN] = paced(board.main.clock), board.at[SOUND] = paced(board.sound.clock);
	laterLoaded(&board.later);
	slapsticLoaded(&board.guard);
	for (unsigned n = 0; n < POKEYS; n++) {
		pokeyBoardLoaded(&board.pokey[n], &board.pokeySound[n]);
		board.bank[n] &= 63, board.tileBank[n] &= 15;
	}
	ym2151Loaded(&board.fm);
	tms5220Loaded(&board.speech, &speechWiring);
	board.speechIsFast &= 1, board.pin &= 1, board.fmStands &= 1;
	board.speechFrom = 0, board.speechAt = board.speechAt < 0 || board.speechAt >= speechTicks() ? 0 : board.speechAt;
	speechRate();
	board.commandWaits &= 1, board.answerWaits &= 1, board.topWaits &= 1, board.late &= 1, board.scan = 0;
	board.blankAsks &= 1, board.stripAsks &= 1, board.answerAsks &= 1, board.readAsks &= 1;
	board.asks = board.asks < 0 || board.asks > ASKS ? 0 : board.asks;
	board.dog = board.dog < 0 || board.dog > PATIENCE + FRAME ? PATIENCE : board.dog;
	board.place = board.place < 0 || board.place >= TURN ? 0 : board.place;
	linesSet();
	banksSet();
	viewSet();
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.sprites), arcTilesFree(&hw.letters);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(struct ArcTiles* t, const char* tag, unsigned width, unsigned planes) {  // four dots of two planes in each byte
	const struct ArcMemory* const from = arcMemory(tag);
	if (!from) {
		return false;
	}
	uint32_t const bytes = width * width / 4, half = planes == 4 ? (uint32_t) from->size / 2 : 0;
	struct ArcLayout l = { .width = (uint8_t) width, .height = (uint8_t) width, .planes = (uint8_t) planes, .step = bytes * 8,
		.count = (uint32_t) from->size / (planes / 2) / bytes, .plane = { 0, 4, half * 8, half * 8 + 4 } };
	for (unsigned i = 0; i < width; i++) {
		l.x[i] = i / 4 * 8 + i % 4, l.y[i] = i * width * 2;
	}
	return l.count && arcTilesLoad(t, from, &l);
}

static bool load(char* problem, size_t size) {
	static const char* const names[] = { "ADC0", "ADC1", "ADC2", "ADC3", "LETA0", "LETA1", "LETA2", "LETA3" };
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.m = !strcmp(machines[i].name, arcGame.set->machine) ? &machines[i] : hw.m;
	}
	const struct ArcMemory *const rom = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const kept = arcMemory("eeprom");
	if (!hw.m || !rom || rom->size < 0x90000 || !sound || sound->size < 0x10000) {
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	}
	if (!tilesLoad(&hw.tiles, "tiles", 8, 4) || !tilesLoad(&hw.sprites, "sprites", 16, 4) || !tilesLoad(&hw.letters, "chars", 8, 2)) {
		unload();
		snprintf(problem, size, "its pictures aren't there");
		return false;
	}
	for (size_t i = 0; i < (size_t) hw.sprites.count * 256; i++) {
		hw.sprites.dots[i] ^= 15;                            // (the last of a sprite's colors is clear, not the first: turned over here, and back when it is drawn)
	}
	hw.rom = rom->data, hw.soundRom = sound->data;
	hw.in[0] = arcPort("IN0"), hw.in[1] = arcPort("IN1");
	for (unsigned i = 0; i < 4; i++) {
		hw.stick[i] = arcPort(names[i]), hw.wheel[i] = arcPort(names[i + 4]);
	}
	hw.switches[0] = arcPort("DSW0"), hw.switches[1] = arcPort("DSW1");
	hw.control = arcPort("SELECT"), hw.fakes[0] = arcPort("FAKE_JOY_X"), hw.fakes[1] = arcPort("FAKE_JOY_Y"), hw.fakes[2] = arcPort("FAKE_SPINNER");
	hw.guard = (struct SlapsticWiring) { .chip = hw.m->guard, .start = 0x8000, .end = 0x81FF, .isWide = true };
	atariMoLoad(&hw.objects, &objectsWiring, &hw.sprites);
	for (unsigned n = 0; n < POKEYS; n++) {
		pokeyWire(&hw.pokey[n], POKEY_LINEAR, 0, 0, 0, CRYSTAL / 8.0);
		hw.pokey[n].all = n ? switches1 : switches0, hw.pokey[n].coupled = true;
	}

	memset(&bus, 0, sizeof(bus)), memset(&pages, 0, sizeof(pages));
	bus.readOther = mainRead, bus.writeOther = mainWrite;
	arcT11Map(&pages, 0x0000, 0x0FFF, board.ram, board.ram);
	arcT11Map(&pages, 0x1000, 0x11FF, board.colors, board.colors);
	arcT11Map(&pages, 0x1200, 0x13FF, board.colors, board.colors);
	arcT11Map(&pages, 0x8000, 0xFFFF, hw.rom + 0x8000, NULL);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.kind = ARC_6502;
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite;
	arc6502Map(&soundBus, 0x0000, 0x0FFF, board.soundRam, board.soundRam);
	arc6502Map(&soundBus, 0x2000, 0x2FFF, board.soundRam, board.soundRam);
	arc6502Map(&soundBus, 0x4000, 0xFFFF, hw.soundRom + 0x4000, NULL);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.frameRate = (double) TICKS / FRAME;
	arcOutput.soundRate = arcOutput.frameRate * SAMPLES;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), 0 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.letters, sizeof(board.letters), 0x2000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.objects, sizeof(board.objects), 0x3800 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.field[0], sizeof(board.field[0]), 0x2000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.field[1], sizeof(board.field[1]), 0x2000 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.colors, sizeof(board.colors), 0x1000 };
	arcWatched[6] = (struct ArcWork) { board.soundRam, sizeof(board.soundRam), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes), arcStreamPart(&voices[0]), arcStreamPart(&voices[1]), arcStreamPart(&words);
	memset(board.kept, 0xFF, sizeof(board.kept));
	if (kept && kept->size >= KEPT) {
		memcpy(board.kept, kept->data, KEPT);
	}
	arcKept.data = board.kept, arcKept.size = KEPT;
	return true;
}

static void power(void) {
	uint8_t kept[KEPT];
	memcpy(kept, board.kept, KEPT);
	memset(&board, 0, sizeof(board));
	memcpy(board.kept, kept, KEPT);
	hw.pace = paces[arcMameLike];
	hw.frame = unitsOf(FRAME), hw.now = 0, hw.drawn = 0;
	arcT11Power(&board.main, 0x36FF);
	arc6502Power(&board.sound, &soundBus);
	board.sound.event = NEVER, board.sound.held = 1;
	double const rate = arcOutput.soundRate;
	arcStreamSet(&notes, CRYSTAL / 4.0 / YM2151_SAMPLE, rate, 0.60);
	arcStreamSet(&words, (double) TICKS / SPEECH_TICKS / TMS5220_CLOCKS, rate, 0.75);
	for (unsigned n = 0; n < POKEYS; n++) {
		arcStreamSet(&voices[n], CRYSTAL / 8.0 / POKEY_SAMPLE, rate, 1.35 * 32768 / POKEY_FULL);
		pokeyPower(&board.pokey[n], &board.pokeySound[n]);
	}
	ym2151Power(&board.fm);
	tms5220Power(&board.speech);
	tms5220Strobes(&board.speech, TMS5220_RS | TMS5220_WS);
	board.stick[0] = 1;                                      // (to the right)
	board.mix = 0xFF;
	reset();
	banksSet();
	board.late = arcMameLike;
}

static void frame(void) {
	if (!board.late) {                                       // line 384: the blank's interrupt, and one of those of every 64 lines
		board.blankAsks = board.enable >> 3 & 1;
		linesSet();
	}
	board.scan = board.late;
	hw.turns = (struct Turns) { .cpus = { { runMain, &board.at[MAIN], hw.pace.cycle[MAIN], NULL, 0 },
		{ runSound, &board.at[SOUND], hw.pace.cycle[SOUND], &board.sound.held, (int32_t) board.early } },
		.count = CPUS, .longest = unitsOf(TICKS / 60), .fine = unitsOf(FINE), .fineUntil = &board.fineUntil, .next = next, .happen = happen };
	turnsRun(&hw.turns, 0, hw.frame);
	drawTo(HEIGHT - 1);
	hw.drawn = 0;
	show();

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	notesTo(hw.frame), voicesTo(hw.frame), wordsTo(hw.frame);
	arcStreamMix(&notes, sums, SAMPLES);
	arcStreamMix(&voices[0], sums, SAMPLES), arcStreamMix(&voices[1], sums, SAMPLES);
	if (hw.m->hasSpeech) {
		arcStreamMix(&words, sums, SAMPLES);
		int64_t const ticks = board.speechAt + FRAME - board.speechFrom, clocks = ticks / speechTicks();
		tms5220Frame(&board.speech, clocks);
		board.speechAt = ticks - clocks * speechTicks(), board.speechFrom = 0;
	}
	arcSoundFinish(sums, SAMPLES);

	int64_t const cycles = soundCycles(hw.frame);
	board.early = (hw.frame + board.early) % hw.pace.cycle[SOUND];
	ym2151Frame(&board.fm, cycles * FM_CLOCKS);
	pokeyBoardFrame(&board.pokeySound[0], cycles), pokeyBoardFrame(&board.pokeySound[1], cycles);
	arc6502Frame(&board.sound, cycles * arcCpuPercent / 100);
	arcT11Frame(&board.main, (int64_t) FRAME * arcCpuPercent / 100);
	board.at[MAIN] = paced(board.main.clock), board.at[SOUND] = paced(board.sound.clock);
	laterFrame(&board.later, hw.frame);
	board.asks -= FRAME, board.dog -= FRAME, board.adc.done -= board.adc.busy ? FRAME : 0;
	board.fineUntil = board.fineUntil > hw.frame ? board.fineUntil - hw.frame : 0;
	board.late = 0, board.scan = 0;
}

static void mode(void) {
}

const struct ArcBoard atarisy2Board = { "ATARISY2", load, unload, power, frame, mode };
