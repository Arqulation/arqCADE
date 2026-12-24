/* Copyright (c) Farfetch'd, David Haywood, Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tecmo/tecmosys.cpp, tecmosys_v.cpp and tecmosys_m.cpp (BSD-3-Clause). */

// Tecmo's board of 1995: a 68000, letters, three maps, sprites of any size that can be made larger and smaller, and colors that mix with each other.
// A Z80 plays a YMF262, a YMZ280B and an MSM6295. Nobody has read the program of the microcontroller that guards it, but what it answers is known.

#include "tecmosys.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "../eeprom.h"
#include "../tiles.h"
#include "../ymf262.h"
#include "../ymz280b.h"
#include "msm6295.h"

struct Samples {
	const uint8_t* rom;
	uint32_t size, bank[2];
};
static inline uint8_t okiByte(const struct Samples* m, uint32_t at) {
	uint32_t const place = m->bank[at >> 17 & 1] + (at & 0x1FFFF);
	return place < m->size ? m->rom[place] : 0;
}
#define MSM6295_NAME(x) tecmoOki##x
#define MSM6295_BUS const struct Samples
#define MSM6295_ROM(m, s, a) okiByte((m), (a))
#include "msm6295.inc"

enum {
	HERTZ = 16000000, SOUND_HERTZ = HERTZ / 2, OPL_HERTZ = 14318181, OKI_HERTZ = HERTZ / 8, VOICE_HERTZ = 16934400,
	LINE = 1024, LINES = 272, TICKS = LINE * LINES, MAME_TICKS = 278523, MAME_BLANK = 48000, SCAN = 512,  // (the last: lines that MAME counts in a frame)
	WIDTH = 320, HEIGHT = 240, SIDE = 512, LAYERS = 4, PENS = 16, GROUPS = 64,
	RAM_WORDS = 0x8000, MAP_WORDS = 0x2000, LINE_WORDS = 0x200, OBJECT_WORDS = 0x8000, LIST_WORDS = 0x2000, HUE_WORDS = 0x4000, MAP_HUES = 0x800,
	GROUND = 0x3F00, MIXES = 0x8000, BANK = 0x4000, OKI_BANK = 0x20000,
};
enum Port { P1, P2, PORTS };
enum { ASKS_CHIP = 1, PATIENCE = 400 };  // (the watchdog's is MAME's guess)

static struct {
	struct Arc68k cpu;
	struct ArcZ80 sound;
	struct ArcClock clock, soundClock, oplClock, okiClock, voiceClock;
	struct Ymf262 opl;
	struct Ymz280b voice;
	struct Msm6295 oki;
	int64_t okiAt;
	uint16_t ram[RAM_WORDS], maps[LAYERS][MAP_WORDS], lines[3][0x800], objects[OBJECT_WORDS], hues[HUE_WORDS], mapHues[MAP_HUES];
	uint16_t shown[LIST_WORDS], shownX, shownY;  // the sprites, a picture late
	uint16_t registers[24], scroll[LAYERS][3];
	uint8_t soundRam[0x1800];
	uint8_t latch, pending, quiet, soundBank, okiBanks;
	uint8_t guard, guardAt, guardValue;          // what the microcontroller does, how far it is, and its answer
	uint8_t late, spare;
	uint16_t unwatched;                          // blanks since the program last wrote to the watchdog
	uint8_t spare2[4];
} board;
static struct Eeprom eeprom;

