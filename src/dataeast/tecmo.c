/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tecmo/tecmo.cpp (BSD-3-Clause). */

// Tecmo's boards of 1986 to 1988: a Z80, two maps of tiles of 16 x 16 dots with a map of small ones over them, chained sprites, and a second Z80 with a
// YM3526 or a YM3812 and, but for the copies, an MSM5205 that plays from a ROM of its own.

#include "tecmo.h"

#include <stdio.h>
#include <string.h>

#include "../msm5205.h"
#include "../tiles.h"
#include "decosound.h"
#include "tecmospr.h"

enum {
	CRYSTAL = 24000000, LINES = 264, TICKS_LINE = 384 * 4, TICKS_FRAME = LINES * TICKS_LINE, WIDTH = 256, HEIGHT = 224, TOP = 16, BOTTOM = TOP + HEIGHT, SIDE = 256,
	RAM = 0x1000, TEXT = 0x800, MAP = 0x400, OBJECTS = 0x800, COLORS = 0x400, PALETTE = 2 * COLORS, BANKS = 32, BANK = 0x800, GROUPS = 16, PENS = 16,
	LEVEL = 12,                 // a dot's number has here what covers it: 1 is the rear map, 2 the front one, 3 the text; a sprite's, what it is behind
	VOICE_FULL = 8, VOLUME = 15,
};
enum Port { P1, B1, P2, B2, SYSTEM_0, SYSTEM_1, DIPS_A, DIPS_B, SYSTEM_2, SYSTEM_3, PORTS };
enum Kind { OLDEST, MIDDLE, YOUNGEST };  // of the tiles' and the sprites' numbers

struct Machine {
	const char* name;
	enum Kind kind;
	uint32_t crystal, hertz;    // the picture's and the sound's, and the main processor's
	uint16_t ram, text, front, rear, objects, palette;
	uint16_t voiceTicks;        // from one half byte to the next of the MSM5205, or 0 without one
	bool opl2, patches;         // a YM3812; and 128 bytes of RAM in the middle of the player's program
};

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	struct Msm5205 msm;
	int64_t voiceAt;            // when it takes its next half byte
	uint8_t ram[RAM], text[TEXT], front[MAP], rear[MAP], objects[OBJECTS], palette[PALETTE];
	uint8_t scroll[6];          // the front map's across, in two bytes, and down; then the rear one's
	uint8_t bank, turned, late;
	uint8_t patch[256];         // the page of the player's program with RAM in it
	uint16_t voicePlace;
	uint8_t voiceEnd, voiceLower, voiceOn, volume, nibble;
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t* program;
	const struct ArcMemory *voice, *player;
	struct ArcTiles text, front, rear, sprites;
	unsigned drawn;             // up to this line of the picture
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream voiceStream;
static uint16_t dots[SIDE * SIDE], spriteDots[SIDE * SIDE];
static struct ArcCanvas under = { .dots = dots, .width = SIDE, .height = SIDE, .right = SIDE }, over = { .dots = spriteDots, .width = SIDE, .height = SIDE, .right = SIDE };
static uint16_t tilePens[3][GROUPS][PENS];

static const struct Machine machines[] = {
	{ "rygar", OLDEST, CRYSTAL, CRYSTAL / 4, 0xC000, 0xD000, 0xD800, 0xDC00, 0xE000, 0xE800, .voiceTicks = 2880 },
	{ "gemini", YOUNGEST, CRYSTAL, 8000000, 0xC000, 0xD000, 0xD800, 0xDC00, 0xE800, 0xE000, .voiceTicks = 3000, .opl2 = true },
	{ "geminib", YOUNGEST, 24180000, 8000000, 0xC000, 0xD000, 0xD800, 0xDC00, 0xE800, 0xE000, .opl2 = true },
	{ "backfirtb", YOUNGEST, CRYSTAL, 8000000, 0xC000, 0xD000, 0xD800, 0xDC00, 0xE800, 0xE000, .opl2 = true, .patches = true },
	{ "silkworm", MIDDLE, CRYSTAL, 8000000, 0xD000, 0xC800, 0xC400, 0xC000, 0xE000, 0xE800, .voiceTicks = 3000, .opl2 = true },
	{ "silkwormj", MIDDLE, CRYSTAL, 8000000, 0xD000, 0xC800, 0xC400, 0xC000, 0xE000, 0xE800, .voiceTicks = 3000, .opl2 = true, .patches = true },
	{ "silkwormp", MIDDLE, CRYSTAL, 8000000, 0xD000, 0xC800, 0xC400, 0xC000, 0xE000, 0xE800, .opl2 = true, .patches = true },
};

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- The picture ---

