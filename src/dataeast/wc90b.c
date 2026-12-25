/* Copyright (c) Ernesto Corvi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tecmo/wc90b.cpp (BSD-3-Clause). */

// The copies of Tecmo's board of 1989 with three Z80s: two maps of tiles of 16 x 16 dots and one of small ones, sprites of one size, and for the sound two
// YM2203s and an MSM5205 that the third processor feeds.

#include "wc90b.h"

#include <stdio.h>
#include <string.h>

#include "../msm5205.h"
#include "../tiles.h"
#include "../slices.h"
#include "crossed.h"
#include "decosound.h"

enum {
	CLOCK = 12000000, SOUND_HERTZ = 5000000, REFRESH = 60, TICKS_FRAME = CLOCK / REFRESH, LINES = 256, WIDTH = 256, HEIGHT = 224, TOP = 16, SIDE = 256,
	RAM = 0x2000, MAP = 0x1000, MOVES = 0x1000, SHARED = 0x400, SUB_RAM = 0x1000, OBJECTS = 0x800, PALETTE = 0x800, COLORS = PALETTE / 2, PENS = 16, GROUPS = 32,
	BANK = 0x800, BANKED = 0x10000, VOICE_TICKS = CLOCK / 4000,
};
enum Port { P1, P2, SWITCHES_1, SWITCHES_2, PORTS };
enum { MAIN, SUB, CPUS };
enum Layer { REAR, FRONT, LETTERS, LAYERS };

static struct {
	struct ArcZ80 cpu[CPUS];
	struct ArcClock clock;
	struct Msm5205 msm;
	int64_t voiceAt;            // when it takes its next half byte, in ticks
	uint8_t voice, voiceUpper, voiceSilent, voiceBank;
	uint8_t ram[RAM], maps[LAYERS][MAP], moves[MOVES], shared[SHARED], subRam[SUB_RAM], objects[OBJECTS], moreRam[OBJECTS], palette[PALETTE];
	uint8_t across[2], down[2], fine;  // the front map's first
	uint8_t bank[CPUS], late;
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *program[CPUS], *player;
	struct ArcTiles text, tiles, sprites;
	uint32_t hertz;
	bool league;                // the later copy, with places for how far the maps are moved in their own RAMs
} hw;
static struct ArcZ80Bus bus[CPUS];
static struct ArcStream voices;
static uint16_t dots[SIDE * SIDE], pens[3][GROUPS][PENS];
enum { SPRITE_PENS, LETTER_PENS, MAP_PENS };

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- The picture ---

static struct ArcCell mapCell(unsigned column, unsigned row, enum Layer layer) {
	const uint8_t* const map = board.maps[layer];
	unsigned const at = row * 64 + column, look = map[at];
	unsigned const group = (look & 3) + (look >> 1 & 4) + (layer == REAR ? 8 : 0);
	return (struct ArcCell) { .tile = map[MAP / 2 + at] | group << 8, .pens = pens[MAP_PENS][look >> 4 | (layer == REAR ? GROUPS / 2 : 0)] };
}
static struct ArcCell rearCell(unsigned column, unsigned row) {
	return mapCell(column, row, REAR);
}
static struct ArcCell frontCell(unsigned column, unsigned row) {
	return mapCell(column, row, FRONT);
}
static struct ArcCell textCell(unsigned column, unsigned row) {
	unsigned const at = row * 64 + column, look = board.maps[LETTERS][at];
	return (struct ArcCell) { .tile = board.maps[LETTERS][MAP / 2 + at] | (look & 7) << 8, .pens = pens[LETTER_PENS][look >> 4] };
}

static void spritesDraw(struct ArcCanvas* c, bool behind) {
	for (int at = OBJECTS - 8; at >= 0; at -= 8) {
		const uint8_t* const s = board.objects + at;
		if (!(s[3] & 0x80) == behind) {
			arcDraw(c, &hw.sprites, (s[3] & 0x3Fu) << 6 | s[0] >> 2, pens[SPRITE_PENS][s[4] >> 4], s[0] & 1, s[0] & 2, s[2] - (s[3] & 0x40 ? 0 : 256), 240 - s[1]);
		}
	}
}

