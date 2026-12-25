/* Copyright (c) Bryan McPhail, David Haywood, Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND LGPL-2.1-or-later AND GPL-2.0-or-later
 *
 * After MAME's seibu/raiden.cpp and seibu/dynduke.cpp (BSD-3-Clause), and seibu/seibu_crtc.cpp (LGPL-2.1+). */

// Seibu's boards of 1989 and 1990 with two V30s that share 4 KiB of RAM (dynduke, dbldynj, raiden): the first has the text, 512 sprites of 16 dots and
// the scroll registers, the second two maps of 32 by 32 tiles of 16 dots and the colors. The sprites lie before, between or behind the maps; dynduke's
// rear map has 64 colors to a tile, some of which lie before sprites as well. The sound is Seibu's, with a YM3812 and an MSM6295.

#include "raiden.h"
#include "../cpunec.h"
#include "../tiles.h"
#include "seibusound.h"

#include <stdio.h>
#include <string.h>

enum {
	SOUND_HERTZ = 14318181 / 4, OKI_HERTZ = 1000000, SOUND_BANK = 0x4007,
	LINES = 256, LINE = 1000, TICKS_FRAME = LINES * LINE,
	WIDTH = 256, HEIGHT = 224, TOP = 16, DOTS = WIDTH * HEIGHT,
	OWN = 0x7000, BODIES = 0x1000, SHARED = 0x1000, TEXT = 0x800, MAPS = 0x1000, PALETTE = 0x1000, COLORS = PALETTE / 2, CLEAR = 15,
	SCROLLS = 0x80, CRTC_AT = 0xD040, CRTC = 0x50, CRTC_OFF = 0x1C / 2, CRTC_SCROLL = 0x20 / 2, SOUND_PLACES = 7,
	VECTOR = 0xC8 / 4, MAIL = 0x400,
};
enum Port { P1_P2, DSW, PORTS };
enum Off { REAR_OFF = 1, FRONT_OFF = 2, TEXT_OFF = 4, BODIES_OFF = 8, TURNED = 0x40 };
enum Kind { RAIDEN, RAIDENB, DYNDUKE };
static const struct Machine {
	char name[12];
	enum Kind kind;
	uint32_t hertz, rate;              // the processors' clock, and how many frames there are in 100 seconds
	uint32_t shared, ports, text, scrolls, sound;  // where the first processor has them
	uint32_t subOwn, subShared;        // the second one's own RAM ends with the maps and the colors; and where it has the shared one
	enum SeibuLock lock;
	double spoken;
} machines[] = {
	{ "raiden", RAIDEN, 10000000, 5960, 0x8000, 0xE000, 0xC000, 0xF000, 0xA000, 0x4000, 0x4000, SEIBU_OPEN, 0.75 },
	{ "raidene", RAIDEN, 10000000, 5960, 0x8000, 0xE000, 0xC000, 0xF000, 0xA000, 0x4000, 0x4000, SEIBU_WHOLE, 0.75 },
	{ "raidenkb", RAIDEN, 8000000, 5960, 0x8000, 0xE000, 0xC000, 0xF000, 0xA000, 0x4000, 0x4000, SEIBU_OPEN, 0.75 },
	{ "raidenu", RAIDEN, 10000000, 5960, 0xA000, 0xB000, 0xC000, 0x8000, 0xD000, 0x8000, 0x8000, SEIBU_WHOLE, 0.75 },
	{ "raidenb", RAIDENB, 10000000, 5960, 0xA000, 0xB000, 0xC000, 0, 0xD000, 0x4000, 0x4000, SEIBU_OPEN, 0.75 },
	{ "dynduke", DYNDUKE, 8000000, 6000, 0xA000, 0xB000, 0xC000, 0x8000, 0xD000, 0x8000, 0x8000, SEIBU_WHOLE, 0.40 },
	{ "dbldyn", DYNDUKE, 8000000, 6000, 0xE000, 0xF000, 0x8000, 0xC000, 0x9000, 0x8000, 0x8000, SEIBU_WHOLE, 0.40 },
};

