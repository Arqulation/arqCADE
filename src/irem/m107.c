/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's irem/m107.cpp (BSD-3-Clause). */

// Irem's M107 of 1993: the M92 (m92.c) with a faster V33, four maps of tiles, whose lines can also be chosen one by one, twice as many
// colors and twice as many sprites. Some boards have a ROM that says what tiles a sprite is made of. The sound is the M92's, on two speakers.

#include "m107.h"
#include "../cpunec.h"
#include "../pic8259.h"
#include "planes.h"
#include "v35sound.h"

#include <stdio.h>
#include <string.h>

enum {
	DOT = 4, LINE = 424 * DOT, BLANK = 248,
	BASE_HERTZ = 26666666, LINES = 262,             // a tick: the M92's crystal's, whose raster this is taken to be
	MAME_HERTZ = 60 * 256 * LINE, MAME_LINES = 256, // MAME's guess: 60 pictures a second, of 256 lines
	MAME_FLAG = 65126,                              // and of 2,500 microseconds in which its flag shows the blank
	TOP = 8, LEFT = 80, WIDTH = 320, HEIGHT = 240,
	WORK = 0x10000, MAPS = 0x10000, BANK = 0x20000,
	COLORS = 0x800, LIST = 0x800,                   // words
	LAYERS = 4, CONTROLS = 16,
};
enum Port { PLAYERS12, COINS, SWITCHES, PLAYERS34, SWITCHES0, SWITCHES1, SWITCHES2, INPUTS0, INPUTS1, PORTS };
enum Kind {
	BANKED = 1,       // 128 KiB of the program come in banks
	TABLE = 2,        // a ROM has the sprites' parts
	SWAPPED = 4,      // the sprites' ROMs are of 16 bits, with the bytes the other way round
	MORE = 8,         // more switches and inputs, and the DIP switches unlike the others'
};
static const struct Machine {
	const char* name;
	uint32_t hertz;
	uint8_t cipher, kind;
} machines[] = {
	{ "airass", 14000000, IREM_011, TABLE }, { "firebarr", 14000000, IREM_019, TABLE | SWAPPED },
	{ "dsoccr94", 10000000, IREM_026, BANKED }, { "wpksoc", 14000000, IREM_024, MORE | SWAPPED },
};

enum { SCROLL_Y = 0, SCROLL_X = 1, LAYER = 8, RASTER = 15 };  // among the sixteen: two for each map, one more for each, the line that interrupts
static struct {
	struct ArcNec cpu;
	struct ArcClock clock, soundClock;
	struct Pic8259 pic;
	int32_t raster;
	uint8_t work[WORK], maps[MAPS];
	uint16_t sprites[LIST], copied[LIST], palette[COLORS];
	uint16_t control[CONTROLS];
	uint8_t bank, shown;               // … and whether sprites are
	uint8_t copies, late;
	uint8_t spare[4];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	uint8_t* program;
	const struct ArcMemory* parts;
	struct ArcTiles tiles, bodies;
	uint16_t kinds[2][2][16];          // of the last map and the others, by a tile's group and a dot's number: CLEAR, ABOVE and UPPER
} hw;
static struct ArcNecBus bus;

static inline unsigned word(const uint8_t* at) {
	return at[0] | (unsigned) at[1] << 8;
}

static inline void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcNecNow());
}

static int64_t soundAt(uint64_t ticks) {
	return arcCycles(&board.soundClock, ticks);
}

static inline int lines(void) {
	return arcMameLike ? MAME_LINES : LINES;
}

// --- The picture ---

enum {
	NUMBER = COLORS - 1,
	CLEAR = 0x8000, ABOVE = 0x4000, UPPER = 0x2000,  // a map's dot isn't there; or it is, above the other maps and the sprites; its tile is of those that are
	FREE = 0x8000,                                   // a sprite's that nothing hides
};
static uint16_t bodies[HEIGHT][WIDTH], dots[HEIGHT][WIDTH];
static uint32_t hues[COLORS];
static int drawn;                          // the lines that are, since the last blank

static void hueSet(unsigned at) {
	uint32_t const c = board.palette[at];
	uint32_t const rgb = (c & 31) << 16 | (c >> 5 & 31) << 8 | (c >> 10 & 31);
	hues[at] = rgb << 3 | (rgb >> 2 & 0x070707);
}

