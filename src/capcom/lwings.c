/* Copyright (c) Paul Leaman
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's capcom/lwings.cpp (BSD-3-Clause). */

// Capcom's boards of 1985 to 1987 with a Z80 and RAM for their colors: a map of characters, one of tiles that scrolls, and 96 objects,
// whose list the hardware copies while the Z80 is off its bus. The later ones have a second map behind the first, some of whose dots can
// be over the objects, and a third Z80 that feeds an MSM5205; the last also has an 8751, through which the sound's bytes go.

#include "lwings.h"
#include "capsound.h"
#include "capvoice.h"
#include "../cpu8051.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, LINE = 4 * 384, LINES = 282, TICKS_FRAME = LINES * LINE,
	WIDTH = 256, TOP = 8, HEIGHT = 240, END = TOP + HEIGHT,  // the blank starts with line END, and so does a frame
	HALFWAY = 128, SOUND_HERTZ = 3000000, CHIP_HERTZ = 1500000, GUARD_HERTZ = 6000000,
	RAM = 0x2000, TEXT = 0x800, MAP = 0x800, COLORS = 0x400, OBJECTS = 0x180, LIST = 0x1E00, BANK = 0x4000,
	COPYING_HERTZ = 6000000, COPYING = OBJECTS * 2,          // how long the copy takes, in cycles of this clock
	SHADES = 0x400, PENS = 16, PORTS = 7,
};
enum Layer { FRONT, BACK, OVER, FAR, OBJECT, LAYERS };       // characters; the tiles, and those of their dots over the objects; the map behind; the objects
enum Has { PLAIN, SPEAKS, GUARDED };                         // nothing more; the third Z80 and the map behind; and the 8751 too
enum { TURNED = 1, CALLS = 8, HELD = 0x20 };                 // of the control register: the picture isn't turned, the blank is an NMI, the sound's Z80 held

struct Machine {
	const char* name;
	uint32_t hertz;
	enum Has has;
	bool across;                                             // its objects are turned as on a monitor that stands upright
	bool other;                                              // another maker's: an MSM6295, and more players' ports
};
static const struct Machine machines[] = {
	{ "sectionz", 3000000, PLAIN, false, false }, { "lwings", 6000000, PLAIN, false, false }, { "fball", 6000000, PLAIN, false, true },
	{ "trojan", 3000000, SPEAKS, false, false }, { "avengers", 6000000, GUARDED, true, false }, { "buraikenb", 6000000, SPEAKS, true, false },
};

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, guardClock;
	struct CapSound sound;
	struct Arc8051 guard;
	struct CapVoice voice;
	uint8_t ram[RAM], text[TEXT], map[MAP];
	uint8_t colors[2 * COLORS];                              // the upper halves first
	uint8_t shown[OBJECTS];                                  // the list as last copied
	uint8_t scroll[4], behind[2];                            // of the first map; of the one behind: how far, and which part of it
	uint8_t control, turned;
	uint8_t toGuard[2], fromGuard, given[2], guardPins, late;  // given: what the 8751 has on its ports
	uint8_t spare[1];
} board;
static struct {
	const struct Machine* machine;
	const uint8_t *program, *maps;
	uint32_t mapsSize;
	const uint32_t* port[PORTS];                             // from F808 on; NULL for one that isn't there
	struct ArcTiles tiles[LAYERS];
	uint16_t pens[LAYERS][PENS][16];
	uint32_t shades[SHADES + 1];
} hw;
static struct ArcZ80Bus bus;
static const uint8_t* slow[256];                             // the pages of a program whose every access takes a cycle more
static struct Arc8051Bus guardBus;
static struct CapSoundWiring wiring;
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- The 8751 ---

static void guardTo(uint64_t ticks) {
	if (hw.machine->has == GUARDED) {
		arc8051Run(&board.guard, &guardBus, arcCycles(&board.guardClock, ticks));
	}
}