static void leagueSpritesDraw(struct ArcCanvas* c, bool behind) {
	enum { LOOKS = 0x200 };
	for (int at = LOOKS - 4; at > 0; at -= 4) {
		const uint8_t* const s = board.objects + at;
		if (((s[3] & 0x10) != 0) == behind) {
			arcDraw(c, &hw.sprites, (s[3] & 15u) << 8 | s[0], pens[SPRITE_PENS][(s[LOOKS] & 7) | 8], s[3] & 0x40, s[3] & 0x80, s[2] - (s[3] & 0x20 ? 0 : 256), 240 - s[1]);
		}
	}
}

static void origins(unsigned across[LAYERS], unsigned down[LAYERS]) {
	enum { PLACE = 0xFFC, REAR_PLACE = 0xF00 };
	for (unsigned i = 0; i < LAYERS; i++) {
		if (hw.league) {
			const uint8_t* const at = i == REAR ? board.moves + REAR_PLACE : board.maps[i] + PLACE;
			across[i] = (at[0] | at[1] << 8) + 33u, down[i] = (at[2] | at[3] << 8) + 1u;
		} else if (i == LETTERS) {
			across[i] = down[i] = 0;
		} else {
			unsigned const n = i == REAR;
			across[i] = 8u * (board.across[n] & 0x7F) + 256 - (n ? 4 : 6) + (board.fine >> (n ? 0 : 3) & 7), down[i] = board.down[n] + 1u + (board.across[n] & 0x80 ? 256 : 0);
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	struct ArcCanvas canvas = { .dots = dots, .width = SIDE, .height = SIDE, .right = SIDE, .top = TOP, .bottom = TOP + HEIGHT };
	void (*const sprites)(struct ArcCanvas*, bool) = hw.league ? leagueSpritesDraw : spritesDraw;
	unsigned across[LAYERS], down[LAYERS];
	origins(across, down);
	arcMap(&canvas, &hw.tiles, 64, 32, across[REAR], down[REAR], false, false, rearCell);
	sprites(&canvas, true);
	arcMap(&canvas, &hw.tiles, 64, 32, across[FRONT], down[FRONT], false, false, frontCell);
	arcMap(&canvas, &hw.text, 64, 32, across[LETTERS], down[LETTERS], false, false, textCell);
	sprites(&canvas, false);
	static uint32_t hues[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const blue = board.palette[2 * i] & 15, low = board.palette[2 * i + 1] & 15, high = board.palette[2 * i + 1] >> 4;
		hues[i] = ((hw.league ? high : low) << 16 | (hw.league ? low : high) << 8 | blue) * 17;
	}
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		arcPicture[i] = hues[dots[TOP * SIDE + i]];
	}
}

// --- The sound ---

// With every second half byte, the upper one, the processor is asked for the next byte: the lower one is that byte's.
static void voiceTo(uint64_t ticks) {
	for (; board.voiceAt <= (int64_t) ticks; board.voiceAt += VOICE_TICKS) {
		int level = 0;
		decoSoundTo((uint64_t) board.voiceAt);
		board.voiceUpper ^= 1;
		unsigned const half = board.voiceUpper ? board.voice >> 4 : board.voice & 15;
		if (board.voiceUpper) {
			decoSoundNmi();
		}
		if (board.voiceSilent) {
			msm5205Reset(&board.msm);
		} else {
			level = msm5205Next(&board.msm, half);
		}
		arcStreamAdd(&voices, level, level);
	}
}

static void playerBank(uint8_t bank) {
	board.voiceBank = bank & 1;
	decoSoundMap(0x8000, 0xBFFF, hw.player + 0x8000 + 0x4000 * board.voiceBank);
}

static void playerWrite(uint32_t a, uint8_t data) {
	if (a == 0xE000) {
		playerBank(data);
		board.voiceSilent = (data & 8) != 0;
	} else {
		board.voice = data;
	}
}

// --- The two others' buses ---

static void bankSet(unsigned cpu, uint8_t data) {
	board.bank[cpu] = data >> 3;
	arcZ80Map(&bus[cpu], 0xF000, 0xF7FF, hw.program[cpu] + BANKED + BANK * board.bank[cpu], NULL);
}

static uint8_t mainRead(uint16_t a) {
	switch (a) {
	case 0xFD00: return (uint8_t) *hw.port[P1];
	case 0xFD02: return (uint8_t) *hw.port[P2];
	case 0xFD06: return (uint8_t) *hw.port[SWITCHES_1];
	case 0xFD08: return (uint8_t) *hw.port[SWITCHES_2];
	case 0xFD0C:
		if (!hw.league) {
			board.cpu[MAIN].irq = 0;
			return 0xFF;
		}
		return 0;
	default: return 0;
	}
}

static void mainWrite(uint16_t a, uint8_t data) {
	if (a == 0xFC00) {
		bankSet(MAIN, data);
	} else if (a == (hw.league ? 0xFD0E : 0xFD00)) {
		decoSoundLatch(nowTicks(), data);
	} else if (hw.league) {
		board.cpu[MAIN].irq = a == 0xFD0C ? 0 : board.cpu[MAIN].irq;
	} else {
		switch (a) {
		case 0xFD04: case 0xFD08: board.down[a == 0xFD08] = data; break;
		case 0xFD06: case 0xFD0A: board.across[a == 0xFD0A] = data; break;
		case 0xFD0E: board.fine = data; break;
		default: break;
		}
	}
}

static uint8_t nothing(uint16_t a) {
	(void) a;
	return 0;
}

static void subWrite(uint16_t a, uint8_t data) {
	if (a == 0xFC00) {
		bankSet(SUB, data);
	} else if (a == 0xFD0C) {
		board.cpu[SUB].irq = 0;
	}
}

// --- Loading ---

static bool tilesLoad(void) {
	static const uint8_t crossed[] = { 0, 1, 2, 5, 6, 7, 8, 9, 10, 11, 12, 3, 4 };
	const struct ArcMemory *const text = arcMemory("chargfx"), *const tiles = arcMemory("tilegfx"), *const sprites = arcMemory("spritegfx");
	if (!text || !tiles || !sprites || !romUncross(tiles->data, tiles->size, crossed, sizeof(crossed))) {
		return false;
	}
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 4, .step = 8 * 8 };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i % 8 + i / 8 * 128, l.y[i] = i * 8;
	}
	bool good = true;
	const struct ArcMemory* const all[] = { text, tiles, sprites };
	struct ArcTiles* const to[] = { &hw.text, &hw.tiles, &hw.sprites };
	for (unsigned i = 0; i < 3 && good; i++) {
		uint32_t const quarter = (uint32_t) (all[i]->size / 4);
		for (unsigned k = 0; k < 4; k++) {
			l.plane[k] = k * quarter * 8;
		}
		l.count = quarter * 8 / l.step;
		good = arcTilesLoad(to[i], all[i], &l);
		l.width = l.height = 16, l.step = 32 * 8;
	}
	return good;
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.hertz * arcCpuPercent / 100, board.clock.base = CLOCK;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= CLOCK;
	for (unsigned i = 0; i < CPUS; i++) {
		arcZ80Loaded(&board.cpu[i]);
		bankSet(i, (uint8_t) (board.bank[i] << 3));
	}
	playerBank(board.voiceBank);
	msm5205Loaded(&board.msm);
	board.voiceUpper &= 1;
	board.voiceAt = board.voiceAt < 0 || board.voiceAt > VOICE_TICKS ? 0 : board.voiceAt;
	arcStreamLoaded(&voices);
}

