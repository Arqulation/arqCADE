/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/atarisy1.cpp and atarisy1_v.cpp (BSD-3-Clause). */

// Atari's System 1 of 1984, one board for many cartridges: a 68010 whose program is partly behind a SLAPSTIC, and the sound's 6502 (atarijsa.h). Two
// PROMs in a cartridge say for each group of 256 tiles which ROMs they are in, how many planes they have (four to six) and their colors. Later cartridges
// can have an interrupt at a line that an entry in the objects' list names.

#include "atarigen.h"
#include "../adc0808.h"

#include <stdlib.h>
#include <string.h>

enum { WIDTH = 336, HEIGHT = 240, PROGRAM = 0x80000, GUARDED = 0x80000, BANK = 0x2000, WORK = 0x1000, PALETTE = 0x400 };
enum { MAP = 0, OBJECTS = 0x1000, LETTERS = 0x1800, VIDEO = 0x2000, LIST = 0x100 };  // words of the memory at A00000; and of one of the eight lists there
enum { COLUMNS = 64, ROWS = 64, LETTER_ROWS = 32, SCROLLS = 0x1FF };
enum { GROUP = 0x100, SOME = 0x1000, TILE_BANK = 0x80000, PLANE = 0x10000, TILE_BANKS = 7, MOST_PLANES = 6 };  // tiles of a group, and of a bank's
enum { ADC_CLOCK = 8, ADC_FIRST = 2, NO_STICK = 0xFF, TIMER = 0xFFFF, NO_LINE = -1 };

enum Balls { NO_BALL, TWO_BALLS, WHEEL };
static const struct Kind {
	const char* name;
	uint8_t chip;                              // the SLAPSTIC's number
	enum Balls balls;
	bool hasAdc, hasTimers;                    // for sticks, and for interrupts at lines
	bool isDigital;                            // its sticks only have switches
	uint8_t stick[8];                          // the ports at the converter's inputs, from 1 on
} kinds[] = {
	{ .name = "marble", .chip = 103, .balls = TWO_BALLS },
	{ .name = "peterpak", .chip = 107, .hasAdc = true, .isDigital = true },
	{ .name = "indytemp", .chip = 105, .hasAdc = true, .isDigital = true },
	{ .name = "roadrunn", .chip = 108, .hasAdc = true, .hasTimers = true, .stick = { [6] = 1, [7] = 2 } },
	{ .name = "roadb109", .chip = 109, .balls = WHEEL, .hasAdc = true, .hasTimers = true, .stick = { [2] = 2 } },
	{ .name = "roadb110", .chip = 110, .balls = WHEEL, .hasAdc = true, .hasTimers = true, .stick = { [2] = 2 } },
	{ .name = "reliefs1", .hasAdc = true, .hasTimers = true, .stick = { [4] = 1, [5] = 2, [6] = 3, [7] = 4 } },
};

static struct {
	struct Adc0808 adc;
	int64_t adcBegins;                         // when it takes up what it was told to do
	int64_t timerAt, timerEnds;                // the next interrupt at a line, and the end of the one there is
	int32_t timerLine;
	uint16_t x, y, yNext;                      // the map's scroll: down, from where the picture is; and from the next picture's top on
	uint16_t priorities;                       // which of the map's first eight colors stand before objects
	uint8_t select;                            // the objects' list, the map's half of its PROMs, and whether the sound runs
	uint8_t adcAsks, timerAsks, spare;
	uint8_t balls[2][2];
	uint8_t spares[2];
} board;
static struct Group {                         // what the PROMs say of one
	uint16_t bank, first, colors;              // where its tiles are in `tiles`
} groups[2][256];                              // of the map's and the objects'
static struct {
	const struct Kind* kind;
	uint16_t rom[(PROGRAM + 4 * BANK) / 2];
	struct ArcTiles tiles, letters;
	struct AtariMo objects;
	struct AtariGuard guard;
	const uint32_t *in, *stick[4];
} hw;

