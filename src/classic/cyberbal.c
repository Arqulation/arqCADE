/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/cyberbal.cpp and atarisac.cpp (BSD-3-Clause). */

// Atari's board of 1988 for two monitors: a 68000 for each side's half of the work, with a map of tiles, letters and objects for each monitor, all in
// one memory; and its sound board SAC, on which another 68000 plays samples. Its later board has one monitor, one 68000 and a JSA II.

#include "atarigen.h"
#include "../dac.h"

#include <string.h>

enum { WIDTH = 672, HEIGHT = 240, LINE_DOTS = 912, LINES = 262, PROGRAM = 0x40000, LARGE = 0x80000, COLORS = 0x800, LETTERS = 0x780, OBJECTS = 0x600 };
enum { MAP = 0, TEXT = 0x1000, LIST = 0x1800, FIRST = 0x2000 };    // words of a monitor's memory; the first one's is behind the second one's
enum { COLUMNS = 64, ROWS = 64, TEXT_ROWS = 32, STEP = 8, VALUES = 47, BANK = 0x2000, GUARDED = 0x18000 };
enum { DAC_STEPS = 149, DAC_RAM = 0x4000, TIMES = 10000, ASKS_LATCH = 2, ASKS_TIME = 6 };
enum LaterWhat { LATER_PUT, LATER_GIVEN, LATER_HOLD };

static struct {
	struct Later later;
	struct Arc68k dac;                         // SAC's 68000
	struct ArcDac out;
	int64_t dacAt, dacEarly;                   // its clock at its usual pace, and the part of a cycle that the frame before left
	int64_t timed;                             // when it is interrupted next
	uint16_t dacRam[DAC_RAM / 2];
	uint16_t first[2], x[2], y[2];             // a monitor's list of objects and its map's scroll
	uint8_t bank[2];
	uint8_t put, putWaits, given, givenWaits;  // the two bytes between the sound board's processors
	uint8_t timeAsks, spare;
} board;
static struct {
	uint16_t rom[LARGE / 2], extra[PROGRAM / 2], dacRom[PROGRAM / 2];
	struct ArcTiles tiles, sprites, letters;
	struct AtariMo objects;
	struct AtariGuard guard;
	const uint32_t* in[3];
	bool isPair;
} hw;
static struct Arc68kBus dacBus;
static struct ArcStream samples;
static uint16_t dots[WIDTH * HEIGHT];          // a monitor's objects
static uint16_t letterPens[2][8][16];          // for each monitor
static const uint16_t* seen;                   // the memory of the monitor that is drawn

// --- The sound board's 68000 ---

