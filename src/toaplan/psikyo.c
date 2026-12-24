/* Copyright (c) Luca Elia, Olivier Galibert, Paul Priest
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's psikyo/psikyo.cpp and psikyo_v.cpp (BSD-3-Clause). */

// Psikyo's boards of 1993 to 1996 (SH201B, KA302C, SH403, SH404): a 68EC020, two maps of tiles whose lines can each be moved, sprites of up to 8 x 8 tiles
// that can be drawn smaller, and a Z80 with a YM2610 or a YMF278B. The last ones have a PIC that guards the program, and chooses the tiles' banks. A
// copy of one game has an MSM6295 for all of its sound.

#include "psikyo.h"
#include "dots.h"
#include "../pic16c5x.h"
#include "../ym2610.h"
#include "../ymf278b.h"

#include "msm6295.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 14318181, TICKS_LINE = 456 * 2, TICKS_FRAME = 262 * TICKS_LINE, TICKS_BLANK = 38 * TICKS_LINE,
	WIDTH = 320, HEIGHT = 224, BESIDE = 16, COLORS = 0x1000,
	LIST = 0x1000, SPRITES = 0x300, ORDER = 0xC00, SWITCHES = 0xFFF,  // the sprites' memory in words: what each is, the order they are drawn in, and its last word
	ROWS = 0x2000, REGISTERS = 0x2200,                                // in the words of the maps' memory: how far each line is moved, and the registers
	TILE_BYTES = 128, LAYER_PENS = 0x800, Z80_BANK = 0x8000,
};
enum { PIC_HERTZ = 4000000, PIC_WORDS = 0x800, ENABLES = 11 };
enum { COPY_HERTZ_10 = 593, COPY_BLANK_MICROSECONDS = 2500 };         // (as MAME has the copy's screen; nobody has measured one)
enum { OKI_HERTZ = 1000000, OKI_RATE = 48000, OKI_FIXED = 0x30000, OKI_BANK = 0x10000 };
enum Kind { SH201, KA302, SH404, COPY };
static const struct Machine {
	const char* name;
	enum Kind kind;
	uint32_t z80Hertz;
	uint8_t latch;           // where the 68EC020 writes the sound's commands
	double gain;
} machines[] = {
	{ "sngkace", SH201, 4000000, 0x13, 1.0 }, { "gunbird", KA302, 8000000, 0x13, 0.55 }, { "s1945n", KA302, 8000000, 0x11, 0.55 },
	{ "s1945", SH404, 8000000, 0x11, 1.0 }, { "s1945bl", COPY, 0, 0, 1.0 },
};

static struct {
	const struct Machine* machine;
	uint32_t frame, blank;
	const uint32_t *players, *switches, *coins;
	const uint8_t *sprites, *tiles;     // of 16 x 16 dots, two to a byte
	uint32_t spriteCount, tileCount;
	const uint8_t* numbers;             // which sprite tile each number stands for
	const uint8_t* guard;               // what the PIC gives the program, or NULL
	struct Pic16c5xBus pic;             // its own program, where that is known
	const uint8_t* sound;               // the Z80's program
	struct Ym2610Rom samples;
	struct Ymf278bRom waves;
} hw;
static struct {
	struct Arc68020 cpu;
	struct ArcZ80 z80;
	struct ArcClock clock, z80Clock, chipClock, rateClock, picClock;
	uint16_t ram[0x10000];
	uint16_t sprite[LIST], taken[LIST]; // the sprites' memory, and what it held at the last blank
	uint16_t color[COLORS];
	uint16_t map[0x4000];               // two maps, then their lines and registers
	uint16_t copyRam[0x800];
	uint8_t zram[0x800];
	uint8_t bank[2];                    // the maps' tiles
	uint8_t zbank, latch, waits;
	uint8_t late;
	struct { uint8_t direction, latch[2], in, index, latching, control, bank, toggles, enables; } pic;
} board;
static struct Pic16c5x pic;
static struct Ym2610 opnb;
static struct Ymf278b opl;
static struct ArcStream notes, psg;
static struct Arc68020Bus bus;
static struct ArcZ80Bus zbus;

// --- The copy's sound ---

struct Samples {
	const uint8_t* rom;
	uint32_t size, bank;
};
static inline uint8_t okiByte(const struct Samples* m, uint32_t at) {
	at += at >= OKI_FIXED ? m->bank * OKI_BANK : 0;
	return at < m->size ? m->rom[at] : 0;
}
#define MSM6295_NAME(x) psikyoOki##x
#define MSM6295_BUS const struct Samples
#define MSM6295_ROM(m, s, a) okiByte((m), (a))
#include "msm6295.inc"