// --- Sticks ---

static int64_t adcClocks(unsigned clocks) {
	return (int64_t) clocks * ADC_CLOCK * atariPace()->main;
}
static bool converts(void) {
	return board.adc.busy && !board.adcBegins;
}
static void adcAsksSet(void) {
	atariAsk(0, 2, board.adcAsks && !converts());
}
static void adcStart(uint32_t at) {
	int64_t const now = atariNow();
	bool const was = converts();
	adc0808Start(&board.adc, at >> 1 & 7, now, adcClocks(ADC0808_CLOCKS));
	board.adcBegins = was ? 0 : now + adcClocks(ADC_FIRST);
	board.adcAsks = !(at & 0x10);
	adcAsksSet();
	atariStop();
}
static uint8_t adcLevel(void) {
	unsigned const input = board.adc.input;
	if (hw.kind->isDigital) {
		return input > 3 ? 0xFF : *hw.stick[0] >> (7 - input) & 1 ? 0xF0 : 0;
	}
	return hw.kind->stick[input] ? (uint8_t) *hw.stick[hw.kind->stick[input] - 1] : 0xFF;
}

static uint16_t ballRead(uint32_t at) {        // (a ball stands turned by an eighth: its wheels tell the sum and the difference)
	if (hw.kind->balls == WHEEL) {
		return (uint16_t) *hw.stick[0];
	} else if (hw.kind->balls != TWO_BALLS) {
		return 0xFF;
	}
	unsigned const player = at >> 2 & 1;
	if (!(at & 2)) {
		unsigned const x = *hw.stick[player * 2], y = *hw.stick[player * 2 + 1];
		board.balls[player][0] = (uint8_t) (x + y), board.balls[player][1] = (uint8_t) (x - y);
	}
	return board.balls[player][at >> 1 & 1];
}

// --- Interrupts at lines ---

static const uint16_t* list(void) {
	return atari.video + OBJECTS + (board.select >> 3 & 7) * LIST;
}

static void timersSet(int line) {              // the next of the lines that the list in use names
	if (!hw.kind->hasTimers) {
		return;
	}
	const uint16_t* const entries = list();
	bool seen[64] = { false }, found = false;
	int best = line;
	for (unsigned at = 0; !seen[at]; at = entries[at + 0xC0] & 0x3F) {
		seen[at] = true;
		if (entries[at + 0x40] == TIMER) {
			int const there = (256 - (entries[at] >> 5) - ((entries[at] & 15) + 1) * 8 - 1) & SCROLLS;
			found = true;
			if (best > line ? there < best : there < best || there > line) {
				best = there;
			}
		}
	}
	best = found ? best : NO_LINE;
	if (best != board.timerLine) {
		board.timerLine = best;
		board.timerAt = best == NO_LINE ? ATARI_NEVER : atariNext(best, 0);
		atariStop();                       // (it may come before the next thing that was in sight)
	}
}

static int64_t next(void) {
	int64_t const at[] = { board.timerAt, board.timerEnds, !board.adc.busy ? ATARI_NEVER : board.adcBegins ? board.adcBegins : board.adc.done };
	int64_t first = at[0];
	for (unsigned i = 1; i < 3; i++) {
		first = at[i] < first ? at[i] : first;
	}
	return first;
}
static void happen(int64_t now) {
	if (board.timerEnds <= now) {
		board.timerEnds = ATARI_NEVER;
		board.timerAsks = 0;
		atariAsk(0, 3, false);
	} else if (board.timerAt <= now) {
		int const line = board.timerLine;
		board.timerAsks = 1;
		atariAsk(0, 3, true);
		board.timerEnds = now + 456 * (int64_t) atariPace()->dot;
		board.timerLine = NO_LINE, board.timerAt = ATARI_NEVER;
		timersSet(line);
	} else if (board.adcBegins) {
		board.adcBegins = 0;
		adcAsksSet();
	} else {
		adc0808Done(&board.adc, adcLevel());
		adcAsksSet();
	}
}