static uint8_t guardIn(unsigned port) {
	switch (port) {
	case 0: return board.guardPins & 0x80 ? 0xFF : board.toGuard[0];
	case 1: return (uint8_t) ((arcTicks(&board.guardClock, board.guard.clock) / LINE + END) % LINES);
	case 2: return board.guardPins & 0x80 ? 0xFF : board.toGuard[1];
	default: return 0xFF;
	}
}

static void guardOut(unsigned port, uint8_t data) {
	if (port == 0) {
		board.given[0] = data;
	} else if (port == 2) {
		board.given[1] = data;
	} else if (port == 3) {
		if (~board.guardPins & data & 0x40) {
			board.fromGuard = board.given[0];
			capSoundWrite(0, board.given[1]);
		}
		if ((board.guardPins ^ data) & 0x80) {
			board.guard.int0 = 0;
		}
		board.guardPins = data;
	}
}

static uint8_t soundRead(uint16_t at) {                      // (the latch that the 8751 writes: at two places)
	if (hw.machine->has == GUARDED && (at == 0xC800 || at == 0xE006)) {
		guardTo(capSoundNow());
		return board.sound.latch[0];
	}
	return 0;
}

static void voiceTo(uint64_t ticks) {
	if (hw.machine->has != PLAIN) {
		capVoiceTo(ticks);
	}
}

// --- The first Z80 ---

static void allTo(uint64_t ticks) {
	capSoundTo(ticks);
	guardTo(ticks);
}

static void shadeSet(unsigned n) {
	unsigned const high = board.colors[n], low = board.colors[COLORS + n];
	hw.shades[n] = (high >> 4) * 0x110000u | (high & 15) * 0x1100u | (low >> 4) * 0x11u;
}

static void bankSet(void) {
	const uint8_t* const from = hw.program + 0x10000 + (board.control >> 1 & 3) * BANK;
	for (unsigned page = 0x80; page < 0xC0; page++) {
		const uint8_t* const at = from + ((page - 0x80) << 8);
		if (hw.machine->has == GUARDED) {
			slow[page] = bus.fetch[page] = at;
		} else {
			bus.read[page] = at;
		}
	}
}

static uint8_t readOther(uint16_t at) {
	if (at >= 0xF808 && at < 0xF808 + PORTS) {
		if (at == 0xF80D && hw.machine->has == GUARDED) {
			allTo(nowTicks());
			return board.fromGuard;
		}
		const uint32_t* const port = hw.port[at - 0xF808];
		return port ? (uint8_t) *port : 0xFF;
	}
	return 0xFF;
}

static void copyAsk(void) {                                  // the hardware wants the bus, but only in the blank
	if (nowTicks() < (LINES - HEIGHT) * LINE) {
		memcpy(board.shown, board.ram + LIST, OBJECTS);
		arcZ80Wait((int64_t) hw.machine->hertz * COPYING / COPYING_HERTZ);
	}
}

static void controlWrite(uint8_t data) {
	if ((board.control ^ data) & HELD) {
		allTo(nowTicks());
		capSoundHold(data & HELD);
	}
	board.control = data, board.turned = !(data & TURNED);
	bankSet();
}

static void soundLatch(uint8_t data) {
	capSoundTo(nowTicks());
	capSoundWrite(0, data);
}

static bool colorsWrite(uint16_t at, uint8_t data) {
	if (at < 0xF000 || at >= 0xF000 + 2 * COLORS) {
		return false;
	}
	board.colors[at - 0xF000] = data;
	shadeSet(at & (COLORS - 1));
	return true;
}

static void plainWrite(uint16_t at, uint8_t data) {
	if (colorsWrite(at, data)) {
		return;
	}
	switch (at) {
	case 0xF808: case 0xF809: case 0xF80A: case 0xF80B: board.scroll[at & 3] = data; break;
	case 0xF80C: soundLatch(data); break;
	case 0xF80D: copyAsk(); break;
	case 0xF80E: controlWrite(data); break;
	default: break;
	}
}

