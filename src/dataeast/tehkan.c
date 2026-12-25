/* Copyright (c) Mirko Buffoni, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tecmo/bombjack.cpp, tecmo/solomon.cpp and tecmo/pbaction.cpp (BSD-3-Clause). */

// Tehkan's boards of 1984 to 1986: a Z80, a map of letters over a second map or a picture made of tiles, sprites of 16 and of 32 dots, and a second Z80
// with three AY-3-8910s or YM2149s.

#include "tehkan.h"

#include <stdio.h>
#include <string.h>

#include "../psg.h"
#include "../sega/segacrp2.h"
#include "../sega/segacrpt.h"
#include "../tiles.h"
#include "../z80ctc.h"
#include "../slices.h"

enum {
	CRYSTAL = 12000000, HERTZ = 4000000, LINES = 264, TICKS_LINE = 768, TICKS_FRAME = LINES * TICKS_LINE, TICKS_MAME = CRYSTAL / 60,
	WIDTH = 256, HEIGHT = 224, TOP = 16, SIDE = 256, RAM = 0x1000, MAP = 0x400, OBJECTS = 0x80, PALETTE = 0x200, SOUND_RAM = 0x800, SOUND_ROM = 0x4000, PSGS = 3,
	PSG_HERTZ = CRYSTAL / 8, PSG_STEPS = 4, ENCRYPTED = 0x8000, GROUPS = 16, PENS = 16,
};
enum Port { P1, P2, SYSTEM, SWITCHES_1, SWITCHES_2, PORTS };
enum Kind { BOMBJACK, CALORIE, SOLOMON, PBACTION };
enum Layer { FRONT, REAR, LAYERS };

struct Machine {
	const char* name;
	enum Kind kind;
	uint32_t soundHertz;
	bool yamaha;                // YM2149s
	bool counters;              // a CTC asks for the sound's interrupts
	uint16_t cipher;            // of the Z80's opcodes: Sega's part, or 0
	bool mameSixty;             // MAME gives it 60 pictures a second
	double gain;                // of each of an AY's outputs, as MAME has it
};

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, stepClock;
	struct Psg psg[PSGS];
	struct Z80Ctc ctc;
	uint8_t ram[RAM], tiles[LAYERS][MAP], looks[LAYERS][MAP], objects[OBJECTS], palette[PALETTE], soundRam[SOUND_RAM];
	uint8_t large[2];           // BOMBJACK: the sprites after the first number up to the second are the large ones
	uint8_t picture;            // which of the pictures in ROM is behind
	uint8_t scroll, turned, latch, asks, asking, late;
	uint8_t spare;
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t* pictures;
	struct ArcTiles front, rear, sprites, large;
	uint16_t base;              // where the RAM and the ports begin
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct ArcStream notes[PSGS];
static struct PsgWiring wiring;
static uint8_t opcodes[ENCRYPTED];
static uint16_t dots[SIDE * SIDE], pens[LAYERS + 1][GROUPS][PENS];

static const struct Machine machines[] = {
	{ "bombjack", BOMBJACK, 3000000, .gain = 0.13 },
	{ "calorie", CALORIE, 3000000, .yamaha = true, .cipher = 4, .gain = 0.13 },
	{ "calorieb", CALORIE, 3000000, .yamaha = true, .gain = 0.13 },
	{ "solomon", SOLOMON, 3072000, .yamaha = true, .mameSixty = true, .gain = 0.12 },
	{ "pbaction", PBACTION, 3000000, .counters = true, .mameSixty = true, .gain = 0.25 },
	{ "pbactionx", PBACTION, 3000000, .counters = true, .cipher = 5128, .mameSixty = true, .gain = 0.25 },
	{ "pbactiont", PBACTION, 3000000, .counters = true, .mameSixty = true, .gain = 0.25 },  // (its third Z80 shows numbers on a lamp board)
};

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static uint32_t ticksFrame(void) {
	return arcMameLike && hw.machine->mameSixty ? TICKS_MAME : TICKS_FRAME;
}

// --- The picture ---