struct Answers {  // of that microcontroller: a password, a piece of program, and the sums of some of the ROMs' ranges
	const char* init;
	const char* password;
	uint8_t length;              // with the 0 at its end
	uint8_t code[8], sums[4];
};
static const struct Answers known[] = {
	{ "deroon", "LUNA", 5, { 2, 0x4E, 0x75, 0 }, { 0xA6, 0x29, 0x4B, 0x3F } },
	{ "tkdensho", "AGEPROTECT START", 17, { 6, 0x4E, 0xF9, 0x00, 0x00, 0x22, 0xC4, 0 }, { 0xBF, 0xFA, 0xDA, 0xDA } },
	{ "tkdensha", "AGEPROTECT START", 17, { 6, 0x4E, 0xF9, 0x00, 0x00, 0x22, 0xC4, 0 }, { 0xBF, 0xFA, 0x21, 0x5D } },
};
static struct {
	const uint32_t* port[PORTS];
	const struct Answers* answers;
	const uint8_t* dots;                         // the sprites'
	const uint8_t* soundProgram;
	uint32_t dotMask, ticks, blank;
	struct ArcTiles tiles[LAYERS];
	struct Ymz280bRom voiceRom;
} hw;
static struct Samples samples;
static struct Arc68kBus bus;
static struct ArcZ80Bus soundBus;
static struct ArcStream opl, voice, oki;
static uint16_t dots[SIDE * SIDE], spriteDots[HEIGHT * WIDTH], pens[LAYERS][GROUPS][PENS];
enum { LEVEL_AT = 14, MAP_HUE = 0x7FF, HUE = 0x3FFF };  // in both kinds of dots

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}
static uint64_t soundTicks(void) {
	return arcTicks(&board.soundClock, arcZ80Now());
}
static int32_t microseconds(uint64_t ticks) {
	return (int32_t) (ticks * 1000000 / HERTZ);
}

// --- The picture ---

static struct ArcCell mapCell(unsigned column, unsigned row, unsigned layer) {
	const uint16_t* const word = &board.maps[layer][2 * (row * (layer ? 32 : 64) + column)];
	return (struct ArcCell) { word[1], pens[layer][word[0] & 0x3F], word[0] & 0x40, word[0] & 0x80 };
}
static struct ArcCell cell0(unsigned column, unsigned row) {
	return mapCell(column, row, 0);
}
static struct ArcCell cell1(unsigned column, unsigned row) {
	return mapCell(column, row, 1);
}
static struct ArcCell cell2(unsigned column, unsigned row) {
	return mapCell(column, row, 2);
}
static struct ArcCell cell3(unsigned column, unsigned row) {
	return mapCell(column, row, 3);
}

// 16 bytes each; a later one is over an earlier one. Sizes are the way on the screen for each of its dots, in 256ths: larger than one leaves holes.
static void spriteDraw(const uint16_t* s) {
	enum { OFF = 0x8000, ONE = 0x100 };
	if (s[4] & OFF) {
		return;
	}
	int x = (s[0] + 386 - board.shownX) & 0x3FF, y = (s[1] + 1 - board.shownY) & 0x1FF;
	x -= x & 0x200 ? 0x400 : 0, y -= y & 0x100 ? 0x200 : 0;
	uint32_t const from = (s[5] | (s[4] & 15u) << 16) << 8;
	bool const flipX = s[4] & 0x40, flipY = s[4] & 0x80;
	int const stepX = s[2] & 0xFFF, stepY = s[3] & 0xFFF, height = (s[6] & 0xFF) * 16, width = (s[6] >> 8) * 16;
	uint16_t const look = (uint16_t) ((s[4] & 0x3F00) | (s[4] & 0x30) << 10);
	if (!stepX || !stepY) {
		return;
	}
	for (int row = 0, down = y * ONE; row < height && down < HEIGHT * ONE; row++, down += stepY) {
		if (down < 0) {
			continue;
		}
		uint32_t const line = from + (uint32_t) ((flipY ? height - 1 - row : row) * width);
		uint16_t* const to = spriteDots + (down >> 8) * WIDTH;
		for (int column = 0, across = x * ONE; column < width && across < WIDTH * ONE; column++, across += stepX) {
			uint8_t const dot = across < 0 ? 0 : hw.dots[(line + (uint32_t) (flipX ? width - 1 - column : column)) & hw.dotMask];
			if (dot) {
				to[across >> 8] = look | dot;
			}
		}
	}
}

