/* Copyright (c) Aaron Giles, Philip Bennett
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's rare/btoads.cpp and video/tlc34076.cpp (BSD-3-Clause). */

#include "btoads.h"
#include "../bsmt2000.h"
#include "../cpu34010.h"

#include <stdio.h>
#include <string.h>

// Rare's board of 1994: a TMS34020 that is the only main processor, two backgrounds of dots, and two pages of sprites, which the board's own chips
// put together, scale and shade while the processor moves rows through the video memory's shift registers. A Z80 with a BSMT2000 for the sound.
enum { HERTZ = 120000000, CPU_HERTZ = 8000000, AUDIO_HERTZ = 6000000, DOT_TICKS = HERTZ / 10000000 };  // a second's ticks, and the processors' cycles
enum { DOTS = 640, LINES = 257, WIDTH = 512, HEIGHT = 224, MOST_LINES = 512 };
enum { RAM = 0x400000 / 16, SPRITES = 0x800000 / 16, PAGE = 0x40000, GROUND_MASK = 0x3FCFF, KEPT = 0x2000, OWN_RAM = 0x8000 };
enum { BEAT = 32768 };                 // the Z80's cycles between two of its interrupts
enum { SLICE = 16 };                   // of the Z80's cycles: how long it and the BSMT2000 run by turns, as it waits for the other
enum { SOUND_RUNS = 8, SHADOWS = 16 };  // in the register at 20000400
enum { P1, P2, P3, UNKNOWN, SPECIAL, SWITCHES, PORTS };

static struct {
	struct Arc34010 cpu;
	struct Arc34010Screen screen;
	struct ArcZ80 z80;
	struct Bsmt2000 bsmt;
	struct ArcClock clock, audioClock, chipClock;
	int64_t beatAt;                    // in the Z80's cycles
	uint32_t from, to;                 // the sprite's dot in the row, and the picture's
	uint32_t base;                     // the picture's row in its page
	uint32_t scale[8];                 // the registers at 20000000,
	uint32_t shape[4];                 // and at 20000100
	uint16_t misc;
	uint8_t across[2], down[2];        // the backgrounds' places
	uint8_t control, page;             // how they and the sprites cover each other; and which page is drawn into
	uint8_t toSound, toSoundWaits, toMain, toMainWaits, beatControl;
	uint8_t index[2], part[2];         // the palette's, to write and to read
	uint8_t shown;                     // which bits of a color's number count
	uint8_t shades[3][256];
	uint8_t kept[KEPT], ownRam[OWN_RAM];
	uint16_t ram[RAM], sprites[SPRITES], ground[2][PAGE];
	uint8_t pages[2][PAGE];
} board;
static struct Arc34010Bus bus;
static struct ArcZ80Bus z80Bus;
static struct ArcStream stream;
static struct Arc34010Screen usual;
static uint32_t colors[256], raw[MOST_LINES][2 * WIDTH];
static const uint32_t* ports[PORTS];

// --- The sound board ---

static int64_t chipDue;                // up to where the BSMT2000 has been put off

static void audioTo(int64_t ticks) {
	int64_t const until = arcCycles(&board.audioClock, (uint64_t) ticks), chipUntil = arcCycles(&board.chipClock, (uint64_t) ticks);
	chipDue = board.bsmt.chip.clock;
	for (int64_t left = until - board.z80.clock; left > 0; left = until - board.z80.clock) {
		int64_t next = board.z80.clock + (left < SLICE ? left : SLICE);
		if (board.z80.clock >= board.beatAt) {
			board.z80.irq = board.z80.irq | !board.z80.held;
			board.beatAt += BEAT;
		}
		next = board.beatAt < next ? board.beatAt : next;
		arcZ80Run(&board.z80, &z80Bus, next);
		int64_t const behind = chipUntil - (until - board.z80.clock);
		chipDue = behind < chipUntil ? behind : chipUntil;
		if (board.bsmt.waits) {            // else the Z80 can't tell when the chip does what: it is put off to the next write, or to the end
			bsmt2000Run(&board.bsmt, &stream, chipDue);
		}
	}
	bsmt2000Run(&board.bsmt, &stream, chipUntil);
}

