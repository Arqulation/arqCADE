/* Copyright (c) Ville Linde, hap, Nicola Salmoria
 * Copyright (c) Olivier Galibert, Angelo Salese, David Haywood, Tomasz Slanina
 * Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND LGPL-2.1-or-later AND GPL-2.0-or-later
 *
 * After MAME's seibu/seibuspi.cpp, seibu/seibuspi_v.cpp and seibu/sei25x_rise1x_spr.cpp (BSD-3-Clause), seibu/seibu_crtc.cpp (LGPL-2.1+) and
 * devices/machine/intelfsh.cpp (BSD-3-Clause). */

// Seibu's boards of 1995 to 2000 with an 80386: three maps of tiles of 16 dots that can move line by line, one of 8 dots on top, and sprites, all of 64
// colors to a tile and in encrypted ROMs. The SPI is a mainboard with cartridges: the 386 gives a Z80 its program and talks to it through two FIFOs, and
// the YMF271 plays samples out of two flash chips on the mainboard, which the first start with another cartridge fills from that one's ROMs, for
// minutes. The boards for a single game have ROMs instead, and later ones two MSM6295s, or a YMZ280B and only sprites, but of 256 colors.

#include "seibuspi.h"
#include "../cpu386.h"
#include "../ds2404.h"
#include "../eeprom.h"
#include "../simd.h"
#include "../tiles.h"
#include "../ymf271.h"
#include "../ymz280b.h"
#include "msm6295.h"
#include "spicipher.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 320, HEIGHT = 240, RAM = 0x40000, PROGRAM = 0x200000, SOUND = 0x40000, BANK = 0x8000, FLASH = 0x100000, ERASED = 0x10000, FIFO = 512,
	MAPS = 0x4000, COLORS = 0x2000, BODIES = 0x1000, PORTS_FROM = 0x400, PORTS_TO = 0x700,
	FM_HERTZ = 16934400, SOUND_HERTZ = 28636363 / 4, OKI_HERTZ = 28636363 / 20, VECTOR = 0x20, SOUND_VECTOR = 0xD7,
	MAP_PENS = 0x1000, TEXT_PENS = 0x1600, BODY_PENS = 0x1000, PRIORITY = 14, KEYS = 5,
};
#define FIRST_DAY INT64_C(788918400)     // of the clock: 1995-01-01, from 1970

enum {                                   // what a board has
	CARTRIDGE = 1,                       // the Z80's program from the 386, flash chips and both FIFOs
	RISE = 2,                            // the later sprite chips: their transfer is asked for elsewhere
	CLOCK = 4, EEPROM = 8, Z80 = 16, OKIS = 32,
	ALONE = 64,                          // sprites only, a YMZ280B, and every port elsewhere
};
static const struct Machine {
	const char* name;
	uint8_t has;
	uint32_t mainHertz, soundHertz, chipHertz;
	uint32_t hertz;                      // the board's ticks
	uint16_t line, lines;
} machines[] = {
	{ "spi", CARTRIDGE | CLOCK | Z80, 25000000, SOUND_HERTZ, FM_HERTZ, 28636363, 1792, 296 },
	{ "ejanhs", CARTRIDGE | CLOCK | Z80, 25000000, SOUND_HERTZ, FM_HERTZ, 28636363, 1792, 296 },
	{ "rdft2", CARTRIDGE | CLOCK | Z80 | RISE, 25000000, SOUND_HERTZ, FM_HERTZ, 28636363, 1792, 296 },
	{ "sxx2e", CLOCK | Z80, 25000000, SOUND_HERTZ, FM_HERTZ, 28636363, 1792, 296 },
	{ "sxx2f", EEPROM | Z80 | RISE, 25000000, SOUND_HERTZ, FM_HERTZ, 28636363, 1792, 296 },
	{ "sxx2g", EEPROM | Z80 | RISE, 28636363, 4951200, 16384000, 28636363, 1792, 296 },
	{ "sys386i", EEPROM | OKIS | RISE, 40000000, 0, OKI_HERTZ, 28636363, 1792, 296 },
	{ "sys386f", EEPROM | ALONE | RISE, 25000000, 0, 16384000, 23588864, 1600, 256 },  // 57.59 pictures a second
};

enum FlashMode { ARRAY, STATUS, IDENTITY, PROGRAMS, ERASES };
struct Flash {                           // Intel's E28F008SA, of 1 MiB
	int64_t ready;                       // when it is done erasing
	uint8_t mode, spare[7];
};
struct Fifo {                            // IDT's 7201
	uint16_t first, count;
	uint8_t data[FIFO];
};
static struct {
	struct Arc386 cpu;
	struct ArcZ80 z80;
	struct ArcClock clock, soundClock, chipClock;
	struct Fifo fifo[2];                 // to the Z80, and from it
	struct Flash flash[2];
	struct Ds2404 calendar;
	struct Msm6295 oki[2];
	int64_t okiAt;                       // how far the MSM6295s have run, in their clocks
	uint32_t length, from;               // of the next transfer: words less one, and its first byte
	uint32_t keys;                       // which rows of keys are read
	uint32_t program;                    // how much of its program the Z80 has got
	uint16_t regs[0x20];                 // the CRTC's
	uint8_t tileBanks, bank, coins, okiBank, late, spare[3];
	uint8_t ram[RAM], maps[MAPS], colors[2 * COLORS], bodies[2 * BODIES];
} board;
static uint8_t soundRam[SOUND];          // a cartridge board's Z80 has its program here, the others only their 8 KiB from 2000 on
static struct Ymf271 fm;
static struct Ymz280b pcm;
static struct Eeprom eeprom;
static struct {
	uint8_t clock[DS2404_RAM];
	uint8_t flash[2][FLASH];
} kept;

