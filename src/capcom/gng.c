/* Copyright (c) Mirko Buffoni, Pierpaolo Prazzoli, Paul Leaman
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's capcom/sonson.cpp, capcom/gng.cpp and capcom/srumbler.cpp (BSD-3-Clause). */

// Capcom's boards of 1984 to 1986 with a 6809: the first with a second one for its two PSGs, one map of characters that scrolls and
// objects over it; the others with the makers' usual sound half, and a second map, of tiles that can have some of their dots over the objects.

#include "gng.h"
#include "capsound.h"
#include "../cpu6809.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000,
	RAM = 0x2000, TEXT = 0x1000, MAP = 0x2000, COLORS = 0x400, MORE = 0x100, OBJECTS = 0x80, SHOWN = 0x200, SOUND_RAM = 0x800,
	PORTS = 5, SHADES = 0x200, PENS = 64, WIDTH_MAX = 352, HEIGHT_MAX = 240, IN_FRONT = 11,
};
enum Kind { SONSON, GNG, DIAMRUN, SRUMBLER };
enum Layer { FRONT, BACK, OVER, OBJECT, LAYERS };            // characters; the tiles, and those of their dots that are over the objects; the objects

struct Machine {
	const char* name;
	enum Kind kind;
	uint32_t hertz;                                          // of the 6809's bus
	uint32_t frame, frameMame;                               // a picture's time, in ticks; and as MAME has it
	uint32_t shown;                                          // and that of its blank
	uint16_t left, top, width, height;
	uint16_t turn;                                           // what an object's place across is taken from when the picture is turned
	uint16_t ports;                                          // where the first port is
	const char* tags[PORTS];
};
static const struct Machine machines[] = {
	{ "sonson", SONSON, 1500000, 4 * 384 * 282, BASE_HERTZ * 10 / 554, 0, 8, 8, 240, 240, 240, 0x3002, { "P1", "P2", "SYSTEM", "DSW1", "DSW2" } },
	{ "gng", GNG, 1500000, 4 * 384 * 262, 4 * 384 * 262, 0, 0, 16, 256, 224, 240, 0x3000, { "SYSTEM", "P1", "P2", "DSW1", "DSW2" } },
	{ "diamrun", DIAMRUN, 1500000, 4 * 384 * 262, 4 * 384 * 262, 0, 0, 16, 256, 224, 240, 0x3000, { "SYSTEM", "P1", "P2", "DSW1", "DSW2" } },
	{ "srumbler", SRUMBLER, 2000000, 3 * 512 * 272, 3 * 512 * 272, 3 * 512 * 32, 80, 8, 352, 240, 496, 0x4008, { "SYSTEM", "P1", "P2", "DSW1", "DSW2" } },
};

static struct {
	struct Arc6809 cpu, player;                              // player: the second one, for the sound
	struct ArcClock clock, playerClock;
	struct CapSound sound;
	int64_t ask, askRest;                                    // when the second is interrupted next, in its cycles
	uint8_t ram[RAM], text[TEXT], map[MAP];
	uint8_t colors[COLORS + MORE];
	uint8_t objects[OBJECTS], shown[SHOWN];
	uint8_t playerRam[SOUND_RAM];
	uint8_t scroll[4];
	uint8_t bank, turned, latch, toPlayer, late;
	uint8_t spare[7];
} board;
static struct {
	const struct Machine* machine;
	const uint8_t *program, *banks;                          // banks: the PROMs that say what is where
	const uint32_t* port[PORTS];
	struct ArcTiles tiles[LAYERS];
	uint16_t pens[LAYERS][PENS][16];
	uint32_t shades[SHADES];
	uint32_t frame;
} hw;
static struct Arc6809Bus bus, playerBus;
static struct CapSoundWiring wiring;
static uint16_t dots[HEIGHT_MAX * WIDTH_MAX];
static struct ArcCanvas canvas = { .dots = dots };

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, board.cpu.clock);
}

// --- The second 6809 ---

static uint8_t playerRead(uint16_t at) {
	return at == 0xA000 ? board.toPlayer : 0;
}

