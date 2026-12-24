/* Copyright (c) Phil Stroffolino, Acho A. Tang
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/halleys.cpp (BSD-3-Clause). */

// Taito's board of 1984 to 1986 with a drawing chip and six layers of dots, which nothing clears from one picture to the next: an object
// is drawn, and wiped where it was before. The chip interrupts the 6809 when it draws an object onto one of the other side. A Z80 plays
// three of the board's four sound chips.

#include "halleys.h"
#include "../cpu6809.h"
#include "../psg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	BASE_HERTZ = 19968000, LINE = 1311, LINES = 256, TICKS_FRAME = LINE * LINES,  // 59.5 pictures a second, as measured
	CPU_HERTZ = BASE_HERTZ / 12, SOUND_HERTZ = 3000000, STEP_HERTZ = 1500000 / PSG_CLOCKS, STEPS = 4,
	SOUND_ASK = 4 * 16 * 16 * 10 * 16 / 2,                   // the Z80's cycles from one of its interrupts to the next
	QUIET = 100,                                             // the 6809's until the first game's chip counts as left alone
	WIDTH = 256, TOP = 8, BOTTOM = 248, HEIGHT = BOTTOM - TOP,
	ENTRIES = 0x1000, RAM = 0xF00, IO = 0xC0, COLORS = 0x20, BACKDROP = 0x100, SOUND_RAM = 0x800, HITS = 256,
	PROGRAM = 0x10000, GRAPHICS = 0x20000, UPPER = 0x10000, DOTS = 0x80000, LAYERS = 6, STARS = 4, CHIPS = 3,
};
enum Port { COINS, P1, P2, P3, SWITCHES_1, SWITCHES_2, SWITCHES_3, SWITCHES_4, PORTS };
enum Io { MAME_HIT = 0x66, INPUTS = 0x80, SOUND = 0x8A, HIT = 0x8B, STARS_Y = 0x8E, HIT_TAKEN = 0x98, STARS_X = 0x9A, TIME_TAKEN = 0x9C, LOOK = 0xA0, BACK_Y = 0xA2, BACK_X = 0xA3 };
enum Mode { SEE_THROUGH = 0x01, COLORED = 0x04, MIRROR_X = 0x08, MIRROR_Y = 0x10, GROUP = 0x80 };
enum Code { COMMAND = 0x0F, BACKGROUND = 0x10, BANK_LOW = 0x40, PLANE = 0x80 };
enum Source { STILL = 0x4000, BACKWARD = 0x8000, SOURCE = 0x3FFF };
enum Command { DRAW_STARS = 3, DRAW_TILE = 5, DRAW_BEHIND = 8, TINT_STARS = 13, DRAW_BARS = 14 };
// A layer's dots: one of the 32 colors, maybe behind the layer under it, or marked as the one side's; or a gray; or a color by itself
enum Dot { BEHIND = 0x100, MARKED = 0x300, GRAY = 0x400, COLOR = 0x500, BLACK = 0x600 };

static struct {
	struct Arc6809 cpu;
	struct ArcZ80 sound;
	struct ArcClock clock, soundClock, stepClock;
	struct Psg psg[CHIPS];
	int64_t quiet;                    // when the first game's drawing chip will count as left alone, in the 6809's cycles
	uint16_t layers[LAYERS][WIDTH * LINES];  // two of objects, two of backgrounds, two of stars
	uint8_t entries[ENTRIES], ram[RAM], io[IO], colors[COLORS], backdrop[BACKDROP], soundRam[SOUND_RAM];
	uint8_t hits[HITS];               // MAME's list of the objects that were drawn onto others
	uint16_t hitCount;
	uint8_t second;                   // which of the picture's two interrupts it is
	uint8_t stars;                    // they are seen
	uint8_t owed;                     // interrupts of the first game that waited for its chip
	uint8_t latch, waiting, line;     // a command for the sound; that it hasn't read it; and what its NMI pin is at
	uint8_t spare[7];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *program, *graphics;
	uint8_t* dots;                    // of the graphics, two of the four bits: 0 and 2. (1 and 3 are found the same way.)
	bool first;                       // the game of 1984
	uint32_t shades[BLACK + 1];
} hw;
static struct Arc6809Bus bus;
static struct ArcZ80Bus soundBus;
static struct PsgWiring const chip = { .yamaha = true, .steps = STEPS };
static struct ArcStream noises[CHIPS];

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The drawing chip ---