static struct {
	struct ArcNec cpu, sub;
	struct ArcClock clock, subClock;
	uint16_t own[OWN / 2], subOwn[OWN / 2];
	uint16_t bodies[BODIES / 2], shown[BODIES / 2];  // the sprites, and as they were at the last blank's start
	uint16_t shared[SHARED / 2], text[TEXT / 2], maps[MAPS / 2], palette[COLORS];
	uint16_t scrolls[SCROLLS];               // or raidenb's CRTC
	uint8_t control, banks, late, spare[5];  // which of the maps' tiles: bit 0 the rear map's, 4 the front one's
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t *program, *subProgram;
	struct ArcTiles letters, bodies, rear, front;
	uint16_t pens[COLORS], rearPens[16 * 64];
	unsigned textColors, frontColors, bodyColors;
} hw;
static struct ArcNecBus bus, subBus;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcNecNow());
}

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

// --- The picture ---

enum { IN_REAR = 1, IN_FRONT = 2, IN_TEXT = 4, TAKEN = 8, HIGH = COLORS };  // HIGH: a dot of the rear map that some sprites lie behind
static uint16_t dots[DOTS], more[DOTS];
static uint8_t above[DOTS];                  // which maps a dot has, and whether a sprite has been there

static struct ArcCell rearCell(unsigned column, unsigned row) {
	unsigned const cell = board.maps[column * 32 + row];
	unsigned const each = hw.machine->kind == DYNDUKE ? 64 : 16;
	return (struct ArcCell) { (cell & 0xFFF) + (board.banks & 1) * 0x1000u, hw.rearPens + (cell >> 12) * each, false, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	unsigned const cell = board.maps[0x400 + column * 32 + row];
	return (struct ArcCell) { (cell & 0xFFF) + (board.banks >> 4 & 1) * 0x1000u, hw.pens + hw.frontColors + (cell >> 12) * 16, false, false };
}

static struct ArcCell letterCell(unsigned column, unsigned row) {
	unsigned const cell = board.text[hw.machine->kind == RAIDENB ? column * 32 + row : row * 32 + column];
	return (struct ArcCell) { (cell & 0xFF) | (cell >> 6 & 0x300), hw.pens + hw.textColors + (cell >> 8 & 15) * 16, false, false };
}

static unsigned scroll(unsigned at) {
	const uint16_t* const s = &board.scrolls[at];
	return (s[1] & 0x30) << 4 | (s[2] & 0x7F) << 1 | (s[2] >> 7 & 1);
}

// Puts a map that has been drawn into the picture
static void layerPut(unsigned mark) {
	for (unsigned i = 0; i < DOTS; i++) {
		if (more[i] != ARC_CLEAR) {
			dots[i] = more[i] & (COLORS - 1), above[i] |= (uint8_t) (more[i] & HIGH ? IN_REAR : mark);
		}
	}
}

static void mapDraw(const struct ArcTiles* tiles, unsigned x, unsigned y, unsigned mark, struct ArcCell (*cell)(unsigned, unsigned)) {
	struct ArcCanvas canvas = { .dots = more, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, ARC_CLEAR);
	arcMap(&canvas, tiles, 32, 32, x, y + TOP, false, false, cell);
	layerPut(mark);
}

static void bodyDraw(unsigned code, unsigned color, const uint16_t* s, unsigned behind) {
	const uint16_t* const pens = hw.pens + hw.bodyColors + color * 16;
	const uint8_t* const from = hw.bodies.dots + code % hw.bodies.count * 256;
	bool const flipX = s[0] & 0x2000, flipY = s[0] & 0x4000;
	int const x = (s[2] & 0xFF) - (s[2] & 0x100), y = (s[0] & 0xFF) - TOP;
	for (int row = 0; row < 16; row++) {
		for (int column = 0; column < 16 && y + row >= 0 && y + row < HEIGHT; column++) {
			unsigned const dot = from[(flipY ? 15 - row : row) * 16 + (flipX ? 15 - column : column)];
			int const across = x + column, at = (y + row) * WIDTH + across;
			if (dot != CLEAR && across >= 0 && across < WIDTH) {
				if (!(above[at] & (behind | TAKEN))) {
					dots[at] = pens[dot];
				}
				above[at] |= TAKEN;          // (the first sprite lies on top, even where a map hides it)
			}
		}
	}
}

static void bodiesDraw(void) {
	for (unsigned i = 0; i < BODIES / 2; i += 4) {
		const uint16_t* const s = &board.shown[i];
		unsigned const order = s[2] >> (hw.machine->kind == DYNDUKE ? 13 : 14) & 3;
		if (hw.machine->kind == DYNDUKE) {
			static const uint8_t behind[4] = { IN_REAR | IN_FRONT | IN_TEXT, IN_REAR | IN_FRONT | IN_TEXT, IN_FRONT | IN_TEXT, IN_TEXT };
			if (s[3] >> 8 == 0x0F) {
				bodyDraw(s[1] & 0x3FFF, s[0] >> 8 & 31, s, behind[order]);
			}
		} else if (s[0] & 0x8000 && order) {
			bodyDraw(s[1] & 0x0FFF, s[0] >> 8 & 15, s, order == 1 ? IN_FRONT | IN_TEXT : IN_TEXT);
		}
	}
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint32_t colors[COLORS + 1];
	bool const crtc = hw.machine->kind == RAIDENB;
	const uint16_t* const c = board.scrolls;
	unsigned off = board.control;
	if (crtc) {                                  // (its text, and how it is turned, are the board's own)
		off = (c[CRTC_OFF] & 3) | (c[CRTC_OFF] & 0x10 ? BODIES_OFF : 0) | (board.control & 8 ? TEXT_OFF : 0) | (board.control & 2 ? TURNED : 0);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const level = board.palette[i];
		colors[i] = (level & 15) * 0x11u << 16 | (level >> 4 & 15) * 0x11u << 8 | (level >> 8 & 15) * 0x11u;
	}
	for (unsigned i = 0; i < DOTS; i++) {
		dots[i] = COLORS;                        // (black)
	}
	memset(above, 0, sizeof(above));
	if (!(off & REAR_OFF)) {
		mapDraw(&hw.rear, crtc ? c[CRTC_SCROLL] : scroll(0x08), crtc ? c[CRTC_SCROLL + 1] : scroll(0x00), 0, rearCell);
	}
	if (!(off & FRONT_OFF)) {
		mapDraw(&hw.front, crtc ? c[CRTC_SCROLL + 2] : scroll(0x18), crtc ? c[CRTC_SCROLL + 3] : scroll(0x10), IN_FRONT, frontCell);
	}
	if (!(off & TEXT_OFF)) {
		mapDraw(&hw.letters, 0, 0, IN_TEXT, letterCell);
	}
	if (!(off & BODIES_OFF)) {
		bodiesDraw();
	}
	for (unsigned i = 0; i < DOTS; i++) {        // (it turns the whole of it)
		arcPicture[i] = colors[dots[off & TURNED ? DOTS - 1 - i : i]];
	}
}

// --- The processors' buses ---

static uint16_t* registerAt(uint32_t at) {
	const struct Machine* const m = hw.machine;
	if (m->kind == RAIDENB) {
		return at - CRTC_AT < CRTC ? &board.scrolls[(at - CRTC_AT) / 2] : NULL;
	}
	return at - m->scrolls < (m->kind == DYNDUKE ? 0x100u : 0x40u) ? &board.scrolls[(at - m->scrolls) / 2] : NULL;
}

// The two V30s leave each other messages at the start of the shared RAM. Where the first one finds none it waits for 65,000 cycles before it looks again,
// so a few cycles decide about a frame: at each of its looks the second one is brought to the same moment (their clock is the same).
static uint16_t* mailAt(uint32_t at) {
	uint32_t const place = at - hw.machine->shared;
	if (place >= MAIL) {
		return NULL;
	}
	arcNecRun(&board.sub, &subBus, arcNecNow());
	return &board.shared[place / 2];
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	const struct Machine* const m = hw.machine;
	const uint16_t* const mail = mailAt(at);
	(void) mask;
	if (mail) {
		return *mail;
	}
	if (at - m->sound < 2 * SOUND_PLACES) {
		return seibuSoundRead(nowTicks(), (at - m->sound) >> 1);
	}
	if (at - m->ports < 4) {
		return (uint16_t) *hw.port[at - m->ports < 2 ? P1_P2 : DSW];
	}
	const uint16_t* const reg = m->kind == RAIDEN ? NULL : registerAt(at);  // (raiden's can't be read)
	return reg ? *reg : 0;
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	const struct Machine* const m = hw.machine;
	uint16_t *const mail = mailAt(at), *const reg = registerAt(at);
	if (mail) {
		put(mail, data, mask);
	} else if (reg) {
		put(reg, data, mask);
	} else if (at - m->sound < 2 * SOUND_PLACES) {
		if (mask & 0xFF) {
			seibuSoundWrite(nowTicks(), (at - m->sound) >> 1, (uint8_t) data);
		}
	} else if (at == m->ports + 6 && mask & 0xFF) {
		board.control = (uint8_t) data;
	}
}

static uint16_t nothing(uint32_t at, uint16_t mask) {
	(void) at, (void) mask;
	return 0;
}

static void subWriteOther(uint32_t at, uint16_t data, uint16_t mask) {
	if (at == 0xA000 && mask & 0xFF && hw.machine->kind == DYNDUKE) {
		board.banks = data & 0x11;
	}
}

static uint8_t taken(void) {
	board.cpu.irq = 0;
	return VECTOR;
}

static uint8_t subTaken(void) {
	board.sub.irq = 0;
	return VECTOR;
}

// --- The board's side ---

static uint32_t base(void) {                     // ticks in a second
	return TICKS_FRAME / 100 * hw.machine->rate;
}

static void clocksSet(void) {
	board.clock.hertz = board.subClock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100;
	board.clock.base = board.subClock.base = base();
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= base(), board.subClock.rest %= base();
	board.late &= 1;
	arcNecLoaded(&board.cpu, &bus), arcNecLoaded(&board.sub, &subBus);
}

static void unload(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.bodies), arcTilesFree(&hw.rear), arcTilesFree(&hw.front);
	memset(&hw, 0, sizeof(hw));
}