static void playerWrite(uint16_t at, uint8_t data) {
	if ((at & 0xFFFE) == 0x2000 || (at & 0xFFFE) == 0x4000) {
		capSoundChip(arcTicks(&board.playerClock, board.player.clock), at >> 14, at & 1, data);
	}
}

static void askNext(void) {                                  // four times a picture
	uint64_t const every = (uint64_t) 1500000 * (arcMameLike ? 1 : hw.frame), of = arcMameLike ? 240 : 4ull * BASE_HERTZ;
	board.askRest += (int64_t) (every % of);
	board.ask += (int64_t) (every / of) + (board.askRest >= (int64_t) of);
	board.askRest %= (int64_t) of;
}

static void soundTo(uint64_t ticks) {
	if (hw.machine->kind != SONSON) {
		capSoundTo(ticks);
		return;
	}
	int64_t const until = arcCycles(&board.playerClock, ticks);
	while (board.ask < until) {
		arc6809Run(&board.player, &playerBus, board.ask);
		arc6809Ask(&board.player, 1, 0);
		askNext();
	}
	arc6809Run(&board.player, &playerBus, until);
}

static void soundLatch(uint8_t data) {
	soundTo(nowTicks());
	board.toPlayer = data;
	capSoundWrite(0, data);
}

// --- The first ---

static void bankSet(void) {
	switch (hw.machine->kind) {
	case GNG: case DIAMRUN:                                  // (its fifth is a part of what isn't seen otherwise)
		arc6809Map(&bus, 0x4000, 0x5FFF, hw.program + (board.bank == 4 ? 0x4000 : 0x10000 + (board.bank & 3) * 0x2000), NULL);
		break;
	case SRUMBLER:
		for (unsigned i = 5; i < 16; i++) {
			unsigned const page = (hw.banks[(board.bank & 0xF0) | i] & 3) << 4 | (hw.banks[0x100 | (board.bank & 15) << 4 | i] & 15);
			arc6809Map(&bus, i << 12, (i << 12) + 0xFFF, hw.program + page * 0x1000, NULL);
		}
		break;
	default:
		break;
	}
}

// Eight flip-flops, each at an address of its own
static void latchWrite(unsigned n, bool on) {
	uint8_t const was = board.latch, now = (uint8_t) ((was & ~(1u << n)) | (unsigned) on << n);
	board.latch = now;
	board.turned = !(now & 1);
	if (n != 1 || was == now) {
		return;
	}
	soundTo(nowTicks());
	if (hw.machine->kind == SONSON) {
		if (on) {
			arc6809Ask(&board.player, 0, 1);
		}
	} else {
		capSoundHold(!on);
		if (!on) {
			capSoundChipsReset();
		}
	}
}

static void shadeSet(unsigned n) {
	bool const two = hw.machine->kind == SRUMBLER;
	unsigned const high = board.colors[two ? 2 * n : COLORS + n], low = board.colors[two ? 2 * n + 1 : n];
	hw.shades[n] = (high >> 4) * 0x110000u | (high & 15) * 0x1100u | (low >> 4) * 0x11u;
}

static uint8_t readOther(uint16_t at) {
	const struct Machine* const m = hw.machine;
	if (at >= m->ports && at < m->ports + PORTS) {
		return (uint8_t) *hw.port[at - m->ports];
	}
	if (m->kind == SONSON) {
		return at >= 0x2020 && at < 0x2080 ? board.objects[at - 0x2020] : 0;
	}
	return m->kind == DIAMRUN && at > 0x6000 && at < 0x6100 ? hw.program[at] : 0;
}

static void sonsonWrite(uint16_t at, uint8_t data) {
	if (at >= 0x2020 && at < 0x2080) {
		board.objects[at - 0x2020] = data;
	} else if (at == 0x3000) {
		board.scroll[0] = data;
	} else if (at == 0x3010) {
		soundLatch(data);
	} else if (at >= 0x3018 && at < 0x3020) {
		latchWrite(at & 7, data & 1);
	}
}