static uint32_t hueOf(uint16_t v) {
	uint32_t const green = v >> 10 & 31, red = v >> 5 & 31, blue = v & 31;
	return (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
}

static uint32_t mixed(uint32_t a, uint32_t b) {  // half of each, by its red, green and blue
	return (a & b) + ((a ^ b) >> 1 & 0x7F7F7F);
}

static void show(void) {
	static struct ArcCell (*const cells[LAYERS])(unsigned, unsigned) = { cell0, cell1, cell2, cell3 };
	static const uint8_t order[LAYERS] = { 1, 2, 3, 0 }, right[LAYERS] = { 0, 104, 106, 106 }, below[LAYERS] = { 0, 16, 17, 17 };
	static uint32_t hues[HUE_WORDS], mapHues[MAP_HUES];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	for (unsigned i = 0; i < LAYERS; i++) {
		unsigned const n = order[i];
		const uint16_t* const at = board.scroll[n];
		unsigned const x = n ? at[0] + right[n] : 0, y = n ? at[1] + below[n] : 0;
		arcMap(&canvas, &hw.tiles[n], n ? 32 : 64, n ? 32 : 64, x % SIDE, y % SIDE, at[2] & 1, at[2] & 2, cells[n]);
	}
	for (unsigned i = 0; i < HUE_WORDS; i++) {
		hues[i] = hueOf(board.hues[i]);
	}
	for (unsigned i = 0; i < MAP_HUES; i++) {
		mapHues[i] = hueOf(board.mapHues[i]);
	}
	memset(spriteDots, 0, sizeof(spriteDots));
	for (unsigned i = 0; i < LIST_WORDS; i += 8) {
		spriteDraw(board.shown + i);
	}
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		uint16_t const map = dots[i], sprite = spriteDots[i];
		uint32_t const under = mapHues[map & MAP_HUE], over = hues[sprite & HUE];
		if (!(sprite & 0xFF)) {
			arcPicture[i] = map & 15 ? under : hues[GROUND];
		} else if (!(map & 15)) {
			arcPicture[i] = over;
		} else if (board.mapHues[map & MAP_HUE] & board.hues[sprite & HUE] & MIXES) {
			arcPicture[i] = mixed(under, over);
		} else {
			arcPicture[i] = sprite >> LEVEL_AT >= map >> LEVEL_AT ? over : under;
		}
	}
	memcpy(board.shown, board.objects + (board.registers[4] & 3) * LIST_WORDS, sizeof(board.shown));
	board.shownX = board.registers[0], board.shownY = board.registers[1];
}

// --- The sound ---

static void oplTo(uint64_t ticks) {
	int64_t const clock = arcCycles(&board.oplClock, ticks);
	for (; board.opl.at + board.opl.each <= clock; board.opl.at += board.opl.each) {
		int32_t out[4];
		ymf262Clock(&board.opl);
		ymf262Output(&board.opl, out);
		arcStreamAdd(&opl, out[0] + out[2], out[1] + out[3]);
	}
	ymf262Timers(&board.opl, clock);
}

static void voiceTo(uint64_t ticks) {
	ymz280bTo(&board.voice, &hw.voiceRom, arcCycles(&board.voiceClock, ticks), &voice);
}

static void okiTo(uint64_t ticks) {
	static int32_t out[256];
	int64_t const clock = arcCycles(&board.okiClock, ticks), each = tecmoOkiDivider(&board.oki);
	while (clock - board.okiAt >= each) {
		int64_t const due = (clock - board.okiAt) / each;
		unsigned const n = due < 256 ? (unsigned) due : 256;
		if (!tecmoOkiRun(&samples, &board.oki, out, n)) {
			memset(out, 0, n * sizeof(out[0]));
		}
		for (unsigned i = 0; i < n; i++) {
			arcStreamAdd(&oki, out[i], out[i]);
		}
		board.okiAt += n * each;
	}
}

static void askSet(void) {
	int64_t const next = ymf262Next(&board.opl);
	board.sound.irq = ymf262Irq(&board.opl) ? ASKS_CHIP : 0;
	board.sound.event = next == INT64_MAX ? next : (int64_t) (((uint64_t) next * SOUND_HERTZ + OPL_HERTZ - 1) / OPL_HERTZ) + 1;
}

static void soundEvent(int64_t now) {
	ymf262Timers(&board.opl, arcCycles(&board.oplClock, arcTicks(&board.soundClock, now)));
	askSet();
	board.sound.event = board.sound.event <= now ? now + 1 : board.sound.event;
}

static void soundBankSet(uint8_t data) {
	board.soundBank = data & 15;
	arcZ80Map(&soundBus, 0x8000, 0xBFFF, hw.soundProgram + board.soundBank * BANK, NULL);
}

static void okiBanksSet(uint8_t data) {
	board.okiBanks = data;
	samples.bank[0] = (data & 3) * OKI_BANK, samples.bank[1] = (data >> 4 & 3) * OKI_BANK;
}

