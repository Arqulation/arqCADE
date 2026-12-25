/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tecmo/tbowl.cpp (BSD-3-Clause). */

// Tecmo's board of 1987 with two screens side by side, for four players. One Z80 has the inputs and three maps, a second one the sprites and the palette;
// a third plays two YM3812s and two MSM5205s, which find their voices in ROMs of their own.

#include "tbowl.h"

#include <stdio.h>
#include <string.h>

#include "../arcade.h"
#include "../msm5205.h"
#include "../tiles.h"
#include "../ym3812.h"
#include "../slices.h"
#include "decosound.h"
#include "tecmospr.h"

enum {
	CLOCK = 24000000, HERTZ = 8000000, SOUND_HERTZ = 4000000, REFRESH = 60, TICKS_FRAME = CLOCK / REFRESH, LINES = 256, HEIGHT = 224, TOP = 16, SIDE = 256, WIDE = 2 * SIDE,
	RAM = 0x2000, MAP = 0x2000, TEXT = 0x1000, SHARED = 0x400, SUB_RAM = 0x1800, OBJECTS = 0x800, PALETTE = 0x1000, COLORS = 0x400, PENS = 16, GROUPS = 16,
	BANK = 0x800, BANKED = 0x10000, VOICES = 2, VOICE_TICKS = CLOCK / 8000, VOICE_ROM = 0x10000,
};
enum Port { P1, P2, P3, P4, SYSTEM, SWITCHES_1, SWITCHES_2, SWITCHES_3, PORTS };
enum { MAIN, SUB, CPUS };
enum Layer { REAR, FRONT, LETTERS, LAYERS };

static struct {
	struct ArcZ80 cpu[CPUS];
	struct ArcClock clock, soundClock;
	struct Ym3812 opl;          // the second one: the first is with the sound's processor
	struct Voice {
		struct Msm5205 msm;
		uint32_t from, to;      // where it is, and where it ends
		uint8_t data, lower;    // the byte, and whether its lower half comes next
		uint8_t volume, silent;
	} voice[VOICES];
	int64_t voiceAt;            // when they take their next half bytes, in ticks
	uint8_t ram[RAM], maps[2][MAP], text[TEXT], shared[SHARED], subRam[SUB_RAM], objects[OBJECTS], palette[PALETTE];
	uint16_t across[2], down[2];
	uint8_t bank[CPUS], late;
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *program[CPUS], *voices;
	struct ArcTiles text, tiles, sprites;
	unsigned first;             // the first dot that is seen: the left screen's or the right one's
} hw;
static struct ArcZ80Bus bus[CPUS];
static struct ArcStream notes, voice;
static uint16_t dots[SIDE * WIDE], pens[LAYERS + 1][GROUPS][PENS];
enum { SPRITE_PENS = LAYERS };

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- The picture: both screens at once, as one that is twice as wide ---

static struct ArcCell mapCell(unsigned column, unsigned row, enum Layer layer) {
	enum { UPPER_HALF = 0x400 };        // the front map's tiles are the other ones first
	const uint8_t* const map = board.maps[layer];
	unsigned const at = row * 128 + column;
	uint8_t const look = map[MAP / 2 + at];
	return (struct ArcCell) { .tile = (map[at] | (look & 15u) << 8) ^ (layer == FRONT ? UPPER_HALF : 0), .pens = pens[layer][look >> 4] };
}
static struct ArcCell rearCell(unsigned column, unsigned row) {
	return mapCell(column, row, REAR);
}
static struct ArcCell frontCell(unsigned column, unsigned row) {
	return mapCell(column, row, FRONT);
}
static struct ArcCell textCell(unsigned column, unsigned row) {
	unsigned const at = row * 64 + column;
	uint8_t const look = board.text[TEXT / 2 + at];
	return (struct ArcCell) { .tile = board.text[at] | (look & 7u) << 8, .pens = pens[LETTERS][look >> 4] };
}