enum Layer { BACK, MID, FORE, LAYERS };
static struct {
	const struct Machine* machine;
	const uint32_t *inputs, *system, *others, *coin, *jumpers, *special, *key[KEYS];
	const uint8_t* program;
	const struct ArcMemory *speech, *sound, *samples[2];
	struct ArcTiles tiles, letters, sprites;
	uint16_t pens[0x1800], backPens[0x200], bodyPens[4][BODY_PENS], wide[COLORS];  // (the rear map has no clear dots at first)
	bool mixes[0x2000];                  // the colors that are mixed with what lies under them
	uint32_t fore;                       // which tiles the map in front has
	uint8_t flashFirst;
	bool encodes;                        // a mahjong board's keys come as numbers
	bool mono;
} hw;
static struct Arc386Bus bus;
static struct ArcZ80Bus soundBus;
static struct Ymf271Bus fmBus;
static struct Ymz280bRom pcmRom;
static struct ArcStream front, rear;
static int drawn;                        // how many lines of the picture are

static bool has(unsigned what) {
	return hw.machine->has & what;
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc386Now());
}

static int32_t microseconds(void) {
	return (int32_t) (nowTicks() * 1000000 / hw.machine->hertz);
}

static uint32_t frameTicks(void) {
	return (uint32_t) hw.machine->line * hw.machine->lines;
}

// --- The picture ---

static uint32_t hues[COLORS];
static uint16_t layers[LAYERS + 1][HEIGHT * WIDTH], bodies[HEIGHT * WIDTH];
static unsigned layer;

enum { DECRYPTION = 0x14, BANKS = 0x1A, OFF = 0x1C, SCROLLS = 0x20 };          // the CRTC's places
enum { OFF_BACK = 1, OFF_MID = 2, OFF_FORE = 4, OFF_TEXT = 8, OFF_BODIES = 16, BY_LINES = 0x8000, FORE_BANK = 0x0800 };

static uint16_t half(const uint8_t* at) {
	return (uint16_t) (at[0] | at[1] << 8);
}

static bool byLines(void) {
	return board.regs[BANKS / 2] & BY_LINES;
}

static unsigned placeOf(unsigned l) {            // where a transfer puts it: behind each map lies how far its lines are, if they move
	static const uint16_t places[LAYERS + 1] = { 0x0000, 0x2000, 0x1000, 0x3000 };
	return byLines() ? places[l] : places[l] / 2;
}

static struct ArcCell cellOf(unsigned column, unsigned row) {
	static const uint8_t colors[LAYERS] = { 0, 16, 8 };
	unsigned const cell = half(board.maps + placeOf(layer) + 2 * (column * 32 + row)), color = colors[layer] + (cell >> 13);
	uint32_t tile = (cell & 0x1FFF) | (board.tileBanks >> layer & 1u) << 14;
	if (layer == MID) {
		tile |= 0x2000;
	} else if (layer == FORE) {
		tile |= hw.fore | (board.regs[BANKS / 2] & FORE_BANK ? 0x2000 : 0);
	}
	return (struct ArcCell) { tile, layer == BACK ? hw.backPens + 64 * color : hw.pens + 64 * color, false, false };
}

static struct ArcCell letterOf(unsigned column, unsigned row) {
	unsigned const cell = half(board.maps + placeOf(LAYERS) + 2 * (row * 64 + column));
	return (struct ArcCell) { cell & 0xFFF, hw.pens + TEXT_PENS - MAP_PENS + 32 * (cell >> 12), false, false };
}

static void mapDraw(unsigned l, int top, int bottom) {
	static const uint16_t behind[LAYERS] = { 0x0800, 0x1800, 0x2800 };         // where the lines' places are
	struct ArcCanvas c = { .dots = layers[l], .width = WIDTH, .height = HEIGHT, .left = 0, .right = WIDTH };
	const uint16_t* const scroll = &board.regs[SCROLLS / 2 + 2 * l];
	for (int i = top * WIDTH; i < bottom * WIDTH; i++) {
		c.dots[i] = ARC_CLEAR;
	}
	layer = l;
	for (int y = top; y < bottom; y = c.bottom) {
		unsigned const line = byLines() ? half(board.maps + behind[l] + 2 * ((y + 19) & 511)) : 0;
		c.top = y, c.bottom = byLines() ? y + 1 : bottom;
		while (c.bottom < bottom && half(board.maps + behind[l] + 2 * ((c.bottom + 19) & 511)) == line) {
			c.bottom++;                                  // (most lines are where the one above them is)
		}
		arcMap(&c, &hw.tiles, 32, 32, (scroll[0] + line) & 511, scroll[1] & 511, false, false, cellOf);
	}
}

static unsigned bodiesDraw(int top, int bottom) {  // which priorities there are, a bit each
	unsigned const all = has(ALONE) ? BODIES : BODIES / 2, elements = hw.sprites.count;
	struct ArcCanvas c = { .dots = bodies, .width = WIDTH, .height = HEIGHT, .left = 0, .right = WIDTH, .top = top, .bottom = bottom };
	unsigned seen = 0;
	for (int i = top * WIDTH; i < bottom * WIDTH; i++) {
		c.dots[i] = ARC_CLEAR;
	}
	for (int i = (int) all - 4; i >= 0; i -= 4) {                              // the first one lies on top
		const uint8_t* const s = &board.bodies[2 * i];
		unsigned const how = half(s), across = half(s + 4), down = half(s + 6), wide = (how >> 8 & 7) + 1, high = (how >> 12 & 7) + 1;
		int const x = (int) (across & 0x1FF) - ((across & 0x180) == 0x180 ? 0x200 : 0), y = (int) (down & 0x1FF) - ((down & 0x180) == 0x180 ? 0x200 : 0);
		uint32_t tile = half(s + 2);
		if (!(tile % elements) || y >= bottom || y + 16 * (int) high <= top) {
			continue;
		}
		tile |= !has(ALONE) && elements > 0x10000 && across & 0x1000 ? 0x10000 : 0;
		const uint16_t* const pens = has(ALONE) ? hw.wide + 256 * (how & 31) : hw.bodyPens[how >> 6 & 3] + 64 * (how & 63);
		seen |= 1u << (how >> 6 & 3);
		for (unsigned column = 0; column < wide; column++) {
			for (unsigned row = 0; row < high; row++, tile++) {
				arcDraw(&c, &hw.sprites, tile, pens, how & 0x800, how & 0x8000, x + 16 * (int) (how & 0x800 ? wide - 1 - column : column),
					y + 16 * (int) (how & 0x8000 ? high - 1 - row : row));
			}
		}
	}
	return seen;
}