static int64_t paced(int64_t clock) {
	return arcCpuPercent == 100 ? clock : (clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}
static int64_t dacNow(void) {
	int64_t const at = paced(arc68kNow()) * atariPace()->main - board.dacEarly;
	return at < 0 ? 0 : at;
}
static int64_t period(void) {
	return atariPace()->second / TIMES;
}

static void dacAsks(void) {
	arc68kIrq(&board.dac, board.timeAsks ? ASKS_TIME : board.putWaits ? ASKS_LATCH : 0);
}
static void samplesTo(int64_t units) {
	arcDacTo(&board.out, DAC_STEPS, (units + board.dacEarly) / atariPace()->main, &samples);
}

static uint16_t dacRead(uint32_t at, uint16_t mask) {
	(void) mask;
	return (at & 0x867800) == 0x860000 ? (uint16_t) (board.put << 8 | (0xFF ^ (board.putWaits ? 8 : 0) ^ (board.givenWaits ? 4 : 0))) : 0;
}
static void dacWrite(uint32_t at, uint16_t data, uint16_t mask) {
	switch (at & 0x867800) {
	case 0x860800:
		if (mask & 0xFF00) {
			laterAdd(&board.later, dacNow(), LATER_GIVEN, data >> 8);
			arc68kStop();
		}
		break;
	case 0x861000:
		if (mask & 0xFF00) {
			board.putWaits = 0;
			dacAsks();
		}
		break;
	case 0x861800: {
		int16_t const level = (int16_t) ((int) ((data >> 3 & 0x800) | (data >> 2 & 0x7FF)) * 16 - 0x8000);
		samplesTo(dacNow());
		arcDacLevels(&board.out, at & 0x10 ? level : board.out.level[0], at & 0x10 ? board.out.level[1] : level);
		board.timeAsks = 0;
		dacAsks();
		break;
	}
	default: break;
	}
}

static void put(int64_t at, uint8_t data) {
	laterAdd(&board.later, at, LATER_PUT, data);
}
static uint8_t take(void) {
	board.givenWaits = 0;
	return board.given;
}
static uint8_t waits(void) {
	return (uint8_t) ((board.putWaits ? 0x80 : 0) | (board.givenWaits ? 0x40 : 0));
}
static void hold(int64_t at, bool held) {
	laterAdd(&board.later, at, LATER_HOLD, held);
}
static const struct AtariSac sac = { put, take, waits, hold };

static int64_t next(void) {
	int64_t const at = laterNext(&board.later);
	return at < board.timed ? at : board.timed;
}
static void happen(int64_t now) {
	struct LaterOne one;
	if (!laterTake(&board.later, now, &one)) {
		board.timed += period();
		board.timeAsks = 1;
	} else if (one.what == LATER_PUT) {
		board.put = one.data, board.putWaits = 1;
	} else if (one.what == LATER_GIVEN) {
		board.given = one.data, board.givenWaits = 1;
	} else {
		if (board.dac.held && !one.data) {
			arc68kReset(&board.dac, &dacBus);
			board.timed = arcMameLike ? now + period() : board.timed;  // (MAME counts its time anew then)
		}
		board.dac.held = one.data & 1;
	}
	dacAsks();
}

static void dacRun(int64_t until) {
	arc68kRun(&board.dac, &dacBus, (until * arcCpuPercent + 99) / 100);
	board.dacAt = paced(board.dac.clock);
}
static void others(struct Turns* t) {
	t->cpus[t->count++] = (struct TurnsCpu) { dacRun, &board.dacAt, atariPace()->main, &board.dac.held, (int32_t) board.dacEarly };
}

static void mix(int32_t* sums, unsigned n, int64_t frame) {
	int64_t const all = frame + board.dacEarly, cycles = all / atariPace()->main;
	samplesTo(frame);
	arcStreamMix(&samples, sums, n);
	arcDacFrame(&board.out, cycles);
	arc68kFrame(&board.dac, cycles * arcCpuPercent / 100);
	board.dacAt = paced(board.dac.clock), board.dacEarly = all % atariPace()->main;
	board.timed -= frame;
	laterFrame(&board.later, frame);
}

// --- Memory ---

static uint16_t inputs(unsigned n) {
	return (uint16_t) *hw.in[n];
}
static bool tested(void) {
	return !(*hw.in[hw.isPair ? 0 : 2] & 0x8000);
}

static uint16_t read(uint32_t at, uint16_t mask) {
	switch (at >> 12) {
	case 0xFC0: return atariKeptRead(at & 0xFFF);
	case 0xFC8: case 0xFC9: case 0xFCA: case 0xFCB: case 0xFCC: case 0xFCD: case 0xFCE: case 0xFCF:
		return mask & 0xFF00 ? (uint16_t) (atariSoundAnswer(0xFF) << 8) : 0;
	case 0xFE0: return inputs(0) & (atari.sound.commandWaits ? 0xFF7F : 0xFFFF);
	case 0xFE1: return inputs(1) & (atariBlank() ? 0x7FFF : 0xFFFF);
	default: return 0;
	}
}
static void write(uint32_t at, uint16_t data, uint16_t mask) {
	switch (at >> 13) {
	case 0xFC0 >> 1: atariKeptWrite(at & 0xFFF, data, mask); break;
	case 0xFD0 >> 1: atariKeptUnlock(); break;
	case 0xFD2 >> 1: atariSoundReset(); break;
	case 0xFD4 >> 1: atariKick(); break;
	case 0xFD6 >> 1: atariHold(1, false); break;
	case 0xFD8 >> 1: atariSoundCommand(data >> 8, mask >> 8); break;
	default: break;
	}
}

static uint16_t extraRead(uint32_t at, uint16_t mask) {
	return at >> 13 == 0xFE0 >> 1 ? read(at, mask) : 0;
}
static void extraWrite(uint32_t at, uint16_t data, uint16_t mask) {
	(void) data, (void) mask;
	if (at >> 17 == 0xFC0 >> 5) {
		atariAsk(1, 1, false);
	}
}

static uint16_t singleRead(uint32_t at, uint16_t mask) {
	switch (at >> 12) {
	case 0xFC0: return inputs(0);
	case 0xFC2: return inputs(1);
	case 0xFC4: return (uint16_t) ((inputs(2) & (atari.sound.commandWaits ? 0xDFFF : 0xFFFF) & 0xBFFF) | (atariBlank() ? 0x4000 : 0));
	case 0xFC6: return mask & 0xFF00 ? (uint16_t) (atariSoundAnswer(0xFF) << 8) : 0;
	case 0xFC8: return atariKeptRead(at & 0xFFF);
	case 0xFE0: return atari.sound.commandWaits ? 0 : 0xFFFF;
	default: return 0;
	}
}
static void singleWrite(uint32_t at, uint16_t data, uint16_t mask) {
	switch (at >> 12) {
	case 0xFC8: atariKeptWrite(at & 0xFFF, data, mask); break;
	case 0xFD0: atariKeptUnlock(); break;
	case 0xFD2: atariSoundReset(); break;
	case 0xFD4: atariKick(); break;
	case 0xFD6: atariAsk(0, 1, false); break;
	case 0xFD8: atariSoundCommand(data >> 8, mask >> 8); break;
	default: break;
	}
}

static void blank(void) {
	atariAsk(hw.isPair, 1, true);
}

// --- Picture ---

static const uint16_t* memory(unsigned monitor) {
	return atari.video + (hw.isPair && !monitor ? FIRST : 0);
}

static void change(uint16_t* to, uint16_t value, int line) {
	if (*to != value) {
		atariDrawTo(line);
		*to = value;
	}
}
static void line(int line) {                   // beside the letters there are values for the lines from there on
	for (unsigned n = 0; n <= hw.isPair; n++) {
		const uint16_t* const values = memory(n) + TEXT + ((line / STEP + TEXT_ROWS - 1) % TEXT_ROWS) * COLUMNS + VALUES;
		if (!(values[3] & 1) && board.bank[n] != (values[3] >> 1 & 7)) {
			atariDrawTo(line);
			board.bank[n] = values[3] >> 1 & 7;
		}
		if (!(values[4] & 1)) {
			change(&board.x[n], (uint16_t) (2 * (((values[4] >> 7) + 4) & 0x1FF)), line);
		}
		if (!(values[5] & 1)) {
			change(&board.y[n], (uint16_t) (((values[5] >> 7) - line) & 0x1FF), line);
		}
		if (!(values[7] & 1)) {
			change(&board.first[n], values[7], line);
		}
	}
}

static unsigned screen, banked;
static struct ArcCell tile(unsigned column, unsigned row) {
	uint16_t const data = seen[MAP + row * COLUMNS + column];
	return (struct ArcCell) { data & 0x1FFF, atariPens + screen * COLORS + (banked << 8 | (data >> 11 & 0x0F) << 4), data >> 15, false };
}
static struct ArcCell letter(unsigned column, unsigned row) {
	uint16_t const data = seen[TEXT + row * COLUMNS + column];
	return (struct ArcCell) { data & 0xFFF, letterPens[screen][data >> 12 & 7], data >> 15, false };
}

static const struct AtariMoWiring objectsWiring = {
	.linked = true, .movesNext = true, .band = 1024, .colors = OBJECTS,
	.link = { 0, 0, 0x07F8 }, .tile = { 0x7FFF }, .color = { 0, 0, 0, 0x0F }, .x = { 0, 0, 0, 0xFFC0 }, .y = { 0, 0xFF80 },
	.height = { 0, 0x0F }, .flipX = { 0x8000 }, .beside = { 0, 0, 0, 0x10 },
};

static void draw(struct ArcCanvas* c, struct ArcCanvas* o) {
	for (unsigned n = 0; n <= hw.isPair; n++) {
		struct ArcCanvas one = { c->dots + n * WIDTH, c->width, HEIGHT, 0, c->top, WIDTH, c->bottom };  // (its half of the picture)
		struct ArcCanvas objects = { dots, WIDTH, HEIGHT, 0, c->top, WIDTH, c->bottom };
		(void) o;
		screen = n, seen = memory(n), banked = board.bank[n];
		struct AtariMoView const view = { .list = seen + LIST, .bands = &board.first[n], .x = hw.isPair ? 4 : 5 };
		atariMoDraw(&hw.objects, &view, &objects);
		arcMap(&one, &hw.tiles, COLUMNS, ROWS, board.x[n], board.y[n], false, false, tile);
		for (int y = c->top; y < c->bottom; y++) {
			uint16_t* restrict const to = one.dots + y * one.width;
			const uint16_t* restrict const over = dots + y * WIDTH;
			for (unsigned x = 0; x < WIDTH; x++) {
				to[x] = over[x] != ATARI_NO_OBJECT ? (uint16_t) ((over[x] & ATARI_COLOR) + n * COLORS) : to[x];
			}
		}
		arcMap(&one, &hw.letters, COLUMNS, TEXT_ROWS, 0, 0, false, false, letter);
	}
}

static void color(unsigned at, uint32_t* colors) {
	colors[at] = atariColor(atari.palette[at]);
}

// --- The board ---

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.sprites), arcTilesFree(&hw.letters);
}

