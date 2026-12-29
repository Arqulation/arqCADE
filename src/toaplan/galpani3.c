/* Copyright (c) David Haywood, Uki
 * Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's kaneko/galpani3.cpp and kaneko_grap2.cpp (BSD-3-Clause). */

// Kaneko's board of 1995 with three pictures of 512 by 512 dots, each in a GRAP2 that unpacks it from a ROM and has 256 colors for it. A fourth
// memory says for each dot in which order the three are; the sprites are between them. A TOYBOX guards the 68000's program, and a YMZ280B makes
// the sound.

#include "galpani3.h"
#include "../ymz280b.h"
#include "dog.h"
#include "kanguard.h"
#include "rlespr.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = RLE_WIDTH, HEIGHT = RLE_HEIGHT,
	HERTZ = 33333333, LINE = 2143, LINES = 261,            // (as the board of the same year that has been measured, jchan's)
	LINES_MAME = 512, RATE_MAME = 60,
	CRYSTAL = 28636363,                                    // of which the 68000 has half
	SOUND_CRYSTAL = 33333000,                              // and the YMZ280B half of this one
	RAM = 0x8000, LIST = 0x2000, REGISTERS = 0x20, COLORS = 0x4000, SPRITES = LIST / RLE_SPRITE_WORDS,
	SIDE = 512, PICTURE = SIDE * SIDE, CHIPS = 3, CHIP_COLORS = 256,
	FIRST_LINE = 11, FIRST_DOT = 67, FIRST_ORDER = 66,     // where the screen's first dot is
	OLD_DOTS = 0x200,                                      // the chips' two small memories
};
struct Grap {
	uint16_t dots[PICTURE];
	uint16_t color[CHIP_COLORS + 1];                       // the last one is the color of all of it where the order says so
	uint16_t more[2][OLD_DOTS];                            // nobody knows what for
	uint16_t right, down, shown, light[2];                 // the two lights: which one a color has, its bit 15 says
	uint16_t from[2], line;                                // what is to be unpacked, and to where
	uint16_t turn;                                         // a bit that is another at each look
	uint16_t spare[2];
};

static struct {
	uint32_t ticks, line;
	int lines;
	const uint32_t* ports[3];
	const uint8_t* packed;
	uint32_t packedSize;
	struct RleWiring sprites;
	struct KanGuardWiring guard;
	struct Ymz280bRom samples;
} hw;
static struct {
	struct Arc68k m68;
	struct ArcClock clock, sound;
	struct Dog dog;                                        // (it sleeps until the program first shows a sign of life)
	uint16_t ram[RAM], guarded[RAM], color[COLORS], list[LIST], registers[REGISTERS];
	uint16_t order[PICTURE], orderRight, orderDown;
	uint8_t asks[6];                                       // each level of interrupt
	uint8_t late;
	uint8_t spare[5];
} board;
static struct Grap graps[CHIPS];
static struct RleSprites sprites;
static struct KanGuard guard;
static struct Eeprom settings;
static struct Ymz280b sound;
static struct ArcStream notes;
static struct Arc68kBus bus;

static void askSet(void) {
	int level = 5;
	while (level && !board.asks[level]) {
		level--;
	}
	arc68kIrq(&board.m68, level);
}