static void spritesDraw(struct ArcCanvas* c) {
	for (const uint8_t* s = board.objects; s < board.objects + OBJECTS; s += 8) {
		if (!(s[0] & 0x80)) {
			continue;
		}
		int const x = s[6] | (s[4] & 3) << 8, y = s[5] | (s[4] & 0x10) << 4;
		for (unsigned i = 0; i < 4; i++) {  // (they are cut at the edges of 1024 x 512 dots, and go on at the other ones)
			tecmoSpriteDraw(c, &hw.sprites, &(struct TecmoSprite) { .tile = s[1] << 8 | s[2], .across = (uint8_t) (1u << (s[0] & 3)), .down = (uint8_t) (1u << (s[0] >> 2 & 3)),
				.flipX = s[0] & 0x20, .x = x - (i & 1 ? 0x400 : 0), .y = y - (i & 2 ? 0x200 : 0), .pens = pens[SPRITE_PENS][s[3] & 15] });
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	enum { NOTHING = 0x100 };
	struct ArcCanvas canvas = { .dots = dots, .width = WIDE, .height = SIDE };
	arcCanvasStart(&canvas, NOTHING);
	canvas.right = WIDE, canvas.top = TOP, canvas.bottom = TOP + HEIGHT;
	arcMap(&canvas, &hw.tiles, 128, 32, board.across[REAR], board.down[REAR], false, false, rearCell);
	spritesDraw(&canvas);
	arcMap(&canvas, &hw.tiles, 128, 32, board.across[FRONT], board.down[FRONT], false, false, frontCell);
	arcMap(&canvas, &hw.text, 64, 32, 0, 0, false, false, textCell);
	static uint32_t hues[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		uint8_t const blue = board.palette[2 * i] & 15, two = board.palette[2 * i + 1];
		hues[i] = ((two >> 4u) << 16 | (two & 15u) << 8 | blue) * 17;
	}
	unsigned const width = (unsigned) arcOutput.width;
	for (unsigned y = 0; y < HEIGHT; y++) {
		const uint16_t* const from = dots + (TOP + y) * WIDE + hw.first;
		for (unsigned x = 0; x < width; x++) {
			arcPicture[y * width + x] = hues[from[x]];
		}
	}
}

// --- The sound ---

static int voiceNext(struct Voice* v, unsigned n) {
	enum { LOUDEST = 127, FINER = 8 };
	unsigned half;
	if (v->from >= v->to || v->from >= VOICE_ROM) {
		v->silent = 1;
	}
	if (v->silent) {
		msm5205Reset(&v->msm);
		return 0;
	}
	if (v->lower) {
		half = v->data & 15;
	} else {
		v->data = hw.voices[n * VOICE_ROM + v->from++];
		half = v->data >> 4;
	}
	v->lower ^= 1;
	return msm5205Next(&v->msm, half) * FINER * v->volume / LOUDEST;
}

static void voicesTo(uint64_t ticks) {
	for (; board.voiceAt <= (int64_t) ticks; board.voiceAt += VOICE_TICKS) {
		int const level = voiceNext(&board.voice[0], 0) + voiceNext(&board.voice[1], 1);
		arcStreamAdd(&voice, level, level);
	}
}

static void oplTo(uint64_t ticks) {
	ym3812To(&board.opl, arcCycles(&board.soundClock, ticks), &notes);
}

static uint8_t playerRead(uint32_t a) {
	return a == 0xE010 ? decoSoundLatched() : 0;
}

static void playerWrite(uint32_t a, uint8_t data) {
	uint64_t const now = decoSoundNow();
	struct Voice* const v = &board.voice[a & 1];
	if (a < 0xE000) {
		oplTo(now);
		ym3812Write(&board.opl, a & 1, data);
		return;
	}
	voicesTo(now);
	switch (a) {
	case 0xE000: case 0xE001: v->to = (data + 1u) << 8; break;
	case 0xE002: case 0xE003: v->from = (uint32_t) data << 8, v->silent = 0; break;
	case 0xE004: case 0xE005: v->volume = data & 127; break;
	case 0xE006: decoSoundTaken(); break;
	default: break;
	}
}

// --- The two others' buses ---

static void bankSet(unsigned cpu, uint8_t data) {
	board.bank[cpu] = data >> 3;
	arcZ80Map(&bus[cpu], 0xF000, 0xF7FF, hw.program[cpu] + BANKED + BANK * board.bank[cpu], NULL);
}

static uint8_t mainRead(uint16_t a) {
	static const uint8_t which[] = { P1, P2, P3, P4, PORTS, PORTS, PORTS, SYSTEM, SWITCHES_1, SWITCHES_2, SWITCHES_3 };
	unsigned const at = a - 0xFC00u;
	return at < sizeof(which) && which[at] < PORTS ? (uint8_t) *hw.port[which[at]] : 0;
}

static void half(uint16_t* to, unsigned upper, uint8_t data) {
	*to = (uint16_t) (upper ? (*to & 0xFF) | data << 8 : (*to & 0xFF00) | data);
}

static void mainWrite(uint16_t a, uint8_t data) {
	if (a == 0xFC00) {
		bankSet(MAIN, data);
	} else if (a == 0xFC0D) {
		decoSoundLatch(nowTicks(), data);
	} else if (a >= 0xFC10 && a < 0xFC18) {
		enum Layer const layer = a & 4 ? REAR : FRONT;
		half(a & 2 ? &board.down[layer] : &board.across[layer], a & 1, data);
	}
}

static uint8_t nothing(uint16_t a) {
	(void) a;
	return 0;
}

static void subWrite(uint16_t a, uint8_t data) {
	if (a == 0xFC00) {
		bankSet(SUB, data);
	} else if (a == 0xFC02) {
		board.cpu[MAIN].nmi = 1;
	}
}

static void mainTaken(void) {
	board.cpu[MAIN].irq = 0;
}
static void subTaken(void) {
	board.cpu[SUB].irq = 0;
}

// --- Loading ---

static bool tilesLoad(void) {
	const struct ArcMemory *const text = arcMemory("characters"), *const tiles = arcMemory("bg_tiles"), *const sprites = arcMemory("sprites");
	if (!text || !tiles || !sprites) {
		return false;
	}
	struct ArcLayout small = { .width = 8, .height = 8, .planes = 4, .step = 32 * 8, .plane = { 0, 1, 2, 3 } }, large = small;
	large.width = large.height = 16, large.step = 128 * 8, large.count = (uint32_t) (tiles->size / 128);
	for (unsigned i = 0; i < 16; i++) {
		small.x[i % 8] = i % 8 * 4, small.y[i % 8] = i % 8 * 32;
		large.x[i] = i % 8 * 4 + i / 8 * 256, large.y[i] = i % 8 * 32 + i / 8 * 512;
	}
	small.count = (uint32_t) (text->size / 32);
	bool const good = arcTilesLoad(&hw.text, text, &small) && arcTilesLoad(&hw.tiles, tiles, &large);
	small.count = (uint32_t) (sprites->size / 32);
	return good && arcTilesLoad(&hw.sprites, sprites, &small);
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = CLOCK;
	board.soundClock.hertz = SOUND_HERTZ, board.soundClock.base = CLOCK;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= CLOCK, board.soundClock.rest %= CLOCK;
	for (unsigned i = 0; i < CPUS; i++) {
		arcZ80Loaded(&board.cpu[i]);
		bankSet(i, (uint8_t) (board.bank[i] << 3));
	}
	for (unsigned i = 0; i < VOICES; i++) {
		msm5205Loaded(&board.voice[i].msm);
		board.voice[i].lower &= 1, board.voice[i].volume &= 127;
	}
	board.voiceAt = board.voiceAt < 0 || board.voiceAt > VOICE_TICKS ? 0 : board.voiceAt;
	ym3812Loaded(&board.opl);
	arcStreamLoaded(&notes);
	arcStreamLoaded(&voice);
}

static void unload(void) {
	arcTilesFree(&hw.text);
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "P3", "P4", "SYSTEM", "DSW1", "DSW2", "DSW3" };
	static const struct DecoPlace places[] = { { 0xD000, 0xD001, DECO_OPL }, { 0xD800, 0xD801, DECO_BOARD }, { 0xE000, 0xE007, DECO_BOARD }, { 0xE010, 0xE010, DECO_BOARD } };
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sub = arcMemory("sub"), *const player = arcMemory("audiocpu"), *const voices = arcMemory("adpcm");
	if (!program || program->size < 2 * BANKED || !sub || sub->size < 2 * BANKED || !player || player->size < 0x8000 || !voices || voices->size < VOICES * VOICE_ROM || !tilesLoad()) {
		unload();
		snprintf(problem, size, "the set lacks a ROM");
		return false;
	}
	hw.program[MAIN] = program->data, hw.program[SUB] = sub->data, hw.voices = voices->data;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	static const uint16_t first[LAYERS + 1] = { [REAR] = 0x300, [FRONT] = 0x200, [LETTERS] = 0x100, [SPRITE_PENS] = 0 };
	for (unsigned set = 0; set <= LAYERS; set++) {
		for (unsigned i = 0; i < GROUPS * PENS; i++) {
			pens[set][i / PENS][i % PENS] = i % PENS ? (uint16_t) (first[set] + i) : ARC_CLEAR;
		}
	}
	memset(bus, 0, sizeof(bus));
	const struct {
		uint8_t cpu;
		uint16_t at;
		uint32_t size;
		uint8_t* data;
	} ram[] = { { MAIN, 0x8000, RAM, board.ram }, { MAIN, 0xA000, MAP, board.maps[FRONT] }, { MAIN, 0xC000, MAP, board.maps[REAR] }, { MAIN, 0xE000, TEXT, board.text },
		{ MAIN, 0xF800, SHARED, board.shared }, { SUB, 0xC000, SUB_RAM, board.subRam }, { SUB, 0xD800, OBJECTS, board.objects }, { SUB, 0xE000, PALETTE, board.palette },
		{ SUB, 0xF800, SHARED, board.shared } };
	unsigned watched = 0;
	for (unsigned i = 0; i < sizeof(ram) / sizeof(ram[0]); i++) {
		arcZ80Map(&bus[ram[i].cpu], ram[i].at, (uint16_t) (ram[i].at + ram[i].size - 1), ram[i].data, ram[i].data);
		if (ram[i].cpu == MAIN || ram[i].data == board.objects || ram[i].data == board.palette) {
			arcWatched[watched++] = (struct ArcWork) { ram[i].data, ram[i].size, ram[i].at };
		}
	}
	arcWork = arcWatched[0];
	arcZ80Map(&bus[MAIN], 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus[SUB], 0x0000, 0xBFFF, sub->data, NULL);
	bus[MAIN].readOther = mainRead, bus[MAIN].writeOther = mainWrite, bus[MAIN].acknowledge = mainTaken;
	bus[SUB].readOther = nothing, bus[SUB].writeOther = subWrite, bus[SUB].acknowledge = subTaken;
	decoSoundLoad(&(struct DecoSound) { .cpu = DECO_Z80, .hertz = SOUND_HERTZ, .program = player->data, .ramFrom = 0xC000, .ramSize = 0x800, .places = places,
		.count = sizeof(places) / sizeof(places[0]), .opl = SOUND_HERTZ, .opl2 = true, .oplAsks = true, .oplGain = 0.80, .latchNmi = true, .read = playerRead, .write = playerWrite }, CLOCK);
	arcOutput.width = WIDE, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) CLOCK / TICKS_FRAME;
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	arcStreamPart(&voice);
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
	ym3812Power(&board.opl);
	arcStreamSet(&notes, (double) SOUND_HERTZ / YM3812_SAMPLE, arcOutput.soundRate, 0.80);
	arcStreamSet(&voice, (double) CLOCK / VOICE_TICKS, arcOutput.soundRate, 0.50);
	board.voice[0].volume = board.voice[1].volume = 127;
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
		decoSoundTo(to);
	}
	show();
	voicesTo(TICKS_FRAME);
	oplTo(TICKS_FRAME);
	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const n = decoSoundFrame(TICKS_FRAME, sums);
	arcStreamMix(&notes, sums, n);
	arcStreamMix(&voice, sums, n);
	arcSoundFinish(sums, n);
	board.voiceAt -= TICKS_FRAME;
	int64_t const cycles = arcClockFrame(&board.clock, TICKS_FRAME);
	arcZ80Frame(&board.cpu[MAIN], cycles);
	arcZ80Frame(&board.cpu[SUB], cycles);
	ym3812Frame(&board.opl, arcClockFrame(&board.soundClock, TICKS_FRAME));
}

static void mode(void) {        // both screens side by side, or one of them. (MAME's script looks at the first)
	bool const all = arcScreens == ARC_SCREENS_ALL && !arcMameLike;
	hw.first = arcScreens == ARC_SCREENS_SECOND && !arcMameLike ? SIDE : 0;
	arcOutput.width = all ? WIDE : SIDE, arcOutput.aspect = all ? 8.0 / 3.0 : 4.0 / 3.0;
}

const struct ArcBoard tbowlBoard = { "Tecmo's board of 1987 with two screens", load, unload, power, frame, mode };