static uint8_t soundIn(uint16_t port) {
	uint64_t const now = soundTicks();
	switch (port & 0xFF) {
	case 0x00:
		ymf262Timers(&board.opl, arcCycles(&board.oplClock, now));
		return ymf262Status(&board.opl);
	case 0x10: okiTo(now); return tecmoOkiRead(&board.oki);
	case 0x40: board.pending = 0; return board.latch;
	case 0x60: case 0x61: voiceTo(now); return ymz280bRead(&board.voice, &hw.voiceRom, port & 1);
	default: return 0;
	}
}

static void soundOut(uint16_t port, uint8_t data) {
	uint64_t const now = soundTicks();
	switch (port & 0xFF) {
	case 0x00: case 0x02: ymf262Address(&board.opl, data | (port & 2u) << 7); break;
	case 0x01: case 0x03:
		oplTo(now);
		ymf262Write(&board.opl, data, arcCycles(&board.oplClock, now));
		askSet();
		break;
	case 0x10: okiTo(now); tecmoOkiWrite(&samples, &board.oki, data); break;
	case 0x20: okiTo(now); okiBanksSet(data); break;
	case 0x30: soundBankSet(data); break;
	case 0x50:
		board.sound.nmi |= board.quiet && !data && board.pending;
		board.quiet = data != 0;
		break;
	case 0x60: case 0x61: voiceTo(now); ymz280bWrite(&board.voice, &hw.voiceRom, port & 1, data); break;
	default: break;
	}
}