// Four dots of a byte pair or two, 16 of them in two halves
static bool wide(struct ArcTiles* to, const char* tag, unsigned side) {
	const struct ArcMemory* const m = arcMemory(tag);
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = 4, .step = side * side * 4, .plane = { 12, 8, 4, 0 } };
	for (unsigned i = 0; i < side; i++) {
		l.x[i] = (i & 3) + (i & 4) * 4 + (i & 8) * 64, l.y[i] = i * 32;
	}
	l.count = m ? m->size * 8 / l.step : 0;
	return l.count && arcTilesLoad(to, m, &l);
}

// Two dots' numbers' bits to a part of the ROMs, `parts` of them; dynduke's
static bool split(struct ArcTiles* to, const char* tag, unsigned side, unsigned parts, uint32_t used) {
	const struct ArcMemory* const m = arcMemory(tag);
	uint32_t const part = m ? m->size / parts * 8 : 0;
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = (uint8_t) (2 * parts), .step = side * side * 2, .count = used };
	for (unsigned i = 0; i < parts; i++) {       // (the letters' first part has the higher bits, the maps' last one)
		uint32_t const from = part * (side == 8 ? i : parts - 1 - i);
		l.plane[2 * i] = from + 4, l.plane[2 * i + 1] = from;
	}
	for (unsigned i = 0; i < side; i++) {
		l.x[i] = (i & 3) + (i & 4) * 2 + (i & 8) * 32, l.y[i] = i * 16;
	}
	return part / l.step >= used && arcTilesLoad(to, m, &l);
}