// --- Memory (there is room for a cartridge's own at 900000 to 9FFFFF, but none has any) ---

static uint16_t read(uint32_t at, uint16_t mask) {
	if (at >= 0xF00000 && at < 0xF00400) {
		return atariKeptRead(at);
	} else if (at >= 0xF20000 && at < 0xF20008) {
		return ballRead(at);
	} else if (at >= 0xF40000 && at < 0xF40020) {
		if (!(mask & 0xFF)) {
			return 0;
		} else if (!hw.kind->hasAdc) {
			return 0xFF;
		}
		uint8_t const data = adc0808Read(&board.adc);
		adcStart(at);
		return data;
	} else if (at == 0xF60000 || at == 0xF60002) {
		return (uint16_t) ((*hw.in & 0xFF6F) | (atariBlank() ? 0 : 0x10) | (atari.sound.commandWaits ? 0x80 : 0));
	} else if (at == 0xFC0000) {
		return atariSoundAnswer(mask);
	} else if (at >= 0xB00000 && at < 0xB00800) {
		return atari.palette[at >> 1 & (PALETTE - 1)];
	}
	return at == 0x2E0000 && board.timerAsks ? 0x80 : 0;
}

static void selectSet(uint8_t to) {
	uint8_t const changes = board.select ^ to;
	int const line = atariLine();
	if (changes & 0x80) {
		atariSoundHold(!(to & 0x80), false);
	}
	if (changes & 0x3C) {
		atariDrawTo(line + 1);
	}
	board.select = to;
	timersSet(line);
}

static void objectWrite(unsigned at, uint16_t data, uint16_t mask) {
	uint16_t* const to = &atari.video[OBJECTS + at];
	uint16_t const before = *to;
	uint16_t now = before;
	atariPut(&now, data, mask);
	if (now != before && at >> 8 == (board.select >> 3 & 7)) {
		unsigned const part = at >> 6 & 3;
		if ((part == 0 && atari.video[OBJECTS + (at | 0x40)] == TIMER) || (part == 1 && (now == TIMER || before == TIMER))) {
			*to = now;
			timersSet(atariLine());
		} else {
			atariDrawTo(atariLine() + 3);      // (what is drawn goes into a line's memory before it is seen)
		}
	}
	*to = now;
}

static void write(uint32_t at, uint16_t data, uint16_t mask) {
	if (at >= 0xA02000 && at < 0xA03000) {
		objectWrite(at >> 1 & 0x7FF, data, mask);
	} else if (at >= 0xB00000 && at < 0xB00800) {
		atariPut(&atari.palette[at >> 1 & (PALETTE - 1)], data, mask);
	} else if (at >= 0xF00000 && at < 0xF00400) {
		atariKeptWrite(at, data, mask);
	} else if (at >= 0xF40000 && at < 0xF40020 && mask & 0xFF && hw.kind->hasAdc) {
		adcStart(at);
	}
	uint16_t to;
	switch (at) {
	case 0x800000:
		to = board.x;
		atariPut(&to, data, mask);
		if (to != board.x) {
			atariDrawTo(atariLine() + 1);
			board.x = to;
		}
		break;
	case 0x820000: {
		int const line = atariLine();
		atariDrawTo(line + 1);
		atariPut(&board.yNext, data, mask);
		board.y = (uint16_t) (board.yNext - (line < HEIGHT ? line + 1 : 0));
		break;
	}
	case 0x840000:
		to = board.priorities;
		atariPut(&to, data, mask);
		if (to != board.priorities) {
			atariDrawTo(atariLine() + 1);
			board.priorities = to;
		}
		break;
	case 0x860000:
		if (mask & 0xFF) {
			selectSet((uint8_t) data);
		}
		break;
	case 0x880000:
		if (mask & 0xFF) {
			atariKick();
		}
		break;
	case 0x8A0000:
		if (mask & 0xFF) {
			atariAsk(0, 4, false);
		}
		break;
	case 0x8C0000:
		if (mask & 0xFF) {
			atariKeptUnlock();
		}
		break;
	case 0xF80000: case 0xFE0000: atariSoundCommand(data, mask); break;
	default: break;
	}
}