static void laterWrite(uint16_t at, uint8_t data) {
	bool const guarded = hw.machine->has == GUARDED;
	if (colorsWrite(at, data)) {
		return;
	}
	switch (at) {
	case 0xF800: case 0xF801: case 0xF802: case 0xF803: board.scroll[at & 3] = data; break;
	case 0xF804: case 0xF805: board.behind[at & 1] = data; break;
	case 0xF808: copyAsk(); break;
	case 0xF809: case 0xF80C:
		if (guarded) {
			allTo(nowTicks());
			board.toGuard[at == 0xF80C] = data;
			board.guard.int0 |= at == 0xF809;
		} else if (at == 0xF80C) {
			soundLatch(data);
		}
		break;
	case 0xF80D: voiceTo(nowTicks()), capVoiceWrite(data); break;
	case 0xF80E: controlWrite(data); break;
	default: break;
	}
}

// The last one's Z80 waits a cycle at each of its accesses, to stay in step with the 8751.
static uint8_t slowRead(uint16_t at) {
	arcZ80Wait(1);
	return slow[at >> 8] ? slow[at >> 8][at & 0xFF] : readOther(at);
}

static uint8_t* ramAt(uint16_t at) {
	return at >= 0xC000 && at < 0xE000 ? board.ram + (at & (RAM - 1)) : at >= 0xE000 && at < 0xE800 ? board.text + (at & (TEXT - 1))
		: at >= 0xE800 && at < 0xF000 ? board.map + (at & (MAP - 1)) : NULL;
}

static void slowWrite(uint16_t at, uint8_t data) {
	uint8_t* const to = ramAt(at);
	arcZ80Wait(1);
	if (to) {
		*to = data;
	} else {
		laterWrite(at, data);
	}
}

static uint8_t nothingIn(uint16_t port) {
	(void) port;
	return 0;
}