static void unload(void) {
	arcTilesFree(&hw.text);
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "DSW1", "DSW2" };
	static const struct DecoPlace places[] = { { 0xE000, 0xE000, DECO_BOARD }, { 0xE400, 0xE400, DECO_BOARD }, { 0xE800, 0xE801, DECO_OPN }, { 0xEC00, 0xEC01, DECO_OPN_2 },
		{ 0xF800, 0xF800, DECO_LATCH } };
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sub = arcMemory("sub"), *const player = arcMemory("audiocpu");
	if (!program || program->size < 2 * BANKED || !sub || sub->size < 2 * BANKED || !player || player->size < 0x10000 || !tilesLoad()) {
		unload();
		snprintf(problem, size, "the set lacks a ROM");
		return false;
	}
	hw.program[MAIN] = program->data, hw.program[SUB] = sub->data, hw.player = player->data;
	hw.league = !strcmp(arcGame.set->machine, "eurogael"), hw.hertz = hw.league ? 8000000 : 14318181 / 2;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < GROUPS * PENS; i++) {
		bool const clear = i % PENS == PENS - 1;
		pens[SPRITE_PENS][i / PENS][i % PENS] = clear ? ARC_CLEAR : (uint16_t) (i % 0x100);
		pens[LETTER_PENS][i / PENS][i % PENS] = clear ? ARC_CLEAR : (uint16_t) (0x100 + i % 0x100);
		pens[MAP_PENS][i / PENS][i % PENS] = clear && i / PENS < GROUPS / 2 ? ARC_CLEAR : (uint16_t) (0x200 + i);
	}
	memset(bus, 0, sizeof(bus));
	const struct {
		uint8_t cpu;
		uint16_t at;
		uint32_t size;
		uint8_t* data;
	} ram[] = { { MAIN, 0x8000, RAM, board.ram }, { MAIN, 0xA000, MAP, board.maps[FRONT] }, { MAIN, 0xC000, MAP, board.maps[REAR] }, { MAIN, 0xE000, MAP, board.maps[LETTERS] },
		{ MAIN, 0xF800, SHARED, board.shared }, { SUB, 0xC000, SUB_RAM, board.subRam }, { SUB, 0xD000, OBJECTS, board.objects }, { SUB, 0xD800, OBJECTS, board.moreRam },
		{ SUB, 0xE000, PALETTE, board.palette }, { SUB, 0xF800, SHARED, board.shared }, { MAIN, 0xD000, MOVES, board.moves } };
	unsigned watched = 0;
	for (unsigned i = 0; i < sizeof(ram) / sizeof(ram[0]) - !hw.league; i++) {
		arcZ80Map(&bus[ram[i].cpu], ram[i].at, (uint16_t) (ram[i].at + ram[i].size - 1), ram[i].data, ram[i].data);
		if (i < 5 || ram[i].data == board.objects || ram[i].data == board.palette) {
			arcWatched[watched++] = (struct ArcWork) { ram[i].data, ram[i].size, ram[i].at };
		}
	}
	arcWork = arcWatched[0];
	arcZ80Map(&bus[MAIN], 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus[SUB], 0x0000, 0xBFFF, sub->data, NULL);
	arcZ80Map(&bus[SUB], 0xE800, 0xEFFF, sub->data + 0xE800, NULL);
	bus[MAIN].readOther = mainRead, bus[MAIN].writeOther = mainWrite;
	bus[SUB].readOther = nothing, bus[SUB].writeOther = subWrite;
	decoSoundLoad(&(struct DecoSound) { .cpu = DECO_Z80, .hertz = SOUND_HERTZ, .program = player->data, .ramFrom = 0xF000, .ramSize = 0x800, .places = places,
		.count = sizeof(places) / sizeof(places[0]), .opn = hw.league ? 4000000 : 1250000, .opnTwice = true, .fmGain = 0.40, .psgGain = 0.40, .latchIrq = true,
		.write = playerWrite }, CLOCK);
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = (double) CLOCK / TICKS_FRAME;
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&voices);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	for (unsigned i = 0; i < CPUS; i++) {
		arcZ80Power(&board.cpu[i]);
		board.cpu[i].event = INT64_MAX;
		bankSet(i, 0);
	}
	decoSoundPower();
	playerBank(0);
	msm5205Reset(&board.msm);
	arcStreamSet(&voices, (double) CLOCK / VOICE_TICKS, arcOutput.soundRate, 8 * 0.20);
	board.voiceAt = VOICE_TICKS;
	board.late = arcMameLike;  // (MAME starts with the blank, but asks at the start of the next one)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (!board.late) {
		board.cpu[MAIN].irq = board.cpu[SUB].irq = 1;
	}
	board.late = 0;
	for (unsigned i = 1; i <= LINES; i++) {
		uint64_t const to = (uint64_t) TICKS_FRAME * i / LINES;
		arcZ80Run(&board.cpu[MAIN], &bus[MAIN], cyclesBefore(&board.clock, to, REFRESH));
		arcZ80Run(&board.cpu[SUB], &bus[SUB], cyclesBefore(&board.clock, to, REFRESH));
		voiceTo(to);
		decoSoundTo(to);
	}
	show();
	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const n = decoSoundFrame(TICKS_FRAME, sums);
	arcStreamMix(&voices, sums, n);
	arcSoundFinish(sums, n);
	board.voiceAt -= TICKS_FRAME;
	int64_t const cycles = arcClockFrame(&board.clock, TICKS_FRAME);
	arcZ80Frame(&board.cpu[MAIN], cycles);
	arcZ80Frame(&board.cpu[SUB], cycles);
}

static void mode(void) {
}

const struct ArcBoard wc90bBoard = { "The copies of Tecmo's board of 1989 with three Z80s", load, unload, power, frame, mode };