static inline uint32_t mixed(uint32_t under, uint32_t over) {
	uint32_t const even = ((over & 0xFF00FF) * 127 + (under & 0xFF00FF) * 129) >> 8, odd = ((over & 0xFF00) * 127 + (under & 0xFF00) * 129) >> 8;
	return (even & 0xFF00FF) | (odd & 0xFF00);
}

// The dots of a map, or of the sprites of one priority, over what is there already
static void lay(const uint16_t* dots, unsigned kind, int top, int bottom) {
	_Static_assert(WIDTH % 8 == 0, "eight at a time");
	for (int i = top * WIDTH; i < bottom * WIDTH; i += 8) {
		Dots const eight = dotsLoad(dots + i), here = (Dots) (eight >> PRIORITY == (uint16_t) kind) & (Dots) (eight != ARC_CLEAR);
		uint64_t any[2];
		memcpy(any, &here, sizeof(any));
		if (!(any[0] | any[1])) {
			continue;
		}
		for (int k = i; k < i + 8; k++) {
			unsigned const pen = dots[k] & ((1u << PRIORITY) - 1);
			if (dots[k] != ARC_CLEAR && dots[k] >> PRIORITY == kind) {
				arcPicture[k] = hw.mixes[pen & 0x1FFF] ? mixed(arcPicture[k], hues[pen & 0x1FFF]) : hues[pen & 0x1FFF];
			}
		}
	}
}

static void mapsDraw(int top, int bottom) {
	unsigned const off = board.regs[OFF / 2], seen = off & OFF_BODIES ? 0 : bodiesDraw(top, bottom);
	struct ArcCanvas text = { .dots = layers[LAYERS], .width = WIDTH, .height = HEIGHT, .left = 0, .right = WIDTH, .top = top, .bottom = bottom };
	for (int i = top * WIDTH; i < bottom * WIDTH; i++) {
		arcPicture[i] = 0;
	}
	for (unsigned l = 0; l < LAYERS; l++) {
		if (!(off >> l & 1)) {
			mapDraw(l, top, bottom);
		}
	}
	bool const fore = !(off & OFF_FORE);
	if (!(off & OFF_BACK)) {                     // of all its dots, also those that are clear
		for (int i = top * WIDTH; i < bottom * WIDTH; i++) {
			uint16_t* const pen = &layers[BACK][i];
			arcPicture[i] = hues[*pen & (COLORS - 1)];
			*pen = *pen % 64 == 63 ? ARC_CLEAR : *pen;               // (when it is laid over sprites, they are)
		}
	}
	for (unsigned kind = 0; kind < 4; kind++) {
		if (kind == (fore ? 2u : 1u) && !(off & OFF_MID)) {                             // the sprites of priority 1 are behind it with the map in front on
			lay(layers[MID], 0, top, bottom);
		}
		if (kind == 3 && fore) {
			lay(layers[FORE], 0, top, bottom);
		}
		if (seen >> kind & 1) {
			lay(bodies, kind, top, bottom);
		}
		if (!kind && seen & 1 && !(off & (OFF_BACK | OFF_FORE))) {              // and those of priority 0 behind the back one's
			lay(layers[BACK], 0, top, bottom);
		}
	}
	if (!(off & OFF_TEXT)) {
		for (int i = top * WIDTH; i < bottom * WIDTH; i++) {
			text.dots[i] = ARC_CLEAR;
		}
		arcMap(&text, &hw.letters, 64, 32, 0, 0, false, false, letterOf);
		lay(text.dots, 0, top, bottom);
	}
}

static void drawTo(int line) {
	line = line > HEIGHT ? HEIGHT : line;
	if (line <= drawn || arcPictureSkipped) {
		return;
	}
	if (has(ALONE)) {
		bodiesDraw(drawn, line);
		for (int i = drawn * WIDTH; i < line * WIDTH; i++) {
			arcPicture[i] = bodies[i] == ARC_CLEAR ? 0 : hues[bodies[i]];
		}
	} else {
		mapsDraw(drawn, line);
	}
	drawn = line;
}

// Before something changes that the picture is made of: what the screen has shown by now is drawn. (A frame begins with the blank)
static void changes(void) {
	if (!arcMameLike) {
		drawTo((int) (nowTicks() / hw.machine->line) - (hw.machine->lines - HEIGHT));
	}
}