static void ask(unsigned level) {
	board.asks[level] = 1;
	askSet();
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static void acknowledge(int level) {
	board.asks[level < 6 ? level : 0] = 0;
	askSet();
}

static void soundTo(uint64_t ticks) {
	uint32_t i = notes.count;
	for (ymz280bTo(&sound, &hw.samples, arcCycles(&board.sound, ticks), &notes); i < notes.count; i++) {  // (one speaker)
		notes.left[i] = notes.right[i] = notes.left[i] + notes.right[i];
	}
}

// --- The GRAP2s ---

// From a place on to the picture's end: a byte with bit 7 says how many come as they are, another one how often the next is repeated.
static void unpack(struct Grap* g, uint32_t from, uint32_t to) {
	uint32_t const mask = hw.packedSize - 1;
	while (to < PICTURE) {
		uint8_t const code = hw.packed[from++ & mask];
		uint8_t const same = code & 0x80 ? 0 : hw.packed[from++ & mask];
		for (unsigned n = (code & 0x7F) + 1u; n && to < PICTURE; n--) {
			g->dots[to++] = code & 0x80 ? hw.packed[from++ & mask] : same;
		}
	}
}

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static uint16_t* grapWord(struct Grap* g, uint32_t at) {
	if (at < 0x400) {
		return &g->more[0][at / 2];
	} else if (at >= 0x800 && at < 0xC00) {
		return &g->more[1][(at - 0x800) / 2];
	} else if (at >= 0x80000 && at < 0x80200) {
		return &g->color[(at - 0x80000) / 2];
	}
	return NULL;
}

static uint16_t grapRead(struct Grap* g, uint32_t at) {
	const uint16_t* const word = grapWord(g, at);
	if (word) {
		return *word;
	} else if (at == 0xC04) {
		return g->shown;
	} else if (at == 0xC16) {  // (a program waits here until the chip has done something)
		g->turn ^= 1;
		return (uint16_t) (0xFFFE | (g->turn ^ 1));
	}
	return 0;
}

static void grapWrite(struct Grap* g, uint32_t at, uint16_t data, uint16_t mask) {
	uint16_t* const word = grapWord(g, at);
	if (word) {
		put(word, data, mask);
		return;
	}
	switch (at) {
	case 0x400: g->right = data; break;
	case 0xC00: g->down = data; break;
	case 0xC02: g->shown = data; break;
	case 0xC06: put(&g->color[CHIP_COLORS], data, mask); break;
	case 0xC10: case 0xC12: put(&g->light[at >> 1 & 1], data, mask); break;
	case 0xC18: case 0xC1A: put(&g->from[at >> 1 & 1], data, mask); break;
	case 0xC1C: put(&g->line, data, mask); break;
	case 0xC1E:
		if ((data & 0xF000) == 0x3000) {
			unpack(g, (uint32_t) g->from[0] << 16 | g->from[1], (data & 0x1FFu) | (g->line & 0x1FFu) << 9);
		}
		break;
	default: break;
	}
}

// --- The 68000's bus ---

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	if (address >= 0x800000 && address < 0xE00000) {
		return grapRead(&graps[(address - 0x800000) >> 21], address & 0x1FFFFF);
	} else if (address - 0x380000 < 2 * REGISTERS) {
		return board.registers[(address - 0x380000) / 2];
	} else if (address - 0xF00010 < 6) {
		return (uint16_t) *hw.ports[(address - 0xF00010) / 2];
	} else if (address == 0xF00040) {
		dogHears(&board.dog, nowTicks(), hw.ticks);
	}
	return 0;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	if (address >= 0x800000 && address < 0xE00000) {
		grapWrite(&graps[(address - 0x800000) >> 21], address & 0x1FFFFF, data, mask);
	} else if (address - 0x380000 < 2 * REGISTERS) {
		put(&board.registers[(address - 0x380000) / 2], data, mask);
	} else if (address >= 0x580000 && address <= 0x700000 && !(address & 0x7FFFE)) {
		kanGuardWrite(&guard, &hw.guard, (address >> 19) - (0x580000 >> 19), data, mask, board.guarded, &settings);
	} else if (address == 0xE80000) {
		board.orderRight = data;
	} else if (address == 0xE80002) {
		board.orderDown = data;
	} else if (address - 0xF00020 < 4 && mask & 0xFF) {
		soundTo(nowTicks());
		ymz280bWrite(&sound, &hw.samples, address >> 1 & 1, (uint8_t) data);
	} else if (address == 0xF00040) {
		dogHears(&board.dog, nowTicks(), hw.ticks);
	}
}

// --- The picture ---