static void loaded(void) {
	if (!hw.isPair) {
		return;
	}
	arc68kLoaded(&board.dac);
	board.dac.held &= 1;
	laterLoaded(&board.later);
	arcDacLoaded(&board.out, DAC_STEPS);
	arcStreamLoaded(&samples);
	board.dacAt = paced(board.dac.clock);
	board.dacEarly = board.dacEarly < 0 || board.dacEarly >= atariPace()->main ? 0 : board.dacEarly;
	board.timed = board.timed < 0 || board.timed > 2 * period() ? period() : board.timed;
	board.bank[0] &= 7, board.bank[1] &= 7;
	dacAsks();
}

// Tiles of 8 x 8 or 16 x 8 dots, whose dots are in pairs in some parts of the ROMs, the last part's first; wide: each dot is two of the picture's
static bool tilesLoad(struct ArcTiles* t, const char* tag, unsigned parts, bool wide) {
	const struct ArcMemory* const from = arcMemory(tag);
	if (!from || from->size < 32 * parts) {
		return false;
	}
	uint32_t const part = (uint32_t) from->size / parts * 8, step = parts == 1 ? 32 : 16;
	struct ArcLayout l = { .width = 16, .height = 8, .planes = 4, .count = part / (step * 8), .step = step * 8, .plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < 16; i++) {
		unsigned const dot = wide ? i / 2 : i, half = parts * 2;
		l.x[i] = parts == 1 ? dot * 4 : (parts - 1 - dot % half / 2) * part + dot / half * 8 + dot % 2 * 4;
		l.y[i] = i * step;
	}
	return arcTilesLoad(t, from, &l);
}