static void gngWrite(uint16_t at, uint8_t data) {
	if (at >= 0x3800 && at < 0x3A00) {
		board.colors[at < 0x3900 ? COLORS + (at & 0xFF) : at & 0xFF] = data;
		shadeSet(at & 0xFF);
	} else if (at == 0x3A00) {
		soundLatch(data);
	} else if (at >= 0x3B08 && at < 0x3B0C) {
		board.scroll[at & 3] = data;
	} else if (at == 0x3C00) {
		memcpy(board.shown, board.ram + 0x1E00, SHOWN);
	} else if (at >= 0x3D00 && at < 0x3D08) {
		if (hw.machine->kind == GNG) {
			latchWrite(at & 7, data & 1);
		}
	} else if (at == 0x3E00) {
		board.bank = data == 4 ? 4 : data & 3;
		bankSet();
	}
}

static void srumblerWrite(uint16_t at, uint8_t data) {
	if (at >= 0x5000 && at < 0x6000) {
		board.text[at & 0xFFF] = data;
	} else if (at >= 0x7000 && at < 0x7000 + COLORS) {
		board.colors[at & 0x3FF] = data;
		shadeSet((at & 0x3FF) >> 1);
	} else if (at == 0x4008) {
		board.bank = data;
		bankSet();
	} else if (at == 0x4009) {
		board.turned = data & 1;
	} else if (at >= 0x400A && at < 0x400E) {
		board.scroll[(at - 0x400A) & 3] = data;
	} else if (at == 0x400E) {
		soundLatch(data);
	}
}

// --- The picture ---

static struct ArcCell gngCharacter(unsigned column, unsigned row) {
	unsigned const at = row * 32 + column, look = board.text[0x400 + at];
	return (struct ArcCell) { board.text[at] | (look & 0xC0) << 2, hw.pens[FRONT][look & 15], look & 0x10, look & 0x20 };
}

static struct ArcCell gngTile(unsigned column, unsigned row) {
	unsigned const at = column * 32 + row, look = board.map[0x400 + at];
	return (struct ArcCell) { board.map[at] | (look & 0xC0) << 2, hw.pens[BACK][look & 7], look & 0x10, look & 0x20 };
}

static const uint16_t nothing[16] = {
	ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR,
};
static struct ArcCell gngOver(unsigned column, unsigned row) {
	struct ArcCell cell = gngTile(column, row);
	unsigned const look = board.map[0x400 + column * 32 + row];
	cell.pens = look & 8 ? hw.pens[OVER][look & 7] : nothing;
	return cell;
}

static struct ArcCell srumblerCharacter(unsigned column, unsigned row) {
	const uint8_t* const c = board.text + (column * 32 + row) * 2;
	return (struct ArcCell) { c[1] | (c[0] & 3) << 8, hw.pens[FRONT][(c[0] >> 2 & 15) | (c[0] >> 2 & 16)], false, false };
}

static struct ArcCell srumblerTile(unsigned column, unsigned row) {
	const uint8_t* const c = board.map + (column * 64 + row) * 2;
	return (struct ArcCell) { c[1] | (c[0] & 7) << 8, hw.pens[BACK][c[0] >> 5], false, c[0] & 8 };
}

static struct ArcCell srumblerOver(unsigned column, unsigned row) {
	const uint8_t* const c = board.map + (column * 64 + row) * 2;
	return (struct ArcCell) { c[1] | (c[0] & 7) << 8, c[0] & 0x10 ? hw.pens[OVER][c[0] >> 5] : nothing, false, c[0] & 8 };
}

static struct ArcCell sonsonCharacter(unsigned column, unsigned row) {
	unsigned const at = row * 32 + column, look = board.text[0x400 + at];
	return (struct ArcCell) { board.text[at] | (look & 3) << 8, hw.pens[FRONT][look >> 2], false, false };
}

static void map(enum Layer layer, unsigned columns, unsigned rows, unsigned x, unsigned y, struct ArcCell (*cell)(unsigned, unsigned)) {
	const struct Machine* const m = hw.machine;
	arcMap(&canvas, &hw.tiles[layer], columns, rows, x + m->left, y + m->top, board.turned, board.turned, cell);
}