static struct ArcCell frontCell(unsigned column, unsigned row) {
	unsigned const at = row * 32 + column;
	uint8_t const tile = board.tiles[FRONT][at], look = board.looks[FRONT][at];
	switch (hw.machine->kind) {
	case SOLOMON: return (struct ArcCell) { .tile = tile | (look & 7u) << 8, .pens = pens[FRONT][look >> 4 & 7] };
	case PBACTION: return (struct ArcCell) { .tile = tile | (look & 0x30u) << 4, .pens = pens[FRONT][look & 15], .flipX = look & 0x40, .flipY = look & 0x80 };
	case CALORIE: return (struct ArcCell) { .tile = tile | (look & 0x30u) << 4, .pens = pens[FRONT][look & 15], .flipX = look & 0x40, .flipY = look & 0x80 };
	default: return (struct ArcCell) { .tile = tile | (look & 0x10u) << 4, .pens = pens[FRONT][look & 15] };
	}
}

static struct ArcCell rearCell(unsigned column, unsigned row) {
	if (hw.machine->kind <= CALORIE) {
		const uint8_t* const at = hw.pictures + ((board.picture & 15u) << 9) + row * 16 + column;
		uint8_t const look = at[0x100];
		bool const more = hw.machine->kind == CALORIE;
		return (struct ArcCell) { .tile = at[0] | (more ? (look & 0x10u) << 4 : 0), .pens = pens[REAR][look & 15], .flipX = more && look & 0x40, .flipY = look & 0x80 };
	}
	unsigned const at = row * 32 + column;
	uint8_t const tile = board.tiles[REAR][at], look = board.looks[REAR][at];
	if (hw.machine->kind == SOLOMON) {
		return (struct ArcCell) { .tile = tile | (look & 7u) << 8, .pens = pens[REAR][look >> 4 & 7], .flipX = look & 0x80, .flipY = look & 8 };
	}
	return (struct ArcCell) { .tile = tile | (look & 0x70u) << 4, .pens = pens[REAR][look & 7], .flipY = look & 0x80 };
}

static void spritesDraw(struct ArcCanvas* c) {
	enum { SECOND = 0x40, LARGE = 0x80, SHOWN = 24, ALL = OBJECTS / 4 };
	enum Kind const kind = hw.machine->kind;
	unsigned const last = kind <= CALORIE ? ALL - SHOWN : 0;
	// (Turned round, MAME has them a line or two from where a mirror would.)
	int const lower = !board.turned ? 0 : kind == SOLOMON ? -2 : kind == PBACTION ? -1 : 0;
	for (unsigned n = ALL; n-- > last;) {
		const uint8_t* const s = board.objects + 4 * n;
		uint8_t const look = s[1];
		uint32_t tile = s[0];
		unsigned color = look & 15;
		bool large = false;
		if (kind == BOMBJACK) {
			uint8_t const low = board.large[0] < board.large[1] ? board.large[0] : board.large[1], high = board.large[0] ^ board.large[1] ^ low;
			large = n / 2 > low && n / 2 <= high;
		} else if (kind == CALORIE) {
			large = look & 0x10;
		} else if (kind == PBACTION) {
			large = s[0] & LARGE;
			if (n && s[-4] & LARGE) {       // (the one after a large one belongs to it)
				continue;
			}
		} else {
			tile |= (look & 0x10u) << 4, color = look >> 1 & 7;
		}
		if (large && kind <= CALORIE) {
			if (n & 1) {
				continue;
			}
			tile |= SECOND;
		}
		int const x = s[3] - (kind == PBACTION ? (int8_t) board.scroll : 0), y = (large ? 225 : 241) - s[2] + lower;
		arcDraw(c, large ? &hw.large : &hw.sprites, tile, pens[LAYERS][color], look & 0x40, look & 0x80, x, y);
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	enum { SHOWN = 0x10 };
	static uint32_t hues[PALETTE / 2];
	enum Kind const kind = hw.machine->kind;
	unsigned const across = kind == PBACTION ? board.scroll : 0;
	struct ArcCanvas canvas = { .dots = dots, .width = SIDE, .height = SIDE };
	arcCanvasStart(&canvas, 0);
	canvas.top = TOP, canvas.bottom = TOP + HEIGHT;
	if (kind > CALORIE) {
		arcMap(&canvas, &hw.rear, 32, 32, across, 0, false, false, rearCell);
	} else if (board.picture & SHOWN) {
		arcMap(&canvas, &hw.rear, 16, 16, 0, 0, false, false, rearCell);
	}
	if (kind == PBACTION) {
		spritesDraw(&canvas);
	}
	arcMap(&canvas, &hw.front, 32, 32, across, 0, false, false, frontCell);
	if (kind != PBACTION) {
		spritesDraw(&canvas);
	}
	for (unsigned i = 0; i < PALETTE / 2; i++) {
		uint8_t const two = board.palette[2 * i], blue = board.palette[2 * i + 1] & 15;
		hues[i] = ((two & 15u) << 16 | (two >> 4u) << 8 | blue) * 17;
	}
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		unsigned const at = TOP * SIDE + i;
		arcPicture[i] = hues[dots[board.turned ? SIDE * SIDE - 1 - at : at]];
	}
}