static uint8_t soundNothing(uint16_t a) {
	(void) a;
	return 0;
}
static void soundNowhere(uint16_t a, uint8_t data) {
	(void) a, (void) data;
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- What the microcontroller answers ---

enum { IDLE, ASKED, CODE, RANGES, SUMS, DONE };

static uint8_t rangeByte(unsigned n) {
	static const uint8_t ranges[17] = { 0x10, 0x11, 0x12, 0x13, 0x24, 0x25, 0x26, 0x27, 0x38, 0x39, 0x3A, 0x3B, 0x4C, 0x4D, 0x4E, 0x4F, 0 };
	return n < sizeof(ranges) ? ranges[n] : 0xFF;
}

// The program sends each byte back that it got; a wrong one is answered with FF.
static void guardWrite(uint8_t data) {
	const struct Answers* const a = hw.answers;
	unsigned const at = board.guardAt;
	switch (board.guard) {
	case IDLE:
		if (data == 0x13) {
			board.guard = ASKED, board.guardValue = a->length, board.guardAt = 0;
		}
		break;
	case ASKED:
		if (at >= a->length) {
			board.guard = CODE, board.guardValue = a->code[0], board.guardAt = 1;
		} else {
			board.guardValue = (uint8_t) a->password[at] == data ? 0 : 0xFF, board.guardAt++;
		}
		break;
	case CODE:
		if (at >= a->code[0] + 2u) {
			board.guard = RANGES, board.guardValue = rangeByte(0), board.guardAt = 1;
		} else if (data == a->code[at - 1]) {
			board.guardValue = a->code[at], board.guardAt++;
		} else {
			board.guardValue = 0xFF;
		}
		break;
	case RANGES:
		if (at >= 17) {
			board.guard = SUMS, board.guardValue = 0, board.guardAt = 0;
		} else if (data == rangeByte(at - 1)) {
			board.guardValue = rangeByte(at), board.guardAt++;
		} else {
			board.guardValue = 0xFF;
		}
		break;
	case SUMS:
		if (at >= 4) {
			board.guard = DONE, board.guardValue = 0;
		} else if (data == a->sums[at]) {
			board.guardValue = a->sums[at], board.guardAt++;
		} else {
			board.guardValue = 0xFF;
		}
		break;
	default: break;
	}
}

// --- The main processor's bus ---

static bool linesLow(void) {  // the registers may be written now: the lines of the blank, and as MAME counts them some more
	uint32_t const since = (uint32_t) ((nowTicks() + hw.blank) % hw.ticks);
	return since < (uint64_t) hw.ticks * (SCAN - HEIGHT) / SCAN;
}

static uint16_t mainRead(uint32_t address, uint16_t mask) {
	switch (address & ~1u) {
	case 0x880000: return linesLow() ? 0 : 1;
	case 0xB80000: return mask & 0xFF00 ? 0 : 0xC0;
	case 0xD00000: return (uint16_t) *hw.port[P1];
	case 0xD00002: return (uint16_t) *hw.port[P2];
	case 0xD80000: return eepromOut(&eeprom, microseconds(nowTicks())) ? 0x800 : 0;
	case 0xF00000:
		soundTo(nowTicks());
		return board.pending;
	case 0xF80000: {
		uint8_t const data = board.guardValue;
		board.guardValue = 0xFF;
		return (uint16_t) (data << 8);
	}
	default: return 0;
	}
}

static void mainWrite(uint32_t address, uint16_t data, uint16_t mask) {
	static const struct {
		uint32_t at;
		uint8_t layer;
	} scrolls[LAYERS] = { { 0xC00000, 0 }, { 0xC80000, 1 }, { 0xA80000, 2 }, { 0xB00000, 3 } };
	uint32_t const at = address & ~1u;
	if (at >= 0x880000 && at < 0x880030) {
		uint16_t* const word = &board.registers[(at - 0x880000) >> 1];
		*word = (uint16_t) ((*word & ~mask) | (data & mask));
		board.unwatched = at == 0x880022 ? 0 : board.unwatched;
		return;
	}
	for (unsigned i = 0; i < LAYERS; i++) {
		if (at >= scrolls[i].at && at < scrolls[i].at + 6) {
			uint16_t* const word = &board.scroll[scrolls[i].layer][(at - scrolls[i].at) >> 1];
			*word = (uint16_t) ((*word & ~mask) | (data & mask));
			return;
		}
	}
	switch (at) {
	case 0xA00000:
		if (mask & 0xFF00) {
			eepromSet(&eeprom, data & 0x200, !(data & 0x400), data & 0x800, microseconds(nowTicks()));
		}
		break;
	case 0xE00000:
		if (mask & 0xFF) {
			soundTo(nowTicks());
			board.sound.nmi |= !board.pending && !board.quiet;
			board.latch = (uint8_t) data, board.pending = 1;
		}
		break;
	case 0xE80000: guardWrite((uint8_t) (data >> 8)); break;
	default: break;
	}
}

static void taken(int level) {
	(void) level;
	board.cpu.irq = 0;
}

// --- Loading ---

// Four bytes have four of a sprite's dots: the upper halves of each, then the lower ones.
static bool spritesPrepare(void) {
	struct ArcMemory* const from = arcMemory("sprites");
	if (!from || !from->size || from->size & (from->size - 1)) {
		return false;
	}
	for (size_t i = 0; i < from->size; i += 4) {
		uint8_t* const b = from->data + i;
		uint8_t const upper0 = b[0], upper1 = b[1], lower0 = b[2], lower1 = b[3];
		b[0] = (upper0 & 0xF0) | lower0 >> 4, b[1] = (uint8_t) (upper0 << 4) | (lower0 & 15);
		b[2] = (upper1 & 0xF0) | lower1 >> 4, b[3] = (uint8_t) (upper1 << 4) | (lower1 & 15);
	}
	hw.dots = from->data, hw.dotMask = (uint32_t) from->size - 1;
	return true;
}

static bool tilesLoad(void) {
	static const char* const tags[LAYERS] = { "layer0", "layer1", "layer2", "layer3" };
	bool good = true;
	for (unsigned n = 0; good && n < LAYERS; n++) {
		const struct ArcMemory* const from = arcMemory(tags[n]);
		unsigned const size = n ? 16 : 8;
		struct ArcLayout l = { .width = (uint8_t) size, .height = (uint8_t) size, .planes = 4, .step = size * size * 4, .plane = { 0, 1, 2, 3 } };
		for (unsigned i = 0; i < size; i++) {
			l.x[i] = i % 8 * 4 + i / 8 * 256, l.y[i] = i % 8 * 32 + i / 8 * 512;
		}
		l.count = from ? (uint32_t) (from->size * 2 / (size * size)) : 0;
		good = from && arcTilesLoad(&hw.tiles[n], from, &l);
	}
	return good;
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100;
	board.soundClock.hertz = SOUND_HERTZ, board.oplClock.hertz = OPL_HERTZ, board.okiClock.hertz = OKI_HERTZ, board.voiceClock.hertz = VOICE_HERTZ;
	board.clock.base = board.soundClock.base = board.oplClock.base = board.okiClock.base = board.voiceClock.base = HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= HERTZ, board.soundClock.rest %= HERTZ, board.oplClock.rest %= HERTZ, board.okiClock.rest %= HERTZ, board.voiceClock.rest %= HERTZ;
	arc68kLoaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	ymf262Loaded(&board.opl);
	ymz280bLoaded(&board.voice);
	tecmoOkiLoaded(&board.oki);
	board.okiAt = board.okiAt < -200000 || board.okiAt > 200000 ? 0 : board.okiAt;
	board.guard = board.guard > DONE ? DONE : board.guard;
	board.guardAt = board.guardAt > 17 ? 17 : board.guardAt;
	soundBankSet(board.soundBank);
	okiBanksSet(board.okiBanks);
	arcStreamLoaded(&opl);
	arcStreamLoaded(&voice);
	arcStreamLoaded(&oki);
}

static void eepromStateLoaded(void) {
	eepromLoaded(&eeprom);
}

static void unload(void) {
	for (unsigned n = 0; n < LAYERS; n++) {
		arcTilesFree(&hw.tiles[n]);
	}
	memset(&hw, 0, sizeof(hw));
}

static void busesMake(const struct ArcMemory* program) {
	memset(&bus, 0, sizeof(bus));
	const struct {
		uint32_t at, end;
		uint16_t* data;
	} ram[] = {
		{ 0x200000, 0x20FFFF, board.ram }, { 0x300000, 0x300FFF, board.maps[1] }, { 0x301000, 0x301FFF, board.lines[0] },
		{ 0x400000, 0x400FFF, board.maps[2] }, { 0x401000, 0x401FFF, board.lines[1] }, { 0x500000, 0x500FFF, board.maps[3] },
		{ 0x501000, 0x501FFF, board.lines[2] }, { 0x700000, 0x703FFF, board.maps[0] }, { 0x800000, 0x80FFFF, board.objects },
		{ 0x900000, 0x907FFF, board.hues }, { 0x980000, 0x980FFF, board.mapHues },
	};
	arc68kMap(&bus, 0x000000, 0x0FFFFF, (const uint16_t*) (const void*) program->data, NULL);
	for (unsigned i = 0; i < sizeof(ram) / sizeof(ram[0]); i++) {
		arc68kMap(&bus, ram[i].at, ram[i].end, ram[i].data, ram[i].data);
	}
	bus.readOther = mainRead, bus.writeOther = mainWrite, bus.acknowledge = taken;
	memset(&soundBus, 0, sizeof(soundBus));
	arcZ80Map(&soundBus, 0x0000, 0x7FFF, hw.soundProgram, NULL);
	arcZ80Map(&soundBus, 0xE000, 0xF7FF, board.soundRam, board.soundRam);
	soundBus.readOther = soundNothing, soundBus.writeOther = soundNowhere, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.event = soundEvent;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2" };
	memset(&hw, 0, sizeof(hw));
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const player = arcMemory("audiocpu"), *const voices = arcMemory("ymz"), *const more = arcMemory("oki");
	for (unsigned i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
		hw.answers = !strcmp(known[i].init, arcGame.set->init) ? &known[i] : hw.answers;
	}
	if (!hw.answers || !program || program->size < 0x100000 || !player || player->size < 16 * BANK || !voices || !more || !tilesLoad() || !spritesPrepare()) {
		unload();
		snprintf(problem, size, "the set lacks a ROM");
		return false;
	}
	arcWordsToHost(program->data, program->size);
	hw.soundProgram = player->data;
	hw.voiceRom = (struct Ymz280bRom) { .data = voices->data, .size = (uint32_t) voices->size };
	samples = (struct Samples) { .rom = more->data, .size = (uint32_t) more->size };
	hw.ticks = arcMameLike ? MAME_TICKS : TICKS, hw.blank = arcMameLike ? MAME_BLANK : (LINES - HEIGHT) * LINE;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < LAYERS * GROUPS * PENS; i++) {
		unsigned const layer = i / (GROUPS * PENS), group = i / PENS % GROUPS, pen = i % PENS;
		static const uint8_t level[LAYERS] = { 3, 0, 1, 2 };
		pens[layer][group][pen] = pen ? (uint16_t) (level[layer] << LEVEL_AT | (layer ? 0 : 0x400) | group * PENS | pen) : ARC_CLEAR;
	}
	busesMake(program);
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = (double) HERTZ / hw.ticks, arcOutput.soundRate = (double) VOICE_HERTZ / YMZ280B_SAMPLE;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), 0x200000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.maps[0], 0x4000, 0x700000 };
	for (unsigned n = 1; n < LAYERS; n++) {
		arcWatched[1 + n] = (struct ArcWork) { (uint8_t*) board.maps[n], 0x1000, 0x200000 + n * 0x100000 };
	}
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.objects, sizeof(board.objects), 0x800000 };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) board.hues, sizeof(board.hues), 0x900000 };
	arcWatched[7] = (struct ArcWork) { (uint8_t*) board.mapHues, sizeof(board.mapHues), 0x980000 };
	memset(eeprom.data, 0xFF, sizeof(eeprom.data));
	arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(&eeprom, offsetof(struct Eeprom, data), eepromStateLoaded);
	arcStreamPart(&opl);
	arcStreamPart(&voice);
	arcStreamPart(&oki);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	soundBankSet(0);
	okiBanksSet(0);
	arc68kPower(&board.cpu, &bus);
	arcZ80Power(&board.sound);
	eepromPower(&eeprom, true);
	ymf262Power(&board.opl, YMF262_SAMPLE);
	ymz280bPower(&board.voice);
	tecmoOkiPower(&board.oki, true);
	board.guardValue = 0xFF;
	double const rate = arcOutput.soundRate;
	arcStreamSet(&opl, (double) OPL_HERTZ / YMF262_SAMPLE, rate, 0.5);
	arcStreamSet(&voice, rate, rate, 0.3 * YMZ280B_GAIN);
	arcStreamSet(&oki, (double) OKI_HERTZ / tecmoOkiDivider(&board.oki), rate, 0.25 * 16);
	askSet();
	// A frame goes from one blank's end to the next, when the picture is made; the machine starts with a blank
	board.cpu.clock = arcCycles(&board.clock, hw.ticks - hw.blank);
	board.sound.clock = arcCycles(&board.soundClock, hw.ticks - hw.blank);
	board.late = arcMameLike;  // (MAME's first blank asks for nothing)
}