struct Order {                       // one of its 256 entries, taken apart
	unsigned mode, pick, command, plane, layer, bank;
	int x, y, w, h;
	unsigned first, second;          // where the two halves of its dots' bits are, and how they are read
	bool background, group;
};

static inline uint16_t* dotAt(unsigned layer, int x, int y) {
	return &board.layers[layer][(unsigned) (y & (LINES - 1)) * WIDTH + (unsigned) (x & (WIDTH - 1))];
}

static void wipe(unsigned layer, int x, int y, int w, int h) {
	for (int row = y; row < y + h; row++) {
		for (int column = x; column < x + w; column++) {
			*dotAt(layer, column, row) = 0;
		}
	}
}

static void hit(unsigned number) {
	if (arcMameLike) {
		board.hits[board.hitCount++ & (HITS - 1)] = (uint8_t) number;
	} else {
		board.io[HIT] = (uint8_t) number, board.cpu.irq = 1;
	}
}

// Of w by h dots, each of four bits, whose bits come from two places
static void object(const struct Order* o, unsigned number) {
	static const uint8_t pens[16] = { 3, 7, 11, 15, 2, 6, 10, 14, 1, 5, 9, 13, 0, 4, 8, 12 };
	int const x = o->mode & MIRROR_X ? o->x - (o->w - 1) : o->x, y = o->mode & MIRROR_Y ? o->y - (o->h - 1) : o->y;
	int const left = x, right = x + o->w > WIDTH ? WIDTH : x + o->w, top = y < TOP ? TOP : y, bottom = y + o->h > BOTTOM ? BOTTOM : y + o->h;
	int const from = left < 0 ? 0 : left;
	if (from >= right || top >= bottom) {
		return;
	}
	if (!(o->mode & SEE_THROUGH)) {
		wipe(o->layer, from, top, right - from, bottom - top);
		if (!(o->mode & COLORED)) {
			return;
		}
	}

	// The way through the dots
	unsigned const both = o->first | o->second;
	bool const backward = both & BACKWARD, still = both & STILL;
	bool const turned = ((o->mode & MIRROR_X) != 0) != backward, down = ((o->mode & MIRROR_Y) != 0) != backward;
	int const across = still ? 0 : turned ? -1 : 1, along = still ? 0 : down ? -o->w : o->w;
	int const start = (backward ? 8 - o->w * o->h : 0) + (down ? o->w * (o->h - 1) : 0) + (turned ? o->w - 1 : 0) + (top - y) * along + (from - x) * across;
	unsigned const one = ((o->bank + (o->first & SOURCE)) << 3) + (unsigned) start, two = ((o->bank + (o->second & SOURCE)) << 3) + (unsigned) start;

	bool const marks = !hw.first && !o->layer, single = !((o->first ^ o->second) & SOURCE);
	unsigned const behind = o->command == DRAW_BEHIND ? BEHIND : 0, pen = pens[o->pick] ? o->plane | behind | pens[o->pick] : 0;
	unsigned const mask = o->pick == 10 ? 0xFC : 0xFF;
	unsigned under = 0;
	for (int row = top; row < bottom; row++) {
		uint16_t* const to = dotAt(o->layer, 0, row);
		unsigned at = (unsigned) ((row - top) * along);
		for (int column = from; column < right; column++, at += (unsigned) across) {
			unsigned const low = hw.dots[(one + at) & (DOTS - 1)], dot = low | hw.dots[(two + at) & (DOTS - 1)] << 1;
			if (o->mode & COLORED && single) {
				to[column] = low ? (uint16_t) pen : to[column];
			} else if (!dot) {
				continue;
			} else if (!(o->mode & COLORED)) {
				to[column] = marks && !o->group ? to[column] & MARKED : 0;
			} else if (o->pick) {
				to[column] = (uint16_t) (COLOR | (board.colors[o->plane | dot] & mask));
			} else if (!marks) {
				to[column] = (uint16_t) (o->plane | behind | dot);
			} else {
				under |= o->group ? 0 : to[column];
				to[column] = (uint16_t) (o->group ? dot | MARKED : dot);
			}
		}
	}
	if (under & MARKED) {
		hit(number);
	}
}