// --- The sound ---

static void askSet(void) {
	if (hw.machine->counters) {
		int const vector = z80CtcAsks(&board.ctc);
		board.sound.irq = vector >= 0, board.sound.vector = (uint8_t) (vector >= 0 ? vector : 0xFF), board.sound.event = z80CtcNext(&board.ctc);
	}
}

static void soundEvent(int64_t now) {
	z80CtcTo(&board.ctc, now, NULL);
	askSet();
}

static void soundTaken(void) {
	if (hw.machine->counters) {
		z80CtcTaken(&board.ctc);
		askSet();
	} else {
		board.sound.irq = 0;
	}
}

static void soundReturned(void) {
	if (hw.machine->counters) {
		z80CtcReturned(&board.ctc);
		askSet();
	}
}

static uint64_t soundTicks(void) {
	return arcTicks(&board.soundClock, arcZ80Now());
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static void psgsTo(uint64_t ticks) {
	for (unsigned n = 0; n < PSGS; n++) {
		psgTo(&board.psg[n], &wiring, arcCycles(&board.stepClock, ticks), &notes[n]);
	}
}

static uint8_t soundRead(uint16_t a) {
	enum Kind const kind = hw.machine->kind;
	uint16_t const from = kind == BOMBJACK ? 0x6000 : kind == CALORIE ? 0xC000 : 0x8000;
	if (kind == BOMBJACK ? (a & 0x7FFF) < from : kind == CALORIE ? a < from : a != from) {
		return 0;
	}
	uint8_t const data = board.latch;
	board.latch = kind <= CALORIE ? 0 : data;   // (reading clears it)
	return data;
}

static void soundWrite(uint16_t a, uint8_t data) {
	(void) a, (void) data;
}

static int psgOf(uint8_t port) {        // which one is there, or -1
	enum { LINES_USED = 0x91 };
	if (hw.machine->kind <= CALORIE) {
		uint8_t const which = port & LINES_USED & ~1u;
		return which == 0 ? 0 : which == 0x10 ? 1 : which == 0x80 ? 2 : -1;
	}
	return port >= 0x10 && port < 0x40 && (port & 15) < 2 ? (port >> 4) - 1 : -1;
}

static uint8_t soundIn(uint16_t port) {
	int const n = psgOf((uint8_t) port);
	if (hw.machine->counters && (port & 0xFF) < 4) {
		return z80CtcRead(&board.ctc, port & 3, arcZ80Now());
	}
	if (n < 0 || !(port & 1) || hw.machine->kind > CALORIE) {
		return 0;
	}
	psgTo(&board.psg[n], &wiring, arcCycles(&board.stepClock, soundTicks()), &notes[n]);
	return psgRead(&board.psg[n], &wiring);
}

static void soundOut(uint16_t port, uint8_t data) {
	int const n = psgOf((uint8_t) port);
	if (hw.machine->counters && (port & 0xFF) < 4) {
		z80CtcTo(&board.ctc, arcZ80Now(), NULL);
		z80CtcWrite(&board.ctc, port & 3, data, arcZ80Now());
		askSet();
	} else if (n >= 0 && port & 1) {
		psgTo(&board.psg[n], &wiring, arcCycles(&board.stepClock, soundTicks()), &notes[n]);
		psgWrite(&board.psg[n], &wiring, data);
	} else if (n >= 0) {
		psgAddress(&board.psg[n], data);
	}
}

static void latchWrite(uint8_t data) {
	uint64_t const now = nowTicks();
	soundTo(now);
	board.latch = data;
	if (hw.machine->kind == SOLOMON) {
		board.sound.nmi = 1;
	} else if (hw.machine->counters) {
		int64_t const clocks = arcCycles(&board.soundClock, now);
		z80CtcTo(&board.ctc, clocks, NULL);
		z80CtcLine(&board.ctc, 0, false, clocks, NULL);
		z80CtcLine(&board.ctc, 0, true, clocks, NULL);
		askSet();
	}
}

// --- The main processor's bus ---

static void nmiAllow(bool on) {         // (its line stays low until the program takes that away)
	board.asks = on, board.asking = on && board.asking;
}

static uint8_t portsRead(uint16_t a) {  // the five ports; the last two aren't right after the others
	static const int8_t which[8] = { P1, P2, SYSTEM, -1, SWITCHES_1, SWITCHES_2, -1, -1 };
	return which[a & 7] < 0 ? 0 : (uint8_t) *hw.port[which[a & 7]];
}

static uint8_t readOther(uint16_t a) {
	enum { UNREAD_AT = 0xAB80 };        // (where pbaction2's program makes sure that this isn't RAM)
	if (hw.machine->kind <= CALORIE) {
		uint16_t const at = (uint16_t) (a - hw.base);
		return at >= 0x3000 && at < 0x3800 ? portsRead(at) : 0;
	}
	if (hw.machine->kind == PBACTION && a >= 0xC000 && a < 0xC100) {
		return a == 0xC000 && arcZ80Pc() == UNREAD_AT ? 0 : board.ram[a & 0xFF];
	}
	if (a == 0xE603 && hw.machine->kind == SOLOMON && arcZ80Pc() == 0x4CF0) {
		return arcZ80Bc() & 8;          // (what the real board has there, nobody knows; the title and some scores ask for it)
	}
	return a >= 0xE000 && a < 0xE080 ? board.objects[a & 0x7F] : a >= 0xE600 && a < 0xE606 ? portsRead(a) : 0;
}

static void writeOther(uint16_t a, uint8_t data) {
	if (hw.machine->kind <= CALORIE) {
		uint16_t const at = (uint16_t) (a - hw.base);
		if (at >= 0x1800 && at < 0x1A00) {
			board.objects[at & 0x7F] = data;
		} else if (at >= 0x1A00 && at < 0x1C00) {
			board.large[at & 1] = data & 15;
		} else if (at >= 0x1E00 && at < 0x2000) {
			board.picture = data & 31;
		} else if (at >= 0x3000 && at < 0x3800 && !(at & 7)) {
			nmiAllow(data & 1);
		} else if (at >= 0x3000 && at < 0x3800 && (at & 7) == 4) {
			board.turned = data & 1;
		} else if (at >= 0x3800 && at < 0x4000) {
			latchWrite(data);
		}
		return;
	}
	switch (a) {
	case 0xE600: nmiAllow(data & 1); break;
	case 0xE604: board.turned = data & 1; break;
	case 0xE606: board.scroll = (uint8_t) (board.turned ? 3 - data : data - 3); break;
	case 0xE800: latchWrite(data); break;
	default:
		if (a >= 0xE000 && a < 0xE080) {
			board.objects[a & 0x7F] = data;
		}
		break;
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- Loading ---

static struct ArcLayout layoutOf(const struct ArcMemory* m, unsigned side, unsigned planes, unsigned parts) {  // a plane to a part of the ROMs
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = (uint8_t) planes, .step = side * side };
	uint32_t const part = (uint32_t) (m->size / parts);
	l.count = part * 8 / l.step;
	for (unsigned i = 0; i < planes; i++) {
		l.plane[i] = i * part * 8;
	}
	for (unsigned i = 0; i < side; i++) {
		l.x[i] = i % 8 + (i / 8 & 1) * 64 + i / 16 * 256, l.y[i] = i % 8 * 8 + (i / 8 & 1) * 128 + i / 16 * 512;
	}
	return l;
}

static bool tilesLoad(void) {
	enum { LARGE_AT = 0x1000 };
	enum Kind const kind = hw.machine->kind;
	bool const pinball = kind == PBACTION;
	const struct ArcMemory *const front = arcMemory(pinball ? "fgchars" : "fgtiles"), *const rear = arcMemory(pinball ? "bgchars" : "bgtiles"), *const sprites = arcMemory("sprites");
	if (!front || !rear || !sprites) {
		return false;
	}
	struct ArcLayout packed = { .width = 8, .height = 8, .planes = 4, .step = 32 * 8, .plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < 8; i++) {
		packed.x[i] = i * 4, packed.y[i] = i * 32;
	}
	if (kind == SOLOMON) {
		struct ArcLayout const sprite = layoutOf(sprites, 16, 4, 4);
		packed.count = (uint32_t) (front->size / 32);
		bool const good = arcTilesLoad(&hw.front, front, &packed);
		packed.count = (uint32_t) (rear->size / 32);
		return good && arcTilesLoad(&hw.rear, rear, &packed) && arcTilesLoad(&hw.sprites, sprites, &sprite);
	}
	struct ArcLayout const small = layoutOf(front, 8, 3, 3), behind = pinball ? layoutOf(rear, 8, 4, 4) : layoutOf(rear, 16, 3, 3), sprite = layoutOf(sprites, 16, 3, 3);
	struct ArcLayout large = layoutOf(sprites, 32, 3, 3);
	if (pinball) {                      // (the large ones have the second half of each ROM)
		large.count /= 2;
		for (unsigned i = 0; i < 3; i++) {
			large.plane[i] += LARGE_AT * 8;
		}
	}
	return arcTilesLoad(&hw.front, front, &small) && arcTilesLoad(&hw.rear, rear, &behind) && arcTilesLoad(&hw.sprites, sprites, &sprite)
		&& arcTilesLoad(&hw.large, sprites, &large);
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = CRYSTAL;
	board.soundClock.hertz = hw.machine->soundHertz, board.soundClock.base = CRYSTAL;
	board.stepClock.hertz = PSG_HERTZ / PSG_CLOCKS, board.stepClock.base = CRYSTAL;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	z80CtcLoaded(&board.ctc);
	clocksSet();
	board.clock.rest %= CRYSTAL, board.soundClock.rest %= CRYSTAL, board.stepClock.rest %= CRYSTAL;
	board.turned &= 1, board.picture &= 31, board.large[0] &= 15, board.large[1] &= 15;
	for (unsigned n = 0; n < PSGS; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
}

static void unload(void) {
	arcTilesFree(&hw.front);
	arcTilesFree(&hw.rear);
	arcTilesFree(&hw.sprites);
	arcTilesFree(&hw.large);
	memset(&hw, 0, sizeof(hw));
}

static void mainMap(uint8_t* program) {
	enum Kind const kind = hw.machine->kind;
	uint16_t const base = hw.base;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, kind == BOMBJACK ? 0x7FFF : 0xBFFF, program, NULL);
	if (kind <= CALORIE) {
		arcZ80Map(&bus, base, (uint16_t) (base + RAM - 1), board.ram, board.ram);
		arcZ80Map(&bus, (uint16_t) (base + 0x1000), (uint16_t) (base + 0x13FF), board.tiles[FRONT], board.tiles[FRONT]);
		arcZ80Map(&bus, (uint16_t) (base + 0x1400), (uint16_t) (base + 0x17FF), board.looks[FRONT], board.looks[FRONT]);
		arcZ80Map(&bus, (uint16_t) (base + 0x1C00), (uint16_t) (base + 0x1CFF), board.palette, board.palette);
		arcZ80Map(&bus, (uint16_t) (base + 0x1D00), (uint16_t) (base + 0x1DFF), board.palette, board.palette);
		if (kind == BOMBJACK) {
			arcZ80Map(&bus, 0xC000, 0xDFFF, program + 0xC000, NULL);
		}
		return;
	}
	bool const solomon = kind == SOLOMON;   // (it has a map's looks before its tiles, and both have the front one first)
	uint8_t* const quarters[4] = { solomon ? board.looks[FRONT] : board.tiles[FRONT], solomon ? board.tiles[FRONT] : board.looks[FRONT],
		solomon ? board.looks[REAR] : board.tiles[REAR], solomon ? board.tiles[REAR] : board.looks[REAR] };
	arcZ80Map(&bus, 0xC000, 0xCFFF, board.ram, board.ram);
	for (unsigned i = 0; i < 4; i++) {
		arcZ80Map(&bus, (uint16_t) (0xD000 + i * MAP), (uint16_t) (0xD3FF + i * MAP), quarters[i], quarters[i]);
	}
	arcZ80Map(&bus, 0xE400, 0xE5FF, board.palette, board.palette);
	if (solomon) {
		arcZ80Map(&bus, 0xF000, 0xFFFF, program + 0xF000, NULL);
	}
	if (!strcmp(arcGame.set->init, "pbaction2")) {
		bus.read[0xC0] = NULL;
	}
}

static void soundMap(const uint8_t* program) {
	enum Kind const kind = hw.machine->kind;
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.event = soundEvent;
	soundBus.acknowledge = soundTaken, soundBus.returned = soundReturned;
	arcZ80Map(&soundBus, 0x0000, kind == PBACTION ? 0x1FFF : 0x3FFF, program, NULL);
	if (kind == BOMBJACK) {
		for (uint32_t at = 0x4000; at < 0x10000; at += SOUND_RAM) {
			uint32_t const place = at & 0x7FFF;
			if (place < 0x4000) {
				arcZ80Map(&soundBus, (uint16_t) at, (uint16_t) (at + SOUND_RAM - 1), program + place, NULL);
			} else if (place < 0x6000) {
				arcZ80Map(&soundBus, (uint16_t) at, (uint16_t) (at + SOUND_RAM - 1), board.soundRam, board.soundRam);
			}
		}
	} else if (kind == CALORIE) {
		arcZ80Map(&soundBus, 0x4000, 0x7FFF, program, NULL);
		for (uint32_t at = 0x8000; at < 0xC000; at += SOUND_RAM) {
			arcZ80Map(&soundBus, (uint16_t) at, (uint16_t) (at + SOUND_RAM - 1), board.soundRam, board.soundRam);
		}
	} else {
		arcZ80Map(&soundBus, 0x4000, 0x47FF, board.soundRam, board.soundRam);
	}
}

static bool decrypt(struct ArcMemory* program) {
	const struct Machine* const m = hw.machine;
	if (!strcmp(arcGame.set->init, "pbaction2")) {
		for (uint32_t i = 0; i < 0xC000; i++) {
			uint8_t const d = program->data[i];
			program->data[i] = (uint8_t) ((d & 0xF1) | (d & 2) << 2 | (d & 4) | (d & 8) >> 2);
		}
	}
	if (!strcmp(arcGame.set->init, "calorieb")) {
		if (program->size < 0x10000 + ENCRYPTED) {
			return false;
		}
		memcpy(opcodes, program->data + 0x10000, ENCRYPTED);
	} else if (!m->cipher) {
		return true;
	} else if (!(m->cipher == 4 ? segacrp2Decrypt(4, program->data, opcodes) : segacrptDecrypt(m->cipher, program->data, opcodes, ENCRYPTED))) {
		return false;
	}
	for (unsigned page = 0; page < ENCRYPTED >> 8; page++) {
		bus.fetch[page] = opcodes + (page << 8);
	}
	return true;
}

static void pensMake(void) {
	enum { SPRITES = LAYERS };
	bool const solomon = hw.machine->kind == SOLOMON;
	unsigned const dots8 = solomon ? 16 : 8;
	for (unsigned i = 0; i < GROUPS * PENS; i++) {
		unsigned const group = i / PENS, pen = i % PENS, rear = hw.machine->kind >= SOLOMON ? 0x80 + i : group * 8 + pen;
		pens[FRONT][group][pen] = pens[SPRITES][group][pen] = pen ? (uint16_t) (group * dots8 + pen) : ARC_CLEAR;
		pens[REAR][group][pen] = (uint16_t) (rear & (PALETTE / 2 - 1));
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[2][PORTS] = { { "P1", "P2", "SYSTEM", "SW1", "SW2" }, { "P1", "P2", "SYSTEM", "DSW1", "DSW2" } };
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(arcGame.set->machine, machines[i].name) ? hw.machine : &machines[i];
	}
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const sound = arcMemory("audiocpu"), *const pictures = arcMemory("bgmaps");
	bool const older = hw.machine && hw.machine->kind <= CALORIE;
	if (!hw.machine || !program || program->size < (hw.machine->kind == PBACTION ? 0xC000 : 0x10000) || !sound || sound->size < SOUND_ROM
		|| (older && (!pictures || pictures->size < 0x2000)) || !tilesLoad()) {
		unload();
		snprintf(problem, size, "the set lacks a ROM");
		return false;
	}
	hw.base = hw.machine->kind == BOMBJACK ? 0x8000 : 0xC000, hw.pictures = pictures ? pictures->data : NULL;
	mainMap(program->data);
	soundMap(sound->data);
	if (!decrypt(program)) {
		unload();
		snprintf(problem, size, "the program's cipher isn't known");
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[!older][i]);
	}
	pensMake();
	wiring = (struct PsgWiring) { .yamaha = hw.machine->yamaha, .steps = PSG_STEPS };
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = (double) CRYSTAL / ticksFrame(), arcOutput.soundRate = (double) PSG_HERTZ / PSG_CLOCKS / PSG_STEPS;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, hw.base };
	uint16_t const map = (uint16_t) (hw.base + 0x1000);
	bool const looksFirst = hw.machine->kind == SOLOMON;
	arcWatched[1] = (struct ArcWork) { looksFirst ? board.looks[FRONT] : board.tiles[FRONT], MAP, map };
	arcWatched[2] = (struct ArcWork) { looksFirst ? board.tiles[FRONT] : board.looks[FRONT], MAP, map + MAP };
	arcWatched[3] = (struct ArcWork) { board.objects, OBJECTS, older ? hw.base + 0x1800u : 0xE000 };
	arcWatched[4] = (struct ArcWork) { board.palette, PALETTE, older ? hw.base + 0x1C00u : 0xE400 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned n = 0; n < PSGS; n++) {
		arcStreamPart(&notes[n]);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	board.cpu.event = board.sound.event = INT64_MAX;
	z80CtcPower(&board.ctc);
	for (unsigned n = 0; n < PSGS; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], arcOutput.soundRate, arcOutput.soundRate, hw.machine->gain * 0.5);
	}
	board.late = arcMameLike;  // (MAME starts with the blank, but asks at the start of the next one)
}