static void object(unsigned tile, unsigned color, bool flipX, bool flipY, int x, int y) {
	const struct Machine* const m = hw.machine;
	bool const turn = board.turned;
	arcDraw(&canvas, &hw.tiles[OBJECT], tile, hw.pens[OBJECT][color], flipX != turn, flipY != turn, (turn ? m->turn - x : x) - m->left, (turn ? 240 - y : y) - m->top);
}

static void sonsonPicture(void) {
	int const top = hw.machine->top, still = 5 * 8 - top;    // (the first rows don't scroll)
	canvas.top = board.turned ? canvas.height - still : 0, canvas.bottom = board.turned ? canvas.height : still;
	map(FRONT, 32, 32, 0, 0, sonsonCharacter);
	canvas.top = board.turned ? 0 : still, canvas.bottom = board.turned ? canvas.height - still : canvas.height;
	map(FRONT, 32, 32, board.scroll[0], 0, sonsonCharacter);
	canvas.top = 0, canvas.bottom = canvas.height;
	for (int i = 0x60 - 4; i >= 0; i -= 4) {
		const uint8_t* const o = board.objects + i;
		int const back = board.turned ? -256 : 256;
		unsigned const tile = o[2] | (o[1] & 0x20) << 3;
		object(tile, o[1] & 31, !(o[1] & 0x40), !(o[1] & 0x80), o[3], o[0]);
		object(tile, o[1] & 31, !(o[1] & 0x40), !(o[1] & 0x80), o[3] - back, o[0]);
		object(tile, o[1] & 31, !(o[1] & 0x40), !(o[1] & 0x80), o[3], o[0] - back);
	}
}

static void gngPicture(void) {
	unsigned const x = board.scroll[0] | board.scroll[1] << 8, y = board.scroll[2] | board.scroll[3] << 8;
	map(BACK, 32, 32, x, y, gngTile);
	for (int i = SHOWN - 4; i >= 0; i -= 4) {
		const uint8_t* const o = board.shown + i;
		object(o[0] | (o[1] & 0xC0) << 2, o[1] >> 4 & 3, o[1] & 4, o[1] & 8, o[3] - (o[1] << 8 & 0x100), o[2]);
	}
	map(OVER, 32, 32, x, y, gngOver);
	map(FRONT, 32, 32, 0, 0, gngCharacter);
}

static void srumblerPicture(void) {
	unsigned const x = board.scroll[0] | board.scroll[1] << 8, y = board.scroll[2] | board.scroll[3] << 8;
	map(BACK, 64, 64, x, y, srumblerTile);
	for (int i = SHOWN - 4; i >= 0; i -= 4) {
		const uint8_t* const o = board.shown + i;
		object(o[0] | (o[1] & 0xE0) << 3, o[1] >> 2 & 7, false, o[1] & 2, o[3] | (o[1] & 1) << 8, o[2]);
	}
	map(OVER, 64, 64, x, y, srumblerOver);
	map(FRONT, 64, 32, 0, 0, srumblerCharacter);
}

// --- The board ---

static void pensRow(enum Layer layer, unsigned color, unsigned first, unsigned clear) {  // clear: a bit for each dot that isn't drawn
	for (unsigned i = 0; i < 16; i++) {
		hw.pens[layer][color][i] = clear >> i & 1 ? ARC_CLEAR : (uint16_t) (first + i);
	}
}