// The switch alone turns the picture round
static bool turned(void) {
	return !arcMameLike && !(hw.machine->kind & MORE) && !(*hw.port[SWITCHES] & 0x100);
}

struct Body {                              // a column of tiles, from the lowest one's place upwards
	unsigned tile;
	int x, y;
	uint8_t count;
	bool flipX, flipY;
};

static void columnDraw(struct ArcCanvas* c, const struct Body* b, const uint16_t* pens) {
	for (int i = 0; i < b->count; i++) {
		int const y = ((b->y - 16 * i) & 511) - TOP;
		unsigned const tile = b->tile + (unsigned) (b->flipY ? i : b->count - 1 - i);
		arcDraw(c, &hw.bodies, tile, pens, b->flipX, b->flipY, b->x - LEFT, y);
		arcDraw(c, &hw.bodies, tile, pens, b->flipX, b->flipY, b->x - LEFT, y - 512);
	}
}

// The parts that the ROM has for a sprite's number, eight bytes each, up to the one that is marked as the last
static void partsDraw(struct ArcCanvas* c, const struct Body* b, const uint16_t* pens) {
	const uint8_t* const rom = hw.parts->data;
	size_t const start = b->tile * 8;
	if (start + 8 > hw.parts->size || !(rom[start + 1] | rom[start + 3] | rom[start + 5] | rom[start + 7])) {
		return;
	}
	size_t end = start;
	while (!(rom[end + 1] & 0x80) && end + 16 <= hw.parts->size) {
		end += 8;
	}
	for (size_t at = end + 8; at > start;) {   // (the first lies above the others)
		at -= 8;
		const uint8_t* const p = rom + at;
		int const across = (int) word(p + 6), up = (int) word(p + 2), count = 1 << (p[3] >> 1 & 3);
		struct Body const part = {
			.tile = word(p + 4), .count = (uint8_t) count, .flipX = b->flipX != (p[1] & 1), .flipY = b->flipY != (p[1] >> 1 & 1),
			.x = (b->x + (b->flipX ? -across - 16 : across)) & 511, .y = b->y + (b->flipY ? up + 16 * count - 1 : -up),
		};
		columnDraw(c, &part, pens);
	}
}

static void bodyDraw(struct ArcCanvas* c) {
	for (unsigned at = LIST; at;) {            // (and so does the first of the sprites)
		at -= 4;
		const uint16_t* const s = board.copied + at;
		if (!(s[0] & 511) || !(s[3] & 511)) {
			continue;
		}
		struct Body const b = {
			.tile = s[1] & 0x7FFF, .x = (s[3] & 511) - 16, .y = 384 - 16 - (s[0] & 511), .count = (uint8_t) (1 << (s[0] >> 11 & 3)),
			.flipX = s[2] & 0x100, .flipY = s[2] & 0x200,
		};
		uint16_t pens[16] = { ARC_CLEAR };
		for (unsigned i = 1; i < 16; i++) {
			pens[i] = (uint16_t) ((s[2] & 0x7F) << 4 | i | (s[2] & 0x80 ? FREE : 0));
		}
		if (hw.parts) {
			partsDraw(c, &b, pens);
		} else {
			columnDraw(c, &b, pens);
		}
	}
}

static void mapLine(uint16_t* to, unsigned layer, unsigned line) {
	unsigned const how = board.control[LAYER + layer];
	unsigned down = line + 128 + board.control[2 * layer + SCROLL_Y];
	unsigned across = board.control[2 * layer + SCROLL_X] + iremDot(turned(), LEFT, WIDTH, 2 * (int) layer - 3);
	if (how & 0x80) {
		for (int x = 0; x < WIDTH; x++) {
			to[x] = CLEAR;
		}
		return;
	}
	if (how & 1) {
		across += word(board.maps + 0xE000 + 0x200 * layer + (2 * line & 0x1FE));
	}
	if (how & 2) {
		down += word(board.maps + 0xE800 + 0x200 * layer + (2 * line & 0x1FE));
	}
	unsigned const row = (how >> 8 & 15) * 0x1000 + (down >> 3 & 63) * 256;
	for (int x = 0; x < WIDTH;) {
		const uint8_t* const cell = board.maps + ((row + (across >> 3 & 63) * 4) & (MAPS - 1));
		unsigned const look = word(cell + 2), code = word(cell) | (look & 0x1000) << 4, color = (look & 0x7F) << 4;
		const uint16_t* const kinds = hw.kinds[layer == LAYERS - 1][look >> 9 & 1];
		const uint8_t* const from = hw.tiles.dots + (size_t) (code % hw.tiles.count) * 64 + (look & 0x800 ? ~down & 7 : down & 7) * 8;
		int n = 8 - (int) (across & 7), at = look & 0x400 ? (int) (~across & 7) : (int) (across & 7);
		int const move = look & 0x400 ? -1 : 1;
		n = n < WIDTH - x ? n : WIDTH - x;
		for (int i = 0; i < n; i++, at += move) {
			to[x + i] = (uint16_t) (color | from[at] | kinds[from[at]]);
		}
		x += n, across += (unsigned) n;
	}
}