static bool tilesLoad(void) {
	if (hw.machine->kind != DYNDUKE) {
		return wide(&hw.letters, "text", 8) && wide(&hw.rear, "bgtiles", 16) && wide(&hw.front, "fgtiles", 16) && wide(&hw.bodies, "sprites", 16);
	}
	return split(&hw.letters, "chars", 8, 2, 0x400) && split(&hw.rear, "bgtiles", 16, 3, 0x2000) && split(&hw.front, "fgtiles", 16, 2, 0x2000)
		&& wide(&hw.bodies, "sprites", 16);
}

// The programs' data lines from the word `first` on: some are turned as the address says, and their order is changed
static void unscramble(uint8_t* program, uint32_t first, const uint16_t* turned, unsigned mask, const uint8_t order[16]) {
	for (uint32_t i = 0; i < 0x20000; i++) {
		uint8_t* const at = program + 2 * (first + i);
		unsigned const word = (at[0] | (unsigned) at[1] << 8) ^ turned[i & mask];
		unsigned made = 0;
		for (unsigned b = 0; b < 16; b++) {
			made = made << 1 | (word >> order[b] & 1);
		}
		at[0] = (uint8_t) made, at[1] = (uint8_t) (made >> 8);
	}
}

static void programsUnscramble(uint8_t* program, uint8_t* subProgram) {
	static const uint16_t turned[16] = {
		0x200E, 0x0006, 0x000A, 0x0002, 0x240E, 0x000E, 0x04C2, 0x00C2, 0x008C, 0x0004, 0x0088, 0x0000, 0x048C, 0x000C, 0x04C0, 0x00C0,
	};
	static const uint16_t subTurned[8] = { 0x0080, 0x0080, 0x0244, 0x0288, 0x0288, 0x0288, 0x1041, 0x1009 };
	static const uint8_t order[16] = { 15, 14, 10, 12, 11, 13, 9, 8, 3, 2, 5, 4, 7, 1, 6, 0 };
	static const uint8_t subOrder[16] = { 15, 14, 13, 9, 11, 10, 12, 8, 2, 0, 5, 4, 7, 3, 1, 6 };
	unscramble(program, 0x10000, turned, 15, order);
	unscramble(subProgram, 0, subTurned, 7, subOrder);
}