static struct Samples samples;
static struct {
	struct Msm6295 oki;
	int64_t at;              // how far it has run, in its clocks
	uint8_t bank;
	uint8_t spare[7];
} copy;

static void okiTo(uint64_t ticks) {
	int64_t const each = psikyoOkiDivider(&copy.oki), clock = arcCycles(&board.chipClock, ticks);
	for (; copy.at + each <= clock; copy.at += each) {
		int32_t out[1];
		if (!psikyoOkiRun(&samples, &copy.oki, out, 1)) {
			out[0] = 0;
		}
		arcStreamAdd(&notes, out[0], out[0]);
	}
}

// --- The picture ---

static uint16_t objects[HEIGHT][BESIDE + WIDTH + BESIDE];
enum { SOLID = 0x8000 };     // a sprite's dot: its pen, its priority above that, and this

// The pens 0 and 15 can be clear: a bit for each
static inline Dots notClear(Dots dots, unsigned clear) {
	Dots const none = { 0 }, first = (Dots) (dots == 0), last = (Dots) (dots == 15);
	return ~((clear & 1 ? first : none) | (clear >> 15 ? last : none));
}

static void objectDraw(uint32_t code, unsigned pens, bool flipX, bool flipY, int left, int top, unsigned wide, unsigned high, unsigned clear) {
	const uint8_t* const tile = hw.sprites + (size_t) (code % hw.spriteCount) * TILE_BYTES;
	uint32_t const across = (16u << 16) / wide, down = (16u << 16) / high;
	if (left <= -BESIDE || left >= WIDTH) {
		return;
	}
	for (unsigned i = 0; i < high; i++) {
		int const y = top + (int) i;
		if (y < 0 || y >= HEIGHT) {
			continue;
		}
		const uint8_t* const row = tile + ((flipY ? high - 1 - i : i) * down >> 16) * 8;
		uint16_t* const to = objects[y] + BESIDE + left;
		for (unsigned k = 0; k < 16 && wide == 16; k += 8) {
			Dots const dots = dotsOf(dotsInOrder(row + (flipX ? 8 - k : k) / 2), flipX);
			dotsStore(to + k, dotsPick(notClear(dots, clear), dots | (uint16_t) pens, dotsLoad(to + k)));
		}
		for (unsigned k = 0; k < wide && wide != 16; k++) {
			unsigned const from = (flipX ? wide - 1 - k : k) * across >> 16, dot = row[from >> 1] >> (from & 1 ? 0 : 4) & 15;
			if (!(clear >> dot & 1)) {
				to[k] = (uint16_t) (pens | dot);
			}
		}
	}
}

// The sprites of a list, each over those before it
static void objectsDraw(const uint16_t list[LIST]) {
	unsigned const flags = list[SWITCHES], clear = (flags & 4 ? 1u : 0) | (flags & 8 ? 1u << 15 : 0);
	memset(objects, 0, sizeof(objects));
	for (unsigned i = ORDER; i < SWITCHES && !(flags & 1) && list[i] != 0xFFFF; i++) {
		const uint16_t* const s = list + list[i] % SPRITES * 4;
		unsigned const across = (s[1] >> 9 & 7) + 1u, down = (s[0] >> 9 & 7) + 1u, lessX = s[1] >> 12, lessY = s[0] >> 12, wide = 32 - lessX, high = 32 - lessY;
		int const x = (s[1] & 0x1FF) - (s[1] % 0x200 >= 0x180 ? 0x200 : 0) + (int) (across * lessX + 2) / 4;
		int const y = (s[0] & 0xFF) - (s[0] & 0x100) + (int) (down * lessY + 2) / 4;
		bool const flipX = s[2] & 0x4000, flipY = s[2] & 0x8000;
		unsigned const pens = SOLID | (s[2] >> 6 & 3u) << 12 | (s[2] >> 8 & 31u) << 4;
		uint32_t number = (s[2] & 1u) << 16 | s[3];
		for (unsigned row = 0; row < down; row++) {
			for (unsigned column = 0; column < across; column++, number++) {
				const uint8_t* const code = hw.numbers + 2 * number;
				unsigned const dx = flipX ? across - 1 - column : column, dy = flipY ? down - 1 - row : row;
				objectDraw(code[0] | (uint32_t) code[1] << 8, pens, flipX, flipY, x + (int) (dx * wide / 2), y + (int) (dy * high / 2), (wide + 1) / 2, (high + 1) / 2, clear);
			}
		}
	}
}