static void nothingOut(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static struct ArcCell character(unsigned column, unsigned row) {
	unsigned const at = row * 32 + column, look = board.text[0x400 + at];
	return (struct ArcCell) { board.text[at] | (look & 0xC0) << 2, hw.pens[FRONT][look & 15], look & 0x10, look & 0x20 };
}

static struct ArcCell tile(unsigned column, unsigned row) {
	unsigned const at = column * 32 + row, look = board.map[0x400 + at];
	return (struct ArcCell) { board.map[at] | (look & 0xE0) << 3, hw.pens[BACK][look & 7], look & 0x08, look & 0x10 };
}

static struct ArcCell tileTwo(unsigned column, unsigned row) {   // on the boards with another map behind this one
	unsigned const at = column * 32 + row, look = board.map[0x400 + at];
	return (struct ArcCell) { board.map[at] | (look & 0xE0) << 3, hw.pens[BACK][look & 15], look & 0x10, false };
}

static struct ArcCell tileOver(unsigned column, unsigned row) {
	struct ArcCell cell = tileTwo(column, row);
	cell.pens = hw.pens[OVER][board.map[0x400 + column * 32 + row] & 15];
	return cell;
}

static struct ArcCell farther(unsigned column, unsigned row) {
	const uint8_t* const at = hw.maps + ((row * 0x800 + column * 2 + board.behind[1] * 0x20u) & (hw.mapsSize - 1));
	return (struct ArcCell) { at[0] | (at[1] & 0x80) << 1, hw.pens[FAR][at[1] & 7], at[1] & 0x10, at[1] & 0x20 };
}

static void map(enum Layer layer, unsigned rows, unsigned x, unsigned y, struct ArcCell (*cell)(unsigned, unsigned)) {
	arcMap(&canvas, &hw.tiles[layer], 32, rows, x, y + TOP, board.turned, board.turned, cell);
}

static void objects(void) {
	enum Has const has = hw.machine->has;
	bool const turn = board.turned;
	for (int i = OBJECTS - 4; i >= 0; i -= 4) {
		const uint8_t* const o = board.shown + i;
		unsigned const look = o[1];
		int const x = o[3] - (look << 8 & 0x100), y = o[2] - (o[2] > 0xF8 ? 0x100 : 0);
		unsigned number = o[0], color;
		bool flipX, flipY;
		if (has == PLAIN) {
			number |= (look & 0xC0) << 2 | (board.control & 0x10) << 6, color = look >> 3 & 7, flipX = look & 2, flipY = look & 4;
		} else {
			number |= (look & 0x80) << 3 | (look & 0x20) << 4 | (look & 0x40) << 2, color = look >> 1 & 7;
			flipX = !hw.machine->across && look & 0x10, flipY = !hw.machine->across || !(look & 0x10);
		}
		arcDraw(&canvas, &hw.tiles[OBJECT], number, hw.pens[OBJECT][color], flipX != turn, flipY != turn, turn ? 240 - x : x, (turn ? 240 - y : y) - TOP);
	}
}

static void show(void) {
	unsigned const x = board.scroll[0] | board.scroll[1] << 8, y = board.scroll[2] | board.scroll[3] << 8;
	arcCanvasStart(&canvas, SHADES);
	if (hw.machine->has == PLAIN) {
		map(BACK, 32, x, y, tile);
		objects();
	} else {
		map(FAR, 16, board.behind[0], 0, farther);
		map(BACK, 32, x, y, tileTwo);
		objects();
		map(OVER, 32, x, y, tileOver);
	}
	map(FRONT, 32, 0, 0, character);
	arcCanvasShow(&canvas, 0, 0, hw.shades);
}

// --- The board ---

static void pensSet(void) {
	enum { SPLIT = 0x0F80 };                                 // the dots that some tiles have over the objects
	bool const two = hw.machine->has != PLAIN;
	unsigned const first[LAYERS] = { two ? 768 : 512, two ? 256 : 0, 256, 0, two ? 640 : 384 };
	for (unsigned color = 0; color < PENS; color++) {
		for (unsigned dot = 0; dot < 16; dot++) {
			bool const split = color & 8 && SPLIT >> dot & 1;
			hw.pens[FRONT][color][dot] = dot % 4 == 3 ? ARC_CLEAR : (uint16_t) (first[FRONT] + color * 4 + dot % 4);
			hw.pens[BACK][color][dot] = two && (!dot || split) ? ARC_CLEAR : (uint16_t) (first[BACK] + color % 8 * 16 + dot);
			hw.pens[OVER][color][dot] = split ? (uint16_t) (first[OVER] + color % 8 * 16 + dot) : ARC_CLEAR;
			hw.pens[FAR][color][dot] = (uint16_t) (color % 8 * 16 + dot);
			hw.pens[OBJECT][color][dot] = dot == 15 ? ARC_CLEAR : (uint16_t) (first[OBJECT] + color % 8 * 16 + dot);
		}
	}
}

static bool tilesLoad(void) {
	const struct ArcMemory *const chars = arcMemory("gfx1"), *const tiles = arcMemory("gfx2"), *const sprites = arcMemory("gfx3"), *const far = arcMemory("gfx4");
	if (!chars || !tiles || !sprites) {
		return false;
	}
	uint32_t const c = (uint32_t) chars->size * 8, t = (uint32_t) tiles->size * 8, o = (uint32_t) sprites->size * 8, f = far ? (uint32_t) far->size * 8 : 0;
	struct ArcLayout text = { 8, 8, 2, c / 128, 128, { 0, 4 }, { 0, 1, 2, 3, 8, 9, 10, 11 }, { 0 } };
	struct ArcLayout flat = { 16, 16, 4, t / 1024, 256, { t / 4 * 3, t / 2, t / 4, 0 }, { 0 }, { 0 } };        // one plane after the other
	struct ArcLayout four = { 16, 16, 4, o / 1024, 512, { o / 2 + 4, o / 2, 4, 0 }, { 0 }, { 0 } };            // two halves with two planes each
	for (unsigned i = 0; i < 16; i++) {
		text.y[i % 8] = i % 8 * 16;
		flat.x[i] = i / 8 * 128 + i % 8, flat.y[i] = i * 8;
		four.x[i] = i / 8 * 256 + i % 8 / 4 * 8 + i % 4, four.y[i] = i * 16;
	}
	if (!arcTilesLoad(&hw.tiles[FRONT], chars, &text) || !arcTilesLoad(&hw.tiles[BACK], tiles, &flat) || !arcTilesLoad(&hw.tiles[OBJECT], sprites, &four)) {
		return false;
	}
	four.count = f / 1024, four.plane[0] = f / 2, four.plane[1] = f / 2 + 4, four.plane[2] = 0, four.plane[3] = 4;
	return hw.machine->has == PLAIN || (far && arcTilesLoad(&hw.tiles[FAR], far, &four));
}

static void clocksSet(void) {
	arcClockSet(&board.clock, hw.machine->hertz, BASE_HERTZ);
	arcClockSet(&board.guardClock, GUARD_HERTZ / ARC_8051_DIVIDER, BASE_HERTZ);
}

static void stateLoaded(void) {
	uint64_t const rests[2] = { board.clock.rest, board.guardClock.rest };
	clocksSet();
	board.clock.rest = rests[0] % BASE_HERTZ, board.guardClock.rest = rests[1] % BASE_HERTZ;
	arcZ80Loaded(&board.cpu);
	arc8051Loaded(&board.guard);
	capSoundLoaded();
	board.late &= 1, board.turned &= 1;
	if (hw.machine->has != PLAIN) {
		capVoiceLoaded();
	}
	bankSet();
	for (unsigned i = 0; i < COLORS; i++) {
		shadeSet(i);
	}
}

static void unload(void) {
	hw.tiles[OVER].dots = NULL;                              // (the same as those of BACK)
	for (unsigned i = 0; i < LAYERS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

enum { HALF = 0x20000 };                                     // the MSM6295's upper half is one of eight parts of its ROM
static void otherWrite(uint16_t at, uint8_t data) {
	if (at == 0xA000) {
		capSoundOkiBank(((data >> 1 & 7u) - 1) * HALF);
	}
}

static bool load(char* problem, size_t size) {
	static const char* const plainPorts[PORTS] = { "SERVICE", "P1", "P2", "DSWA", "DSWB", NULL, NULL };
	static const char* const laterPorts[PORTS] = { "SERVICE", "P1", "P2", "DSWB", "DSWA", NULL, NULL };
	static const char* const otherPorts[PORTS] = { "SERVICE", "P1", "P2", "DSWA", NULL, "P3", "P4" };
	const struct ArcSet* const set = arcGame.set;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("soundcpu"), *const voice = arcMemory("adpcmcpu");
	const struct ArcMemory *const guard = arcMemory("mcu"), *const maps = arcMemory("gfx5"), *const voices = arcMemory("oki");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, set->machine) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	bool const good = m && program && program->size >= 0x20000 && sound && sound->size >= (m->other ? 0x1000 : 0x8000) && (!m->other || (voices && voices->size >= 0x100000))
		&& (m->has == PLAIN || (voice && voice->size >= 0x10000 && maps && maps->size >= 0x8000)) && (m->has != GUARDED || (guard && guard->size >= 0x1000));
	if (!good || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	hw.tiles[OVER] = hw.tiles[BACK];
	hw.program = program->data, hw.maps = maps ? maps->data : NULL, hw.mapsSize = maps ? (uint32_t) maps->size : 0;
	for (unsigned i = 0; i < PORTS; i++) {
		const char* const tag = (m->other ? otherPorts : m->has == PLAIN ? plainPorts : laterPorts)[i];
		hw.port[i] = tag ? arcPort(tag) : NULL;
	}
	pensSet();

	memset(&bus, 0, sizeof(bus));
	memset(slow, 0, sizeof(slow));
	bus.in = nothingIn, bus.out = nothingOut, bus.acknowledge = taken;
	if (m->has == GUARDED) {
		bus.readOther = slowRead, bus.writeOther = slowWrite, bus.longer = bus.longerOf = 1;
		for (unsigned page = 0; page < 0xF0; page++) {
			slow[page] = page < 0x80 ? hw.program + (page << 8) : page < 0xC0 ? NULL : ramAt((uint16_t) (page << 8));
			bus.fetch[page] = slow[page];
		}
	} else {
		bus.readOther = readOther, bus.writeOther = m->has == PLAIN ? plainWrite : laterWrite;
		arcZ80Map(&bus, 0x0000, 0x7FFF, hw.program, NULL);
		arcZ80Map(&bus, 0xC000, 0xDFFF, board.ram, board.ram);
		arcZ80Map(&bus, 0xE000, 0xE7FF, board.text, board.text);
		arcZ80Map(&bus, 0xE800, 0xEFFF, board.map, board.map);
	}
	guardBus = (struct Arc8051Bus) { .rom = m->has == GUARDED ? guard->data : NULL, .mask = 0xFFF, .in = guardIn, .out = guardOut };
	wiring = (struct CapSoundWiring) {
		.chips = CAPSOUND_OPN, .hertz = SOUND_HERTZ, .chipHertz = CHIP_HERTZ, .programEnd = 0x7FFF, .ram = 0xC000, .latches = m->has != GUARDED, .latch = { 0xC800 },
		.chip = { 0xE000, 0xE002 }, .fm = 0.10, .psg = 0.20, .read = soundRead,
	};
	if (m->other) {
		wiring.chips = CAPSOUND_OKI, wiring.chipHertz = 1000000, wiring.programEnd = 0x0FFF, wiring.latch[0] = 0x8000, wiring.chip[1] = 0, wiring.write = otherWrite;
		wiring.oki = 1.0, wiring.voices = (struct Oki6295Rom) { voices->data, 0x100000, HALF };
	}
	capSoundWire(&board.sound, &wiring, sound->data, BASE_HERTZ);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = capSoundRate();
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xC000 };
	arcWatched[1] = (struct ArcWork) { board.text, sizeof(board.text), 0xE000 };
	arcWatched[2] = (struct ArcWork) { board.map, sizeof(board.map), 0xE800 };
	arcWatched[3] = (struct ArcWork) { board.colors + COLORS, COLORS, 0xF400 };
	arcWatched[4] = (struct ArcWork) { board.colors, COLORS, 0xF000 };
	if (m->has != PLAIN) {
		capVoiceWire(&board.voice, voice->data, SOUND_HERTZ, BASE_HERTZ, 0.50);
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	board.cpu.vector = 0xFF;
	board.guardPins = board.given[0] = board.given[1] = 0xFF;
	arc8051Reset(&board.guard);
	capSoundPower();
	board.sound.oki.bank = hw.machine->other ? (uint32_t) -HALF : 0;  // (its first part)
	if (hw.machine->has != PLAIN) {
		capVoicePower();
	}
	bankSet();
	for (unsigned i = 0; i < COLORS; i++) {
		shadeSet(i);
	}
	board.late = arcMameLike;  // (MAME's counter of lines starts at line 0, so the first blank interrupts nobody)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	board.cpu.nmi |= board.control & CALLS && !board.late;
	board.late = 0;
	for (unsigned line = 32; line < END; line += 32) {
		uint64_t const at = (uint64_t) (line + LINES - END) * LINE;
		if (line == HALFWAY) {
			arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, at));
			board.cpu.irq = 1;
		} else if (line % 64) {                          // (the sound's Z80 is interrupted four times)
			capSoundTo(at);
			capSoundIrq();
		}
	}
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	allTo(TICKS_FRAME);
	show();
	unsigned const n = capSoundFrame(TICKS_FRAME, sums);
	if (hw.machine->has != PLAIN) {
		capVoiceFrame(TICKS_FRAME, sums, n);
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	board.guard.clock -= hw.machine->has == GUARDED ? arcClockFrame(&board.guardClock, TICKS_FRAME) : 0;
}

static void mode(void) {
}

const struct ArcBoard lwingsBoard = { "Capcom's boards of 1985 to 1987 with a Z80", load, unload, power, frame, mode };