static void huesSet(unsigned from, unsigned to) {
	for (unsigned i = from; i < to; i++) {
		unsigned const w = half(&board.colors[2 * i]), red = w & 31, green = w >> 5 & 31, blue = w >> 10 & 31;
		hues[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
}

// --- The transfers out of the 386's RAM ---

// Games also send what is there already, some of them again and again: then the picture stays as it is, and nothing has to be drawn before
static bool copy(uint8_t* to, uint32_t from, uint32_t length) {
	from %= RAM;
	uint32_t const before = RAM - from < length ? RAM - from : length;
	if (!memcmp(to, board.ram + from, before) && !memcmp(to + before, board.ram, length - before)) {
		return false;
	}
	changes();
	memcpy(to, board.ram + from, before);
	memcpy(to + before, board.ram, length - before);
	return true;
}

static void mapsTransfer(void) {
	static const uint16_t order[LAYERS] = { BACK, FORE, MID }, behind[LAYERS] = { 0x0800, 0x2800, 0x1800 };
	uint32_t from = board.from & ~3u;
	for (unsigned i = 0; i < LAYERS; i++, from += 0x800) {
		copy(board.maps + placeOf(order[i]), from, 0x800);
		if (byLines()) {
			from += 0x800;
			copy(board.maps + behind[i], from, 0x800);
		}
	}
	copy(board.maps + placeOf(LAYERS), from, 0x1000);
}

static void colorsTransfer(void) {
	uint32_t const room = has(ALONE) ? 0x4000 : 0x3000, length = (board.length + 1) * 2 & ~3u;
	if (copy(board.colors, board.from & ~3u, length < room ? length : room)) {
		huesSet(0, COLORS);
	}
}

static void bodiesTransfer(void) {
	copy(board.bodies, board.from & ~3u, has(ALONE) ? 0x2000 : 0x1000);
}

// --- The FIFOs and the flash ---

static void fifoWrite(struct Fifo* f, uint8_t data) {
	if (f->count < FIFO) {
		f->data[(f->first + f->count++) % FIFO] = data;
	}
}

static uint8_t fifoRead(struct Fifo* f) {
	if (!f->count) {
		return 0xFF;
	}
	uint8_t const data = f->data[f->first];
	f->first = (uint16_t) ((f->first + 1) % FIFO), f->count--;
	return data;
}

static int64_t soundNow;                         // in the board's ticks, while the YMF271 works at the flash chips

static uint8_t flashRead(uint32_t at) {
	unsigned const n = at / FLASH & 1;
	const struct Flash* const f = &board.flash[n];
	switch (f->mode) {
	case STATUS: return soundNow >= f->ready ? 0x80 : 0;
	case IDENTITY: return (at & 0xFF) == 0 ? 0x89 : (at & 0xFF) == 1 ? 0xA2 : 0;
	default: return kept.flash[n][at % FLASH];
	}
}

static void flashBusSet(void) {                  // the usual case without a call for each byte
	bool const plain = board.flash[0].mode == ARRAY && board.flash[1].mode == ARRAY;
	fmBus.read = has(CARTRIDGE) && !plain ? flashRead : NULL;
}

static void flashWrite(uint32_t at, uint8_t data) {
	unsigned const n = at / FLASH & 1;
	struct Flash* const f = &board.flash[n];
	switch (f->mode) {
	case PROGRAMS:
		kept.flash[n][at % FLASH] = data;
		f->ready = soundNow, f->mode = STATUS;
		break;
	case ERASES:
		if (data == 0xD0) {
			memset(kept.flash[n] + (at % FLASH & ~(ERASED - 1u)), 0xFF, ERASED);
			f->ready = soundNow + hw.machine->hertz, f->mode = STATUS;           // a second
		}
		break;
	default:
		f->mode = data == 0xFF || data == 0xF0 ? ARRAY : data == 0x90 ? IDENTITY : data == 0x40 || data == 0x10 ? PROGRAMS : data == 0x20 ? ERASES
			: data == 0x50 || data == 0x70 ? STATUS : f->mode;
		f->ready = data == 0x50 ? soundNow : f->ready;
		break;
	}
	flashBusSet();
}

// --- The Z80 and its YMF271 ---

static uint64_t soundTicks(void) {
	return arcTicks(&board.soundClock, arcZ80Now());
}

static void fmTo(uint64_t ticks) {
	soundNow = (int64_t) ticks;
	ymf271To(&fm, &fmBus, arcCycles(&board.chipClock, ticks), &front, hw.mono ? &rear : NULL);
}

static void fmPins(void) {
	int64_t const next = ymf271Next(&fm);
	board.z80.irq = ymf271Irq(&fm);
	board.z80.event = next == INT64_MAX ? next : arcCycles(&board.soundClock, arcTicks(&board.chipClock, next)) + 1;
}

static void soundEvent(int64_t now) {
	fmTo(arcTicks(&board.soundClock, now));
	fmPins();
	board.z80.event = board.z80.event <= now ? now + 1 : board.z80.event;
}

static void bankSet(void) {
	const uint8_t* const from = has(CARTRIDGE) ? soundRam : hw.sound->data;
	arcZ80Map(&soundBus, 0x8000, 0xFFFF, from + (size_t) (board.bank & 7) * BANK, NULL);
}

static uint8_t soundRead(uint16_t at) {
	if (at >= 0x6000 && at < 0x6010) {
		fmTo(soundTicks());
		uint8_t const data = ymf271Read(&fm, &fmBus, at & 15);
		fmPins();
		return data;
	}
	switch (at) {
	case 0x4008: return fifoRead(&board.fifo[0]);
	case 0x4009: return (uint8_t) ((has(CARTRIDGE) && board.fifo[1].count < FIFO) | (board.fifo[0].count != 0) << 1);
	case 0x400A: return has(CARTRIDGE) ? (uint8_t) *hw.jumpers : 0;
	case 0x4013: return (uint8_t) *hw.coin;
	default: return 0;
	}
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at >= 0x6000 && at < 0x6010) {
		fmTo(soundTicks());
		ymf271Write(&fm, &fmBus, at & 15, data);
		fmPins();
		return;
	}
	switch (at) {
	case 0x4004: board.coins = data ? 0xA0 | data : 0; break;                  // (and its counters)
	case 0x4008:
		if (has(CARTRIDGE)) {
			fifoWrite(&board.fifo[1], data);
		}
		break;
	case 0x401B: board.bank = data & 7, bankSet(); break;
	default: break;
	}
}

static uint8_t soundIn(uint16_t port) {
	(void) port;
	return 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void soundTo(uint64_t ticks) {
	if (has(Z80)) {
		arcZ80Run(&board.z80, &soundBus, arcCycles(&board.soundClock, ticks));
	}
}

// --- The boards without a Z80 ---

static inline uint8_t okiByte(const struct ArcMemory* m, uint32_t at) {
	at += m == hw.samples[1] ? board.okiBank * 0x40000u : 0;
	return at < m->size ? m->data[at] : 0;
}
#define MSM6295_NAME(x) spiOki##x
#define MSM6295_BUS const struct ArcMemory
#define MSM6295_ROM(m, s, a) okiByte((m), (a))
#include "msm6295.inc"

static void okisTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.chipClock, ticks);
	unsigned const each = spiOkiDivider(&board.oki[0]);
	for (; board.okiAt + each <= until; board.okiAt += each) {
		int32_t sum = 0;
		for (unsigned i = 0; i < 2; i++) {
			int32_t level = 0;
			spiOkiRun(hw.samples[i], &board.oki[i], &level, 1);
			sum += level;
		}
		arcStreamAdd(&front, sum, sum);
	}
}