static unsigned control(unsigned layer) {
	return board.map[REGISTERS + 9 + 2 * layer];
}

// The pens of a line of a map over what is there. mark: added to them. `to` has BESIDE dots more at both ends
static void layerLine(unsigned layer, unsigned y, uint16_t mark, uint16_t* to) {
	unsigned const flags = control(layer), size = flags >> 6 & 3, clear = flags & 2 ? 16 : flags & 8 ? 0 : 15;
	const uint16_t *const map = board.map + layer * 0x1000, *const lines = board.map + ROWS + layer * 0x100;
	unsigned const line = y + board.map[REGISTERS + 1 + 4 * layer], row = line >> 4;
	unsigned across = board.map[REGISTERS + 3 + 4 * layer];
	across += flags & 0x200 ? lines[y >> 4] : flags & 0x100 ? lines[y] : 0;
	if (flags & 1) {
		return;
	}
	uint16_t* at = to + BESIDE - (across & 15);
	for (unsigned i = 0; i <= WIDTH / 16; i++, across += 16, at += 16) {
		static const uint8_t bits[4] = { 6, 7, 8, 5 };  // how many tiles there are across, as a power of two: there are 4,096 in all
		unsigned const column = across >> 4 & ((1u << bits[size]) - 1);
		uint16_t const place = map[(row << bits[size] | column) & 0xFFF];
		uint32_t const tile = ((place & 0x1FFFu) + 0x2000u * board.bank[layer]) % hw.tileCount;
		const uint8_t* const from = hw.tiles + (size_t) tile * TILE_BYTES + (line & 15) * 8;
		uint16_t const pens = (uint16_t) (mark | (LAYER_PENS + layer * 0x400) | place >> 13 << 4);
		for (unsigned k = 0; k < 16; k += 8) {
			Dots const dots = dotsOf(dotsInOrder(from + k / 2), false);
			dotsStore(at + k, dotsPick((Dots) (dots != (uint16_t) clear), dots | pens, dotsLoad(at + k)));
		}
	}
}

static uint32_t five(unsigned x) {
	return (x & 31) << 3 | (x >> 2 & 7);
}

static void show(void) {
	uint32_t shown[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.color[i];
		shown[i] = five(c >> 10) << 16 | five(c >> 5) << 8 | five(c);
	}
	for (unsigned n = 0; n < 2 && hw.machine->kind != SH201 && hw.machine->kind != SH404; n++) {
		board.bank[n] = control(n) >> 10 & 1;
	}
	bool const turned = !(*hw.switches & 0x10000);  // (a switch has the picture upside down)
	for (unsigned y = 0; y < HEIGHT; y++) {
		uint16_t line[BESIDE + WIDTH + BESIDE];
		uint32_t* const to = arcPicture + (size_t) (turned ? HEIGHT - 1 - y : y) * WIDTH;
		uint16_t const back = LAYER_PENS + (control(0) & 8 ? 0 : 15);
		for (unsigned x = 0; x < BESIDE + WIDTH + BESIDE; x++) {
			line[x] = back;
		}
		layerLine(0, y, 0, line);
		layerLine(1, y, SOLID, line);
		for (unsigned x = 0; x < WIDTH; x += 8) {
			// A sprite of priority 0 is before all, one of 1 behind the second map, the others behind all
			Dots const below = dotsLoad(line + BESIDE + x), dots = dotsLoad(objects[y] + BESIDE + x), priority = dots >> 12 & 3;
			Dots const seen = (Dots) (dots != 0) & ((Dots) (priority == 0) | ((Dots) (priority == 1) & (Dots) ((below & SOLID) == 0)));
			dotsStore(line + BESIDE + x, dotsPick(seen, dots, below) & (COLORS - 1));
		}
		for (unsigned x = 0; x < WIDTH; x++) {
			to[turned ? WIDTH - 1 - x : x] = shown[line[BESIDE + x]];
		}
	}
}

// --- The sound's side ---

static bool isOpl(void) {
	return hw.machine->kind == SH404;
}

static uint64_t zNow(void) {
	return arcTicks(&board.z80Clock, arcZ80Now());
}