static struct ArcCell textCell(unsigned column, unsigned row) {
	unsigned const at = row * 32 + column;
	uint8_t const look = board.text[at + TEXT / 2];
	return (struct ArcCell) { .tile = board.text[at] | (look & 3u) << 8, .pens = tilePens[0][look >> 4] };
}

static struct ArcCell mapCell(const uint8_t* map, unsigned at, unsigned level) {
	uint8_t const look = map[at + MAP / 2];
	bool const other = hw.machine->kind == YOUNGEST;
	return (struct ArcCell) { .tile = map[at] | (other ? look >> 4 & 7u : look & 7u) << 8, .pens = tilePens[level][other ? look & 15 : look >> 4] };
}
static struct ArcCell frontCell(unsigned column, unsigned row) {
	return mapCell(board.front, row * 32 + column, 1);
}
static struct ArcCell rearCell(unsigned column, unsigned row) {
	return mapCell(board.rear, row * 32 + column, 2);
}

static void spritesDraw(void) {
	enum { SHOWN = 4 };
	for (const uint8_t* s = board.objects; s < board.objects + OBJECTS; s += 8) {
		if (s[0] & SHOWN) {
			unsigned const size = s[2] & 3, side = 1u << size;
			uint32_t const upper = hw.machine->kind == OLDEST ? (s[0] & 0xF0u) << 4 : (s[0] & 0xF8u) << 5;
			uint16_t pens[PENS] = { ARC_CLEAR };
			for (unsigned i = 1; i < PENS; i++) {
				pens[i] = (uint16_t) ((s[3] >> 6) << LEVEL | (s[3] & 15) << 4 | i);
			}
			tecmoSpriteDraw(&over, &hw.sprites, &(struct TecmoSprite) { .tile = (s[1] | upper) & ~((1u << 2 * size) - 1), .across = (uint8_t) side, .down = (uint8_t) side,
				.flipX = s[0] & 1, .flipY = s[0] & 2, .x = s[5] - ((s[3] & 0x10) << 4), .y = s[4] - ((s[3] & 0x20) << 3), .pens = pens });
		}
	}
}