static void lineDraw(int y) {
	uint16_t line[LAYERS][WIDTH];
	bool const last = !(board.control[LAYER + LAYERS - 1] & 0x80);
	for (unsigned l = 0; l < LAYERS; l++) {
		mapLine(line[l], l, (unsigned) y + TOP);
	}
	for (int x = 0; x < WIDTH; x++) {
		uint16_t const a = line[0][x], b = line[1][x], c = line[2][x], d = line[3][x], body = bodies[y][x];
		uint16_t const rest = last ? d : c & UPPER ? 0 : c;  // (without the last map, the third one's clear dots have their tile's color)
		uint16_t const lower = !(a & CLEAR) ? a : !(b & CLEAR) ? b : !(c & CLEAR) ? c : rest;
		uint16_t const dot = a & ABOVE ? a : b & ABOVE ? b : c & ABOVE ? c : lower;
		dots[y][x] = (body && (body & FREE || !((a | b | c | d) & ABOVE)) ? body : dot) & NUMBER;
	}
}

static void paint(int from, int to) {
	if (arcPictureSkipped) {
		return;
	}
	bool const round = turned();
	for (int y = from; y < to; y++) {
		uint32_t* const line = arcPicture + (round ? HEIGHT - 1 - y : y) * WIDTH;
		for (int x = 0; x < WIDTH; x++) {
			line[round ? WIDTH - 1 - x : x] = hues[dots[y][x]];
		}
	}
}

static void drawTo(int until) {
	until = until < HEIGHT ? until : HEIGHT;
	if (until <= drawn) {
		return;
	}
	int const from = turned() ? HEIGHT - until : drawn, end = turned() ? HEIGHT - drawn : until;
	drawn = until;
	struct ArcCanvas canvas = { .dots = bodies[0], .width = WIDTH, .height = HEIGHT, .left = 0, .top = from, .right = WIDTH, .bottom = end };
	memset(bodies[from], 0, sizeof(bodies[0]) * (size_t) (end - from));
	if (board.shown) {
		bodyDraw(&canvas);
	}
	for (int y = from; y < end; y++) {
		lineDraw(y);
	}
	if (!arcMameLike) {
		paint(from, end);
	}
}

// Before something changes that the picture is made of: what the screen has shown is drawn. (MAME draws at the lines that interrupt, and
// has one set of colors for the whole of a picture.)
static void changes(void) {
	if (!arcMameLike) {
		uint64_t const now = nowTicks();
		drawTo((int) (now / LINE) - (LINES - BLANK) - TOP + (now % LINE >= LEFT * DOT));
	}
}

static void interrupts(void) {
	board.cpu.irq = pic8259Irq(&board.pic);
}

static void copyEnd(int64_t now) {
	(void) now;
	board.cpu.event = INT64_MAX;
	board.copies = 0;
}

// --- The main processor's bus ---

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	if (address >= 0xF8000 && address < 0xF9000) {
		return board.sprites[address >> 1 & (LIST - 1)];
	}
	if (address >= 0xF9000 && address < 0xFA000) {
		return board.palette[address >> 1 & (COLORS - 1)];
	}
	return hw.machine->kind & MORE && address >= 0xF0000 && address < 0xF0006 ? (uint16_t) *hw.port[SWITCHES0 + (address >> 1 & 3)] : 0;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	if (address >= 0xF8000 && address < 0xF9000) {
		put(&board.sprites[address >> 1 & (LIST - 1)], data, mask);
	} else if (address >= 0xF9000 && address < 0xFA000) {
		unsigned const at = address >> 1 & (COLORS - 1);
		changes();
		put(&board.palette[at], data, mask);
		hueSet(at);
	}
}