// 16 by 16 dots have up to eight stars, whose places come from one byte that is turned a bit further for each
static void drawStars(const struct Order* o, unsigned layer, int y, int h) {
	unsigned at = o->bank + (o->second & SOURCE) + UPPER;
	int x = o->x;
	for (int row = y; row < y + h; row += 16) {
		for (int const end = x + o->w; x < end; x += 16, at++) {
			unsigned const seen = hw.graphics[at & (GRAPHICS - 1)], place = hw.graphics[(at - 0x100) & (GRAPHICS - 1)];
			for (unsigned n = 0; n < 8; n++) {
				unsigned const turned = (place >> n | place << (8 - n)) & 0xFF;
				if (seen >> n & 1) {
					*dotAt(layer, x + (int) (turned & 15), row + (int) (turned >> 4)) = (uint16_t) (GRAY | place);
				}
			}
		}
	}
	board.stars = layer & 1;
}

static void tintStars(const struct Order* o, unsigned layer, int y, int h) {
	uint16_t const by = (uint8_t) ~hw.graphics[o->bank + (o->second & SOURCE)];
	for (int row = y; row < y + h; row++) {
		for (int column = o->x; column < o->x + o->w; column++) {
			uint16_t* const to = dotAt(layer, column, row);
			*to ^= *to ? by : 0;
		}
	}
}

// 8 by 8 dots, with a color for each line. How it finds their place is a guess after what is seen.
static void drawTile(const struct Order* o, unsigned place, bool high) {
	static const uint8_t rows[8] = { 0, 5, 9, 13, 16, 20, 24, 28 };
	int const x = place & 1 ? o->x - 8 : o->x, y = rows[place] * 8 + (high ? 8 : 0);
	unsigned const at = o->bank + (o->first & SOURCE);
	if (y > 0xF8 || o->layer & 1) {
		return;
	}
	if (o->mode & SEE_THROUGH) {
		wipe(o->layer, x, y, 8, 8);
	}
	for (unsigned row = 0; row < 8; row++) {
		unsigned const color = hw.graphics[at + row], seen = hw.graphics[(at + UPPER + row) & (GRAPHICS - 1)];
		for (unsigned n = 0; n < 8; n++) {
			if (seen >> n & 1) {
				*dotAt(2, x + (int) n, y + (int) row) = (uint16_t) (COLOR | color);
			}
		}
	}
}

// Bars of 32 dots, or one of any width, with a color for each line
static void drawBars(const struct Order* o, int y, int h) {
	bool const two = !(o->second & STILL);
	unsigned const step = o->first & STILL ? 0 : o->first & BACKWARD ? ~0u : 1;
	unsigned at[2] = { o->bank + (o->first & SOURCE) + (!two && o->pick & 4 ? UPPER : 0), o->bank + (o->second & SOURCE) + UPPER };
	int const w = two ? 32 : o->w, bars = two ? (o->w + 31) / 32 : o->x < 32;
	for (int bar = 0; bar < bars; bar++) {
		for (int row = y; row < y + h; row++, at[bar & 1] += step) {
			unsigned const color = hw.graphics[at[bar & 1] & (GRAPHICS - 1)];
			for (int column = 0; color && column < w; column++) {
				*dotAt(o->layer, o->x + bar * 32 + column, row) = (uint16_t) (COLOR | color);
			}
		}
	}
}

