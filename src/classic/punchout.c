/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nintendo/punchout.cpp and devices/machine/rp5h01.cpp (BSD-3-Clause). */

// Nintendo's boards of 1984 and 1985 with two screens, one above the other: a Z80, a 2A03 and a VLM5030 that speaks. Each screen has a map behind.
// Over them are two large sprites, each a map of its own: one that both screens can show, in any size, and one on the lower screen.

#include "punchout.h"
#include "../rp2a03.h"
#include "../rp5c01.h"
#include "../tiles.h"
#include "../vlm5030.h"

#include <stdio.h>
#include <string.h>

enum {
	TICKS = 6000000, FRAME = 100000, MAIN_HERTZ = 4000000, CRYSTAL = 21477272, SOUND_PART = 12, SPEECH_PART = 6,
	SIDE = 256, TALL = 224, TOP = 16, SOUNDS = 800, KEPT = 0x400, RAM = 0x3000, SMALL = 0x800, PENS = 256, SPEECH_BUSY = 0x10,
	VIDEO = 0x800, FIRST = 0xFF0, SECOND = 0xFF8, PALETTES = 0xFFD, FIRST_MAP = 0x1000, SECOND_MAP = 0x1800, LOWER = 0x2000, UPPER = 0x2800,  // from D000 on
	KEY_BITS = 128, PROGRAM = 0xC000,
};
enum Latch { NMI_ON, SOUND_RESET = 3, SPEECH_RESET, SPEECH_START, SPEECH_HIGH };

static struct {
	struct ArcZ80 cpu;
	struct Rp2a03 sound;
	struct Vlm5030 speech;
	struct ArcClock clock, soundClock, speechClock;
	struct Rp5c01 calendar;    // spnchout's, whose oscillator stands still: the program only stores numbers in it
	uint8_t kept[KEPT], ram[RAM], small[SMALL];
	uint8_t command[2];
	uint8_t nmiOn, nmiLine;    // the line stays up until the program lets it go
	uint8_t key, keyClock, keyReset, keyLong;  // spnchout's serial PROM: which bit it gives, and its pins
	uint8_t late;
	uint8_t spare[7];
} board;
static struct {
	bool isArm, hasKey;        // the later board: other maps; and a serial PROM and a calendar chip on a small board
	const uint8_t *rom, *soundRom;
	struct Vlm5030Rom speechRom;
	const uint32_t *in[2], *switches[2];
	struct ArcTiles tiles[4];
	uint32_t colors[2][2][PENS];           // the upper screen's and the lower's
} hw;
static struct ArcZ80Bus bus;
static struct Rp2a03Bus soundBus;
static struct ArcStream tones, speech;