static int64_t chipNow(void) {
	return arcCycles(&board.chipClock, zNow());
}

static void chipTo(uint64_t ticks) {
	int64_t const clock = arcCycles(&board.chipClock, ticks);
	if (isOpl()) {
		uint32_t i = notes.count;
		for (ymf278bTo(&opl, &hw.waves, clock, &notes, true); i < notes.count; i++) {
			notes.left[i] = notes.right[i] += notes.left[i];  // (one speaker)
		}
	} else {
		uint32_t i = notes.count;
		for (ym2610To(&opnb, &hw.samples, clock, &notes, &psg); i < notes.count; i++) {
			notes.left[i] = notes.right[i] += notes.left[i];
		}
	}
}

static void timersSet(void) {
	int64_t const next = isOpl() ? ymf278bNext(&opl) : ym2610Next(&opnb);
	board.z80.irq = isOpl() ? ymf278bIrq(&opl) : ym2610Irq(&opnb);
	board.z80.event = next == INT64_MAX ? INT64_MAX : arcCycles(&board.z80Clock, arcTicks(&board.chipClock, next)) + 1;
}

static void event(int64_t now) {
	(void) now;
	chipTo(zNow());
	timersSet();
}

static void bankSet(void) {
	const uint8_t* const from = hw.sound + board.zbank * Z80_BANK;
	if (hw.machine->kind == SH201) {
		arcZ80Map(&zbus, 0x8000, 0xFFFF, from, NULL);
	} else {
		arcZ80Map(&zbus, 0x8200, 0xFFFF, from + 0x200, NULL);
	}
}

static uint8_t zReadOther(uint16_t address) {
	(void) address;
	return 0;
}

static void zWriteOther(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

// Where the sound chip, the command and what takes it are, by board
static unsigned chipAt(void) {
	return hw.machine->kind == SH201 ? 0 : isOpl() ? 8 : 4;
}

static uint8_t zIn(uint16_t port) {
	unsigned const at = (port & 0xFF) - chipAt();
	if (at < (isOpl() ? 6u : 4u)) {
		chipTo(zNow());
		uint8_t const data = isOpl() ? ymf278bRead(&opl, &hw.waves, at, chipNow()) : ym2610Read(&opnb, at, chipNow());
		timersSet();
		return data;
	}
	return (port & 0xFF) == (isOpl() ? 0x10 : 0x08) ? board.latch : 0;
}

static void zOut(uint16_t port, uint8_t data) {
	unsigned const at = (port & 0xFF) - chipAt();
	if (at < (isOpl() ? 6u : 4u)) {
		chipTo(zNow());
		if (isOpl()) {
			ymf278bWrite(&opl, &hw.waves, at, data, chipNow());
		} else {
			ym2610Write(&opnb, at, data, chipNow());
		}
		timersSet();
	} else if ((port & 0xFF) == (hw.machine->kind == SH201 ? 4 : 0)) {
		board.zbank = data >> (hw.machine->kind == SH201 ? 0 : 4) & 3;
		bankSet();
	} else if ((port & 0xFF) == (isOpl() ? 0x18 : 0x0C)) {
		board.waits = 0;
	}
}

static void soundTo(uint64_t ticks) {
	if (hw.machine->kind != COPY) {
		arcZ80Run(&board.z80, &zbus, arcCycles(&board.z80Clock, ticks));
	}
}

// --- The PIC ---

// Eight of its pins are the main processor's data at C00006, and four the handshake at C00008, whose bits both may pull low: C00009 and C0000B say
// which of them the main processor drives. It gives a byte of a table of addresses in the program that it was sold with, or 55.

static uint64_t nowTicks(void);

static bool picRuns(void) {
	return hw.pic.program && !arcMameLike;
}

static void picTo(uint64_t ticks) {
	pic16c5xRun(&pic, &hw.pic, arcCycles(&board.picClock, ticks));
}

// The pins as the main processor and the pull-ups have them. (What its third port is wired to isn't known. It adds what is there to the place in the
// table if it is told to, which these programs don't do.)
static uint8_t picIn(unsigned port) {
	return port == 0 ? (uint8_t) (board.pic.control | ~board.pic.enables) : port == 1 && board.pic.direction ? board.pic.in : 0xFF;
}

static void picOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) port, (void) data, (void) driven;  // (picPins looks when it is asked)
}