static void background(const struct Order* o) {
	unsigned const stars = STARS + (o->layer & 1), layer = o->command == DRAW_STARS || o->command == TINT_STARS ? stars : o->layer;
	bool const high = o->command && o->y >= 0xF8;
	int const times = o->command && o->command != DRAW_TILE ? 32 : 1;
	int const y = (high ? o->y - 0xF8 : o->y) * times, h = o->h * times;
	if (o->command && (o->h > 8 || (!high && o->y >= 8))) {
		return;
	}
	if (!(o->mode & (SEE_THROUGH | COLORED))) {
		if (o->command) {
			wipe(layer, o->x, y, o->w, h);
		} else if (y == 0xFF && h == 1) {
			wipe(stars, o->x, 0, o->w, LINES);
			board.stars = !(o->layer & 1);
		} else {
			wipe(o->layer, o->x, y, o->w, h);
			wipe(o->layer & 1, o->x, y, o->w, h);
		}
	} else if (o->mode & COLORED) {
		switch (o->command) {
		case DRAW_STARS: drawStars(o, layer, y, h); break;
		case TINT_STARS: tintStars(o, layer, y, h); break;
		case DRAW_TILE: drawTile(o, (unsigned) y, high); break;
		case DRAW_BARS:
			if (!(o->layer & 1)) {
				drawBars(o, y, h);
			}
			break;
		default: break;
		}
	}
}

// Any byte written to an entry's first has the chip draw it. One of odd number leaves itself in the one before, by which it is wiped.
static void draw(unsigned number) {
	uint8_t* const e = board.entries + number * 16;
	bool const pairs = hw.first || number < 0xF4;
	unsigned const color = e[6], code = e[7];
	struct Order o = { .mode = e[5], .pick = color & 15, .command = code & COMMAND, .plane = code & PLANE ? 0x10 : 0, .layer = (code >> 3 & 2) | code >> 7,
		.bank = (code & BANK_LOW) << 8 | (color & 0x80) << 8, .x = e[9], .y = e[8], .w = e[11] + 1, .h = e[10], .first = (unsigned) (e[12] << 8 | e[13]),
		.second = (unsigned) (e[14] << 8 | e[15]), .background = code & BACKGROUND, .group = e[5] & GROUP };
	if (pairs && number & 1) {
		memcpy(e - 16, e, 16);
	} else if (pairs && !hw.first) {
		o.group = e[16 + 5] & GROUP;
	}
	o.group = o.group && (!arcMameLike || (number != 0x1A && number != 0x1B));  // (the ship's flame, whose hits would crowd MAME's list)
	if (!o.h) {
		return;
	}
	if (o.background || o.command & 7) {
		background(&o);
	} else {
		object(&o, number);
	}
}

// The first game's backdrop: tiles of 5 by 48 dots of one color
static void backdropWrite(unsigned at, uint8_t data) {
	board.backdrop[at] = data;
	unsigned const n = at - 0x18;
	if (at >= 0x18 && n < 191 && n % 48 < 44) {
		for (unsigned row = 0; row < 48; row++) {
			for (unsigned column = 0; column < 5; column++) {
				*dotAt(2, (int) (n % 48 * 5 + 2 + column), (int) (n / 48 * 48 + 24 + row)) = (uint16_t) (COLOR | data);
			}
		}
	}
}

// --- The 6809's bus ---

static void soundLine(void) {
	const struct Ay8910* const last = &board.psg[CHIPS - 1].chip;
	bool const shut = !(last->regs[7] & 0x80) || last->regs[15] & 1;  // (nothing drives the gate until the program has set its pin up)
	bool const line = board.waiting && !shut;
	board.sound.nmi |= line && !board.line && !arcMameLike;
	board.line = line;
}

static void soundCommand(uint8_t data) {
	soundTo(arcTicks(&board.clock, board.cpu.clock));
	board.latch = data, board.waiting = 1;
	board.sound.nmi |= arcMameLike;  // (it has no gate)
	soundLine();
}