static uint64_t now(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- Picture: as it is at the blank. Colors are numbers in the screen's own 256 ---

static uint8_t dotOf(const struct ArcTiles* t, unsigned tile, bool flip, unsigned x, unsigned y) {
	return t->dots[tile % t->count * 64 + (y & 7) * 8 + (flip ? 7 - (x & 7) : x & 7)];
}

// A map that stands behind, or before the rest where `clear` is a dot's number. shift: how far its rows are to the left, or NULL
static void mapShow(uint8_t* out, const struct ArcTiles* t, const uint8_t* map, unsigned columns, const uint8_t* shift, int clear) {
	bool const large = hw.isArm && map == board.ram + UPPER, before = clear >= 0;  // the one with twice as many tiles, which don't turn round
	for (unsigned y = 0; y < TALL; y++) {
		unsigned const line = y + TOP, row = line / 8;
		unsigned const from = shift ? 58u + shift[2 * row] + 256u * (shift[2 * row + 1] & 1) : 0;
		for (unsigned x = 0; x < SIDE; x++) {
			unsigned const across = (x + from) % (columns * 8);
			const uint8_t* const cell = map + 2 * (row * columns + across / 8);
			unsigned const high = large ? cell[1] >> 7 : 0u, tile = cell[0] | (cell[1] & (before ? 7u : 3u)) << 8 | high << 10;
			uint8_t const dot = dotOf(t, tile, cell[1] & 0x80 && !large, across, line);
			if (dot != clear) {
				out[y * SIDE + x] = (uint8_t) (before ? (cell[1] >> 3) * 8 + dot : (cell[1] >> 2 & 0x1F) * 4 + dot);
			}
		}
	}
}

static void firstShow(uint8_t* out) {                  // the sprite of any size
	const uint8_t* const r = board.ram + FIRST;
	int const zoom = r[0] | (r[1] & 0x0F) << 8;
	if (!zoom) {
		return;
	}
	int sx = 4096 - (r[2] | (r[3] & 0x0F) << 8), sy = -(r[4] | (r[5] & 1) << 8);
	sx -= sx > (hw.isArm ? 2048 : 4096 - 4 * 127) ? 4096 : 0;
	sy += (sy <= -256 + zoom / 0x40 ? 512 : 0) + 12;
	bool const turned = r[6] & 1;
	unsigned const wide = hw.isArm ? 256 : 128, tall = hw.isArm ? 128 : 256;
	uint32_t across = (uint32_t) (-sx * 0x4000 + 3740 * zoom), down = (uint32_t) (-sy * 0x10000 - 178 * zoom + 0x400 * zoom), step = (uint32_t) zoom << 6;
	down += TOP * step;
	if (turned) {
		across = (wide << 16) - across - 1;
	}
	for (unsigned y = 0; y < TALL; y++, down += step) {
		unsigned const line = down >> 16;
		uint32_t at = across;
		for (unsigned x = 0; line < tall && x < SIDE; x++, at += turned ? 0u - step : step) {
			unsigned const column = at >> 16;
			if (column < wide) {
				// (the wide one is two halves of 16 columns, and turned round as a whole)
				unsigned const place = hw.isArm ? ((column >> 7) ^ turned) << 8 | (line & 0x78) << 1 | (column >> 3 & 15) : line >> 3 << 4 | column >> 3;
				const uint8_t* const cell = board.ram + FIRST_MAP + 4 * place;
				uint8_t const dot = dotOf(&hw.tiles[2], cell[0] | (cell[1] & 0x1F) << 8, cell[3] & 0x80, column, line);
				if (dot != 7) {
					out[y * SIDE + x] = (uint8_t) ((cell[3] & 0x1F) * 8 + dot);
				}
			}
		}
	}
}

static void secondShow(uint8_t* out) {
	const uint8_t* const r = board.ram + SECOND;
	int sx = 512 - (r[0] | (r[1] & 1) << 8);
	sx -= (sx > 512 - 127 ? 512 : 0) + 55;
	int const sy = -(int) r[2] + 256 * (r[3] & 1) + 3;
	for (int y = 0; y < TALL; y++) {
		int const line = y + TOP - sy;
		for (int x = 0; line >= 0 && line < 256 && x < SIDE; x++) {
			int const column = r[4] & 1 ? 127 - (x - sx) : x - sx;
			if (column >= 0 && column < 128) {
				const uint8_t* const cell = board.ram + SECOND_MAP + 4 * (line >> 3 << 4 | column >> 3);
				uint8_t const dot = dotOf(&hw.tiles[3], cell[0] | (cell[1] & 0x0F) << 8, cell[3] & 0x80, (unsigned) column, (unsigned) line);
				if (dot != 3) {
					out[y * SIDE + x] = (uint8_t) ((cell[3] & 0x3F) * 4 + dot);
				}
			}
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint8_t screens[2][SIDE * TALL];
	const uint8_t* const r = board.ram;
	mapShow(screens[0], &hw.tiles[0], r + (hw.isArm ? UPPER : VIDEO), 32, NULL, -1);
	if (r[FIRST + 7] & 1) {
		firstShow(screens[0]);
	}
	mapShow(screens[1], &hw.tiles[hw.isArm ? 0 : 1], r + LOWER, hw.isArm ? 32 : 64, hw.isArm ? NULL : r + LOWER, -1);
	if (r[FIRST + 7] & 2) {
		firstShow(screens[1]);
	}
	secondShow(screens[1]);
	if (hw.isArm) {
		mapShow(screens[1], &hw.tiles[1], r + VIDEO, 32, NULL, 7);
	}
	for (unsigned n = 0; n < 2; n++) {
		const uint32_t* const colors = hw.colors[n][r[PALETTES] >> (n ^ 1) & 1];
		for (unsigned i = 0; i < SIDE * TALL; i++) {
			arcPicture[n * SIDE * TALL + i] = colors[screens[n][i]];
		}
	}
}

// --- Sound ---

static void soundTo(uint64_t ticks) {
	rp2a03Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static void speechTo(uint64_t ticks) {
	vlm5030To(&board.speech, &hw.speechRom, arcCycles(&board.speechClock, ticks), &speech);
}

static uint8_t soundRead(uint16_t at) {
	return at == 0x4016 || at == 0x4017 ? board.command[at & 1] : 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

// --- The small board with a serial PROM that spnchout's program asks. Its content isn't known: MAME's guess answers what the program wants ---

static void keyClockSet(uint8_t data) {
	board.key = (uint8_t) ((board.key + (board.keyClock && !data)) & (KEY_BITS - 1));
	board.keyClock = data, board.keyLong = data;
}

static void keyResetSet(uint8_t data) {
	board.key = data && !board.keyReset ? 0 : board.key;
	board.keyReset = data;
	if (data) {
		keyClockSet(0);
	}
}

static uint8_t keyRead(unsigned n) {
	enum { ALARM = 4, MINUTE = 2, MONTH = 7 };
	unsigned const at = board.key & (board.keyLong ? KEY_BITS - 1 : KEY_BITS / 2 - 1), byte = at / 8;
	bool const bit = byte < 10 || (byte & 2) == 0;
	bool const alarm = board.calendar.mode & ALARM && !memcmp(board.calendar.digits[0] + MINUTE, board.calendar.digits[1] + MINUTE, MONTH - MINUTE);
	return (uint8_t) (rp5c01Read(&board.calendar, n) | 0x10 | (alarm ? 0x20 : 0) | (board.key & 0x20 ? 0 : 0x40) | (bit ? 0 : 0x80));
}

// --- The processor ---

static uint8_t readOther(uint16_t at) {
	(void) at;
	return 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t portIn(uint16_t port) {
	switch (port & 0xFF) {
	case 0: case 1: return (uint8_t) *hw.in[port & 1];
	case 2: return (uint8_t) *hw.switches[1];
	case 3:
		speechTo(now());
		return (uint8_t) ((*hw.switches[0] & ~SPEECH_BUSY) | (board.speech.busy ? 0 : SPEECH_BUSY));
	default: return hw.hasKey && (port & 0x0F) == 7 ? keyRead(port >> 4 & 15) : 0;
	}
}

static void latchWrite(unsigned line, uint8_t data) {
	switch (line) {
	case NMI_ON: board.nmiOn = data, board.nmiLine &= data; break;
	case SOUND_RESET:
		soundTo(now());
		rp2a03Hold(&board.sound, &soundBus, data);
		break;
	case SPEECH_RESET: case SPEECH_START: case SPEECH_HIGH:
		speechTo(now());
		if (line == SPEECH_RESET) {
			vlm5030Reset(&board.speech, data);
		} else if (line == SPEECH_START) {
			vlm5030Start(&board.speech, &hw.speechRom, data);
		} else {
			vlm5030Vcu(&board.speech, data);
		}
		break;
	default: break;
	}
}

static void portOut(uint16_t port, uint8_t data) {
	unsigned const at = port & 0xFF;
	if (at == 2 || at == 3) {
		soundTo(now());
		board.command[at & 1] = data;
	} else if (at == 4) {
		speechTo(now());
		vlm5030Data(&board.speech, data);
	} else if (at >= 8 && at < 16) {
		latchWrite(at & 7, data & 1);
	} else if (hw.hasKey) {
		switch (at & 0x0F) {
		case 5: keyResetSet(data & 1); break;
		case 6: keyClockSet(data & 1); break;
		case 7: rp5c01Write(&board.calendar, at >> 4, data & 15); break;
		default: break;
		}
	}
}

// --- The board ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = TICKS;
	board.soundClock.hertz = CRYSTAL, board.soundClock.base = (uint64_t) TICKS * SOUND_PART;
	board.speechClock.hertz = CRYSTAL, board.speechClock.base = (uint64_t) TICKS * SPEECH_PART;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base, board.soundClock.rest %= board.soundClock.base, board.speechClock.rest %= board.speechClock.base;
	arcZ80Loaded(&board.cpu);
	board.cpu.event = INT64_MAX;
	rp2a03Loaded(&board.sound);
	vlm5030Loaded(&board.speech);
	rp5c01Loaded(&board.calendar);
	arcStreamLoaded(&tones);
	arcStreamLoaded(&speech);
	board.nmiOn &= 1, board.nmiLine &= 1, board.late &= 1;
	board.key &= KEY_BITS - 1, board.keyClock &= 1, board.keyReset &= 1, board.keyLong &= 1;
}

static void unload(void) {
	for (unsigned i = 0; i < 4; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
}

static bool tilesLoad(void) {
	static const char* const names[4] = { "gfx1", "gfx2", "gfx3", "gfx4" };
	for (unsigned n = 0; n < 4; n++) {
		const struct ArcMemory* const from = arcMemory(names[n]);
		unsigned const planes = n == 2 || (n == 1 && hw.isArm) ? 3 : 2;
		if (!from || from->size < planes * 64) {
			return false;
		}
		uint32_t const part = from->size / planes;
		struct ArcLayout layout = { .width = 8, .height = 8, .planes = (uint8_t) planes, .count = part / 8, .step = 64 };
		for (unsigned i = 0; i < 8; i++) {
			layout.x[i] = i, layout.y[i] = 8 * i;
		}
		for (unsigned i = 0; i < planes; i++) {
			layout.plane[i] = (planes - 1 - i) * part * 8;
		}
		if (!arcTilesLoad(&hw.tiles[n], from, &layout)) {
			return false;
		}
	}
	return true;
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const proms = arcMemory("proms");
	const struct ArcMemory* const words = arcMemory("vlm");
	memset(&hw, 0, sizeof(hw));
	hw.isArm = !strcmp(set->machine, "armwrest"), hw.hasKey = !strcmp(set->machine, "spnchout");
	if (!program || program->size < PROGRAM || !sound || sound->size < 0x10000 || !proms || proms->size < 0xC00 || !words || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	hw.rom = program->data, hw.soundRom = sound->data, hw.speechRom = (struct Vlm5030Rom) { words->data, words->size };
	hw.in[0] = arcPort("IN0"), hw.in[1] = arcPort("IN1"), hw.switches[0] = arcPort("DSW1"), hw.switches[1] = arcPort("DSW2");
	for (unsigned i = 0; i < 4 * PENS; i++) {          // two banks for each screen
		const uint8_t* const p = proms->data + (i / 512) * 0x600 + i % 512;
		unsigned const red = 15 - (p[0] & 15), green = 15 - (p[0x200] & 15), blue = 15 - (p[0x400] & 15);
		hw.colors[i / 512][i / PENS & 1][i % PENS] = red * 0x110000 | green * 0x1100 | blue * 0x11;
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut;
	arcZ80Map(&bus, 0x0000, PROGRAM - 1, hw.rom, NULL);
	arcZ80Map(&bus, 0xC000, 0xC3FF, board.kept, board.kept);
	arcZ80Map(&bus, 0xD000, 0xFFFF, board.ram, board.ram);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.stream = &tones;
	rp2a03Map(&soundBus, 0x0000, 0x07FF, board.small, board.small);
	rp2a03Map(&soundBus, 0xE000, 0xFFFF, hw.soundRom + 0xE000, NULL);

	arcOutput.width = SIDE, arcOutput.height = 2 * TALL;
	arcOutput.frameRate = (double) TICKS / FRAME, arcOutput.soundRate = SOUNDS * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 6.0;
	arcWork = (struct ArcWork) { board.ram, 0x800, 0xD000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.ram + VIDEO, 0x800, 0xD800 };
	arcWatched[2] = (struct ArcWork) { board.ram + FIRST_MAP, 0x1000, 0xE000 };
	arcWatched[3] = (struct ArcWork) { board.ram + LOWER, 0x1000, 0xF000 };
	arcWatched[4] = (struct ArcWork) { board.kept, KEPT, 0xC000 };
	arcKept = (struct ArcKept) { board.kept, KEPT };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&tones);
	arcStreamPart(&speech);
	return true;
}

static void power(void) {
	uint8_t kept[KEPT];
	memcpy(kept, board.kept, KEPT);
	memset(&board, 0, sizeof(board));
	memcpy(board.kept, kept, KEPT);
	clocksSet();
	arcZ80Power(&board.cpu);
	rp2a03Power(&board.sound, &soundBus);
	vlm5030Power(&board.speech);
	rp5c01Power(&board.calendar, 0);
	memset(board.calendar.digits[0], 0, sizeof(board.calendar.digits[0]));
	arcStreamSet(&tones, (double) CRYSTAL / SOUND_PART / RP2A03_CYCLES, arcOutput.soundRate, 0.5);
	arcStreamSet(&speech, (double) CRYSTAL / SPEECH_PART / VLM5030_CLOCKS, arcOutput.soundRate, 0.5);
	board.late = arcMameLike;              // (MAME's screens start at a blank that nobody is told of)
}

static void frame(void) {
	clocksSet();
	if (!board.late) {
		if (board.nmiOn && !board.nmiLine) {
			board.nmiLine = 1, board.cpu.nmi = 1;
		}
		rp2a03Nmi(&board.sound);
	}
	board.late = 0;
	int64_t const cycles = arcCycles(&board.clock, FRAME);
	arcZ80Run(&board.cpu, &bus, cycles);
	soundTo(FRAME);
	speechTo(FRAME);
	show();

	static int32_t sums[2 * SOUNDS], words[2 * SOUNDS];
	memset(sums, 0, sizeof(sums));
	memset(words, 0, sizeof(words));
	arcStreamMix(&tones, sums, SOUNDS);
	arcStreamMix(&speech, words, SOUNDS);
	for (unsigned i = 0; i < SOUNDS; i++) {            // the speech has an amplifier and a loudspeaker of its own
		sums[2 * i] = words[2 * i];
	}
	arcSoundFinish(sums, SOUNDS);
	arcClockFrame(&board.clock, FRAME);
	rp2a03Frame(&board.sound, arcClockFrame(&board.soundClock, FRAME));
	vlm5030Frame(&board.speech, arcClockFrame(&board.speechClock, FRAME));
	arcZ80Frame(&board.cpu, cycles);
}

static void mode(void) {
}

const struct ArcBoard punchoutBoard = { "Nintendo's boards with two screens", load, unload, power, frame, mode };