static bool load(void) {
	memset(&hw, 0, sizeof(hw));
	const char* const machine = arcGame.set->machine;
	hw.isPair = strcmp(machine, "cyberbal2p") != 0;
	unsigned const parts = hw.isPair ? 2 : 1;
	if (!atariWords(hw.rom, "maincpu", hw.isPair ? PROGRAM : LARGE) || !tilesLoad(&hw.tiles, "tiles", parts, true) || !tilesLoad(&hw.letters, "chars", parts, true) ||
		!tilesLoad(&hw.sprites, "sprites", 4, false)) {
		return false;
	}
	if (hw.isPair && (!atariWords(hw.extra, "extra", PROGRAM) || !atariWords(hw.dacRom, "sac:dac", PROGRAM))) {
		return false;
	}
	atariMoLoad(&hw.objects, &objectsWiring, &hw.sprites);
	for (unsigned i = 0; i < 0x80; i++) {
		letterPens[0][i / 16][i % 16] = i % 16 ? (uint16_t) (LETTERS + i) : ARC_CLEAR;
		letterPens[1][i / 16][i % 16] = i % 16 ? (uint16_t) (COLORS + LETTERS + i) : ARC_CLEAR;
	}
	hw.in[0] = arcPort("IN0"), hw.in[1] = arcPort("IN1"), hw.in[2] = arcPort("IN2");

	for (unsigned n = 0; n < parts; n++) {
		struct Arc68kBus* const bus = &atariBus[n];
		arc68kMap(bus, 0, hw.isPair ? PROGRAM - 1 : LARGE - 1, n ? hw.extra : hw.rom, NULL);
		arc68kMap(bus, 0xFF0000, 0xFFFFFF, atari.video, atari.video);
		if (hw.isPair) {                       // (one's own memory is what the other can only read)
			uint32_t const from = n ? 0xFFC000 : 0xFFA000, to = n ? 0xFFFFFF : 0xFFBFFF;
			arc68kMap(bus, from, to, atari.video + (from & 0xFFFF) / 2, NULL);
			arc68kMap(bus, 0xFE8000, 0xFE8FFF, atari.palette + COLORS, atari.palette + COLORS);
			arc68kMap(bus, 0xFEC000, 0xFECFFF, atari.palette, atari.palette);
		} else {
			arc68kMap(bus, 0xFCA000, 0xFCAFFF, atari.palette, atari.palette);
		}
	}
	atariBus[1].readOther = extraRead, atariBus[1].writeOther = extraWrite;
	if (!strcmp(machine, "cyberbalt")) {
		arc68kMap(&atariBus[0], GUARDED, GUARDED + 4 * BANK - 1, NULL, NULL);
		hw.guard = (struct AtariGuard) { { .chip = 116, .start = GUARDED, .end = GUARDED + BANK - 1, .mirror = 3 * BANK, .isWide = true }, hw.rom + GUARDED / 2, BANK };
		atariGuard(&hw.guard);
	}

	memset(&dacBus, 0, sizeof(dacBus));
	dacBus.readOther = dacRead, dacBus.writeOther = dacWrite;
	for (uint32_t at = 0; at < 0x1000000; at += DAC_RAM) {
		if ((at & 0x87C000) < PROGRAM) {
			arc68kMap(&dacBus, at, at + DAC_RAM - 1, hw.dacRom + (at & (PROGRAM - 1)) / 2, NULL);
		} else if ((at & 0x864000) == 0x864000) {
			arc68kMap(&dacBus, at, at + DAC_RAM - 1, board.dacRam, board.dacRam);
		}
	}
	arcStatePart(&board, sizeof(board), loaded);
	arcStreamPart(&samples);
	arcWork = (struct ArcWork) { ARC_BIG(atari.video + 0x3C00), 0x8800, 0xFF7800 };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) atari.video, 0x10000, 0xFF0000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) atari.palette, COLORS * 2, hw.isPair ? 0xFEC000 : 0xFCA000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) (atari.palette + COLORS), COLORS * 2, 0xFE8000 };
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.timed = ATARI_NEVER;
	if (hw.isPair) {
		arc68kPower(&board.dac, &dacBus);
		arcDacPower(&board.out);
		arcStreamSet(&samples, (double) atariPace()->second / atariPace()->main / DAC_STEPS, arcOutput.soundRate, 0.5);
	}
}