static uint8_t readOther(uint16_t at) {
	if (at < ENTRIES) {
		return at % 16 == 0 || at % 16 == 4 ? 1 : board.entries[at];  // (the chip is through with it: here it always is)
	}
	if (at >= 0xFFE0) {
		// Its address isn't the processor's own: only the first of the picture's two interrupts, and a reset, are at the usual places
		bool const other = (at & 0xE) == 0x8 || ((at & 0xE) == 0x6 && board.second);
		return hw.program[other ? at & ~0x10u : at];
	}
	if (at >= 0xFFC0) {
		return board.colors[at & (COLORS - 1)];
	}
	unsigned const n = at & 0xFF;
	switch (n) {
	case MAME_HIT: return arcMameLike && board.hitCount ? board.hits[--board.hitCount & (HITS - 1)] : board.io[n];
	case INPUTS: case INPUTS + 1: case INPUTS + 2: case INPUTS + 3: case INPUTS + 16: case INPUTS + 17: case INPUTS + 18: case INPUTS + 19:
		return (uint8_t) *hw.port[COINS + (n & 3)];
	case INPUTS + 20: return (uint8_t) ((*hw.port[SWITCHES_4] >> 5 & 1) | (*hw.port[COINS] >> 6 & 2) | (*hw.port[COINS] >> 4 & 4));
	case INPUTS + 21: case INPUTS + 22: case INPUTS + 23: return (uint8_t) *hw.port[SWITCHES_1 + n - (INPUTS + 21)];
	default: return board.io[n];
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at < ENTRIES) {
		board.entries[at] = data;
		if (at % 16 == 0) {
			draw(at / 16);
		}
		// The first game's interrupts would spoil its picture while it writes to the chip. (How the board keeps them off isn't known.)
		if (hw.first) {
			bool const through = at % 16 == 0 || (at % 16 == 4 && !data);
			board.quiet = through ? 0 : board.cpu.clock + QUIET;
			board.cpu.firq |= through && board.owed;
		}
		return;
	}
	if (at >> 8 == 0x1F) {
		backdropWrite(at & 0xFF, data);
		return;
	}
	if (at >= 0xFFC0) {
		board.colors[at & (COLORS - 1)] = at < 0xFFE0 ? data : board.colors[at & (COLORS - 1)];
		return;
	}
	if (at < 0xFF00) {
		return;
	}
	board.io[at & 0xFF] = data;
	switch (at & 0xFF) {
	case SOUND: soundCommand(data); break;
	case HIT_TAKEN: board.cpu.irq = 0; break;
	case TIME_TAKEN:
		board.owed -= board.owed != 0;
		board.cpu.firq = 0;
		break;
	default: break;
	}
}

// --- The sound's ---

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static int64_t soundSteps(void) {
	return arcCycles(&board.stepClock, arcTicks(&board.soundClock, arcZ80Now()));
}

static uint8_t soundRead(uint16_t at) {
	if (at == 0x5000) {
		board.waiting = 0;
		soundLine();
		return board.latch;
	}
	return at == 0x4801 || at == 0x4803 || at == 0x4805 ? psgRead(&board.psg[(at - 0x4800) / 2], &chip) : 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at < 0x4800 || at > 0x4805) {
		return;
	}
	unsigned const n = (at - 0x4800u) / 2;
	if (at & 1) {
		psgTo(&board.psg[n], &chip, soundSteps(), &noises[n]);
		psgWrite(&board.psg[n], &chip, data);
		soundLine();
	} else {
		psgAddress(&board.psg[n], data);
	}
}

static void soundAsks(int64_t now) {
	(void) now;
	board.sound.irq = 1, board.sound.event += SOUND_ASK;
}

static void soundTaken(void) {
	board.sound.irq = 0;
}

// --- The picture ---

// A line of a layer that moves, around the lines that are seen; nothing where it has no dot, or its first color
static void moving(uint16_t* to, unsigned layer, unsigned line, uint8_t x, uint8_t y, bool under) {
	unsigned const across = -x & 0xFFu, along = -y & 0xFFu, split = along < HEIGHT ? HEIGHT - along : 0;
	const uint16_t* const from = board.layers[layer] + (TOP + (line < split ? line + along : line - split)) * WIDTH;
	for (unsigned column = 0; column < WIDTH; column++) {
		uint16_t const dot = from[(column + across) % WIDTH];
		to[column] = dot || under ? dot : to[column];
	}
}