static uint32_t colorOf(uint16_t x) {
	unsigned const green = x >> 10 & 31, red = x >> 5 & 31, blue = x & 31;
	return (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
}

static uint32_t mixed(uint32_t behind, uint32_t color, uint32_t part) {
	uint32_t const rest = 256 - part;
	return (((color & 0xFF00FF) * part + (behind & 0xFF00FF) * rest) >> 8 & 0xFF00FF) | (((color & 0xFF00) * part + (behind & 0xFF00) * rest) >> 8 & 0xFF00);
}

// A GRAP2's color made ready, with its light in the upper byte
static uint32_t readyOf(const struct Grap* g, unsigned dot) {
	uint16_t const color = g->color[dot];
	return (uint32_t) (g->light[color >> 15] & 0xFF) << 24 | colorOf(color);
}

static inline uint32_t grapOver(uint32_t behind, uint32_t ready) {
	uint32_t const light = ready >> 24, color = ready & 0xFFFFFF;
	return !light ? behind : light == 0xFF ? color : mixed(behind, color, light);
}

// What the fourth memory's bytes were seen to stand for: the chips from the back to the front, and how many of them have but one color
static const struct Order {
	uint8_t chip[CHIPS], plain;
} orders[] = { { { 0, 1, 2 }, 0 }, { { 2, 0, 1 }, 0 }, { { 0, 1, 2 }, 2 }, { { 1, 0, 2 }, 0 } };

static void aroundTo(uint16_t* to, const uint16_t* row, unsigned at) {  // a line of the screen out of one that goes around
	unsigned const first = SIDE - at % SIDE < WIDTH ? SIDE - at % SIDE : WIDTH;
	memcpy(to, row + at % SIDE, first * sizeof(*to));
	memcpy(to + first, row, (WIDTH - first) * sizeof(*to));
}

static inline bool eightClear(const uint16_t* dots) {      // in their lower halves
	uint64_t parts[2];
	memcpy(parts, dots, sizeof(parts));
	return !((parts[0] | parts[1]) & UINT64_C(0x00FF00FF00FF00FF));
}

static void draw(void) {
	uint32_t ready[CHIPS][CHIP_COLORS + 1];
	rleDraw(&sprites, &hw.sprites, board.list, SPRITES, board.registers);
	if (arcPictureSkipped) {  // (what the sprites' chip has drawn stays for the next picture)
		return;
	}
	for (unsigned i = 0; i < CHIPS; i++) {
		for (unsigned n = 0; n <= CHIP_COLORS; n++) {
			ready[i][n] = readyOf(&graps[i], n);
		}
	}
	for (int y = 0; y < HEIGHT; y++) {
		const uint16_t* const sprite = rleLine(&sprites, y);
		uint16_t order[WIDTH], rows[CHIPS][WIDTH];
		uint8_t depths[WIDTH / 8 + 1] = { 0 };             // of each eight dots of the sprites: which of the four they have
		aroundTo(order, board.order + (y + board.orderDown + FIRST_LINE) % SIDE * SIDE, board.orderRight + FIRST_ORDER);
		for (unsigned i = 0; i < CHIPS; i++) {
			if (graps[i].shown) {
				aroundTo(rows[i], graps[i].dots + (y + graps[i].down + FIRST_LINE) % SIDE * SIDE, graps[i].right + FIRST_DOT);
			}
		}
		for (int x = 0; x < WIDTH; x++) {
			if (!(x & 7) && x + 8 <= WIDTH && eightClear(sprite + x)) {
				x += 7;
				continue;
			}
			depths[x / 8] |= sprite[x] & 0xFF ? 1 << (sprite[x] >> 14) : 0;
		}
		uint32_t* const out = arcPicture + y * WIDTH;
		for (int x = 0, end; x < WIDTH; x = end) {
			// The dots up to where the order is another
			unsigned const kind = order[x] & 0xFF;
			for (end = x + 1; end < WIDTH && (order[end] & 0xFF) == kind; end++) {
			}
			const struct Order* const o = &orders[kind == 0x0F ? 1 : kind == 0xCF ? 2 : kind == 0x30 ? 3 : 0];
			uint32_t line[WIDTH];
			memset(line, 0, sizeof(line[0]) * (size_t) (end - x));
			for (unsigned i = 0; i <= CHIPS; i++) {
				for (int k = x; k < end; k++) {
					if (!(depths[k / 8] >> i & 1)) {
						k |= 7;
						continue;
					}
					line[k - x] = sprite[k] & 0xFF && sprite[k] >> 14 == i ? colorOf(board.color[sprite[k] & (COLORS - 1)]) : line[k - x];
				}
				const struct Grap* const g = i < CHIPS ? &graps[o->chip[i]] : NULL;
				if (g && g->shown) {
					const uint16_t* const from = rows[o->chip[i]];
					const uint32_t* const colors = ready[o->chip[i]];
					for (int k = x; k < end; k++) {
						if (i && i >= o->plain && k + 8 <= end && eightClear(from + k)) {
							k += 7;
							continue;
						}
						unsigned const n = i < o->plain ? CHIP_COLORS : from[k] & 0xFF;
						line[k - x] = n || !i ? grapOver(line[k - x], colors[n]) : line[k - x];
					}
				}
			}
			memcpy(out + x, line, sizeof(line[0]) * (size_t) (end - x));
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CRYSTAL / 2 * arcCpuPercent / 100, board.clock.base = hw.ticks;
	board.sound.hertz = SOUND_CRYSTAL / 2, board.sound.base = hw.ticks;
}

static void stateLoaded(void) {
	arc68kLoaded(&board.m68);
	board.clock.rest %= hw.ticks, board.sound.rest %= hw.ticks;
	clocksSet();
	dogLoaded(&board.dog, hw.ticks);
	kanGuardLoaded(&guard);
	eepromLoaded(&settings);
	ymz280bLoaded(&sound);
	arcStreamLoaded(&notes);
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool partsLoad(void) {
	static const char* const ports[3] = { "P1", "P2", "COIN" };
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const packed = arcMemory("rlebg"), *const packedSprites = arcMemory("spritegen"), *const samples = arcMemory("ymz");
	hw.guard.kind = TOYBOX_FIRST;
	if (!program || program->size < 0x180000 || !packed || !packedSprites || !samples || !kanGuardLoad(&hw.guard)) {
		return false;
	}
	hw.packed = packed->data, hw.packedSize = (uint32_t) packed->size;
	hw.sprites = (struct RleWiring) { .rom = packedSprites->data, .size = (uint32_t) packedSprites->size };
	hw.samples = (struct Ymz280bRom) { samples->data, (uint32_t) samples->size, NULL };
	for (unsigned i = 0; i < 3; i++) {
		hw.ports[i] = arcPort(ports[i]);
	}
	arcWordsToHost(program->data, program->size);
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0x000000, 0x17FFFF, program->data, NULL);
	arc68kMap(&bus, 0x200000, 0x20FFFF, board.ram, board.ram);
	arc68kMap(&bus, 0x280000, 0x287FFF, board.color, board.color);
	arc68kMap(&bus, 0x300000, 0x303FFF, board.list, board.list);
	arc68kMap(&bus, 0x400000, 0x40FFFF, board.guarded, board.guarded);
	for (uint32_t i = 0; i < CHIPS; i++) {
		arc68kMap(&bus, 0x900000 + 0x200000 * i, 0x97FFFF + 0x200000 * i, graps[i].dots, graps[i].dots);
	}
	arc68kMap(&bus, 0xE00000, 0xE7FFFF, board.order, board.order);
	return true;
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	hw.lines = arcMameLike ? LINES_MAME : LINES, hw.line = LINE;
	hw.ticks = arcMameLike ? RATE_MAME * LINES_MAME * LINE : HERTZ;
	if (strcmp(arcGame.set->machine, "galpani3") || !partsLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	memset(settings.data, 0xFF, sizeof(settings.data));
	arcKept = (struct ArcKept) { settings.data, sizeof(settings.data) };
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) hw.ticks / hw.line / hw.lines;
	arcOutput.soundRate = SOUND_CRYSTAL / 2.0 / YMZ280B_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { ARC_BIG(board.ram), sizeof(board.ram), 0x200000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.guarded, sizeof(board.guarded), 0x400000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0x280000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.list, sizeof(board.list), 0x300000 };
	for (unsigned i = 0; i < CHIPS; i++) {  // (the part of each picture that begins the screen's second quarter)
		arcWatched[4 + i] = (struct ArcWork) { (uint8_t*) (graps[i].dots + 0x10000), 0x8000, 0x920000 + 0x200000 * i };
	}
	arcWatched[7] = (struct ArcWork) { (uint8_t*) (board.order + 0x10000), 0x8000, 0xE20000 };
	arcStatePart(graps, sizeof(graps), NULL);
	arcStatePart(&sprites, sizeof(sprites), NULL);
	arcStatePart(&guard, sizeof(guard), NULL);
	arcStatePart(&settings, sizeof(settings), NULL);
	arcStatePart(&sound, sizeof(sound), NULL);
	arcStreamPart(&notes);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(graps, 0, sizeof(graps));
	memset(&sprites, 0, sizeof(sprites));
	clocksSet();
	kanGuardPower(&guard);
	eepromPower(&settings, EEPROM_WORDS);
	ymz280bPower(&sound);
	arcStreamSet(&notes, arcOutput.soundRate, arcOutput.soundRate, YMZ280B_GAIN);
	arc68kPower(&board.m68, &bus);
	dogPower(&board.dog, false, hw.ticks);
	board.late = arcMameLike;  // (its screens start at a blank that nobody is told of)
}

// What the watchdog resets
static void bitten(uint64_t ticks) {
	soundTo(ticks);
	int64_t const at = sound.at;
	ymz280bPower(&sound);
	sound.at = at;
	kanGuardPower(&guard);
	arc68kReset(&board.m68, &bus);
	dogPower(&board.dog, false, hw.ticks);
}

static void runTo(uint32_t ticks) {
	for (int64_t at = board.dog.bites; at <= ticks; at = board.dog.bites) {
		arc68kRun(&board.m68, &bus, arcCycles(&board.clock, (uint64_t) at));
		if (board.dog.bites == at) {
			bitten((uint64_t) at);
		}
	}
	arc68kRun(&board.m68, &bus, arcCycles(&board.clock, ticks));
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	static const struct { uint8_t line, level; } asked[3] = { { 240, 2 }, { 0, 3 }, { 128, 5 } };
	clocksSet();
	for (unsigned i = 0; i < 3; i++) {
		runTo((uint32_t) ((asked[i].line - HEIGHT + hw.lines) % hw.lines) * hw.line);
		if (i || !board.late) {
			ask(asked[i].level);
		}
	}
	board.late = 0;
	uint32_t const end = (uint32_t) hw.lines * hw.line;
	runTo(end);
	soundTo(end);
	draw();
	unsigned const n = notes.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcSoundFinish(sums, n);
	ymz280bFrame(&sound, arcClockFrame(&board.sound, end));
	arc68kFrame(&board.m68, arcClockFrame(&board.clock, end));
	dogFrame(&board.dog, end);
}

static void mode(void) {
}

const struct ArcBoard galpani3Board = { "Kaneko's board with three GRAP2s", load, unload, power, frame, mode };