// What the watchdog does: the program has made its settings in the EEPROM and waits for this, for one. The memories keep what they hold.
static void restart(uint64_t at) {
	oplTo(at);
	voiceTo(at);
	okiTo(at);
	int64_t const oplAt = board.opl.at, voiceAt = board.voice.at;
	ymf262Power(&board.opl, YMF262_SAMPLE);
	ymz280bPower(&board.voice);
	tecmoOkiPower(&board.oki, true);
	board.opl.at = oplAt, board.voice.at = voiceAt;
	eepromPower(&eeprom, true);
	arc68kReset(&board.cpu, &bus);
	arcZ80Reset(&board.sound);
	askSet();
	board.unwatched = 0;
}

static void frame(void) {
	enum { SLICE = 1024 };
	clocksSet();
	uint32_t const asks = hw.ticks - hw.blank;
	for (uint32_t at = 0; at < hw.ticks;) {
		uint32_t const next = at < asks && at + SLICE > asks ? asks : at + SLICE > hw.ticks ? hw.ticks : at + SLICE;
		if (at == asks) {
			arc68kIrq(&board.cpu, board.late ? 0 : 1);
			board.unwatched += !board.late;
			board.late = 0;
			if (board.unwatched >= PATIENCE) {
				restart(at);
			}
		}
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, next));
		soundTo(next);
		at = next;
	}
	show();
	oplTo(hw.ticks);
	voiceTo(hw.ticks);
	okiTo(hw.ticks);
	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned n = opl.count < voice.count ? opl.count : voice.count;
	n = (oki.count < n ? oki.count : n) - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&opl, sums, n);
	arcStreamMix(&voice, sums, n);
	arcStreamMix(&oki, sums, n);
	arcSoundFinish(sums, n);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, hw.ticks));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, hw.ticks));
	ymf262Frame(&board.opl, arcClockFrame(&board.oplClock, hw.ticks));
	ymz280bFrame(&board.voice, arcClockFrame(&board.voiceClock, hw.ticks));
	board.okiAt -= arcClockFrame(&board.okiClock, hw.ticks);
	eepromFrame(&eeprom, microseconds(hw.ticks));
	askSet();
}

static void mode(void) {
}

const struct ArcBoard tecmosysBoard = { "Tecmo's board of 1995", load, unload, power, frame, mode };