// The address lines of dynduke's samples are crossed
static void samplesSort(struct ArcMemory* m) {
	static uint8_t sorted[0x10000];
	memcpy(sorted, m->data, sizeof(sorted));
	for (uint32_t i = 0; i < m->size; i++) {
		m->data[i] = sorted[(i & 0xFFF) | (i >> 13 & 1) << 15 | (i >> 14 & 1) << 14 | (i >> 15 & 1) << 13 | (i >> 12 & 1) << 12];
	}
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(arcGame.set->machine, machines[i].name) ? hw.machine : &machines[i];
	}
	if (!hw.machine) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	const struct Machine* const m = hw.machine;
	bool const dynduke = m->kind == DYNDUKE;
	uint32_t const from = dynduke ? 0 : 0xA0000, subFrom = dynduke ? 0 : 0xC0000;  // (raiden's memories have only what the ROMs hold)
	struct ArcMemory *const program = (struct ArcMemory*) arcMemory("maincpu"), *const sub = (struct ArcMemory*) arcMemory(dynduke ? "slave" : "sub");
	struct ArcMemory* const samples = (struct ArcMemory*) arcMemory("oki");
	struct SeibuWires const wires = {
		.chip = SEIBU_YM3812, .hertz = SOUND_HERTZ, .okiHertz = OKI_HERTZ, .voices = 1, .bank = SOUND_BANK, .lock = m->lock, .fm = 1.0, .spoken = m->spoken,
	};
	if (!program || program->size < 0x100000 - from || !sub || sub->size < 0x100000 - subFrom || !samples || samples->size < 0x10000 || !tilesLoad()
		|| !seibuSoundLoad(&wires, base())) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	hw.program = program->data + 0xA0000 - from, hw.subProgram = sub->data + 0xC0000 - subFrom;
	if (dynduke) {
		samplesSort(samples);
	} else if (!strcmp(arcGame.set->init, "decryption")) {
		programsUnscramble(program->data, sub->data);
	}
	hw.textColors = dynduke ? 0x500 : 0x300, hw.frontColors = dynduke ? 0x200 : 0x100, hw.bodyColors = dynduke ? 0x300 : 0x200;
	for (unsigned i = 0; i < COLORS; i++) {
		hw.pens[i] = i % 16 == CLEAR ? ARC_CLEAR : (uint16_t) i;
	}
	for (unsigned i = 0; i < 16 * 64; i++) {     // (dynduke's bit 4 is another 256 colors, and bit 5 lies before sprites)
		hw.rearPens[i] = (uint16_t) (dynduke ? (i & 15) | (i >> 6) << 4 | (i & 0x10) << 4 | (i & 0x20 ? HIGH : 0) : i);
	}
	hw.port[P1_P2] = arcPort("P1_P2"), hw.port[DSW] = arcPort("DSW");

	memset(&bus, 0, sizeof(bus)), memset(&subBus, 0, sizeof(subBus));
	bus.kind = subBus.kind = ARC_V30;
	bus.readOther = readOther, bus.writeOther = writeOther, bus.vector = taken;
	subBus.readOther = nothing, subBus.writeOther = subWriteOther, subBus.vector = subTaken;
	arcNecMap(&bus, 0x00000, OWN - 1, board.own, board.own);
	arcNecMap(&bus, OWN, OWN + BODIES - 1, board.bodies, board.bodies);
	arcNecMap(&bus, m->shared + MAIL, m->shared + SHARED - 1, board.shared + MAIL / 2, board.shared + MAIL / 2);
	arcNecMap(&bus, m->text, m->text + TEXT - 1, dynduke ? board.text : NULL, board.text);  // (raiden's can't be read)
	arcNecMap(&bus, 0xA0000, 0xFFFFF, hw.program, NULL);
	uint32_t const mapsAt = m->subOwn - PALETTE - MAPS;
	arcNecMap(&subBus, 0x00000, mapsAt - 1, board.subOwn, board.subOwn);
	arcNecMap(&subBus, mapsAt, mapsAt + MAPS - 1, board.maps, board.maps);
	arcNecMap(&subBus, mapsAt + MAPS, m->subOwn - 1, board.palette, board.palette);
	arcNecMap(&subBus, m->subShared, m->subShared + SHARED - 1, board.shared, board.shared);
	arcNecMap(&subBus, 0xC0000, 0xFFFFF, hw.subProgram, NULL);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = m->rate / 100.0;
	arcWork = (struct ArcWork) { (uint8_t*) board.own, sizeof(board.own), 0 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.bodies, sizeof(board.bodies), OWN };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.shared, sizeof(board.shared), 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.text, sizeof(board.text), 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.maps, MAPS / 2, 0 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.maps + MAPS / 2, MAPS / 2, 0 };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) board.palette, sizeof(board.palette), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.late = arcMameLike;                    // (MAME's screens start at a blank that nobody is told of)
	clocksSet();
	seibuSoundPower();
	arcNecPower(&board.cpu, &bus), arcNecPower(&board.sub, &subBus);
}

// From one blank's start to the next. The sprites are copied then, so what is seen of them is a frame old.
static void frame(void) {
	clocksSet();
	board.cpu.irq |= !board.late, board.sub.irq |= !board.late;
	board.late = 0;
	for (unsigned line = 1; line <= LINES; line++) {
		arcNecRun(&board.cpu, &bus, arcCycles(&board.clock, line * LINE));
		arcNecRun(&board.sub, &subBus, arcCycles(&board.subClock, line * LINE));
	}
	draw();
	memcpy(board.shown, board.bodies, sizeof(board.shown));
	arcNecFrame(&board.cpu, &bus, arcClockFrame(&board.clock, TICKS_FRAME));
	arcNecFrame(&board.sub, &subBus, arcClockFrame(&board.subClock, TICKS_FRAME));
	seibuSoundFrame(TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard raidenBoard = { "Seibu's boards of dynduke and raiden", load, unload, power, frame, mode };