static uint8_t picPins(unsigned port) {
	uint8_t const inputs = port ? pic.inputs[1] : pic.inputs[0] | 0xF0;
	return (uint8_t) ((picIn(port) & inputs) | (pic.latch[port] & ~inputs));
}

// Where its own program isn't known: what MAME found that the main programs ask for, and the tables that they need.
static const uint8_t guards[3][48] = {
	{ 0x00, 0x00, 0x64, 0xAE, 0x00, 0x00, 0x26, 0x2C, 0x00, 0x00, 0x2C, 0xDA, 0x00, 0x00, 0x2C, 0xBC,
		0x00, 0x00, 0x2C, 0x9E, 0x00, 0x00, 0x2F, 0x0E, 0x00, 0x00, 0x31, 0x10, 0x00, 0x00, 0xC5, 0x1E,
		0x00, 0x00, 0x32, 0x90, 0x00, 0x00, 0xAC, 0x5C, 0x00, 0x00, 0x2B, 0xC0 },
	{ 0x00, 0x00, 0x64, 0xBE, 0x00, 0x00, 0x26, 0x2C, 0x00, 0x00, 0x2C, 0xDA, 0x00, 0x00, 0x2C, 0xBC,
		0x00, 0x00, 0x2C, 0x9E, 0x00, 0x00, 0x2F, 0x0E, 0x00, 0x00, 0x31, 0x10, 0x00, 0x00, 0xC7, 0x2A,
		0x00, 0x00, 0x32, 0x90, 0x00, 0x00, 0xAD, 0x4C, 0x00, 0x00, 0x2B, 0xC0 },
	{ 0x00, 0x00, 0x64, 0xB6, 0x00, 0x00, 0x26, 0x2C, 0x00, 0x00, 0x2C, 0xDA, 0x00, 0x00, 0x2C, 0xBC,
		0x00, 0x00, 0x2C, 0x9E, 0x00, 0x00, 0x2F, 0x0E, 0x00, 0x00, 0x31, 0x10, 0x00, 0x00, 0xC5, 0x92,
		0x00, 0x00, 0x32, 0x90, 0x00, 0x00, 0xAC, 0x64, 0x00, 0x00, 0x2B, 0xC0 },
};

static void picCommand(uint8_t data) {
	switch (data | (board.pic.direction ? 0x100 : 0)) {
	case 0x11C:
		board.pic.latching = 5;
		board.pic.index = board.pic.in;
		break;
	case 0x013:
		board.pic.latching = 1;
		if (hw.guard) {
			board.pic.latch[0] = board.pic.index < sizeof(guards[0]) ? hw.guard[board.pic.index] : 0;
		}
		break;
	case 0x113:
		if (board.pic.in == 1) {
			board.pic.latching &= (uint8_t) ~1;
			board.pic.latch[1] = 0x55;
		} else {
			board.pic.latching = (uint8_t) ((board.pic.latching & ~1) | 2);
		}
		board.pic.latching &= (uint8_t) ~4;
		board.pic.latch[0] = board.pic.in;
		break;
	case 0x010: case 0x110:
		board.pic.latching |= 4;
		break;
	default:
		break;
	}
}

static void picWrite(unsigned at, uint8_t data) {
	if (picRuns()) {
		picTo(nowTicks());
	}
	switch (at) {
	case 6:
		board.pic.in = data;
		break;
	case 7:
		board.pic.bank = data;
		board.bank[1] = data >> 6, board.bank[0] = data >> 4 & 3;
		break;
	case 8:
		board.pic.control = data;
		break;
	case 9:
		board.pic.direction = data;
		break;
	case ENABLES:
		board.pic.enables = data;
		picCommand(data);
		break;
	default:
		break;
	}
}

static uint32_t picRead(void) {
	if (picRuns()) {
		picTo(nowTicks());
		return (uint32_t) picPins(1) << 8 | (board.pic.bank & 0xF0);
	}
	unsigned const n = board.pic.control & 0x10 ? 0 : 1, bit = n ? 1 : 4;
	uint32_t const data = board.pic.latching & bit ? 0xFF : board.pic.latch[n];
	board.pic.latching |= bit;
	return data << 8 | (board.pic.bank & 0xF0);
}

// --- The 68EC020's bus ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68020Now());
}

static uint8_t picStatus(void) {
	if (picRuns()) {
		picTo(nowTicks());
		return picPins(0) & 15;
	}
	return board.pic.latching | 8;
}