static void show(void) {
	static uint16_t dots[WIDTH];
	const uint8_t* const io = board.io;
	for (unsigned n = 0; n < COLORS; n++) {
		uint32_t const shade = hw.shades[COLOR + board.colors[n]];
		hw.shades[n] = hw.shades[n + BEHIND] = hw.shades[n + 2 * BEHIND] = hw.shades[n + MARKED] = shade;
	}
	for (unsigned line = 0; line < HEIGHT; line++) {
		const uint16_t *const front = board.layers[0] + (TOP + line) * WIDTH, *const next = board.layers[1] + (TOP + line) * WIDTH;
		uint32_t* const to = arcPicture + (size_t) line * WIDTH;
		for (unsigned x = 0; x < WIDTH; x++) {
			dots[x] = BLACK;
		}
		if (hw.first && io[LOOK] & 0x80) {
			moving(dots, 2, line, io[BACK_X], io[BACK_Y], true);
		} else if (!hw.first) {
			if (board.stars) {
				moving(dots, STARS + 1, line, io[STARS_X], io[STARS_Y], true);
				moving(dots, STARS, line, io[BACK_X], io[BACK_Y], false);
			}
			moving(dots, 2, line, io[BACK_X], io[BACK_Y], false);
		}
		for (unsigned x = 0; x < WIDTH; x++) {
			bool const over = next[x] && (hw.first || !(next[x] & BEHIND) || !dots[x]);
			to[x] = hw.shades[front[x] ? front[x] : over ? next[x] : dots[x]];
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.soundClock.hertz = SOUND_HERTZ, board.stepClock.hertz = STEP_HERTZ;
	board.clock.base = board.soundClock.base = board.stepClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arc6809Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	board.clock.rest %= BASE_HERTZ, board.soundClock.rest %= BASE_HERTZ, board.stepClock.rest %= BASE_HERTZ;
	clocksSet();
	board.sound.event = board.sound.event < -ARC_Z80_LATE || board.sound.event > SOUND_ASK ? SOUND_ASK : board.sound.event;
	board.quiet = board.quiet > CPU_HERTZ ? 0 : board.quiet;
	for (unsigned n = 0; n < CHIPS; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&noises[n]);
	}
	for (unsigned layer = 0; layer < LAYERS; layer++) {
		for (unsigned at = 0; at < WIDTH * LINES; at++) {
			board.layers[layer][at] = board.layers[layer][at] < BLACK ? board.layers[layer][at] : 0;
		}
	}
	board.second &= 1, board.stars &= 1, board.waiting &= 1, board.line &= 1;
}

static void unload(void) {
	free(hw.dots);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "IN3", "DSW1", "DSW2", "DSW3", "DSW4" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const graphics = arcMemory("gfx1");
	uint8_t* const was = malloc(GRAPHICS);
	memset(&hw, 0, sizeof(hw));
	hw.dots = malloc(DOTS);
	if (!was || !hw.dots || !program || program->size < PROGRAM || !sound || sound->size < 0x10000 || !graphics || graphics->size < GRAPHICS) {
		free(was);
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.first = !strcmp(arcGame.set->machine, "benberob");
	hw.program = program->data, hw.graphics = graphics->data;

	// The program's address and data lines are crossed, and the graphics are read from their ends
	memcpy(was, program->data, PROGRAM);
	for (unsigned at = 0; at < PROGRAM; at++) {
		static const uint8_t lines[10] = { 2, 9, 8, 7, 3, 6, 5, 4, 0, 1 }, pins[8] = { 3, 2, 4, 1, 5, 6, 7, 0 };  // the lowest first
		unsigned from = at & 0xFC00, data = 0;
		for (unsigned n = 0; n < 10; n++) {
			from |= (at >> lines[n] & 1) << n;
		}
		for (unsigned n = 0; n < 8; n++) {
			data |= (was[from] >> pins[n] & 1u) << n;
		}
		program->data[at] = (uint8_t) data;
	}
	memcpy(was, graphics->data, GRAPHICS);
	for (unsigned at = 0; at < UPPER; at++) {
		uint8_t const low = graphics->data[at] = was[UPPER - 1 - at], high = graphics->data[at + UPPER] = was[GRAPHICS - 1 - at];
		for (unsigned n = 0; n < 8; n++) {
			hw.dots[at * 8 + n] = (uint8_t) ((low >> n & 1) | (high >> n & 1) << 2);
		}
	}
	free(was);
	for (unsigned n = 0; n < 256; n++) {
		uint32_t const more = n >> 6, red = (n >> 2 & 12) | more, green = (n & 12) | more, blue = (n << 2 & 12) | more;
		hw.shades[GRAY + n] = (n >> 4) * 0x111111;
		hw.shades[COLOR + n] = (red << 16 | green << 8 | blue) * 0x11;
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc6809Map(&bus, 0x1000, 0xEFFF, program->data + 0x1000, NULL);
	arc6809Map(&bus, 0x1F00, 0x1FFF, board.backdrop, NULL);
	arc6809Map(&bus, 0xF000, 0xFEFF, board.ram, board.ram);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = nothing, soundBus.out = nowhere;
	soundBus.event = soundAsks, soundBus.acknowledge = soundTaken;
	arcZ80Map(&soundBus, 0x0000, 0x3FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x4000, 0x47FF, board.soundRam, board.soundRam);
	arcZ80Map(&soundBus, 0xE000, 0xEFFF, sound->data + 0xE000, NULL);  // (for a ROM that its makers tested it with)

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = (double) STEP_HERTZ / STEPS;
	arcOutput.aspect = 4.0 / 3.0;
	arcWatched[0] = (struct ArcWork) { board.entries, sizeof(board.entries), 0 };
	arcWork = arcWatched[1] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xF000 };
	arcWatched[2] = (struct ArcWork) { board.io, sizeof(board.io), 0xFF00 };
	arcWatched[3] = (struct ArcWork) { board.colors, sizeof(board.colors), 0xFFC0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned n = 0; n < CHIPS; n++) {
		arcStreamPart(&noises[n]);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	memset(board.io, 0xFF, sizeof(board.io));
	memcpy(board.backdrop, hw.program + 0x1F00, BACKDROP);
	arc6809Power(&board.cpu, &bus);
	arcZ80Power(&board.sound);
	board.sound.event = SOUND_ASK;
	for (unsigned n = 0; n < CHIPS; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&noises[n], arcOutput.soundRate, arcOutput.soundRate, 0.15 * 0.5);
	}
}

static void runTo(unsigned line) {
	uint64_t const ticks = (uint64_t) line * LINE;
	arc6809Run(&board.cpu, &bus, arcCycles(&board.clock, ticks));
	soundTo(ticks);
}

static void ask(bool second) {
	board.second = second;
	if (board.cpu.clock < board.quiet) {
		board.owed++;
	} else {
		board.cpu.firq = 1;
	}
}

// From the end of the lines that are seen to the next picture's. (When in it the interrupts come is a guess.)
static void frame(void) {
	clocksSet();
	board.hitCount = 0;
	runTo(LINES - BOTTOM + 56);
	ask(false);
	runTo(LINES - BOTTOM + 112);
	ask(true);
	runTo(LINES - BOTTOM + 168);
	arc6809Nmi(&board.cpu);
	runTo(LINES);
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	int64_t const end = arcCycles(&board.stepClock, TICKS_FRAME);
	for (unsigned n = 0; n < CHIPS; n++) {
		psgTo(&board.psg[n], &chip, end, &noises[n]);
	}
	unsigned const count = noises[0].count - 1;
	memset(sums, 0, 2 * count * sizeof(sums[0]));
	for (unsigned n = 0; n < CHIPS; n++) {
		arcStreamMix(&noises[n], sums, count);
	}
	arcSoundFinish(sums, count);
	int64_t const passed = arcClockFrame(&board.clock, TICKS_FRAME), steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	board.cpu.clock -= passed;
	board.quiet = board.quiet > passed ? board.quiet - passed : 0;
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	for (unsigned n = 0; n < CHIPS; n++) {
		psgFrame(&board.psg[n], steps);
	}
}

static void mode(void) {
}

const struct ArcBoard halleysBoard = { "Taito's boards with a drawing chip of 1984 to 1986", load, unload, power, frame, mode };