static void pcmTo(uint64_t ticks) {
	ymz280bTo(&pcm, &pcmRom, arcCycles(&board.chipClock, ticks), &front);
}

// --- The 386's bus ---

static uint32_t ramGet(uint32_t at) {
	const uint8_t* const b = &board.ram[at % RAM];
	return b[0] | (uint32_t) b[1] << 8 | (uint32_t) b[2] << 16 | (uint32_t) b[3] << 24;
}

static void ramPut(uint32_t at, uint32_t data, uint32_t mask) {
	uint32_t const word = (ramGet(at) & ~mask) | (data & mask);
	for (unsigned i = 0; i < 4; i++) {
		board.ram[(at + i) % RAM] = (uint8_t) (word >> 8 * i);
	}
}

static uint32_t withEeprom(uint32_t port, uint32_t bit) {
	return has(EEPROM) ? (port & ~bit) | (eepromOut(&eeprom, microseconds()) ? bit : 0) : port;
}

static uint32_t inputs(void) {
	uint32_t numbers = 0;
	if (!hw.encodes) {
		return *hw.inputs;
	}
	for (unsigned i = 0; i < 4; i++) {           // each three bits: which of a row's keys is down
		static const uint8_t places[4] = { 0, 3, 8, 11 };
		for (unsigned key = 6; key--;) {
			if (!(*hw.key[i] >> key & 1)) {
				numbers = (numbers & ~(7u << places[i])) | (key + 2) << places[i];
			}
		}
	}
	return (*hw.inputs & ~0x3F3Fu) | (~numbers & 0x3F3F);
}

static uint32_t keysRead(void) {
	static const uint8_t rows[KEYS] = { 3, 4, 2, 0, 1 };
	uint32_t row = withEeprom(*hw.special, 0x4000);
	for (unsigned i = 0; i < KEYS; i++) {
		row &= board.keys >> i & 1 ? *hw.key[rows[i]] : UINT32_MAX;
	}
	return (row & ~31u) | (row & 1) << 4 | (row & 2) << 2 | (row & 4) | (row >> 2 & 2) | (row >> 4 & 1);
}

static uint32_t aloneRead(uint32_t at) {
	switch (at) {
	case 0x010: return (ramGet(at) & ~0xFFu) | 1;
	case 0x400: return *hw.system;
	case 0x600: case 0x604: pcmTo(nowTicks()); return ymz280bRead(&pcm, &pcmRom, at >> 2 & 1);
	case 0x60C: return keysRead();
	default: return ramGet(at);
	}
}

static uint32_t readOther(uint32_t at, uint32_t mask) {
	if (at >= 0x1000) {
		if (has(OKIS) && (at & ~4u) == 0x1200000) {
			okisTo(nowTicks());
			return spiOkiRead(&board.oki[at >> 2 & 1]);
		}
		return 0;
	}
	if (has(ALONE)) {
		return aloneRead(at);
	}
	switch (at) {
	case 0x418: return (uint32_t) board.regs[BANKS / 2] << 16;
	case 0x600: return (ramGet(at) & ~0xFFu) | 1;                              // it waits for this to be 1, and doesn't say why
	case 0x604: return inputs();
	case 0x608: return *hw.others;
	case 0x60C: return withEeprom(*hw.system, 0x40);
	case 0x680:
		if (!has(Z80) || !(mask & 0xFF)) {
			return 0;
		}
		soundTo(nowTicks());
		if (!has(CARTRIDGE)) {
			uint8_t const coins = board.coins;
			board.coins = 0;
			return coins;
		}
		return fifoRead(&board.fifo[1]);
	case 0x684:
		if (!has(Z80)) {
			return 0;
		}
		soundTo(nowTicks());
		return (board.fifo[0].count < FIFO) | (has(CARTRIDGE) && board.fifo[1].count != 0) << 1;
	case 0x6DC: return has(CLOCK) ? ds2404Read(&board.calendar, kept.clock) : 0;
	default:
		arc386OnlyMemory();
		return at >= PORTS_FROM && at < PORTS_FROM + 0x40 ? 0 : ramGet(at);
	}
}

static void crtcWrite(unsigned at, uint16_t data, uint16_t mask) {
	uint16_t* const to = &board.regs[at / 2 & 0x1F];
	uint16_t const word = (uint16_t) ((*to & ~mask) | (data & mask));
	if (word != *to) {
		changes();
		*to = word;
	}
}

static void eepromLines(uint8_t data) {
	eepromSet(&eeprom, data & 0x20, data & 0x40, data & 0x80, microseconds());
}

static void aloneWrite(uint32_t at, uint32_t data, uint32_t mask) {
	switch (at) {
	case 0x400: board.keys = data; break;
	case 0x404:
		if (mask & 0xFF) {
			eepromLines((uint8_t) data);
		}
		break;
	case 0x408: case 0x40C:
		if (mask & 0xFF) {
			pcmTo(nowTicks());
			ymz280bWrite(&pcm, &pcmRom, at >> 2 & 1, (uint8_t) data);
		}
		break;
	default: ramPut(at, data, mask); break;
	}
}