static bool tested(void) {
	return !(*hw.in & 0x40);
}
static void blank(void) {
	atariAsk(0, 4, true);
}
static void line(int now) {
	if (!now) {
		board.y = board.yNext;
	}
}

// --- Picture ---

static struct ArcCell tile(unsigned column, unsigned row) {
	uint16_t const data = atari.video[MAP + row * COLUMNS + column];
	const struct Group* const g = &groups[0][(data >> 8 & 0x7F) | (board.select & 4) << 5];
	return (struct ArcCell) { g->bank * SOME + g->first + (data & 0xFF), &atariPens[g->colors], data >> 15, false };
}
static struct ArcCell letter(unsigned column, unsigned row) {
	uint16_t const data = atari.video[LETTERS + row * COLUMNS + column];
	return (struct ArcCell) { data & 0x3FF, atariLetters[data >> 13 & 1][data >> 10 & 7], false, false };
}

static void look(uint32_t* of, unsigned* color, const struct ArcTiles** tiles) {
	(void) tiles;
	const struct Group* const g = &groups[1][*of >> 8 & 0xFF];
	*of = g->bank * SOME + g->first + (*of & 0xFF), *color = g->colors;
}
static const struct AtariMoWiring objectsWiring = {
	.linked = true, .split = true, .most = 0x38, .colors = 0x100, .special = TIMER, .link = { 0, 0, 0, 0x3F }, .tile = { 0, 0xFFFF }, .color = { 0, 0xFF00 },
	.x = { 0, 0, 0x3FE0 }, .y = { 0x3FE0 }, .height = { 0x0F }, .flipX = { 0x8000 }, .priority = { 0, 0, 0x8000 }, .isSpecial = { 0, 0xFFFF },
};

static void draw(struct ArcCanvas* c, struct ArcCanvas* o) {
	struct AtariMoView const view = { .list = list(), .y = 256 };
	atariMoDraw(&hw.objects, &view, o);
	arcMap(c, &hw.tiles, COLUMNS, ROWS, board.x & SCROLLS, board.y & SCROLLS, false, false, tile);
	for (int i = c->top * WIDTH; i < c->bottom * WIDTH; i++) {
		uint16_t const object = o->dots[i], map = c->dots[i];
		if (object == ATARI_NO_OBJECT) {
			continue;
		} else if (object >> ATARI_PRIORITY) {     // one that can be seen through
			c->dots[i] = (object & 0x0F) == 1 ? map : (uint16_t) (0x300 + ((map & 0x0F) << 4) + (object & 0x0F));
		} else if (map & 0xF8 || !(board.priorities >> (map & 7) & 1)) {
			c->dots[i] = object;
		}
	}
	arcMap(c, &hw.letters, COLUMNS, LETTER_ROWS, 0, 0, false, false, letter);
}

static void color(unsigned at, uint32_t* colors) {
	colors[at] = atariColorBright(atari.palette[at]);
}

// --- The cartridge's tiles ---

static unsigned bankOf(uint8_t first, uint8_t second) {  // of its ROMs, from 1 on; 0 for none
	for (unsigned i = 0; i < 4; i++) {
		if (!(first >> (4 + i) & 1)) {
			return i + 1;
		}
	}
	return !(second & 0x40) ? 5 : second & 0x80 ? 0 : second & 8 ? 6 : 7;
}

