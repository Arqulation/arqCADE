/* Copyright (c) Paul Leaman, Curt Coder
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's capcom/sidearms.cpp and sidearms_v.cpp (BSD-3-Clause). */

// Capcom's board of 1986 with a Z80 and a picture of 384 dots by 224: characters, a map of tiles of 32 dots that is in ROM, objects whose
// list is copied when the program asks for it, and stars that a few counters make out of a ROM. Another maker's three later games are on
// copies of it, without the stars; the last has a YM2151.

#include "sidearms.h"
#include "capsound.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 8000000, LINE = 512, LINES = 256, CYCLES_FRAME = LINES * LINE,  // its Z80's clock is also the dots'
	WIDTH = 384, LEFT = 64, TOP = 16, HEIGHT = 224, END = TOP + HEIGHT,  // the blank starts with line END, and so does a frame
	HALFWAY = 112, SOUND_HERTZ = 4000000,
	RAM = 0x1000, OBJECTS = 0x1000, TEXT = 0x800, COLORS = 0x400, BANK = 0x4000, BANKS = 6, PORTS = 8, PENS = 64, STARS = 0x1000,
};
enum Layer { FRONT, BACK, OBJECT, LAYERS };                  // characters, the map, objects
enum { RESETS = 0x10, STARRY = 0x20, WITH_TEXT = 0x40, TURNED = 0x80 };  // of `control`
enum { WITH_MAP = 1, WITH_OBJECTS = 2 };                     // of `layers`

static struct {
	struct ArcZ80 cpu;
	struct CapSound sound;
	uint8_t ram[RAM], objects[OBJECTS], text[2 * TEXT];      // the characters, then how they look
	uint8_t colors[2 * COLORS];                              // the lower halves first
	uint8_t shown[OBJECTS];                                  // the list as last copied
	uint8_t scroll[4], bank, control, layers;
	uint8_t starsHalf, starsDown;                            // which half of a line's stars the ROM gives; how far they have moved
	uint16_t starsAcross;                                    // 9 bits
	uint8_t late, spare[4];
} board;
static struct {
	const uint8_t *program, *map, *stars;                    // stars: NULL on the copies
	bool crossed, last;                                      // the copy that reads a bit of each port at a time; the last game's board
	bool layered;                                            // the objects' list is in four parts
	const uint32_t* port[PORTS];
	uint32_t blank[PORTS];                                   // the bits of them that are the picture's blank
	struct ArcTiles tiles[LAYERS];
	uint16_t pens[LAYERS][PENS][16];
	uint32_t shades[COLORS];
} hw;
static struct ArcZ80Bus bus;
static struct CapSoundWiring wiring;
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };

// --- The first Z80 ---

static void bankSet(void) {
	arcZ80Map(&bus, 0x8000, 0xBFFF, board.bank < BANKS ? hw.program + 0x8000 + board.bank * BANK : NULL, NULL);
}

static void shadeSet(unsigned n) {
	unsigned const low = board.colors[n], high = board.colors[COLORS + n];
	hw.shades[n] = ((low >> 4) << 16 | (low & 15) << 8 | (high & 15)) * 0x11;
}

static void controlWrite(uint8_t data) {
	bool const copy = hw.crossed;                           // (its locks are the other way round)
	arcCoinLocks(3, (copy ? data : ~data) >> 2 & 3);
	if (data & RESETS) {
		capSoundTo((uint64_t) arcZ80Now());
		capSoundHold(true);
		capSoundHold(false);
	}
	if ((board.control ^ data) & STARRY) {
		board.starsHalf = 1, board.starsAcross = 0, board.starsDown = 0;
	}
	board.control = data;
}

static uint8_t portRead(unsigned n) {
	return (uint8_t) (*hw.port[n] | (arcZ80Now() < (LINES - HEIGHT) * LINE ? hw.blank[n] : 0));
}

static uint8_t registerRead(unsigned n) {
	if (!hw.crossed) {
		return n < PORTS ? portRead(n) : 0xFF;
	}
	unsigned data = 0;
	for (unsigned i = 0; i < 5; i++) {
		data |= (portRead(i) >> (n & 7) & 1u) << i;
	}
	return n < 8 ? (uint8_t) data : 0xFF;
}