static uint8_t audioIn(uint16_t port) {
	switch (port) {
	case 0x8000: board.toSoundWaits = 0; return board.toSound;
	case 0x8004: return board.toSoundWaits ? 0x00 : 0x80;
	case 0x8005: return board.toMainWaits ? 0x00 : 0x80;
	case 0x8006: return board.bsmt.waits ? 0x00 : 0x80;
	default: return 0;
	}
}

static void audioOut(uint16_t port, uint8_t data) {
	if (port < 0x8000) {
		bsmt2000Run(&board.bsmt, &stream, chipDue);
		bsmt2000Write(&board.bsmt, (uint8_t) (port >> 8), (uint16_t) (port << 8 | data));
	} else if (port == 0x8000) {
		board.toMain = data, board.toMainWaits = 1;
	} else if (port == 0x8002) {
		if (~board.beatControl & data & 0x80) {
			bsmt2000Run(&board.bsmt, &stream, chipDue);
			bsmt2000Reset(&board.bsmt);
		}
		board.z80.irq = 0, board.beatControl = data;
	}
}

static int64_t now(void) {
	return (int64_t) arcTicks(&board.clock, arc34010Now(&board.cpu));
}

// --- The main processor ---

static void colorSet(unsigned i) {     // six bits a shade
	uint32_t color = 0;
	for (unsigned n = 0; n < 3; n++) {
		unsigned const shade = board.shades[n][i] & 63;
		color = color << 8 | shade << 2 | shade >> 4;
	}
	colors[i] = (i & board.shown) == i ? color : 0;
}

static void paletteWrite(unsigned at, uint8_t data) {
	switch (at) {
	case 0: board.index[0] = data, board.part[0] = 0; break;
	case 1:
		board.shades[board.part[0]][board.index[0]] = data;  // (the chip takes all three at once, with the last)
		if (++board.part[0] == 3) {
			colorSet(board.index[0]++);
			board.part[0] = 0;
		}
		break;
	case 2:
		board.shown = data;
		for (unsigned i = 0; i < 256; i++) {
			colorSet(i);
		}
		break;
	default: board.index[1] = data, board.part[1] = 0; break;
	}
}

static uint8_t paletteRead(unsigned at) {
	if (at != 1) {
		return at == 0 ? board.index[0] : at == 2 ? board.shown : board.index[1];
	}
	uint8_t const data = board.shades[board.part[1]][board.index[1]];
	if (++board.part[1] == 3) {
		board.part[1] = 0, board.index[1]++;
	}
	return data;
}

static uint16_t readOther(uint32_t at) {
	switch (at >> 24) {
	case 0x20: {
		unsigned const n = (at & 0xFFFFFF) >> 7;
		if (n < PORTS) {
			uint32_t data = *ports[n];
			if (n == SPECIAL) {
				audioTo(now());
				data = (data & ~0x81u) | board.toMainWaits | (uint32_t) board.toSoundWaits << 7;
			}
			return (uint16_t) (at & 16 ? data >> 16 : data);
		}
		if (n == 6) {
			return at & 16 ? 0 : paletteRead(at >> 5 & 3);
		}
		if (n == 7) {
			audioTo(now());
			board.toMainWaits = 0;
			return board.toMain;
		}
		return 0;
	}
	case 0x60: return at & 16 || at >= 0x60040000 ? 0 : board.kept[at >> 5 & (KEPT - 1)];
	case 0xA0: return at < 0xA0400000 ? board.pages[!board.page][at >> 4 & (PAGE - 1)] : 0;
	case 0xA4: return at < 0xA4400000 ? board.pages[board.page][at >> 4 & (PAGE - 1)] : 0;
	case 0xB0: return at < 0xB0400000 ? board.ground[0][at >> 4 & GROUND_MASK] : 0;
	case 0xB4: return at < 0xB4400000 ? board.ground[1][at >> 4 & GROUND_MASK] : 0;
	default: return 0;
	}
}

static void half(uint32_t* to, uint32_t at, uint16_t data) {
	unsigned const shift = at & 16;
	*to = (*to & ~(0xFFFFu << shift)) | (uint32_t) data << shift;
}

