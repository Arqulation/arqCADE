/* Copyright (c) Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/flower.cpp and misc/flower_a.cpp (BSD-3-Clause). */

// Clarue's board of 1986: two Z80s with everything in common, two maps, text, objects that shrink, and a third Z80 with a sound chip of its own

#include "flower.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {                                                  // ticks: a Z80's cycles
	CPU_HERTZ = 4608000, LINE = 288, LINES = 264, TICKS_FRAME = LINE * LINES, BLANK = LINE * 40, ASK_EVERY = CPU_HERTZ / 90,
	MIX_HERTZ = 48000, TICKS_SAMPLE = CPU_HERTZ / MIX_HERTZ, SAMPLES = TICKS_FRAME / TICKS_SAMPLE, VOICES = 8,
	WIDTH = 288, HEIGHT = 224, TOP = 16, RAM = 0x2000, TEXT = 0x1000, MAP = 0x200, SOUND_RAM = 0x800, COLORS = 256, OBJECTS = 0x1E08, LAST_OBJECT = 0x1F0,
};
enum Port { P1, P2, DSW1, DSW2, PORTS };
enum { FRONT, BACK, MAPS };

struct Voice {
	uint32_t from, at;                             // where its sound begins, and how far it has got; in both the lowest 7 bits are less than a byte
	uint8_t nibbles[8];                            // where the next begins
	uint8_t pitch[4];
	uint8_t volume, kind;                          // 10 of kind: it goes on when it turns round and round; 20: the other half of the volume table
	uint8_t on, turns;                             // it plays the same 512 bytes over and over, or up to a byte FF
};
static struct {
	struct ArcZ80 cpu[2], sound;
	struct Voice voice[VOICES];
	int64_t ask;                                   // when the sound's Z80 gets its next interrupt
	int64_t heard;                                 // samples
	uint8_t ram[RAM], text[TEXT], map[MAPS][MAP], soundRam[SOUND_RAM];
	uint8_t scroll[MAPS];
	uint8_t bits;                                  // a 74LS259
	uint8_t command, listens;                      // for the sound, whose NMI it is if wanted
	uint8_t coin, late;
	uint8_t spare[1];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles text, tiles, objects;
	const uint8_t *samples, *volumes;
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus[2], soundBus;
static struct ArcStream notes;

// --- The sound ---

static void notesTo(uint64_t ticks) {
	int64_t const until = (int64_t) (ticks / TICKS_SAMPLE);
	for (; board.heard < until; board.heard++) {
		int sum = 0;
		for (struct Voice* v = board.voice; v < board.voice + VOICES; v++) {
			if (!v->on) {
				continue;
			}
			uint8_t const data = hw.samples[v->turns ? (v->from >> 7 & 0x7E00) | (v->at >> 7 & 0x1FF) : (v->from + v->at) >> 7 & 0x7FFF];
			if (v->turns ? !(v->kind & 0x10) : data == 0xFF) {
				v->on = 0;
				continue;
			}
			sum += hw.volumes[(((v->volume | v->kind) & 0x2Fu) << 8 | (v->at >> 6 & 1) << 12 | data) & 0x3FFF] - 0x80;
			v->at += (v->pitch[2] & 15u) << 12 | (v->pitch[3] & 15u) << 8 | (v->pitch[0] & 15u) << 4 | (v->pitch[1] & 15u);
		}
		sum *= 96;
		arcStreamAdd(&notes, sum, sum);
	}
}

static void soundTo(uint64_t ticks) {
	int64_t const until = (int64_t) ticks;
	for (; board.ask <= until; board.ask += ASK_EVERY) {
		arcZ80Run(&board.sound, &soundBus, board.ask);
		board.sound.irq = 1;
	}
	arcZ80Run(&board.sound, &soundBus, until);
}

static uint8_t soundRead(uint16_t at) {
	return at == 0x6000 ? board.command : 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	struct Voice* const v = &board.voice[at >> 3 & 7];
	unsigned const reg = at & 7;
	if (at == 0x4001) {
		board.listens = data & 1;
	} else if ((at & 0xFFC0) == 0x8000 || (at & 0xFFC0) == 0xA000) {
		notesTo((uint64_t) arcZ80Now());
		if (at < 0xA000) {
			if (reg < 4) {
				v->pitch[reg] = data;
			} else if (reg == 4) {
				v->turns = data >> 4 & 1;
			} else if (reg == 7) {
				v->volume = data >> 4;
			}
		} else if (reg < 6) {
			v->nibbles[reg] = data;
		} else if (reg == 7) {
			v->on = 1, v->kind = (data & 3) << 4, v->at = 0, v->from = 0;
			for (unsigned i = 0; i < 6; i++) {
				v->from |= (v->nibbles[i] & 15u) << 4 * i;
			}
		}
	}
}

static uint8_t in(uint16_t port) {
	(void) port;
	return 0;
}

static void out(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void soundTaken(void) {
	board.sound.irq = 0;
}

// --- The two others ---

static uint8_t readOther(uint16_t at) {
	return at >= 0xA100 && at < 0xA100 + PORTS ? (uint8_t) *hw.port[at & 3] : at == 0xF200 ? board.scroll[FRONT] : at == 0xFA00 ? board.scroll[BACK] : 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if ((at & 0xFFF8) == 0xA000) {
		uint8_t const bit = (uint8_t) (1 << (at & 7)), before = board.bits;
		board.bits = data & 1 ? board.bits | bit : board.bits & (uint8_t) ~bit;
		uint8_t const fell = before & (uint8_t) ~board.bits;
		board.cpu[0].irq &= !(fell & 4), board.cpu[1].irq &= !(fell & 8);
	} else if (at == 0xA400) {
		soundTo((uint64_t) arcZ80Now());
		board.command = data;
		board.sound.nmi |= board.listens;
	} else if (at == 0xF200 || at == 0xFA00) {
		board.scroll[at == 0xF200 ? FRONT : BACK] = data;
	}
}

// --- The picture ---

static struct ArcCell textCell(unsigned column, unsigned row) {
	static uint16_t pens[4];
	unsigned const across = column - 2, down = row + 2, at = across & 0x20 ? (across & 0x1F) * 32 + down : down * 32 + across;
	for (unsigned i = 0; i < 4; i++) {
		pens[i] = i < 3 ? (uint16_t) ((board.text[0x400 + at] & 0xFC) + i) : ARC_CLEAR;
	}
	return (struct ArcCell) { board.text[at], pens, false, false };
}

static struct ArcCell mapCell(unsigned n, unsigned at) {
	static uint16_t pens[16];
	for (unsigned i = 0; i < 16; i++) {
		pens[i] = n == FRONT && i == 15 ? ARC_CLEAR : (uint16_t) ((board.map[n][0x100 + at] & 0xF0) + i);
	}
	return (struct ArcCell) { board.map[n][at], pens, false, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return mapCell(FRONT, row * 16 + column);
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	return mapCell(BACK, row * 16 + column);
}

// A tile of an object, from 2 to 16 dots wide and high
static void shrunk(struct ArcCanvas* c, unsigned tile, unsigned color, bool flipX, bool flipY, int x, int y, unsigned wide, unsigned high) {
	const uint8_t* const from = hw.objects.dots + (tile % hw.objects.count) * 256;
	for (unsigned j = 0; j < high; j++) {
		int const line = y + (int) j;
		unsigned const down = (flipY ? high - 1 - j : j) * (0x100000 / high) >> 16;
		for (unsigned i = 0; i < wide && line >= 0 && line < HEIGHT; i++) {
			int const at = x + (int) i;
			unsigned const across = (flipX ? wide - 1 - i : i) * (0x100000 / wide) >> 16, dot = from[down * 16 + across];
			if (dot != 15 && at >= 0 && at < WIDTH) {
				c->dots[line * WIDTH + at] = (uint16_t) (color * 16 + dot);
			}
		}
	}
}

static void objectsDraw(struct ArcCanvas* c, bool turned) {
	for (int i = LAST_OBJECT; i >= 0; i -= 8) {
		const uint8_t* const o = board.ram + OBJECTS + i;
		unsigned const tile = (o[1] & 0x3Fu) | (o[2] & 1u) << 6 | (o[2] & 8u) << 4;
		bool const flipX = o[1] & 0x40, flipY = o[1] & 0x80;
		int const across = o[3] & 0x08 ? 2 : 1, down = o[3] & 0x80 ? 2 : 1;
		int const wide = ((o[3] & 7) + 1) * 2, high = ((o[3] >> 4 & 7) + 1) * 2;
		int const right = (16 - wide) / (across == 2 ? 1 : 2), below = (16 - high) / (down == 2 ? 1 : 2);
		int x = (o[4] | o[5] << 8) - 39, y = 241 - o[0] - TOP;
		if (turned) {
			x = 288 - x - across * 16, y -= 2;
		}
		y -= down == 2 ? 16 : 0;
		for (int j = 0; j < down; j++) {
			for (int k = 0; k < across; k++) {
				int const part = (flipX ? across - k - 1 : k) * 8 + (flipY ? down - j - 1 : j);
				shrunk(c, tile + (unsigned) part, o[6] >> 4, flipX, flipY, x + k * wide + right, y + j * high + below, (unsigned) wide, (unsigned) high);
			}
		}
	}
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	bool const turned = board.bits & 2;
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 16, 16, 0xF0, board.scroll[BACK] + (unsigned) TOP, false, false, backCell);
	arcMap(&canvas, &hw.tiles, 16, 16, 0xF0, board.scroll[FRONT] + (unsigned) TOP, false, false, frontCell);
	objectsDraw(&canvas, turned);
	arcMap(&canvas, &hw.text, 36, 28, 0, 0, false, false, textCell);
	if (turned && arcMameLike) {                   // (it isn't turned round for the second player here)
		for (unsigned i = 0; i < WIDTH * HEIGHT / 2; i++) {
			uint16_t const dot = dots[i];
			dots[i] = dots[WIDTH * HEIGHT - 1 - i], dots[WIDTH * HEIGHT - 1 - i] = dot;
		}
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu[0]);
	arcZ80Loaded(&board.cpu[1]);
	arcZ80Loaded(&board.sound);
	arcStreamLoaded(&notes);
	board.ask = board.ask < 0 || board.ask > ASK_EVERY ? ASK_EVERY : board.ask;
	board.heard = 0;
	board.listens &= 1, board.coin &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.text);
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "DSW1", "DSW2" };
	static struct ArcLayout const small = { 8, 8, 2, 0x200, 128, { 0, 4 }, { 0, 1, 2, 3, 8, 9, 10, 11 }, { 0, 16, 32, 48, 64, 80, 96, 112 } };
	struct ArcLayout large = { 16, 16, 4, 0x100, 512, { 0, 4, 0x20000, 0x20004 }, { 0 }, { 0 } };
	const struct ArcMemory *const rom[2] = { arcMemory("mastercpu"), arcMemory("slavecpu") }, *const sound = arcMemory("audiocpu"), *const proms = arcMemory("proms");
	const struct ArcMemory *const text = arcMemory("text"), *const tiles = arcMemory("tiles"), *const objects = arcMemory("sprites");
	const struct ArcMemory *const samples = arcMemory("flower:samples"), *const volumes = arcMemory("flower:soundvol");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < 16; i++) {
		large.x[i] = (i & 8) * 16 + (i & 4) * 2 + (i & 3), large.y[i] = (i & 8) * 32 + (i & 7) * 16;
	}
	if (!rom[0] || rom[0]->size < 0x8000 || !rom[1] || rom[1]->size < 0x8000 || !sound || sound->size < 0x4000 || !proms || proms->size < 3 * COLORS || !text
			|| text->size < 0x2000 || !tiles || tiles->size < 0x8000 || !objects || objects->size < 0x8000 || !samples || samples->size < 0x8000 || !volumes
			|| volumes->size < 0x4000 || !arcTilesLoad(&hw.text, text, &small) || !arcTilesLoad(&hw.tiles, tiles, &large) || !arcTilesLoad(&hw.objects, objects, &large)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.samples = samples->data, hw.volumes = volumes->data;
	for (unsigned i = 0; i < COLORS; i++) {
		for (unsigned gun = 0; gun < 3; gun++) {
			unsigned const bits = proms->data[gun * COLORS + i];
			hw.colors[i] = hw.colors[i] << 8 | ((bits & 1) * 0x0E + (bits >> 1 & 1) * 0x1F + (bits >> 2 & 1) * 0x43 + (bits >> 3 & 1) * 0x8F);
		}
	}

	memset(bus, 0, sizeof(bus));
	for (unsigned n = 0; n < 2; n++) {
		bus[n].readOther = readOther, bus[n].writeOther = writeOther, bus[n].in = in, bus[n].out = out;
		arcZ80Map(&bus[n], 0x0000, 0x7FFF, rom[n]->data, NULL);
		arcZ80Map(&bus[n], 0xC000, 0xDFFF, board.ram, board.ram);
		arcZ80Map(&bus[n], 0xE000, 0xEFFF, board.text, board.text);
		arcZ80Map(&bus[n], 0xF000, 0xF1FF, board.map[FRONT], board.map[FRONT]);
		arcZ80Map(&bus[n], 0xF800, 0xF9FF, board.map[BACK], board.map[BACK]);
	}
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = in, soundBus.out = out, soundBus.acknowledge = soundTaken;
	arcZ80Map(&soundBus, 0x0000, 0x3FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0xC000, 0xC7FF, board.soundRam, board.soundRam);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) CPU_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = MIX_HERTZ;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0xC000 };
	arcWatched[1] = (struct ArcWork) { board.text, TEXT, 0xE000 };
	arcWatched[2] = (struct ArcWork) { board.map[FRONT], MAP, 0xF000 };
	arcWatched[3] = (struct ArcWork) { board.map[BACK], MAP, 0xF800 };
	arcWatched[4] = (struct ArcWork) { board.soundRam, SOUND_RAM, 0xC000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcZ80Power(&board.cpu[0]);
	arcZ80Power(&board.cpu[1]);
	arcZ80Power(&board.sound);
	board.cpu[0].vector = board.cpu[1].vector = board.sound.vector = 0xFF;
	board.ask = ASK_EVERY;
	arcStreamSet(&notes, MIX_HERTZ, MIX_HERTZ, 1.0);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next. The two Z80s wait for each other in the memory that they have in common.
static void frame(void) {
	static int32_t sums[2 * SAMPLES];
	int32_t const slice = arcMameLike ? 4 : 16;
	uint8_t const coin = !(*hw.port[DSW1] & 1);
	board.cpu[0].nmi |= coin && !board.coin;
	board.coin = coin;
	board.cpu[0].irq = board.cpu[1].irq = !board.late;
	board.late = 0;
	for (int32_t at = 0; at < TICKS_FRAME;) {
		at += slice;
		arcZ80Run(&board.cpu[0], &bus[0], at);
		arcZ80Run(&board.cpu[1], &bus[1], at);
		if (at == BLANK) {
			board.cpu[0].irq = board.cpu[1].irq = 0;
		}
	}
	soundTo(TICKS_FRAME);
	show();
	notesTo(TICKS_FRAME);
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&notes, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);
	arcZ80Frame(&board.cpu[0], TICKS_FRAME);
	arcZ80Frame(&board.cpu[1], TICKS_FRAME);
	arcZ80Frame(&board.sound, TICKS_FRAME);
	board.ask -= TICKS_FRAME, board.heard = 0;
}

static void mode(void) {
}

const struct ArcBoard flowerBoard = { "Clarue's board of 1986", load, unload, power, frame, mode };