static void toSound(uint32_t at, uint32_t data, uint32_t mask) {
	bool const low = mask & 0xFF;
	if (at == 0x68C && mask & 0xFF0000 && has(CARTRIDGE | RISE)) {             // the maps' tiles, and the EEPROM
		uint8_t const banks = data >> 16 & 7;
		if (banks != board.tileBanks) {
			changes();
			board.tileBanks = banks;
		}
		if (has(EEPROM)) {
			eepromLines((uint8_t) (data >> 16));
		}
	}
	if (at == 0x68C && mask & 0xFF000000 && has(OKIS)) {
		okisTo(nowTicks());
		board.okiBank = data >> 26 & 1;
	}
	if (!has(Z80) || !low) {
		return;
	}
	soundTo(nowTicks());
	if (at == 0x680) {
		fifoWrite(&board.fifo[0], (uint8_t) data);
	} else if (at == 0x688 && has(CARTRIDGE) && board.program < SOUND) {
		soundRam[board.program++] = (uint8_t) data;
	} else if (at == 0x68C && has(CARTRIDGE)) {
		bool const held = !(data & 1);
		board.program = 0;
		if (held && !board.z80.held) {
			arcZ80Reset(&board.z80);
			fmPins();
		}
		board.z80.held = held;
	}
}

static bool keyAt(uint32_t at) {                 // where the sprite chip is told by which key its ROMs are written
	return has(RISE) ? at == 0x54C : at == 0x524 || at == 0x528 || at == 0x530 || at == 0x534 || at == 0x53C;
}

static void writeOther(uint32_t at, uint32_t data, uint32_t mask) {
	if (at >= 0x1000) {
		if (has(OKIS) && (at & ~4u) == 0x1200000 && mask & 0xFF) {
			okisTo(nowTicks());
			spiOkiWrite(hw.samples[at >> 2 & 1], &board.oki[at >> 2 & 1], (uint8_t) data);
		}
		return;
	} else if (at < PORTS_FROM || at >= PORTS_TO) {
		ramPut(at, data, mask);
		return;
	}
	switch (at) {
	case 0x484: colorsTransfer(); return;
	case 0x490: board.length = (board.length & ~mask) | (data & mask); return;
	case 0x494: board.from = (board.from & ~mask) | (data & mask); return;
	case 0x50C: case 0x560:
		if (has(RISE) == (at == 0x560)) {
			if (mask >> 16) {
				bodiesTransfer();
			}
			mask &= 0xFFFF;
		}
		break;
	default: break;
	}
	if (at >= 0x500 && at < 0x580) {             // the sprite chip's: MAME keeps what goes to most of them in the RAM below
		if (!keyAt(at)) {
			ramPut(at, data, mask);
		}
		return;
	}
	if (has(ALONE)) {
		aloneWrite(at, data, mask);
	} else if (at < PORTS_FROM + 0x40) {
		crtcWrite(at & 0x3F, (uint16_t) data, (uint16_t) mask), crtcWrite((at & 0x3F) + 2, (uint16_t) (data >> 16), (uint16_t) (mask >> 16));
	} else if (at == 0x480) {
		mapsTransfer();
	} else if (at >= 0x680 && at < 0x690) {
		toSound(at, data, mask);
	} else if (at >= 0x6D0 && at < 0x6E0 && has(CLOCK) && mask & 0xFF) {
		switch (at) {
		case 0x6D0: ds2404Reset(&board.calendar); break;
		case 0x6D4: ds2404Write(&board.calendar, kept.clock, (uint8_t) data); break;
		case 0x6D8: ds2404Clock(&board.calendar); break;
		default: break;
		}
	} else {
		ramPut(at, data, mask);
	}
}

static uint8_t taken(void) {
	board.cpu.irq = 0;
	return VECTOR;
}

// --- Loading ---

static void clocksSet(void) {
	const struct Machine* const m = hw.machine;
	board.clock.hertz = (uint64_t) m->mainHertz * arcCpuPercent / 100, board.soundClock.hertz = m->soundHertz, board.chipClock.hertz = m->chipHertz;
	board.clock.base = board.soundClock.base = board.chipClock.base = m->hertz;
	board.clock.rest %= m->hertz, board.soundClock.rest %= m->hertz, board.chipClock.rest %= m->hertz;
}

static void stateLoaded(void) {
	clocksSet();
	board.late &= 1, board.bank &= 7, board.tileBanks &= 7, board.okiBank &= 1;
	board.program = board.program > SOUND ? SOUND : board.program;
	for (unsigned i = 0; i < 2; i++) {
		struct Flash* const f = &board.flash[i];
		f->mode = f->mode > ERASES ? ARRAY : f->mode, f->ready = f->ready < 0 || f->ready > (int64_t) hw.machine->hertz * 2 ? 0 : f->ready;
		board.fifo[i].first %= FIFO, board.fifo[i].count = board.fifo[i].count > FIFO ? FIFO : board.fifo[i].count;
		spiOkiLoaded(&board.oki[i]);
	}
	board.okiAt = board.okiAt < -200 || board.okiAt > 0 ? 0 : board.okiAt;
	ds2404Loaded(&board.calendar), eepromLoaded(&eeprom);
	ymf271Loaded(&fm), ymz280bLoaded(&pcm);
	arc386Loaded(&board.cpu), arcZ80Loaded(&board.z80);
	flashBusSet();
	if (has(Z80)) {
		bankSet();
	}
	huesSet(0, COLORS);
	arcStreamLoaded(&front), arcStreamLoaded(&rear);
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.letters), arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(struct ArcTiles* to, struct ArcMemory* from, enum SpiChip chip, bool letters) {
	unsigned const size = letters ? 8 : 16;
	struct ArcLayout l = { .width = (uint8_t) size, .height = (uint8_t) size, .planes = letters ? 5 : 6, .step = size * size * 6 };
	if (!from) {
		return false;
	}
	for (unsigned i = 0; i < l.planes; i++) {
		l.plane[i] = 4 * (i + letters);
	}
	for (unsigned i = 0; i < size; i++) {
		l.x[i] = (i >> 2) * 24 + 3 - (i & 3), l.y[i] = i * size * 6;
	}
	l.count = from->size / (l.step / 8);
	spiTilesDecrypt(from, chip, letters);
	return arcTilesLoad(to, from, &l);
}