static bool tilesLoad(void) {                  // the letters come first (which is what an object without ROMs shows), then each bank with as many planes as it is used with
	const struct ArcMemory *const proms = arcMemory("proms"), *const from = arcMemory("tiles");
	if (!proms || proms->size < 0x400 || !from || !atariLettersLoad(&hw.letters, "alpha", 0)) {
		return false;
	}
	uint8_t slots[MOST_PLANES + 1][TILE_BANKS + 1] = { { 0 } };
	unsigned count = 1;
	hw.tiles = (struct ArcTiles) { .width = 8, .height = 8, .count = SOME, .dots = malloc(SOME * 64) };
	if (!hw.tiles.dots) {
		return false;
	}
	for (unsigned i = 0; i < SOME * 64; i++) {
		hw.tiles.dots[i] = hw.letters.dots[i % (hw.letters.count * 64)];
	}
	for (unsigned i = 0; i < 2 * 256; i++) {
		uint8_t const first = proms->data[i], second = proms->data[0x200 + i];
		unsigned const planes = second & 0x10 ? second & 0x20 ? 6 : 5 : 4, bank = bankOf(first, second);
		bool const there = bank && (bank - 1) * (size_t) TILE_BANK < from->size;
		if (there && !slots[planes][bank]) {
			struct ArcLayout l = { .width = 8, .height = 8, .planes = (uint8_t) planes, .count = SOME, .step = 64 };
			for (unsigned p = 0; p < planes; p++) {
				l.plane[p] = ((bank - 1) * TILE_BANK + (planes - 1 - p) * PLANE) * 8;
			}
			for (unsigned p = 0; p < 8; p++) {
				l.x[p] = p, l.y[p] = p * 8;
			}
			struct ArcTiles some = { 0 };
			uint8_t* const all = arcTilesLoad(&some, from, &l) ? realloc(hw.tiles.dots, (count + 1) * (size_t) SOME * 64) : NULL;
			if (!all) {
				arcTilesFree(&some);
				return false;
			}
			memcpy(all + count * (size_t) SOME * 64, some.dots, SOME * 64);
			arcTilesFree(&some);
			hw.tiles.dots = all, hw.tiles.count = (count + 1) * SOME;
			slots[planes][bank] = (uint8_t) count++;
		}
		struct Group* const g = &groups[i >> 8][i & 0xFF];
		g->bank = there ? slots[planes][bank] : 0, g->first = (uint16_t) ((first & 0x0F) * GROUP);
		if (i < 256) {
			g->colors = (uint16_t) (0x200 + ((~second & 0x0F) >> (planes - 4) << planes));
			if (!there) {
				*g = (struct Group) { 1, 0, 0x200 };
			}
		} else {
			g->colors = (uint16_t) ((~second & 7) >> (planes - 4));
		}
	}
	return count > 1;
}

// --- The board ---

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.letters);
}

static void loaded(void) {
	int64_t const most = 3 * atariFrame();
	board.adc.busy &= 1, board.adcAsks &= 1, board.timerAsks &= 1;
	board.adcBegins = board.adcBegins < 0 || board.adcBegins > most ? 0 : board.adcBegins;
	board.adc.done = board.adc.done < 0 || board.adc.done > most ? 0 : board.adc.done;
	board.timerAt = board.timerAt < 0 ? ATARI_NEVER : board.timerAt, board.timerEnds = board.timerEnds < 0 ? ATARI_NEVER : board.timerEnds;
}