static void registerWrite(uint32_t at, uint16_t data) {
	switch (at >> 7) {
	case 0: case 1: half(&board.scale[at >> 5 & 7], at, data); break;
	case 2: half(&board.shape[at >> 5 & 3], at, data); break;
	case 3: board.page = data >> 15, board.control = data >> 8 & 0x7F; break;
	case 4: case 5: board.down[(at >> 7) - 4] = data >> 8, board.across[(at >> 7) - 4] = (uint8_t) data; break;
	case 6:
		if (!(at & 16)) {
			paletteWrite(at >> 5 & 3, (uint8_t) data);
		}
		break;
	case 7:
		audioTo(now());
		board.toSound = (uint8_t) data, board.toSoundWaits = 1;
		break;
	case 8: {
		bool const held = !(data & SOUND_RUNS);
		if (board.z80.held != held) {
			audioTo(now());
			if (!held) {
				arcZ80Reset(&board.z80);
			}
			board.z80.held = held;
		}
		board.misc = data;
		break;
	}
	default: break;
	}
}

static void writeOther(uint32_t at, uint16_t data) {
	switch (at >> 24) {
	case 0x20: registerWrite(at & 0xFFFFFF, data); break;
	case 0x60:
		if (!(at & 16) && at < 0x60040000) {
			board.kept[at >> 5 & (KEPT - 1)] = (uint8_t) data;
		}
		break;
	case 0xA0: case 0xA4:
		if (!(at & 0xC00000)) {
			board.pages[(at >> 24 == 0xA4) ^ !board.page][at >> 4 & (PAGE - 1)] = (uint8_t) data;
		}
		break;
	case 0xB0: case 0xB4:
		if (!(at & 0xC00000)) {
			board.ground[at >> 24 == 0xB4][at >> 4 & GROUND_MASK] = data;
		}
		break;
	default: break;
	}
}

// --- The rows, and the sprites that are made of them ---

enum { ROW = 0x200 };                  // a row's words of sprites, or bytes of a page

static void rowRead(uint32_t at, uint16_t* row) {
	at &= ~0x40000000u;
	switch (at >> 26) {
	case 0xA0000000 >> 26: {
		const uint8_t* const page = board.pages[!board.page];
		for (unsigned i = 0; i < ROW / 2; i++) {
			unsigned const n = (at >> 4) + 2 * i;
			row[i] = (uint16_t) (page[n & (PAGE - 1)] | page[(n + 1) & (PAGE - 1)] << 8);
		}
		break;
	}
	case 0xA4000000 >> 26: board.base = (at & 0x3FC000) >> 4, board.to = (at & 0x3FFF) >> 5; break;
	case 0xA8000000 >> 26:
		memcpy(row, board.sprites + ((at & 0x7FC000) >> 4), ROW * sizeof(*row));
		board.from = (at & 0x3FFF) >> 3;
		break;
	default: break;
	}
}

static void spriteDraw(const uint16_t* row) {
	uint32_t const shape = board.shape[0], width = (~shape & 0x1FF) + 2, end = (board.from << 8) + (width << 8), turn = shape & 0x400 ? 0xFFFF : 0;
	uint8_t const color = (uint8_t) (~shape >> 8 & 0xF0);
	bool const shadow = board.misc & SHADOWS;
	int const step = 0x100 - (int) (board.scale[0] & 0xFFFF), by = 0x100 - (int) (board.scale[4] & 0xFFFF);
	uint32_t from = board.from << 8, to = board.to << 8;
	uint8_t* const page = board.pages[board.page] + board.base;
	for (unsigned most = 0x10000; (int32_t) from < (int32_t) end && most; most--, from += (uint32_t) step, to += (uint32_t) by) {
		unsigned const dot = row[from >> 10 & 0x1FF] >> ((from ^ turn) >> 6 & 12) & 15;
		if (dot) {
			page[to >> 8 & 0x1FF] = shadow ? color : (uint8_t) (dot | color);
		}
	}
	board.from += width, board.to = to >> 8;
}

static void rowWrite(uint32_t at, const uint16_t* row) {
	at &= ~0x40000000u;
	switch (at >> 26) {
	case 0xA0000000 >> 26: {
		uint8_t* const page = board.pages[!board.page] + ((at & 0x3FC000) >> 4);
		for (unsigned i = 0; i < ROW / 2; i++) {
			page[2 * i] = (uint8_t) row[i], page[2 * i + 1] = row[i] >> 8;
		}
		break;
	}
	case 0xA8000000 >> 26: memcpy(board.sprites + ((at & 0x7FC000) >> 4), row, ROW * sizeof(*row)); break;
	case 0xAC000000 >> 26: spriteDraw(row); break;
	default: break;                    // (and A4000000 does nothing)
	}
}