static bool spritesLoad(struct ArcMemory* from, enum SpiChip chip) {
	unsigned const parts = has(ALONE) ? 4 : 3;
	struct ArcLayout l = { .width = 16, .height = 16, .planes = (uint8_t) (2 * parts), .step = 16 * 32 };
	if (!from) {
		return false;
	}
	for (unsigned i = 0; i < l.planes; i++) {
		l.plane[i] = (i >> 1) * (from->size / parts) * 8 + (i & 1) * 8;
	}
	for (unsigned i = 0; i < 16; i++) {          // the later chips have a tile's left half first and then its right one
		l.x[i] = chip == SPI_SEI252 ? (i >> 3) * 16 + 7 - (i & 7) : (i >> 3) * 256 + 7 - (i & 7);
		l.y[i] = i * (chip == SPI_SEI252 ? 32 : 16);
	}
	l.count = from->size / parts / 64;
	if (!has(ALONE)) {
		spiBodiesDecrypt(from, chip);
	}
	return arcTilesLoad(&hw.sprites, from, &l);
}

static void pensSet(void) {
	// By which rule the board mixes colors isn't known: these are MAME's lists of those that look so
	static const struct { uint16_t first, count; } looks[] = {
		{ 0x0730, 16 }, { 0x0780, 32 }, { 0x0FC0, 64 }, { 0x1360, 32 }, { 0x13B0, 16 }, { 0x13F0, 16 }, { 0x15B0, 16 }, { 0x15F0, 16 }, { 0x1770, 16 }, { 0x17F0, 16 },
	};
	for (unsigned i = 0; i < 0x800; i++) {
		unsigned const last = i < TEXT_PENS - MAP_PENS ? 63 : 31;
		hw.pens[i] = (i & last) == last ? ARC_CLEAR : (uint16_t) (MAP_PENS + i);
	}
	for (unsigned i = 0; i < sizeof(hw.backPens) / 2; i++) {
		hw.backPens[i] = (uint16_t) (MAP_PENS + i);
	}
	for (unsigned i = 0; i < 4 * BODY_PENS; i++) {
		hw.bodyPens[i / BODY_PENS][i % BODY_PENS] = i % 64 == 63 ? ARC_CLEAR : (uint16_t) (i % BODY_PENS | i / BODY_PENS << PRIORITY);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		hw.wide[i] = i % 256 == 255 ? ARC_CLEAR : (uint16_t) i;
	}
	for (unsigned i = 0; i < sizeof(looks) / sizeof(looks[0]) && !hw.encodes && !has(ALONE); i++) {
		memset(&hw.mixes[looks[i].first], 1, looks[i].count);
	}
}

static void portsFind(void) {
	hw.inputs = arcPort("INPUTS"), hw.system = arcPort("SYSTEM"), hw.others = arcPort("EXCH"), hw.coin = arcPort("COIN"), hw.jumpers = arcPort("JUMPERS");
	hw.special = arcPort("SPECIAL");
	for (unsigned i = 0; i < KEYS; i++) {
		char tag[8];
		snprintf(tag, sizeof(tag), "KEY%u", i);
		hw.key[i] = arcPort(tag);
	}
}

static void busesSet(void) {
	memset(&bus, 0, sizeof(bus)), memset(&soundBus, 0, sizeof(soundBus)), memset(&fmBus, 0, sizeof(fmBus)), memset(&pcmRom, 0, sizeof(pcmRom));
	bus.mask = 0x1FFFFFF, bus.readOther = readOther, bus.writeOther = writeOther, bus.vector = taken;
	arc386Map(&bus, 0x001000, RAM - 1, board.ram + 0x1000, board.ram + 0x1000);
	arc386Map(&bus, 0x200000, 0x3FFFFF, hw.program, NULL);
	arc386Map(&bus, 0x1E00000, 0x1FFFFFF, hw.program, NULL);                   // (its top, where a reset begins)
	if (has(CARTRIDGE)) {
		arc386Map(&bus, 0xA00000, 0xA00000 + hw.speech->size - 1, hw.speech->data, NULL);
		fmBus.data = kept.flash[0], fmBus.size = 2 * FLASH, fmBus.write = flashWrite, fmBus.open = 0x600000;
	} else if (has(Z80)) {
		fmBus.data = hw.samples[0]->data, fmBus.size = hw.samples[0]->size;
	} else if (has(ALONE)) {
		pcmRom.data = hw.samples[0]->data, pcmRom.size = hw.samples[0]->size;
	}
	if (has(Z80)) {
		soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.event = soundEvent;
		arcZ80Map(&soundBus, 0x0000, 0x1FFF, has(CARTRIDGE) ? soundRam : hw.sound->data, NULL);
		arcZ80Map(&soundBus, 0x2000, 0x3FFF, soundRam + 0x2000, soundRam + 0x2000);
	}
}