static void bankSet(void) {
	if (hw.machine->kind & BANKED) {
		arcNecMap(&bus, 0xA0000, 0xBFFFF, hw.program + 0x80000 + board.bank * BANK, NULL);
	}
}

static void answered(void) {
	pic8259Line(&board.pic, 3, v35SoundAnswers());
	interrupts();
}

// The programs wait for this bit before they have the sprites copied: the M92 has it, and it is the copying's end there. (MAME shows the
// blank in it.)
static bool ready(void) {
	return arcMameLike ? nowTicks() < MAME_FLAG : !board.copies;
}

static uint16_t portIn(uint16_t port, uint16_t mask) {
	bool const low = mask & 0x00FF, more = hw.machine->kind & MORE;
	switch (port) {
	case 0x00: return (uint16_t) *hw.port[PLAYERS12];
	case 0x02: return (uint16_t) ((*hw.port[COINS] & 0xFF7F) | (ready() ? 0x80 : 0));
	case 0x04: return (uint16_t) *hw.port[SWITCHES];
	case 0x06: return (uint16_t) *hw.port[PLAYERS34];
	case 0x08:
		if (low) {
			uint8_t const data = v35SoundAnswer(soundAt(nowTicks()));
			answered();
			return data;
		}
		return 0;
	case 0x40: case 0x42:
		if (low) {
			uint8_t const data = pic8259Read(&board.pic, port >> 1 & 1);
			interrupts();
			return data;
		}
		return 0;
	case 0xC0: return more ? (uint16_t) *hw.port[INPUTS0] : 0;
	case 0xC2: return more ? (uint16_t) *hw.port[INPUTS1] : 0;
	default: return 0;
	}
}

static void copy(uint16_t how) {
	changes();
	board.shown = !(how & 0x1000);
	memcpy(board.copied, board.sprites, sizeof(board.copied));
	board.copies = 1;                      // (for half a dot a word, as on the M92)
	board.cpu.event = arcCycles(&board.clock, nowTicks() + LIST * (DOT / 2));
}

static void portOut(uint16_t port, uint16_t data, uint16_t mask) {
	bool const low = mask & 0x00FF;
	if (port >= 0x80 && port < 0xA0) {
		unsigned const at = port >> 1 & 15;
		changes();
		put(&board.control[at], data, mask);
		if (at == RASTER) {
			board.raster = board.control[at] - 128;
			pic8259Line(&board.pic, 2, false);
			interrupts();
		}
		return;
	}
	switch (port) {
	case 0x00:
		if (low) {
			v35SoundSend(soundAt(nowTicks()), (uint8_t) data);
		}
		break;
	case 0x06:
		if (low) {
			board.bank = data >> 1 & 3;
			bankSet();
		}
		break;
	case 0x40: case 0x42:
		if (low) {
			pic8259Write(&board.pic, port >> 1 & 1, (uint8_t) data);
			interrupts();
		}
		break;
	case 0xB0:
		if (low) {
			copy(data);
		}
		break;
	case 0xC0:
		v35SoundReset(soundAt(nowTicks()), !(data & mask));
		break;
	default:
		break;
	}
}

static uint8_t vector(void) {
	uint8_t const number = pic8259Acknowledge(&board.pic);
	interrupts();
	return number;
}

// --- Loading ---

static void clocksSet(void) {
	uint64_t const base = arcMameLike ? MAME_HERTZ : BASE_HERTZ;
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.clock.base = base;
	board.soundClock.hertz = V35SOUND_HERTZ, board.soundClock.base = base * V35SOUND_DIVIDER;
	board.clock.rest %= board.clock.base, board.soundClock.rest %= board.soundClock.base;
}