static bool isBlank(void) {
	return nowTicks() < hw.blank;
}

static uint32_t readOther(uint32_t address, uint32_t mask) {
	enum Kind const kind = hw.machine->kind;
	if (address >> 5 != 0xC00000 >> 5) {
		return 0;
	}
	switch (address >> 2 & 7) {
	case 0: {
		uint32_t data = *hw.players;
		if (kind == KA302 || kind == SH404) {
			soundTo(nowTicks());
			data |= board.waits ? 0x80 : 0;
		}
		if (kind == SH404) {
			data |= board.pic.toggles ? 4 : 0;
			board.pic.toggles ^= 1;
		}
		return data;
	}
	case 1: {
		uint32_t const data = kind == SH201 ? *hw.switches : *hw.switches ^ (isBlank() ? 0x80 : 0);
		return kind == SH404 ? (data & 0xFFFF000F) | picRead() : data;
	}
	case 2:
		if (kind == SH201) {
			soundTo(nowTicks());
			return (*hw.coins ^ (isBlank() ? 1 : 0)) | (board.waits ? 0x800000 : 0);
		}
		return kind == SH404 ? (uint32_t) picStatus() << 24 : 0;
	case 6:
		if (kind == COPY && mask >> 24) {
			okiTo(nowTicks());
			return (uint32_t) psikyoOkiRead(&copy.oki) << 24;
		}
		return 0;
	default:
		return 0;
	}
}

static void latchWrite(uint8_t data) {
	soundTo(nowTicks());
	board.latch = data;
	board.z80.nmi |= !board.waits;  // (an edge)
	board.waits = 1;
}

static void writeOther(uint32_t address, uint32_t data, uint32_t mask) {
	if (address >> 5 != 0xC00000 >> 5) {
		return;
	}
	for (unsigned i = 0; i < 4; i++) {
		unsigned const at = (address & 0x1C) + i;
		uint8_t const byte = (uint8_t) (data >> (24 - 8 * i));
		if (!(mask >> (24 - 8 * i) & 0xFF)) {
			continue;
		} else if (hw.machine->kind == COPY && at == 0x18) {
			okiTo(nowTicks());
			psikyoOkiWrite(&samples, &copy.oki, byte);
		} else if (hw.machine->kind == COPY && at == 0x19) {
			if (byte < 5) {
				okiTo(nowTicks());
				samples.bank = copy.bank = byte;
			}
		} else if (hw.machine->kind != COPY && at == hw.machine->latch) {
			latchWrite(byte);
		} else if (hw.machine->kind == SH404) {
			picWrite(at, byte);
		}
	}
}

static void acknowledge(int level) {
	(void) level;
	board.cpu.irq = 0;
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) 16000000 * arcCpuPercent / 100, board.z80Clock.hertz = hw.machine->z80Hertz;
	board.chipClock.hertz = isOpl() ? 33868800 : hw.machine->kind == COPY ? OKI_HERTZ : 8000000, board.rateClock.hertz = OKI_RATE;
	board.picClock.hertz = PIC_HERTZ / PIC16C5X_CLOCKS;
	board.clock.base = board.z80Clock.base = board.chipClock.base = board.rateClock.base = board.picClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arc68020Loaded(&board.cpu);
	arcZ80Loaded(&board.z80);
	board.cpu.held = 0;
	board.clock.rest %= BASE_HERTZ, board.z80Clock.rest %= BASE_HERTZ, board.chipClock.rest %= BASE_HERTZ, board.rateClock.rest %= BASE_HERTZ;
	board.picClock.rest %= BASE_HERTZ;
	pic16c5xLoaded(&pic);
	clocksSet();
	board.bank[0] &= 3, board.bank[1] &= 3, board.zbank &= 3, board.waits &= 1, board.late &= 1, board.pic.toggles &= 1;
	arcStreamLoaded(&notes);
	if (hw.machine->kind == COPY) {
		psikyoOkiLoaded(&copy.oki);
		copy.at = copy.at < -200000 || copy.at > 200000 ? 0 : copy.at;
		samples.bank = copy.bank = copy.bank > 4 ? 0 : copy.bank;
		return;
	}
	if (isOpl()) {
		ymf278bLoaded(&opl);
	} else {
		ym2610Loaded(&opnb);
		arcStreamLoaded(&psg);
	}
	bankSet();
}