static void pensSet(const uint8_t* p) {
	static const uint8_t weights[4] = { 0x0E, 0x1F, 0x43, 0x8F };     // 2.2 and 1 kilohms, 470 and 220 ohms
	switch (hw.machine->kind) {
	case SONSON:
		for (unsigned i = 0; i < 32; i++) {
			unsigned const levels[3] = { p[0x20 + i] & 15, p[i] >> 4, p[i] & 15 };
			for (unsigned gun = 0; gun < 3; gun++) {
				unsigned level = 0;
				for (unsigned bit = 0; bit < 4; bit++) {
					level += (levels[gun] >> bit & 1u) * weights[bit];
				}
				hw.shades[i] = hw.shades[i] << 8 | level;
			}
		}
		for (unsigned i = 0; i < 256; i++) {
			hw.pens[FRONT][i / 4][i % 4] = p[0x40 + i] & 15;
			hw.pens[OBJECT][i / 8][i % 8] = i % 8 ? (p[0x140 + i] & 15) | 16 : ARC_CLEAR;
		}
		break;
	case GNG: case DIAMRUN:
		for (unsigned i = 0; i < 16; i++) {
			pensRow(FRONT, i, 0x80 + i * 4, 1u << 3);
			pensRow(BACK, i & 7, (i & 7) * 8, 0);
			pensRow(OVER, i & 7, (i & 7) * 8, 1u << 0 | 1u << 6);
			pensRow(OBJECT, i & 3, 0x40 + (i & 3) * 16, 1u << 15);
		}
		break;
	case SRUMBLER:
		for (unsigned i = 0; i < 16; i++) {
			pensRow(FRONT, i, 448 + i * 4, 1u << 3);
			pensRow(FRONT, 16 + i, 448 + i * 4, 0);          // (a character can have all its dots drawn)
			pensRow(BACK, i & 7, 128 + (i & 7) * 16, 0);
			pensRow(OVER, i & 7, 128 + (i & 7) * 16, (1u << IN_FRONT) - 1);
			pensRow(OBJECT, i & 7, 256 + (i & 7) * 16, 1u << 15);
		}
		break;
	}
}

static bool tilesLoad(void) {
	enum Kind const kind = hw.machine->kind;
	const struct ArcMemory *const chars = arcMemory("chars"), *const tiles = arcMemory("tiles"), *const objects = arcMemory("sprites");
	if (!chars || !objects || (kind != SONSON && !tiles)) {
		return false;
	}
	uint32_t const c = (uint32_t) chars->size * 8, t = tiles ? (uint32_t) tiles->size * 8 : 0, o = (uint32_t) objects->size * 8;
	struct ArcLayout text = { 8, 8, 2, c / 128, 128, { 4, 0 }, { 0, 1, 2, 3, 8, 9, 10, 11 }, { 0 } };
	struct ArcLayout four = { 16, 16, 4, o / 512, 512, { o / 2 + 4, o / 2, 4, 0 }, { 0 }, { 0 } };  // two halves with two planes each
	struct ArcLayout flat = { 16, 16, 3, t / 768, 256, { t / 3 * 2, t / 3, 0 }, { 0 }, { 0 } };     // one plane after the other
	for (unsigned i = 0; i < 16; i++) {
		four.x[i] = i / 8 * 256 + i % 8 / 4 * 8 + i % 4, four.y[i] = i * 16;
		flat.x[i] = i / 8 * 128 + i % 8, flat.y[i] = i * 8;
		text.y[i % 8] = i % 8 * 16;
	}
	if (kind == GNG || kind == DIAMRUN) {
		return arcTilesLoad(&hw.tiles[FRONT], chars, &text) && arcTilesLoad(&hw.tiles[BACK], tiles, &flat) && arcTilesLoad(&hw.tiles[OBJECT], objects, &four);
	}
	if (kind == SRUMBLER) {
		struct ArcLayout ground = four;
		ground.count = t / 512, ground.plane[0] = t / 2 + 4, ground.plane[1] = t / 2, ground.plane[2] = 4, ground.plane[3] = 0;
		flat.planes = 4, flat.count = o / 1024;
		for (unsigned i = 0; i < 4; i++) {
			flat.plane[i] = (3 - i) * (o / 4);
		}
		return arcTilesLoad(&hw.tiles[FRONT], chars, &text) && arcTilesLoad(&hw.tiles[BACK], tiles, &ground) && arcTilesLoad(&hw.tiles[OBJECT], objects, &flat);
	}
	text.count = c / 128, text.step = 64, text.plane[0] = c / 2, text.plane[1] = 0;
	flat.count = o / 768, flat.plane[0] = o / 3 * 2, flat.plane[1] = o / 3, flat.plane[2] = 0;
	for (unsigned i = 0; i < 16; i++) {
		text.x[i % 8] = i % 8, text.y[i % 8] = i % 8 * 8;
		flat.x[i] = (1 - i / 8) * 128 + 7 - i % 8;         // (the other way round)
	}
	return arcTilesLoad(&hw.tiles[FRONT], chars, &text) && arcTilesLoad(&hw.tiles[OBJECT], objects, &flat);
}