static void registerWrite(unsigned n, uint8_t data) {
	switch (n) {
	case 0:
		capSoundTo((uint64_t) arcZ80Now());
		capSoundWrite(0, data);
		break;
	case 1:
		board.bank = hw.last ? (data >> 5 & 2) | data >> 7 : data & 7;
		bankSet();
		break;
	case 2:
		memcpy(board.shown, board.objects, OBJECTS);
		break;
	case 4:
		controlWrite(data);
		break;
	case 5:
		if (!hw.last) {
			board.starsAcross = (board.starsAcross + 1) & 0x1FF;
			board.starsHalf ^= board.starsAcross == 0x100;
		}
		break;
	case 6:
		board.starsDown += !hw.last;
		break;
	case 8: case 9: case 10: case 11:
		board.scroll[n & 3] = data;
		break;
	case 12:
		board.layers = data;
		break;
	default:
		break;
	}
}

static uint8_t readOther(uint16_t at) {
	unsigned const registers = hw.crossed ? 0xE800 : 0xC800;
	return at >= registers && at < registers + 0x100 ? registerRead(at & 0xFF) : 0xFF;
}

static void writeOther(uint16_t at, uint8_t data) {
	unsigned const registers = hw.crossed ? 0xE800 : 0xC800, colors = registers - 0x800;
	if (at >= registers && at < registers + 0x100) {
		registerWrite(at & 0xFF, data);
	} else if (at >= colors && at < colors + 2 * COLORS) {
		board.colors[at - colors] = data;
		shadeSet(at & (COLORS - 1));
	} else if (at >= 0xE800 && at < 0xE900 && !(arcMameLike && (at == 0xE805 || at == 0xE806))) {
		board.ram[at & (RAM - 1)] = data;                    // (MAME has the stars' two places there on the last board)
	}
}

static uint8_t portIn(uint16_t port) {
	(void) port;
	return 0;
}