static bool sounds(void) {
	struct ArcMemory *const a = arcMemory("ymsnd:adpcma"), *const b = arcMemory("ymsnd:adpcmb");
	const struct ArcMemory *const waves = arcMemory("ymf"), *const oki = arcMemory("oki1"), *const program = arcMemory("audiocpu");
	if (hw.machine->kind == COPY) {
		samples = oki ? (struct Samples) { oki->data, (uint32_t) oki->size, 0 } : (struct Samples) { NULL, 0, 0 };
		arcOutput.soundRate = OKI_RATE;
		arcStatePart(&copy, sizeof(copy), NULL);
		return oki;
	}
	if (!program || program->size < 4 * Z80_BANK || (isOpl() ? !waves : !a)) {
		return false;
	}
	hw.sound = program->data;
	if (isOpl()) {
		hw.waves = (struct Ymf278bRom) { waves->data, (uint32_t) waves->size, NULL };
		arcOutput.soundRate = 33868800.0 / YMF278B_SAMPLE;
		arcStatePart(&opl, sizeof(opl), NULL);
	} else {
		const struct ArcMemory* const other = b ? b : a;
		hw.samples = (struct Ym2610Rom) { a->data, other->data, (uint32_t) a->size, (uint32_t) other->size };
		arcOutput.soundRate = 8000000.0 / YM2610_FM;
		arcStatePart(&opnb, sizeof(opnb), NULL);
		arcStreamPart(&psg);
	}
	for (uint32_t i = 0; hw.machine->kind == SH201 && i < a->size; i++) {  // (the samples' upper two bits have changed places on the board)
		uint8_t const x = a->data[i];
		a->data[i] = (uint8_t) ((x & 0x40) << 1 | (x & 0x80) >> 1 | (x & 0x3F));
	}
	return true;
}

static bool pictures(void) {
	const struct ArcMemory *const sprites = arcMemory("sprites"), *const tiles = arcMemory("tiles"), *const numbers = arcMemory("spritelut");
	if (!sprites || sprites->size < TILE_BYTES || !tiles || tiles->size < TILE_BYTES || !numbers || numbers->size < 0x40000) {
		return false;
	}
	hw.sprites = sprites->data, hw.spriteCount = (uint32_t) (sprites->size / TILE_BYTES);
	hw.tiles = tiles->data, hw.tileCount = (uint32_t) (tiles->size / TILE_BYTES);
	hw.numbers = numbers->data;
	return true;
}