static bool load(char* problem, size_t size) {
	const char* const name = arcGame.set->machine;
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(name, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", name);
		return false;
	}
	bool const later = strstr(arcGame.set->init, "rfjet");
	enum SpiChip const chip = !has(RISE) ? SPI_SEI252 : later ? SPI_RISE11 : SPI_RISE10;
	const struct ArcMemory* const program = arcMemory("maincpu");
	hw.encodes = !strcmp(name, "ejanhs"), hw.mono = !has(CARTRIDGE);
	hw.sound = has(Z80) ? arcMemory("audiocpu") : NULL, hw.speech = has(CARTRIDGE) ? arcMemory("sound01") : NULL;
	hw.samples[0] = has(OKIS) ? arcMemory("oki1") : has(ALONE) ? arcMemory("ymz") : has(CARTRIDGE) ? NULL : arcMemory("ymf");
	hw.samples[1] = has(OKIS) ? arcMemory("oki2") : NULL;
	bool good = program && program->size >= PROGRAM && (!has(Z80) || (hw.sound && hw.sound->size >= SOUND)) && (!has(CARTRIDGE) || hw.speech);
	good = good && (has(CARTRIDGE) || hw.samples[0]) && (!has(OKIS) || hw.samples[1]) && spritesLoad((struct ArcMemory*) arcMemory("sprites"), chip);
	if (good && !has(ALONE)) {
		struct ArcMemory* const tiles = (struct ArcMemory*) arcMemory("tiles");
		good = tilesLoad(&hw.tiles, tiles, chip, false) && tilesLoad(&hw.letters, (struct ArcMemory*) arcMemory("chars"), chip, true);
		hw.fore = !tiles || tiles->size <= 0x300000 ? 0x2000 : tiles->size <= 0x600000 ? 0x4000 : 0x8000;
	}
	if (!good) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	hw.program = program->data;
	portsFind();
	pensSet();
	busesSet();
	memset(&kept, 0, sizeof(kept)), memset(kept.flash, 0xFF, sizeof(kept.flash)), memset(eeprom.data, 0xFF, sizeof(eeprom.data));
	const struct ArcMemory *const flash = arcMemory("soundflash1"), *const first = arcMemory("eeprom");
	if (flash) {
		memcpy(kept.flash[0], flash->data, flash->size < FLASH ? flash->size : FLASH);
	}
	hw.flashFirst = kept.flash[0][0];
	if (first && first->size == sizeof(eeprom.data)) {
		memcpy(eeprom.data, first->data, sizeof(eeprom.data));
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = (double) hw.machine->hertz / frameTicks();
	arcOutput.soundRate = (double) hw.machine->chipHertz / (has(Z80) ? (double) YMF271_SAMPLE : has(ALONE) ? (double) YMZ280B_SAMPLE : 132.0 / 4);
	arcKept = has(CARTRIDGE) ? (struct ArcKept) { (uint8_t*) &kept, sizeof(kept) } : has(CLOCK) ? (struct ArcKept) { kept.clock, sizeof(kept.clock) }
		: (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
	arcWork = (struct ArcWork) { board.ram, sizeof(board.ram), 0 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.colors, 0x3000, 0 };
	arcWatched[2] = (struct ArcWork) { board.bodies, 0x1000, 0 };
	arcWatched[3] = (struct ArcWork) { board.maps, sizeof(board.maps), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(has(CARTRIDGE) ? soundRam : soundRam + 0x2000, has(CARTRIDGE) ? sizeof(soundRam) : 0x2000, NULL);
	arcStatePart(&fm, sizeof(fm), NULL);
	arcStatePart(&pcm, sizeof(pcm), NULL);
	arcStatePart(&eeprom, sizeof(eeprom), NULL);
	arcStreamPart(&front), arcStreamPart(&rear);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board)), memset(soundRam, 0, sizeof(soundRam));
	board.late = arcMameLike;                    // (MAME's screens start at a blank that nobody is told of)
	kept.flash[0][0] = has(CARTRIDGE) ? hw.flashFirst : kept.flash[0][0];      // or a flash with another country's byte would never start again
	clocksSet();
	int64_t const now = arcTime();
	ds2404Power(&board.calendar, now > FIRST_DAY ? (uint32_t) (now - FIRST_DAY) : 0);  // (a device without a clock of its own may be in 1970)
	eepromPower(&eeprom, EEPROM_WORDS);
	arc386Power(&board.cpu);
	arcZ80Power(&board.z80);
	board.z80.vector = SOUND_VECTOR, board.z80.held = has(CARTRIDGE);
	ymf271Power(&fm), ymz280bPower(&pcm);
	for (unsigned i = 0; i < 2; i++) {
		spiOkiPower(&board.oki[i], true);
	}
	flashBusSet();
	if (has(Z80)) {
		bankSet();
		fmPins();
	}
	double const out = arcOutput.soundRate;
	arcStreamSet(&front, has(OKIS) ? out / 4 : out, out, has(OKIS) ? 0.5 * 16 : has(ALONE) ? YMZ280B_GAIN : 0.25);
	arcStreamSet(&rear, out, out, 0.25);
	huesSet(0, COLORS);
}

// --- Running ---

static void soundFinish(uint32_t length) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	if (has(Z80)) {
		fmTo(length);
	} else if (has(ALONE)) {
		pcmTo(length);
	} else {
		okisTo(length);
	}
	unsigned const n = (front.count - 1) * (has(OKIS) ? 4 : 1);
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&front, sums, n);
	if (has(Z80) && hw.mono) {
		arcStreamMix(&rear, sums, n);
	}
	for (unsigned i = 0; i < n && hw.mono && !has(OKIS); i++) {                // one amplifier has them all
		sums[2 * i] = sums[2 * i + 1] = sums[2 * i] + sums[2 * i + 1];
	}
	arcSoundFinish(sums, n);
}

// From one blank's start to the next one's
static void frame(void) {
	uint32_t const length = frameTicks();
	clocksSet();
	drawn = 0;
	board.cpu.irq |= !board.late;
	board.late = 0;
	arc386Run(&board.cpu, &bus, arcCycles(&board.clock, length));
	soundTo(length);
	drawTo(HEIGHT);
	soundFinish(length);
	arc386Frame(&board.cpu, arcClockFrame(&board.clock, length));
	arcZ80Frame(&board.z80, arcClockFrame(&board.soundClock, length));
	int64_t const passed = arcClockFrame(&board.chipClock, length);
	if (has(Z80)) {
		ymf271Frame(&fm, passed);
	} else if (has(ALONE)) {
		ymz280bFrame(&pcm, passed);
	} else {
		board.okiAt -= passed;
	}
	for (unsigned i = 0; i < 2; i++) {
		board.flash[i].ready = board.flash[i].ready > length ? board.flash[i].ready - length : 0;
	}
	if (has(CLOCK)) {
		ds2404Frame(&board.calendar, length, hw.machine->hertz);
	}
	eepromFrame(&eeprom, (int32_t) ((uint64_t) length * 1000000 / hw.machine->hertz));
}

static void mode(void) {
}

const struct ArcBoard seibuspiBoard = { "Seibu's 386 boards", load, unload, power, frame, mode };