static bool load(void) {
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
		if (!strcmp(kinds[i].name, arcGame.set->machine)) {
			hw.kind = &kinds[i];
		}
	}
	if (!hw.kind || !atariWords(hw.rom, "maincpu", sizeof(hw.rom)) || !tilesLoad()) {
		return false;
	}
	atariMoLoad(&hw.objects, &objectsWiring, &hw.tiles);
	hw.objects.look = look;
	static const char* const names[] = { "IN0", "IN1", "IN2", "IN3" };
	for (unsigned i = 0; i < 4; i++) {
		hw.stick[i] = arcPort(names[i]);
	}
	hw.in = arcPort("F60000");
	struct Arc68kBus* const b = &atariBus[0];
	arc68kMap(b, 0x000000, PROGRAM - 1, hw.rom, NULL);
	arc68kMap(b, 0x400000, 0x401FFF, atari.ram, atari.ram);
	arc68kMap(b, 0xA00000, 0xA03FFF, atari.video, atari.video);
	arc68kMap(b, 0xA02000, 0xA02FFF, atari.video + OBJECTS, NULL);
	if (hw.kind->chip) {
		hw.guard = (struct AtariGuard) { { .chip = hw.kind->chip, .start = GUARDED, .end = GUARDED + 4 * BANK - 1, .isWide = true }, hw.rom + GUARDED / 2, BANK };
		atariGuard(&hw.guard);
	}
	arcStatePart(&board, sizeof(board), loaded);
	arcWork = (struct ArcWork) { ARC_BIG(atari.ram), WORK * 2, 0x400000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) (atari.video + MAP), (OBJECTS - MAP) * 2, 0xA00000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) (atari.video + OBJECTS), (LETTERS - OBJECTS) * 2, 0xA02000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) (atari.video + LETTERS), (VIDEO - LETTERS) * 2, 0xA03000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) atari.palette, PALETTE * 2, 0xB00000 };
	return true;
}

static void reset(void) {                      // (the sound is held by then)
	board.adcAsks = 0;
	board.select = 0;
	timersSet(atariLine());
}
static void power(void) {
	memset(&board, 0, sizeof(board));
	board.timerAt = board.timerEnds = ATARI_NEVER, board.timerLine = NO_LINE;
}

static void mix(int32_t* sums, unsigned n, int64_t frame) {  // (nothing to hear: its times go on to the next frame)
	(void) sums, (void) n;
	board.timerAt -= board.timerAt == ATARI_NEVER ? 0 : frame, board.timerEnds -= board.timerEnds == ATARI_NEVER ? 0 : frame;
	board.adc.done = board.adc.busy ? board.adc.done - frame : 0;
	board.adcBegins = board.adc.busy && board.adcBegins ? board.adcBegins - frame : 0;
}

static const struct AtariJsaWiring soundWiring = {
	.kind = ATARI_SYSTEM1, .sides = ATARI_JSA_STEREO, .hasPokey = true, .gain = 1.0, .tested = tested, .answers = atariSoundAnswers, .asks = atariSoundAsks,
};
static const struct AtariJsaWiring soundTalks = {
	.kind = ATARI_SYSTEM1, .sides = ATARI_JSA_STEREO, .hasPokey = true, .hasSpeech = true, .gain = 1.0, .tested = tested, .answers = atariSoundAnswers,
	.asks = atariSoundAsks,
};
#define MACHINE(NAME, SOUND) { \
	.name = NAME, .pace = ATARI_PACE, .mame = ATARI_PACE_MAME, .dots = 14318181 / 2.0, .width = WIDTH, .height = HEIGHT, .lineDots = 456, .lines = 262, \
	.isTen = true, .mains = 1, .dog = 8, .kept = 0x200, .sound = &SOUND, .soundLevel = 6, .palette = PALETTE, .color = color, .draw = draw, .load = load, \
	.read = read, .write = write, .unload = unload, .power = power, .reset = reset, .blank = blank, .every = ATARI_STRIP, .line = line, .next = next, \
	.happen = happen, .mix = mix, \
}
const struct AtariMachine marbleMachine = MACHINE("marble", soundWiring), peterpakMachine = MACHINE("peterpak", soundWiring);
const struct AtariMachine indytempMachine = MACHINE("indytemp", soundTalks), roadrunnMachine = MACHINE("roadrunn", soundTalks);
const struct AtariMachine roadb109Machine = MACHINE("roadb109", soundTalks), roadb110Machine = MACHINE("roadb110", soundTalks);
const struct AtariMachine reliefs1Machine = MACHINE("reliefs1", soundTalks);