static void portOut(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static struct ArcCell character(unsigned column, unsigned row) {
	unsigned const at = row * 64 + column, look = board.text[TEXT + at];
	return (struct ArcCell) { board.text[at] | (look << 2 & 0x300), hw.pens[FRONT][look & 63], false, false };
}

static struct ArcCell tile(unsigned column, unsigned row) {  // the map has strips of eight rows, column after column
	const uint8_t* const t = hw.map + 2 * ((row >> 3) << 10 | column << 3 | (row & 7));
	if (hw.stars) {
		return (struct ArcCell) { t[0] | (t[1] & 1) << 8, hw.pens[BACK][t[1] >> 3], t[1] & 2, t[1] & 4 };
	}
	return (struct ArcCell) { t[0] | (t[1] & 1) << 8 | (t[1] & 0x80) << 2, hw.pens[BACK][t[1] >> 3 & 15], t[1] & 2, t[1] & 4 };
}

// A byte of the ROM is on for 32 dots, and its lower five bits say at which of them there is a star. Every second 32 dots of the picture
// itself have no stars, and no new byte comes there: the one before stays on.
static void stars(void) {
	bool const turn = board.control & TURNED;
	unsigned const across = board.starsAcross & 0xFF;
	for (unsigned line = 0; line < HEIGHT; line++) {
		unsigned const down = (board.starsDown + TOP + line) & 0xFF;
		uint16_t* const to = dots + (turn ? HEIGHT - 1 - line : line) * WIDTH;
		unsigned star = 0;
		for (int x = LEFT - (int) (across & 31); x < LEFT + WIDTH && !(down & 2); x += 32) {
			unsigned const at = across + (x & 0xFF);
			if (x <= LEFT || (down ^ (unsigned) x >> 3) & 4) {
				star = hw.stars[down << 4 | ((board.starsHalf ^ at >> 8) & 1) << 3 | (at >> 5 & 7)];
			}
			unsigned const dot = (star ^ 0x1E) & 31;
			int const there = x + (int) dot - LEFT;
			if (there >= 0 && there < WIDTH && !(dot & 4) && (down ^ (unsigned) (there + LEFT) >> 3) & 4) {
				to[turn ? WIDTH - 1 - there : there] = (uint16_t) (0x378 | star >> 5);
			}
		}
	}
}

static void objects(int from, int to) {
	bool const turn = board.control & TURNED;
	for (int i = to - 32; i >= from; i -= 32) {
		const uint8_t* const o = board.shown + i;
		int const x = o[3] | (o[1] << 4 & 0x100), y = o[2];
		if (y && o[5] != 0xC3) {
			arcDraw(&canvas, &hw.tiles[OBJECT], o[0] | (o[1] << 3 & 0x700), hw.pens[OBJECT][o[1] & 15], turn, turn, (turn ? 62 * 8 - x : x) - LEFT, (turn ? 30 * 8 - y : y) - TOP);
		}
	}
}

static void show(void) {
	bool const turn = board.control & TURNED;
	arcCanvasStart(&canvas, 0);
	if (hw.stars && board.control & STARRY) {
		stars();
	}
	if (board.layers & WITH_MAP) {
		arcMap(&canvas, &hw.tiles[BACK], 128, 128, LEFT + (board.scroll[0] | board.scroll[1] << 8), TOP + (board.scroll[2] | board.scroll[3] << 8), turn, turn, tile);
	}
	if (board.layers & WITH_OBJECTS && hw.layered) {
		objects(0x700, 0x800);
		objects(0xE00, 0x1000);
		objects(0x800, 0xF00);
		objects(0x000, 0x700);
	} else if (board.layers & WITH_OBJECTS) {
		objects(0, OBJECTS);
	}
	if (board.control & WITH_TEXT) {
		arcMap(&canvas, &hw.tiles[FRONT], 64, 32, LEFT, TOP, turn, turn, character);
	}
	arcCanvasShow(&canvas, 0, 0, hw.shades);
}

// --- The board ---

static void pensSet(void) {
	for (unsigned color = 0; color < PENS; color++) {
		for (unsigned dot = 0; dot < 16; dot++) {
			hw.pens[FRONT][color][dot] = dot % 4 == 3 ? ARC_CLEAR : (uint16_t) (768 + color * 4 + dot % 4);
			hw.pens[BACK][color][dot] = dot == 15 && hw.stars ? ARC_CLEAR : (uint16_t) (color % 32 * 16 + dot);
			hw.pens[OBJECT][color][dot] = dot == 15 ? ARC_CLEAR : (uint16_t) (512 + color % 16 * 16 + dot);
		}
	}
}

static bool tilesLoad(void) {
	const struct ArcMemory *const chars = arcMemory("gfx1"), *const tiles = arcMemory("gfx2"), *const sprites = arcMemory("gfx3");
	if (!chars || !tiles || !sprites) {
		return false;
	}
	uint32_t const half = (uint32_t) tiles->size * 4, half2 = (uint32_t) sprites->size * 4;
	struct ArcLayout text = { 8, 8, 2, (uint32_t) chars->size / 16, 128, { 4, 0 }, { 0, 1, 2, 3, 8, 9, 10, 11 }, { 0 } };
	struct ArcLayout large = { 32, 32, 4, half / 2048, 2048, { half + 4, half, 4, 0 }, { 0 }, { 0 } };
	struct ArcLayout four = { 16, 16, 4, half2 / 512, 512, { half2 + 4, half2, 4, 0 }, { 0 }, { 0 } };
	for (unsigned i = 0; i < 32; i++) {
		text.y[i % 8] = i % 8 * 16;
		large.x[i] = i / 8 * 512 + i % 8 / 4 * 8 + i % 4, large.y[i] = i * 16;
		four.x[i % 16] = i % 16 / 8 * 256 + i % 8 / 4 * 8 + i % 4, four.y[i % 16] = i % 16 * 16;
	}
	return arcTilesLoad(&hw.tiles[FRONT], chars, &text) && arcTilesLoad(&hw.tiles[BACK], tiles, &large) && arcTilesLoad(&hw.tiles[OBJECT], sprites, &four);
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	capSoundLoaded();
	board.bank &= 7, board.starsAcross &= 0x1FF, board.starsHalf &= 1, board.late &= 1;
	bankSet();
	for (unsigned i = 0; i < COLORS; i++) {
		shadeSet(i);
	}
}

static void unload(void) {
	for (unsigned i = 0; i < LAYERS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const ports[PORTS] = { "SYSTEM", "P1", "P2", "DSW0", "DSW1", "DSW2", NULL, NULL };
	static const char* const lastPorts[PORTS] = { "DSW0", "DSW1", "DSW2", "IN0", "IN1", "IN2", "IN3", "IN4" };
	const struct ArcSet* const set = arcGame.set;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const map = arcMemory("gfx4"), *const from = arcMemory("user1");
	memset(&hw, 0, sizeof(hw));
	hw.crossed = !strcmp(set->machine, "turtship"), hw.last = !strcmp(set->machine, "whizz");
	hw.layered = !strcmp(set->init, "sidearms") || !strcmp(set->init, "turtship");
	bool const first = !hw.crossed && !hw.last;
	bool const good = program && program->size >= 0x8000 + BANKS * BANK && sound && sound->size >= 0x8000 && map && map->size >= 0x8000 && (!first || (from && from->size >= 0x3000 + STARS));
	if (!good || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	hw.program = program->data, hw.map = map->data, hw.stars = first ? from->data + 0x3000 : NULL;
	for (unsigned i = 0; i < PORTS; i++) {
		const char* const tag = (hw.last ? lastPorts : ports)[i];
		struct ArcPortLine line;
		hw.port[i] = arcPort(tag ? tag : "");
		hw.blank[i] = tag && arcPortLines(tag, &line, 1) ? line.mask : 0;
	}
	pensSet();

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.acknowledge = taken;
	unsigned const text = hw.crossed ? 0xF000 : 0xD000, ram = hw.crossed ? 0xC000 : 0xE000, list = hw.crossed ? 0xD000 : 0xF000;
	arcZ80Map(&bus, 0x0000, 0x7FFF, hw.program, NULL);
	arcZ80Map(&bus, (uint16_t) text, (uint16_t) (text + 2 * TEXT - 1), board.text, board.text);
	arcZ80Map(&bus, (uint16_t) ram, (uint16_t) (ram + RAM - 1), board.ram, board.ram);
	arcZ80Map(&bus, (uint16_t) list, (uint16_t) (list + OBJECTS - 1), board.objects, board.objects);
	if (hw.last) {
		arcZ80Map(&bus, 0xE800, 0xE8FF, board.ram + 0x800, NULL);
	}
	wiring = (struct CapSoundWiring) {
		.chips = CAPSOUND_OPN, .hertz = SOUND_HERTZ, .chipHertz = SOUND_HERTZ, .programEnd = 0x7FFF, .ram = 0xC000, .latches = 1, .latch = { 0xD000 },
		.chip = { 0xF000, 0xF002 }, .asks = true, .fm = 0.25, .psg = 0.15,
	};
	if (hw.last) {
		wiring.chips = CAPSOUND_OPM, wiring.ram = 0xF800, wiring.ports = wiring.waits = true, wiring.asks = false;
		wiring.latch[0] = 0x1C0, wiring.chip[0] = 0x100, wiring.chip[1] = 0, wiring.fm = 1.0;
	}
	capSoundWire(&board.sound, &wiring, sound->data, HERTZ);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / CYCLES_FRAME;
	arcOutput.soundRate = capSoundRate();
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), ram };
	arcWatched[1] = (struct ArcWork) { board.objects, sizeof(board.objects), list };
	arcWatched[2] = (struct ArcWork) { board.text, TEXT, text };
	arcWatched[3] = (struct ArcWork) { board.text + TEXT, TEXT, text + TEXT };
	arcWatched[4] = (struct ArcWork) { board.colors, COLORS, hw.crossed ? 0xE000 : 0xC000 };
	arcWatched[5] = (struct ArcWork) { board.colors + COLORS, COLORS, hw.crossed ? 0xE400 : 0xC400 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcZ80Power(&board.cpu);
	board.cpu.vector = 0xFF;
	capSoundPower();
	board.starsHalf = 1;
	bankSet();
	for (unsigned i = 0; i < COLORS; i++) {
		shadeSet(i);
	}
	board.late = arcMameLike;  // (MAME's counter of lines starts at line 0, so the first blank interrupts nobody)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, (HALFWAY + LINES - END) * LINE);
	board.cpu.irq = 1;
	arcZ80Run(&board.cpu, &bus, CYCLES_FRAME);
	capSoundTo(CYCLES_FRAME);
	show();
	arcSoundFinish(sums, capSoundFrame(CYCLES_FRAME, sums));
	arcZ80Frame(&board.cpu, CYCLES_FRAME);
}

static void mode(void) {
}

const struct ArcBoard sidearmsBoard = { "Capcom's board of 1986 with a map in ROM", load, unload, power, frame, mode };