static void blank(void) {
	enum Kind const kind = hw.machine->kind;
	if (kind == CALORIE) {
		board.cpu.irq = board.sound.irq = 1;
		return;
	}
	if (board.asks && !board.asking) {
		board.asking = 1, board.cpu.nmi = 1;
	}
	if (kind == BOMBJACK) {
		board.sound.nmi = 1;
	}
}

// From one blank's start to the next
static void frame(void) {
	uint32_t const whole = ticksFrame();
	bool const twice = hw.machine->kind == SOLOMON;  // the sound's processor has an interrupt 120 times a second
	clocksSet();
	if (!board.late) {
		blank();
	}
	board.late = 0;
	for (unsigned i = 1; i <= LINES; i++) {
		uint64_t const to = (uint64_t) whole * i / LINES;
		arcZ80Run(&board.cpu, &bus, cyclesBefore(&board.clock, to, hw.machine->mameSixty ? 60 : CRYSTAL / 2));
		soundTo(to);
		if (twice && i % (LINES / 2) == 0) {
			board.sound.irq = 1;
		}
	}
	show();
	psgsTo(whole);
	unsigned n = notes[0].count;
	for (unsigned i = 1; i < PSGS; i++) {
		n = notes[i].count < n ? notes[i].count : n;
	}
	static int32_t sums[2 * ARC_SOUND_MAX];
	n -= n != 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	for (unsigned i = 0; i < PSGS; i++) {
		arcStreamMix(&notes[i], sums, n);
	}
	arcSoundFinish(sums, n);
	int64_t const cycles = arcClockFrame(&board.soundClock, whole), steps = arcClockFrame(&board.stepClock, whole);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, whole));
	arcZ80Frame(&board.sound, cycles);
	if (hw.machine->counters) {
		z80CtcFrame(&board.ctc, cycles);
		askSet();
	}
	for (unsigned i = 0; i < PSGS; i++) {
		psgFrame(&board.psg[i], steps);
	}
}

static void mode(void) {
	arcOutput.frameRate = (double) CRYSTAL / ticksFrame();
}

const struct ArcBoard tehkanBoard = { "Tehkan's boards of 1984 to 1986", load, unload, power, frame, mode };