static void clocksSet(void) {
	arcClockSet(&board.clock, hw.machine->hertz, BASE_HERTZ);
	arcClockSet(&board.playerClock, 1500000, BASE_HERTZ);
}

static void stateLoaded(void) {
	uint64_t const rests[2] = { board.clock.rest, board.playerClock.rest };
	clocksSet();
	board.clock.rest = rests[0] % BASE_HERTZ, board.playerClock.rest = rests[1] % BASE_HERTZ;
	arc6809Loaded(&board.cpu);
	arc6809Loaded(&board.player);
	capSoundLoaded();
	board.ask = board.ask < 0 || board.ask > 1000000 ? 0 : board.ask;
	board.askRest = board.askRest < 0 ? 0 : board.askRest;
	board.turned &= 1, board.late &= 1;
	bankSet();
	for (unsigned i = 0; i < SHADES && hw.machine->kind != SONSON; i++) {
		if (hw.machine->kind == SRUMBLER || i < 0x100) {
			shadeSet(i);
		}
	}
}

static void unload(void) {
	hw.tiles[OVER].dots = NULL;                              // (the same as the ones behind)
	for (unsigned i = 0; i < LAYERS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, set->machine) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	if (!m || !program || program->size < (m->kind == SONSON ? 0x10000 : m->kind == SRUMBLER ? 0x40000 : 0x18000) || !sound || sound->size < 0x10000
			|| ((m->kind == SONSON || m->kind == SRUMBLER) && (!proms || proms->size < 0x240)) || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	hw.tiles[OVER] = hw.tiles[BACK];
	hw.program = program->data, hw.banks = proms ? proms->data : NULL;
	hw.frame = arcMameLike ? m->frameMame : m->frame;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(m->tags[i]);
	}
	pensSet(hw.banks);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther;
	wiring = (struct CapSoundWiring) {
		.chips = CAPSOUND_OPN, .hertz = 3000000, .chipHertz = 1500000, .programEnd = 0x7FFF, .ram = 0xC000, .latches = 1, .latch = { 0xC800 }, .chip = { 0xE000, 0xE002 },
		.fm = 0.20, .psg = 0.40, .every = 3000000ull * (arcMameLike ? 1 : hw.frame), .of = arcMameLike ? 240 : 4ull * BASE_HERTZ,
	};
	if (m->kind == SONSON) {
		bus.writeOther = sonsonWrite;
		arc6809Map(&bus, 0x0000, 0x0FFF, board.ram, board.ram);
		arc6809Map(&bus, 0x1000, 0x17FF, board.text, board.text);
		arc6809Map(&bus, 0x4000, 0xFFFF, hw.program + 0x4000, NULL);
		memset(&playerBus, 0, sizeof(playerBus));
		playerBus.readOther = playerRead, playerBus.writeOther = playerWrite;
		arc6809Map(&playerBus, 0x0000, 0x07FF, board.playerRam, board.playerRam);
		arc6809Map(&playerBus, 0xE000, 0xFFFF, sound->data + 0xE000, NULL);
		wiring = (struct CapSoundWiring) { .chips = CAPSOUND_PSG, .chipHertz = 1500000, .psg = 0.15 };
	} else if (m->kind == SRUMBLER) {
		bus.writeOther = srumblerWrite;
		arc6809Map(&bus, 0x0000, 0x1FFF, board.ram, board.ram);
		arc6809Map(&bus, 0x2000, 0x3FFF, board.map, board.map);
		wiring.hertz = wiring.chipHertz = 4000000, wiring.latch[0] = 0xE000, wiring.chip[0] = 0x8000, wiring.chip[1] = 0xA000;
		wiring.fm = 0.25, wiring.psg = 0.10, wiring.asks = true, wiring.every = 0;
	} else {
		bus.writeOther = gngWrite;
		arc6809Map(&bus, 0x0000, 0x1FFF, board.ram, board.ram);
		arc6809Map(&bus, 0x2000, 0x27FF, board.text, board.text);
		arc6809Map(&bus, 0x2800, 0x2FFF, board.map, board.map);
		arc6809Map(&bus, 0x6000, 0xFFFF, hw.program + 0x6000, NULL);
		if (m->kind == DIAMRUN) {
			bus.read[0x60] = NULL;                           // (whatever is there, the program wants a 0 at its first place)
		}
	}
	capSoundWire(&board.sound, &wiring, sound->data, BASE_HERTZ);

	canvas.width = m->width, canvas.height = m->height;
	arcOutput.width = m->width, arcOutput.height = m->height;
	arcOutput.frameRate = (double) BASE_HERTZ / hw.frame;
	arcOutput.soundRate = capSoundRate();
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0x0000 };
	arcWatched[1] = (struct ArcWork) { board.text, sizeof(board.text), 0x2000 };
	arcWatched[2] = (struct ArcWork) { board.map, sizeof(board.map), 0x2800 };
	arcWatched[3] = (struct ArcWork) { board.colors, COLORS, 0x3900 };
	arcWatched[4] = (struct ArcWork) { board.colors + COLORS, MORE, 0x3800 };
	arcWatched[5] = (struct ArcWork) { board.objects, sizeof(board.objects), 0x2020 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	enum Kind const kind = hw.machine->kind;
	memset(&board, 0, sizeof(board));
	clocksSet();
	capSoundPower();
	bankSet();
	arc6809Power(&board.cpu, &bus);
	if (kind == SONSON) {
		arc6809Power(&board.player, &playerBus);
		askNext();
	}
	board.turned = kind == SONSON || kind == GNG;            // (the latch comes up with zeros)
	if (kind == GNG) {
		capSoundHold(true);
	}
	for (unsigned i = 0; i < 0x100 && (kind == GNG || kind == DIAMRUN); i++) {
		board.colors[i] = board.colors[COLORS + i] = (uint8_t) (i % 4 * 0x55);  // (a guess at what its RAM comes up with: shades for the first test's text)
		shadeSet(i);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	const struct Machine* const m = hw.machine;
	static int32_t sums[2 * ARC_SOUND_MAX];
	if (!board.late) {
		arc6809Ask(&board.cpu, 1, 0);
		if (m->kind == SRUMBLER) {
			memcpy(board.shown, board.ram + 0x1E00, SHOWN);
			arc6809Run(&board.cpu, &bus, arcCycles(&board.clock, m->shown));
			arc6809Ask(&board.cpu, 0, 1);                    // (and its other interrupt is the blank's end)
		}
	}
	board.late = 0;
	arc6809Run(&board.cpu, &bus, arcCycles(&board.clock, hw.frame));
	soundTo(hw.frame);

	arcCanvasStart(&canvas, 0);
	if (m->kind == SONSON) {
		sonsonPicture();
	} else if (m->kind == SRUMBLER) {
		srumblerPicture();
	} else {
		gngPicture();
	}
	arcCanvasShow(&canvas, 0, 0, hw.shades);
	arcSoundFinish(sums, capSoundFrame(hw.frame, sums));
	board.cpu.clock -= arcClockFrame(&board.clock, hw.frame);
	int64_t const played = arcClockFrame(&board.playerClock, hw.frame);
	if (m->kind == SONSON) {
		board.player.clock -= played, board.ask -= played;
	}
}

static void mode(void) {
}

const struct ArcBoard gngBoard = { "Capcom's boards of 1984 to 1986 with a 6809", load, unload, power, frame, mode };