// --- The picture ---

// One dot of the two backgrounds, behind and before, and the sprites' (each of theirs is two dots wide): the picture's in the four ways
static uint8_t covered(unsigned way, uint8_t behind, uint8_t before, uint8_t sprite) {
	switch (way) {
	case 0: return sprite && sprite < 0x80 ? sprite : before & 0x80 ? before : sprite ? sprite : before ? before : behind;
	case 1: return sprite && sprite < 0x80 ? sprite : behind ? behind : before & 0x80 ? before : sprite ? sprite : before;
	case 2: return sprite ? sprite : before ? before : behind;
	default: return before & 0x80 ? before : sprite & 0x80 ? sprite : before ? before : sprite ? sprite : behind;
	}
}

static void draw(const struct Arc34010Line* line) {
	if (line->line >= MOST_LINES) {
		return;
	}
	uint32_t* const to = raw[line->line];
	memset(to, 0, sizeof(raw[0]));
	if (!line->on) {
		return;
	}
	uint32_t const at = ((uint32_t) line->row << 16 | line->column) >> 4;
	const uint16_t* const behind = board.ground[0] + ((at + ((uint32_t) board.down[0] << 10)) & 0x3FC00);
	const uint16_t* const before = board.ground[1] + ((at + ((uint32_t) board.down[1] << 10)) & 0x3FC00);
	const uint8_t* const sprites = board.pages[!board.page] + (at & 0x3FC00);
	unsigned column = at & 0x3FF;
	for (int x = line->left; x + 1 < line->right && x + 1 < 2 * WIDTH; x += 2, column++) {
		unsigned const a = behind[(column + board.across[0]) & 0xFF], b = before[(column + board.across[1]) & 0xFF];
		uint8_t const sprite = sprites[column & 0xFF];
		to[x] = colors[covered(board.control & 3, (uint8_t) a, (uint8_t) b, sprite)];
		to[x + 1] = colors[covered(board.control & 3, (uint8_t) (a >> 8), (uint8_t) (b >> 8), sprite)];
	}
}

// --- The board ---

static void clocksSet(void) {
	uint64_t const rests[3] = { board.clock.rest, board.audioClock.rest, board.chipClock.rest };
	arcClockSet(&board.clock, (uint64_t) CPU_HERTZ / 100 * arcCpuPercent, HERTZ);
	arcClockSet(&board.audioClock, AUDIO_HERTZ, HERTZ);
	arcClockSet(&board.chipClock, BSMT_HERTZ, HERTZ);
	board.clock.rest = rests[0] % board.clock.base, board.audioClock.rest = rests[1] % board.audioClock.base;
	board.chipClock.rest = rests[2] % board.chipClock.base;
}

static void loaded(void) {
	clocksSet();
	arc34010Loaded(&board.cpu, &bus);
	arc34010ScreenLoaded(&board.screen, &usual);
	arcZ80Loaded(&board.z80);
	bsmt2000Loaded(&board.bsmt);
	arcStreamLoaded(&stream);
	board.beatAt = board.beatAt < 0 || board.beatAt > BEAT ? 0 : board.beatAt;
	board.base &= PAGE - 0x400, board.page &= 1;
	board.part[0] = (uint8_t) (board.part[0] % 3), board.part[1] = (uint8_t) (board.part[1] % 3);
	for (unsigned i = 0; i < 256; i++) {
		colorSet(i);
	}
}