// The picture up to that line, without it, with what is set now. (A program that has it turned round counts from another place in the maps.)
static void drawTo(unsigned line) {
	enum { AHEAD = 48, AHEAD_TURNED = 208, LEVELS = 3 };
	unsigned const from = hw.drawn, to = line > BOTTOM ? BOTTOM : line;
	if (from >= to) {
		return;
	}
	hw.drawn = to;
	unsigned const ahead = board.turned ? AHEAD_TURNED : AHEAD;
	under.top = over.top = (int) (board.turned ? SIDE - to : from), under.bottom = over.bottom = (int) (board.turned ? SIDE - from : to);
	for (int y = under.top; y < under.bottom; y++) {
		for (unsigned x = 0; x < SIDE; x++) {
			dots[y * SIDE + x] = COLORS / 4, spriteDots[y * SIDE + x] = ARC_CLEAR;
		}
	}
	const uint8_t* const s = board.scroll;
	arcMap(&under, &hw.rear, 32, 16, (s[3] | s[4] << 8) + ahead, s[5], false, false, rearCell);
	arcMap(&under, &hw.front, 32, 16, (s[0] | s[1] << 8) + ahead, s[2], false, false, frontCell);
	arcMap(&under, &hw.text, 32, 32, 0, 0, false, false, textCell);
	spritesDraw();
	for (int i = under.top * SIDE; i < under.bottom * SIDE; i++) {
		if (spriteDots[i] != ARC_CLEAR && (spriteDots[i] >> LEVEL) + (dots[i] >> LEVEL) <= LEVELS) {
			dots[i] = spriteDots[i];
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint32_t hues[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		uint8_t const blue = board.palette[2 * i] & 15, two = board.palette[2 * i + 1];
		hues[i] = ((two >> 4u) << 16 | (two & 15u) << 8 | blue) * 17;
	}
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		unsigned const at = TOP * SIDE + i;
		arcPicture[i] = hues[dots[board.turned ? SIDE * SIDE - 1 - at : at] & (COLORS - 1)];
	}
}

// --- The main processor's bus ---

static void bankMap(void) {
	arcZ80Map(&bus, 0xF000, 0xF7FF, hw.program + 0x10000 + BANK * (uint32_t) board.bank, NULL);
}

static uint8_t readOther(uint16_t a) {
	if (a >= 0xF800 && a <= 0xF805) {
		return (uint8_t) *hw.port[P1 + a - 0xF800];
	}
	switch (a) {
	case 0xF806: return *hw.port[DIPS_A] & 15;
	case 0xF807: return *hw.port[DIPS_A] >> 4 & 15;
	case 0xF808: return *hw.port[DIPS_B] & 15;
	case 0xF809: return *hw.port[DIPS_B] >> 4 & 15;
	case 0xF80E: return hw.machine->kind == MIDDLE ? (uint8_t) *hw.port[SYSTEM_3] : 0;
	case 0xF80F: return (uint8_t) *hw.port[SYSTEM_2];
	default: return 0;
	}
}

static void writeOther(uint16_t a, uint8_t data) {
	uint64_t const now = nowTicks();
	if (a >= 0xF800 && a <= 0xF805) {
		unsigned const line = (unsigned) (now / TICKS_LINE) + BOTTOM;
		if (line >= LINES) {         // (before that the picture's lines are still to come)
			drawTo(line - LINES + 1);
		}
		board.scroll[a - 0xF800] = data;
	} else if (a == 0xF806) {
		decoSoundLatch(now, data);
	} else if (a == 0xF807) {
		board.turned = data & 1;
	} else if (a == 0xF808) {
		board.bank = data >> 3;
		bankMap();
	}
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The voice ---

// The chip counts on by itself. It asks for a half byte in the middle of each period, and takes it at the end.
static void voiceTo(uint64_t ticks) {
	int64_t const half = hw.machine->voiceTicks / 2;
	for (; half && board.voiceAt <= (int64_t) ticks; board.voiceAt += 2 * half) {
		int level = 0;
		if (board.voiceOn) {
			uint8_t const data = hw.voice->data[board.voicePlace % hw.voice->size];
			board.nibble = board.voiceLower ? data & 15 : data >> 4;
			if (board.voiceLower) {
				bool const last = (board.voicePlace & 0xFF) == 0xFF && board.voicePlace >> 8 == board.voiceEnd;
				board.voicePlace++;
				board.voiceOn = !last;
			}
			board.voiceLower ^= 1;
		}
		if (board.voiceOn) {
			level = msm5205Next(&board.msm, board.nibble) * board.volume;
		} else {
			msm5205Reset(&board.msm);
		}
		arcStreamAdd(&voiceStream, level, level);
	}
}

static uint8_t playerRead(uint32_t address) {
	return address == 0xC000 ? decoSoundLatched() : 0;
}

static void playerWrite(uint32_t address, uint8_t data) {
	voiceTo(decoSoundNow());
	switch (address) {
	case 0xC000: board.voicePlace = (uint16_t) (data << 8), board.voiceLower = 0, board.voiceOn = 1; break;
	case 0xC400: case 0xD000: board.voiceEnd = data; break;
	case 0xC800: case 0xE000: board.volume = data & VOLUME; break;
	case 0xCC00: case 0xF000: decoSoundTaken(); break;
	default: board.patch[address & 0xFF] = data; break;
	}
}

static const struct DecoPlace placesOld[] = { { 0x8000, 0x8001, DECO_OPL }, { 0xC000, 0xC000, DECO_BOARD }, { 0xD000, 0xD000, DECO_BOARD }, { 0xE000, 0xE000, DECO_BOARD },
	{ 0xF000, 0xF000, DECO_BOARD } };
static const struct DecoPlace places[] = { { 0xA000, 0xA001, DECO_OPL }, { 0xC000, 0xC000, DECO_BOARD }, { 0xC400, 0xC400, DECO_BOARD }, { 0xC800, 0xC800, DECO_BOARD },
	{ 0xCC00, 0xCC00, DECO_BOARD }, { 0x2000, 0x207F, DECO_BOARD } };

// --- Loading ---

static bool tilesLoad(void) {
	const struct ArcMemory *const text = arcMemory("txtiles"), *const front = arcMemory("fgtiles"), *const rear = arcMemory("bgtiles"), *const sprites = arcMemory("sprites");
	if (!text || !front || !rear || !sprites) {
		return false;
	}
	struct ArcLayout small = { .width = 8, .height = 8, .planes = 4, .step = 32 * 8, .plane = { 0, 1, 2, 3 } }, large = small;
	large.width = large.height = 16, large.step = 128 * 8;
	for (unsigned i = 0; i < 16; i++) {
		small.x[i % 8] = i % 8 * 4, small.y[i % 8] = i % 8 * 32;
		large.x[i] = i % 8 * 4 + i / 8 * 256, large.y[i] = i % 8 * 32 + i / 8 * 512;
	}
	small.count = (uint32_t) (text->size / 32);
	bool good = arcTilesLoad(&hw.text, text, &small);
	small.count = (uint32_t) (sprites->size / 32);
	good = good && arcTilesLoad(&hw.sprites, sprites, &small);
	large.count = (uint32_t) (front->size / 128);
	good = good && arcTilesLoad(&hw.front, front, &large);
	large.count = (uint32_t) (rear->size / 128);
	return good && arcTilesLoad(&hw.rear, rear, &large);
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.clock.base = hw.machine->crystal;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	msm5205Loaded(&board.msm);
	clocksSet();
	board.clock.rest %= board.clock.base;
	board.bank %= BANKS, board.turned &= 1, board.voiceOn &= 1, board.voiceLower &= 1;
	board.voiceAt = board.voiceAt < 0 || board.voiceAt > hw.machine->voiceTicks ? 0 : board.voiceAt;
	bankMap();
	if (hw.machine->voiceTicks) {
		arcStreamLoaded(&voiceStream);
	}
}

static void unload(void) {
	arcTilesFree(&hw.text);
	arcTilesFree(&hw.front);
	arcTilesFree(&hw.rear);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static void soundLoad(void) {
	const struct Machine* const m = hw.machine;
	bool const old = m->kind == OLDEST;
	struct DecoSound sound = { .cpu = DECO_Z80, .hertz = m->crystal / 6, .program = hw.player->data, .programTo = old ? 0x3FFF : 0x7FFF, .ramFrom = old ? 0x4000 : 0x8000,
		.ramSize = 0x800, .places = old ? placesOld : places, .opl = m->crystal / 6, .opl2 = m->opl2, .oplGain = m->opl2 ? 0.33 : 1.0, .oplAsks = true, .latchNmi = true,
		.read = playerRead, .write = playerWrite };
	sound.count = old ? sizeof(placesOld) / sizeof(placesOld[0]) : sizeof(places) / sizeof(places[0]) - (m->patches ? 0 : 1);
	decoSoundLoad(&sound, m->crystal);
	if (m->patches) {
		decoSoundMap(0x2000, 0x20FF, board.patch);
	}
	if (m->voiceTicks) {
		arcStreamPart(&voiceStream);
	}
}

static void pensMake(void) {
	for (unsigned level = 0; level < 3; level++) {
		for (unsigned i = 0; i < GROUPS * PENS; i++) {
			tilePens[level][i / PENS][i % PENS] = i % PENS ? (uint16_t) ((3 - level) << LEVEL | ((level + 1) * 0x100 + i)) : ARC_CLEAR;
		}
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "JOY1", "BUTTONS1", "JOY2", "BUTTONS2", "SYS_0", "SYS_1", "DSWA", "DSWB", "SYS_2", "SYS_3" };
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(arcGame.set->machine, machines[i].name) ? hw.machine : &machines[i];
	}
	const struct ArcMemory* const program = arcMemory("maincpu");
	hw.player = arcMemory("soundcpu"), hw.voice = arcMemory("adpcm");
	if (!hw.machine || !program || program->size < 0x10000 + BANKS * BANK || !hw.player || hw.player->size < 0x8000 || (hw.machine->voiceTicks && !hw.voice) || !tilesLoad()) {
		unload();
		snprintf(problem, size, "the set lacks a ROM");
		return false;
	}
	hw.program = program->data;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	pensMake();
	const struct Machine* const m = hw.machine;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0xBFFF, program->data, NULL);
	arcZ80Map(&bus, m->ram, (uint16_t) (m->ram + RAM - 1), board.ram, board.ram);
	arcZ80Map(&bus, m->text, (uint16_t) (m->text + TEXT - 1), board.text, board.text);
	arcZ80Map(&bus, m->front, (uint16_t) (m->front + MAP - 1), board.front, board.front);
	arcZ80Map(&bus, m->rear, (uint16_t) (m->rear + MAP - 1), board.rear, board.rear);
	arcZ80Map(&bus, m->objects, (uint16_t) (m->objects + OBJECTS - 1), board.objects, board.objects);
	arcZ80Map(&bus, m->palette, (uint16_t) (m->palette + PALETTE - 1), board.palette, board.palette);
	soundLoad();
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = (double) m->crystal / TICKS_FRAME;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, m->ram };
	arcWatched[1] = (struct ArcWork) { board.text, TEXT, m->text };
	arcWatched[2] = (struct ArcWork) { board.front, MAP, m->front };
	arcWatched[3] = (struct ArcWork) { board.rear, MAP, m->rear };
	arcWatched[4] = (struct ArcWork) { board.objects, OBJECTS, m->objects };
	arcWatched[5] = (struct ArcWork) { board.palette, PALETTE, m->palette };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	const struct Machine* const m = hw.machine;
	memset(&board, 0, sizeof(board));
	clocksSet();
	bankMap();
	arcZ80Power(&board.cpu);
	board.cpu.event = INT64_MAX;
	decoSoundPower();
	msm5205Reset(&board.msm);
	board.voiceAt = m->voiceTicks / 2, board.volume = VOLUME;
	memcpy(board.patch, hw.player->data + 0x2000, sizeof(board.patch));
	if (m->patches) {
		memset(board.patch, 0, sizeof(board.patch) / 2);
	}
	if (m->voiceTicks) {
		arcStreamSet(&voiceStream, (double) m->crystal / m->voiceTicks, arcOutput.soundRate, VOICE_FULL * 0.50 / VOLUME);
	}
	board.late = arcMameLike;  // (MAME starts with the blank, but asks at the start of the next one)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	hw.drawn = TOP;
	board.cpu.irq = board.late ? board.cpu.irq : 1;
	board.late = 0;
	for (unsigned i = 1; i <= LINES; i++) {
		uint64_t const to = (uint64_t) i * TICKS_LINE;
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, to));
		decoSoundTo(to);
	}
	drawTo(BOTTOM);
	show();
	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const n = decoSoundFrame(TICKS_FRAME, sums);
	if (hw.machine->voiceTicks) {
		voiceTo(TICKS_FRAME);
		arcStreamMix(&voiceStream, sums, n);
		board.voiceAt -= TICKS_FRAME;
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard tecmoBoard = { "Tecmo's boards of 1986 to 1988", load, unload, power, frame, mode };