static void stateLoaded(void) {
	clocksSet();
	board.bank &= 3, board.shown &= 1, board.copies &= 1, board.late &= 1;
	bankSet();
	arcNecLoaded(&board.cpu, &bus);
	pic8259Loaded(&board.pic);
	for (unsigned i = 0; i < COLORS; i++) {
		hueSet(i);
	}
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	const struct ArcMemory* const from = arcMemory("tiles");
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 4, .count = from ? from->size / 32 : 0, .step = 256, .plane = { 8, 0, 24, 16 } };
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = i, l.y[i] = i * 32;
	}
	return arcTilesLoad(&hw.tiles, from, &l);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1_P2", "COINS_DSW3", "DSW", "P3_P4", "WPK_DSW0", "WPK_DSW1", "WPK_DSW2", "WPK_IN0", "WPK_IN1" };
	struct ArcMemory* const program = arcMemory("maincpu");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, arcGame.set->machine) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	unsigned const kind = m ? m->kind : 0;
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = arcMameLike ? 60 : (double) BASE_HERTZ / (LINE * LINES);
	arcOutput.soundRate = V35SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	hw.parts = kind & TABLE ? arcMemory("sprtable") : NULL;
	bool good = m && program && program->size >= 0x100000 && (hw.parts || !(kind & TABLE));
	good = good && tilesLoad() && iremPlanes(&hw.bodies, "sprites", kind & SWAPPED ? IREM_BODIES_SWAPPED : IREM_BODIES) && v35SoundLoad((enum IremCipher) m->cipher);
	if (!good) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned last = 0; last < 2; last++) {
		for (unsigned upper = 0; upper < 2; upper++) {
			for (unsigned dot = 0; dot < 16; dot++) {
				hw.kinds[last][upper][dot] = (uint16_t) ((upper ? UPPER : 0) | (!dot && !last ? CLEAR : upper ? ABOVE : 0));
			}
		}
	}

	hw.program = program->data;
	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_V33;
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.vector = vector, bus.event = copyEnd;
	arcNecMap(&bus, 0x00000, kind & MORE ? 0x7FFFF : kind & BANKED ? 0x9FFFF : 0xBFFFF, program->data, NULL);
	arcNecMap(&bus, 0xD0000, 0xDFFFF, board.maps, board.maps);
	arcNecMap(&bus, 0xE0000, 0xEFFFF, board.work, board.work);
	arcNecMap(&bus, 0xFFC00, 0xFFFFF, program->data + 0x7FC00, NULL);
	bankSet();

	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, 0xE0000 };
	arcWatched[1] = (struct ArcWork) { board.maps, MAPS, 0xD0000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.sprites, sizeof(board.sprites), 0xF8000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.palette, sizeof(board.palette), 0xF9000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.control, sizeof(board.control), 0x80 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	pic8259Reset(&board.pic);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
	for (unsigned i = 0; i < COLORS; i++) {
		hueSet(i);
	}
	bankSet();
	arcNecPower(&board.cpu, &bus);
	board.cpu.event = INT64_MAX;
	v35SoundPower(true);
}

static int interrupting(void) {  // the line that does, and what planes.h says of it
	return turned() ? 255 - board.raster : board.raster;
}

// From one blank's start to the next
static void frame(void) {
	uint64_t const length = (uint64_t) lines() * LINE;
	clocksSet();
	drawn = 0;
	for (int n = 0; n < lines(); n++) {
		int const line = (BLANK + n) % lines();
		uint64_t const end = (uint64_t) (n + 1) * LINE;
		if (!board.late || line < BLANK) {
			if (line == interrupting()) {      // (its request stays until the next line is chosen, or the blank)
				if (arcMameLike && line < BLANK) {
					drawTo(line + 1 - TOP);
				}
				pic8259Line(&board.pic, 2, true);
			} else {
				pic8259Line(&board.pic, 0, line == BLANK);
				if (line == BLANK) {
					pic8259Line(&board.pic, 2, false);
				}
			}
			interrupts();
		}
		arcNecRun(&board.cpu, &bus, arcCycles(&board.clock, end));
		v35SoundTo(soundAt(end));
		answered();
	}
	board.late = 0;
	drawTo(HEIGHT);
	if (arcMameLike) {
		paint(0, HEIGHT);
	}
	arcNecFrame(&board.cpu, &bus, arcClockFrame(&board.clock, length));
	int64_t const end = soundAt(length);
	v35SoundFrame(end, arcClockFrame(&board.soundClock, length));
}

static void mode(void) {
}

const struct ArcBoard m107Board = { "Irem's M107", load, unload, power, frame, mode };