static bool load(char* problem, size_t size) {
	static const char* const names[PORTS] = { "P1", "P2", "P3", "UNK", "SPECIAL", "SW1" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const audio = arcMemory("audiocpu"), *const samples = arcMemory("bsmt");
	if (!program || program->size < 0x800000 || !audio || audio->size < 0x8000 || !samples) {
		snprintf(problem, size, "a ROM is missing");
		return false;
	}
	if (!bsmt2000Load(samples->data, (uint32_t) samples->size, problem, size)) {
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		ports[i] = arcPort(names[i]);
	}
	memset(&bus, 0, sizeof(bus));
	memset(&z80Bus, 0, sizeof(z80Bus));
	memset(&board, 0, sizeof(board));
	memset(board.kept, 0xFF, sizeof(board.kept));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.rowRead = rowRead, bus.rowWrite = rowWrite, bus.draw = draw;
	bus.clock = &board.clock, bus.videoTicks = DOT_TICKS, bus.dots = 1, bus.is34020 = true;
	arc34010Map(&bus, 0x00000000, 0x003FFFFF, board.ram, board.ram);
	arc34010Map(&bus, 0xA8000000, 0xA87FFFFF, board.sprites, board.sprites);
	arc34010Map(&bus, 0xFC000000, 0xFFFFFFFF, program->data, NULL);
	z80Bus.in = audioIn, z80Bus.out = audioOut;
	arcZ80Map(&z80Bus, 0x0000, 0x7FFF, audio->data, NULL);
	arcZ80Map(&z80Bus, 0x8000, 0xFFFF, board.ownRam, board.ownRam);
	arc34010ScreenSet(&usual, (int64_t) DOT_TICKS * DOTS, DOTS, 0, WIDTH, LINES, 0, HEIGHT);
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = (double) HERTZ / (DOT_TICKS * DOTS * LINES);
	arcOutput.soundRate = (double) BSMT_HERTZ / BSMT_SAMPLE;
	arcStreamSet(&stream, 1, 1, 1);
	arcStreamPart(&stream);
	arcStatePart(&board, sizeof(board), loaded);
	arcKept = (struct ArcKept) { board.kept, KEPT };
	arcWork = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), 0 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.ownRam, OWN_RAM, 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.sprites, sizeof(board.sprites), 0 };
	return true;
}

static void power(void) {
	static uint8_t kept[KEPT];         // what a battery holds stays
	memcpy(kept, board.kept, sizeof(kept));
	memset(&board, 0, sizeof(board));
	memcpy(board.kept, kept, sizeof(kept));
	memset(raw, 0, sizeof(raw));
	clocksSet();
	board.shown = 0xFF, board.beatAt = BEAT, board.screen = usual;
	arc34010Power(&board.cpu, &bus);
	arcZ80Power(&board.z80);
	bsmt2000Power(&board.bsmt);
	arcStreamSet(&stream, 1, 1, 1);
	for (unsigned i = 0; i < 256; i++) {
		colorSet(i);
	}
}

static void runTo(int64_t ticks) {
	arc34010Run(&board.cpu, &bus, arcCycles(&board.clock, (uint64_t) ticks));
	audioTo(ticks);
}

static void frame(void) {
	static int32_t sums[2 * ARC_STREAM_MAX];
	int64_t const ticks = arc34010Picture(&board.cpu, &bus, &board.screen, runTo);
	const struct Arc34010Screen* const s = &board.screen;
	int const right = s->right < 2 * WIDTH ? s->right : 2 * WIDTH - 1, bottom = s->bottom < MOST_LINES ? s->bottom : MOST_LINES - 1;
	int const width = right - s->left + 1 < WIDTH ? right - s->left + 1 : WIDTH, height = bottom - s->top + 1 < HEIGHT ? bottom - s->top + 1 : HEIGHT;
	arcOutput.width = width, arcOutput.height = height;
	for (int y = 0; y < height; y++) {
		memcpy(arcPicture + y * width, raw[y + s->top] + s->left, (size_t) width * sizeof(uint32_t));
	}
	bsmt2000Hear(&board.bsmt, &stream);
	unsigned const n = stream.count > 1 ? stream.count - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&stream, sums, n);
	arcSoundFinish(sums, n);
	int64_t const cycles = arcClockFrame(&board.audioClock, (uint64_t) ticks);
	arcZ80Frame(&board.z80, cycles), board.beatAt -= cycles;
	bsmt2000Frame(&board.bsmt, arcClockFrame(&board.chipClock, (uint64_t) ticks));
	arc34010Frame(&board.cpu, arcClockFrame(&board.clock, (uint64_t) ticks), ticks);
}

const struct ArcBoard btoadsBoard = { "Rare's board of 1994", load, bsmt2000Unload, power, frame, clocksSet };