static void reset(void) {
	if (hw.isPair) {                           // both other 68000s wait until they are let go
		atari.main[1].held = 1, board.dac.held = 1;
		board.timed = period();
		board.putWaits = board.givenWaits = board.timeAsks = 0;
	}
}

static const struct AtariJsaWiring sacWiring = {
	.kind = ATARI_SAC, .sides = ATARI_JSA_STEREO, .noSamples = true, .gain = 1.0, .tested = tested, .answers = atariSoundAnswers, .asks = atariSoundAsks, .sac = &sac,
};
static const struct AtariJsaWiring jsaWiring = {
	.kind = ATARI_JSA_II, .sides = ATARI_JSA_ONE, .gain = 1.0, .tested = tested, .answers = atariSoundAnswers, .asks = atariSoundAsks,
};

#define PACE .pace = { .second = 14318181ll * 4, .dot = 4, .main = 8, .sound = 32 }, \
	.mame = { .second = 14318181ll * 7159090, .dot = 7159090, .main = 14318181, .sound = 57272734 }, \
	.dots = 14318181, .height = HEIGHT, .lineDots = LINE_DOTS, .lines = LINES, .color = color, .draw = draw, .load = load, .unload = unload, \
	.power = power, .reset = reset, .blank = blank, .every = STEP, .line = line
#define PAIR PACE, .width = 2 * WIDTH, .isPair = true, .mains = 2, .turns = 600, .sound = &sacWiring, .soundLevel = 1, .palette = 2 * COLORS, \
	.read = read, .write = write, .next = next, .happen = happen, .others = others, .mix = mix
const struct AtariMachine cyberbalMachine = { .name = "cyberbal", PAIR, .kept = 0x200 };
const struct AtariMachine cyberbaltMachine = { .name = "cyberbalt", PAIR, .kept = 0x800 };
const struct AtariMachine cyberbal2pMachine = {
	.name = "cyberbal2p", PACE, .width = WIDTH, .mains = 1, .kept = 0x800, .sound = &jsaWiring, .soundLevel = 3, .palette = COLORS, .read = singleRead, .write = singleWrite,
};