static void guardLoad(const char* init) {
	struct ArcMemory* const program = arcMemory("mcu");
	hw.guard = !strcmp(init, "s1945") ? guards[0] : !strcmp(init, "s1945a") ? guards[1] : !strcmp(init, "s1945j") ? guards[2] : NULL;
	if (program && program->size >= 2 * PIC_WORDS && program->data[2 * PIC_WORDS - 1]) {  // (its last word is the first that it runs: a branch)
		uint16_t* const words = (uint16_t*) program->data;
		for (unsigned i = 0; i < PIC_WORDS; i++) {
			words[i] = (uint16_t) (program->data[2 * i] | program->data[2 * i + 1] << 8);
		}
		hw.pic = (struct Pic16c5xBus) { .program = words, .mask = PIC_WORDS - 1, .banked = true, .three = true, .in = picIn, .out = picOut };
		arcStatePart(&pic, sizeof(pic), NULL);
	}
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const program = arcMemory("maincpu");
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine || !program || program->size < 0x100000 || !pictures() || !sounds()) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	bool const isCopy = hw.machine->kind == COPY;
	guardLoad(set->init);
	hw.frame = isCopy ? (uint32_t) ((uint64_t) BASE_HERTZ * 10 / COPY_HERTZ_10) : TICKS_FRAME;
	hw.blank = isCopy ? (uint32_t) ((uint64_t) BASE_HERTZ * COPY_BLANK_MICROSECONDS / 1000000) : TICKS_BLANK;
	hw.players = arcPort("P1_P2"), hw.switches = arcPort("DSW"), hw.coins = arcPort("COIN");
	arcWordsToHost(program->data, program->size);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68020Map(&bus, 0x000000, 0x0FFFFF, program->data, NULL);
	arc68020Map(&bus, 0x400000, 0x401FFF, board.sprite, board.sprite);
	arc68020Map(&bus, 0x600000, 0x601FFF, board.color, board.color);
	arc68020Map(&bus, 0x800000, 0x807FFF, board.map, board.map);
	arc68020Map(&bus, 0xFE0000, 0xFFFFFF, board.ram, board.ram);
	if (isCopy) {
		arc68020Map(&bus, 0x200000, 0x200FFF, board.copyRam, board.copyRam);
	}
	memset(&zbus, 0, sizeof(zbus));
	zbus.readOther = zReadOther, zbus.writeOther = zWriteOther, zbus.in = zIn, zbus.out = zOut, zbus.event = event;
	if (hw.machine->kind == SH201) {
		arcZ80Map(&zbus, 0x0000, 0x77FF, hw.sound, NULL);
		arcZ80Map(&zbus, 0x7800, 0x7FFF, board.zram, board.zram);
	} else if (!isCopy) {
		arcZ80Map(&zbus, 0x0000, 0x7FFF, hw.sound, NULL);
		arcZ80Map(&zbus, 0x8000, 0x81FF, board.zram, board.zram);
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / hw.frame;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), 0xFE0000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.sprite, sizeof(board.sprite), 0x400000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.map, sizeof(board.map), 0x800000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0x600000 };
	arcWatched[4] = (struct ArcWork) { board.zram, sizeof(board.zram), 0 };
	arcStreamPart(&notes);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(&copy, 0, sizeof(copy));
	clocksSet();
	board.bank[1] = hw.machine->kind == SH201;  // (this one's second map has the upper half of the tiles)
	board.pic.in = board.pic.latch[0] = board.pic.latch[1] = board.pic.control = 0xFF, board.pic.latching = 5;
	if (hw.pic.program) {
		pic16c5xPower(&pic, &hw.pic);
	}
	ym2610Power(&opnb, false);
	ymf278bPower(&opl);
	psikyoOkiPower(&copy.oki, false);
	samples.bank = 0;
	double const rate = arcOutput.soundRate, gain = hw.machine->gain;
	arcStreamSet(&notes, hw.machine->kind == COPY ? (double) OKI_HERTZ / psikyoOkiDivider(&copy.oki) : rate, rate, hw.machine->kind == COPY ? gain * 16 : gain);
	arcStreamSet(&psg, 8000000.0 / YM2610_PSG, rate, gain * 2 / 3);  // (as MAME has the YM2610's)
	arcZ80Power(&board.z80);
	if (hw.machine->kind != COPY) {
		bankSet();
		timersSet();
	}
	arc68020Power(&board.cpu, &bus);
	board.late = arcMameLike;  // (its screens start at a blank that nobody is told of)
}

// From one blank to the next. The sprites' memory is copied at each, and what is in the copy drawn until the next, to be seen in the picture after that.
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		objectsDraw(board.taken);
		memcpy(board.taken, board.sprite, sizeof(board.taken));
		board.cpu.irq = hw.machine->kind == COPY ? 1 : 4;
	} else {
		memset(objects, 0, sizeof(objects));
	}
	board.late = 0;
	arc68020Run(&board.cpu, &bus, arcCycles(&board.clock, hw.frame));
	soundTo(hw.frame);
	show();

	int64_t const chip = arcCycles(&board.chipClock, hw.frame), plain = arcClockFrame(&board.rateClock, hw.frame);
	if (hw.machine->kind == COPY) {
		okiTo(hw.frame);
		copy.at -= chip;
	} else {
		chipTo(hw.frame);
	}
	unsigned const n = hw.machine->kind == COPY ? (unsigned) plain : notes.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	if (hw.machine->kind != COPY && !isOpl()) {
		arcStreamMix(&psg, sums, n);
	}
	arcSoundFinish(sums, n);
	arcClockFrame(&board.chipClock, hw.frame);
	if (isOpl()) {
		ymf278bFrame(&opl, chip);
	} else if (hw.machine->kind != COPY) {
		ym2610Frame(&opnb, chip);
	}
	int64_t const z80 = arcClockFrame(&board.z80Clock, hw.frame);
	if (hw.machine->kind != COPY) {
		arcZ80Frame(&board.z80, z80);
	}
	if (picRuns()) {
		picTo(hw.frame);
	}
	int64_t const cycles = arcClockFrame(&board.picClock, hw.frame);
	pic.clock -= picRuns() ? cycles : 0;
	arc68020Frame(&board.cpu, arcClockFrame(&board.clock, hw.frame));
}

static void mode(void) {
}

const struct ArcBoard psikyoBoard = { "Psikyo's boards with a 68EC020", load, unload, power, frame, mode };
