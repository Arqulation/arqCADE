/* Copyright (c) Zsolt Vasvari, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's galaxian/fastfred.cpp, fastfred_v.cpp and galaxold_v.cpp (BSD-3-Clause). */

// Kaneko's boards of 1982 to 1984: a map of characters whose columns roll by themselves and eight sprites, all with eight colors. The first has a
// second Z80 with two PSGs, the later one a single PSG on its only Z80. Another maker's has a web of lines and stars behind the picture, letters
// before it, and sprites that its program copies out of a ROM.

#include "fastfred.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	CPU_HERTZ = 3072000, RATE = 60, FRAME = CPU_HERTZ / RATE, SOUND_RATE = 48000, SOUNDS = SOUND_RATE / RATE,
	PSG_STEPS = 4, STEP = 2 * PSG_CLOCKS,   // PSG_STEPS steps of the PSG are a sample, and one of them so many of the processors' cycles
	NMI = CPU_HERTZ / 240, PATIENCE = 3 * RATE,
	WIDTH = 256, HEIGHT = 256, TOP = 16, SEEN = 224, COLUMNS = 32, ROWS = 32,
	RAM = 0x800, MAP = 0x400, SPRITES = 8, SPRITE_LIST = 0x40, PLANE = 0x800, OWN_SPRITES = PLANE / 32,
	SETS = 32, COLORS = 256, STAR_COLORS = COLORS, WEB_COLORS = STAR_COLORS + 64, ALL_COLORS = WEB_COLORS + 2,
	STARS = 252, STARS_WIDE = 512, FRONT_SET = 2,
};
enum Kind { FASTFRED, JUMPCOAS, IMAGO };
enum Sprites { TURNED_BOTH, UPSIDE_DOWN, UPRIGHT, PLAIN };  // what the two highest bits of a sprite's number mean

struct Answer {                // of the protection: by where the program asks. Elsewhere it is 0
	uint16_t pc;
	uint8_t data;
};
static const struct Answer fastfredAnswers[] = {
	{ 0x03C0, 0x9D }, { 0x03E6, 0x9F }, { 0x0446, 0x94 }, { 0x049F, 0x01 }, { 0x0DE4, 0x20 }, { 0x122B, 0x10 }, { 0x1A83, 0x10 }, { 0x1B37, 0x80 },
	{ 0x2491, 0x10 }, { 0x46CE, 0x20 }, { 0x7B18, 0x01 }, { 0x7B58, 0x20 }, { 0, 0 },
};
static const struct Answer flyboyFirst[] = {
	{ 0x049D, 0xAD }, { 0x04B9, 0x03 }, { 0x0563, 0x03 }, { 0x069B, 0x69 }, { 0x076B, 0xBB }, { 0x0852, 0xD9 }, { 0x09D5, 0xA4 }, { 0x0A83, 0xA4 }, { 0, 0 },
};
static const struct Answer flyboySecond[] = {
	{ 0x0395, 0xF7 }, { 0x03F5, 0x01 }, { 0x043D, 0x01 }, { 0x0471, 0x01 }, { 0x1031, 0x01 }, { 0x1068, 0x04 }, { 0x1093, 0x20 }, { 0x10BD, 0x80 }, { 0, 0 },
};

static const struct Way {      // what is special about a set
	const char* init;
	uint8_t sprites, answer;   // answer: what the later board's protection says at one address
	const struct Answer *low, *high;
} ways[] = {
	{ "flyboy", UPSIDE_DOWN, 0, flyboyFirst, flyboySecond }, { "flyboyb", UPSIDE_DOWN, 0, NULL, NULL }, { "fastfred", UPSIDE_DOWN, 0, NULL, fastfredAnswers },
	{ "jumpcoas", TURNED_BOTH, 0x63, NULL, NULL }, { "boggy84b", UPRIGHT, 0x63, NULL, NULL }, { "boggy84", UPRIGHT, 0x6A, NULL, NULL },
	{ "imago", PLAIN, 0, NULL, NULL },
};

static struct {
	struct ArcZ80 cpu, audio;
	struct ArcClock clock;
	struct Psg psg[2];
	int32_t scroll;            // how far the stars have come
	uint16_t from;             // where in the ROM a sprite's bytes are copied from
	uint8_t ram[RAM], audioRam[MAP], codes[MAP], objects[MAP], front[MAP], more[MAP];
	uint8_t planes[3][PLANE];  // the sprites that were copied
	uint8_t asks, line, audioAsks, latch, tileBank, colorBank, flipX, flipY, back, spriteBank;
	uint8_t moves, quiet, kicked, late;
	uint8_t spare[4];
} board;
static struct {
	enum Kind kind;
	const struct Way* way;
	const uint8_t *rom, *audioRom, *copied;
	const uint32_t* port[4];
	struct ArcTiles tiles, sprites, front, web;
	uint16_t pens[SETS][8], webPens[2];
	uint32_t colors[ALL_COLORS];
	struct { uint16_t x; uint8_t y, color; } stars[STARS];
} hw;
static struct ArcZ80Bus bus, audioBus;
static struct PsgWiring const wiring = { .steps = PSG_STEPS };
static struct ArcStream sounds[2];
static bool audioRuns;

// --- Picture: as it is at the blank ---

static void tileDraw(struct ArcCanvas* c, const struct ArcTiles* t, unsigned tile, const uint16_t* pens, unsigned column, int y) {
	arcDraw(c, t, tile, pens, board.flipX, board.flipY, board.flipX ? WIDTH - 8 - (int) column * 8 : (int) column * 8, board.flipY ? HEIGHT - 8 - y : y);
}

static void mapDraw(struct ArcCanvas* c) {
	for (unsigned column = 0; column < COLUMNS; column++) {
		const uint16_t* const pens = hw.pens[board.colorBank | (board.objects[2 * column + 1] & 7)];
		for (unsigned row = 0; row < ROWS; row++) {
			unsigned const tile = (unsigned) board.tileBank << 8 | board.codes[row * COLUMNS + column];
			int const y = (int) ((row * 8 - board.objects[2 * column]) & (HEIGHT - 1));
			tileDraw(c, &hw.tiles, tile, pens, column, y);
			if (y > HEIGHT - 8) {
				tileDraw(c, &hw.tiles, tile, pens, column, y - HEIGHT);
			}
		}
	}
}

static void spritesDraw(struct ArcCanvas* c) {
	c->left = board.flipX ? 0 : 16, c->right = board.flipX ? WIDTH - 16 : WIDTH;
	for (unsigned n = SPRITES; n--; ) {
		const uint8_t* const s = &board.objects[SPRITE_LIST + 4 * n];
		uint8_t const x = board.flipX ? (uint8_t) (240 - s[3]) : s[3], up = (uint8_t) (240 - s[0]), y = board.flipY ? (uint8_t) (240 - up) : up;
		unsigned tile = s[1] & 0x7F;
		bool turnX = false, turnY = false;
		switch (hw.way->sprites) {
		case TURNED_BOTH: tile = (s[1] & 0x3F) | 0x40, turnX = !(s[1] & 0x40), turnY = s[1] & 0x80; break;
		case UPSIDE_DOWN: turnY = !(s[1] & 0x80); break;
		case UPRIGHT: turnY = s[1] & 0x80; break;
		default: tile = s[1] & 0x3F; break;
		}
		arcDraw(c, &hw.sprites, tile, hw.pens[board.colorBank | (s[2] & 7)], turnX != board.flipX, turnY != board.flipY, x, y);
	}
	c->left = 0, c->right = c->width;
}

static void skyDraw(struct ArcCanvas* c) {
	board.scroll = (board.scroll + board.moves) & (STARS_WIDE * HEIGHT - 1);
	board.moves = 1;
	for (unsigned i = 0; i < STARS; i++) {
		unsigned const at = hw.stars[i].x + (unsigned) board.scroll, x = (at & (STARS_WIDE - 1)) >> 1, y = (hw.stars[i].y + (at >> 9)) & 0xFF;
		if ((y ^ x >> 3) & 1) {
			c->dots[y * WIDTH + x] = (uint16_t) (STAR_COLORS + hw.stars[i].color);
		}
	}
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	static struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, board.back);
	if (hw.kind == IMAGO) {
		for (unsigned i = 0; i < MAP; i++) {
			tileDraw(&canvas, &hw.web, i & 0x1FF, hw.webPens, i % COLUMNS, (int) (i / COLUMNS * 8));
		}
		skyDraw(&canvas);
	}
	mapDraw(&canvas);
	spritesDraw(&canvas);
	for (unsigned i = 0; i < MAP && hw.kind == IMAGO; i++) {
		tileDraw(&canvas, &hw.front, board.front[i], hw.pens[FRONT_SET], i % COLUMNS, (int) (i / COLUMNS * 8));
	}
	arcCanvasShow(&canvas, 0, TOP, hw.colors);
}

static void eightDots(unsigned at) {       // of a sprite that has come out of the ROM
	uint8_t* const to = &hw.sprites.dots[(at >> 5) * 256 + (((at & 7) | (at >> 1 & 8)) * 16) + (at & 8)];
	for (unsigned x = 0; x < 8; x++) {
		unsigned const n = 7 - x;
		to[x] = (uint8_t) ((board.planes[2][at] >> n & 1) << 2 | (board.planes[1][at] >> n & 1) << 1 | (board.planes[0][at] >> n & 1));
	}
}

// --- Sound ---

static void psgTell(unsigned n, uint64_t ticks, bool isData, uint8_t data) {
	if (isData) {
		psgTo(&board.psg[n], &wiring, (int64_t) (ticks / STEP), &sounds[n]);
		psgWrite(&board.psg[n], &wiring, data);
	} else {
		psgAddress(&board.psg[n], data);
	}
}

static uint8_t audioRead(uint16_t at) {
	return at == 0x3000 ? board.latch : 0;
}

static void audioWrite(uint16_t at, uint8_t data) {
	if (at == 0x3000) {
		board.audioAsks = data & 1;
	} else if ((at & 0xFFFE) == 0x5000 || (at & 0xFFFE) == 0x6000) {
		psgTell(at >= 0x6000, (uint64_t) arcZ80Now(), at & 1, data);
	}
}

static void audioEvent(int64_t at) {
	board.audio.nmi |= board.audioAsks;
	board.audio.event = at + NMI;
}

static void audioTo(uint64_t ticks) {
	if (hw.audioRom && !audioRuns) {
		audioRuns = true;
		arcZ80Run(&board.audio, &audioBus, (int64_t) ticks);
		audioRuns = false;
	}
}

// --- The first processor ---

static uint64_t now(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static uint8_t port(unsigned n) {
	return (uint8_t) *hw.port[n];
}

static uint8_t answer(const struct Answer* a) {
	uint16_t const pc = arcZ80Pc();
	while (a && a->pc && a->pc != pc) {
		a++;
	}
	return a ? a->data : 0;
}

static uint8_t readOther(uint16_t at) {
	if (at >= 0xC000 && at < 0xC100) {     // (flyboy's)
		return at >= 0xC085 && at <= 0xC099 ? answer(hw.way->low) : board.ram[at & 0xFF];
	}
	if (hw.kind == IMAGO && at >= 0x1000 && at < 0x2000) {
		board.from = at & 0xFFF;
		return 0xFF;
	}
	switch (at & 0xF800) {
	case 0xC800:
		if (hw.kind == JUMPCOAS) {
			return at == 0xC900 ? hw.way->answer : 0;
		}
		return hw.way->low && (at < 0xC8FB || at > 0xC900) ? 0 : answer(hw.way->high);
	case 0xE000: return hw.kind != JUMPCOAS && at == 0xE000 ? port(0) : 0;
	case 0xE800: return hw.kind == JUMPCOAS ? at < 0xE804 ? port(at & 3) : 0 : at == 0xE800 ? port(1) : 0;
	case 0xF000: return hw.kind != JUMPCOAS && at == 0xF000 ? port(2) : 0;
	case 0xF800:
		if (hw.kind == FASTFRED && at == 0xF800) {
			board.quiet = 0, board.kicked = 1;
		}
		return 0;
	default: return 0;
	}
}

static void latchWrite(unsigned which, uint8_t on) {
	switch (which) {
	case 1:
		board.asks = on;
		board.line &= on;
		break;
	case 2: board.colorBank = (uint8_t) ((board.colorBank & 0x10) | on << 3); break;
	case 3: board.colorBank = (uint8_t) ((board.colorBank & 0x08) | on << 4); break;
	case 4:
		if (hw.kind == IMAGO) {
			board.cpu.irq = on;
		} else {
			board.tileBank = (uint8_t) ((board.tileBank & 2) | on);
		}
		break;
	case 5: board.tileBank = hw.kind == IMAGO ? on : (uint8_t) ((board.tileBank & 1) | on << 1); break;
	case 6: board.flipX = on; break;
	case 7: board.flipY = on; break;
	default: break;
	}
}

static void copy(unsigned at) {            // the byte that was read last, into the sprites
	for (unsigned plane = 0; plane < 3; plane++) {
		board.planes[plane][at] = hw.copied[board.from + 0x2000 * plane + 0x1000 * board.spriteBank];
	}
	eightDots(at);
}

static void writeOther(uint16_t at, uint8_t data) {
	switch (at & 0xF800) {
	case 0xB800:
		if (hw.kind == IMAGO) {
			copy(at & (PLANE - 1));
		}
		break;
	case 0xE000:
		if (at == 0xE000 && hw.kind != IMAGO) {
			board.back = data;
		}
		break;
	case 0xF000:
		if (hw.kind != IMAGO || at < 0xF400) {
			latchWrite(at & 7, data & 1);
		} else if (at == 0xF401) {
			board.spriteBank = data >> 1 & 1;
		}
		break;
	case 0xF800:
		if (hw.kind == JUMPCOAS) {
			if (at < 0xF802) {
				psgTell(0, now(), at & 1, data);
			}
		} else if (at == 0xF800) {
			audioTo(now());
			board.latch = data;
		}
		break;
	default: break;
	}
}

// --- The board ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = CPU_HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base;
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.audio);
	board.cpu.event = INT64_MAX;
	board.audio.event = board.audio.event < 0 || board.audio.event > FRAME + NMI ? NMI : board.audio.event;
	for (unsigned n = 0; n < 2; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&sounds[n]);
	}
	board.scroll &= STARS_WIDE * HEIGHT - 1;
	board.from &= 0xFFF;
	board.asks &= 1, board.line &= 1, board.audioAsks &= 1, board.tileBank &= 3, board.colorBank &= 0x18, board.flipX &= 1, board.flipY &= 1;
	board.spriteBank &= 1, board.moves &= 1, board.kicked &= 1, board.late &= 1;
	for (unsigned at = 0; at < PLANE && hw.kind == IMAGO; at++) {
		eightDots(at);
	}
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	arcTilesFree(&hw.front);
	arcTilesFree(&hw.web);
}

static void colorsLoad(const struct ArcMemory* proms) {
	struct ArcWire const wire = { 4, { 1000, 470, 220, 100 }, 470, 0 };
	static const uint8_t star[4] = { 0x00, 0x88, 0xCC, 0xFF };
	uint8_t levels[1][256];
	arcWires(&wire, 1, levels);
	for (unsigned i = 0; i < COLORS; i++) {
		uint32_t color = 0;
		for (unsigned n = 0; n < 3; n++) {
			color = color << 8 | levels[0][i + n * COLORS < proms->size ? proms->data[i + n * COLORS] & 0xF : 0];
		}
		hw.colors[i] = color;
	}
	for (unsigned i = 0; i < 64; i++) {
		hw.colors[STAR_COLORS + i] = (uint32_t) star[i & 3] << 16 | (uint32_t) star[i >> 2 & 3] << 8 | star[i >> 4];
	}
	hw.colors[WEB_COLORS] = 0x500000;
	hw.webPens[0] = WEB_COLORS, hw.webPens[1] = WEB_COLORS + 1;
	for (unsigned set = 0; set < SETS; set++) {
		for (unsigned dot = 0; dot < 8; dot++) {
			hw.pens[set][dot] = (uint16_t) (dot ? set * 8 + dot : ARC_CLEAR);
		}
	}
}

static void starsMake(void) {              // where the shift register of the space board has them
	uint32_t shift = 0;
	unsigned n = 0;
	for (unsigned i = 0; i < STARS_WIDE * HEIGHT; i++) {
		shift = shift << 1 | ((~shift >> 16 ^ shift >> 4) & 1);
		if (!(shift >> 16 & 1) && (shift & 0xFF) == 0xFF && (~shift >> 8 & 0x3F) && n < STARS) {
			hw.stars[n].x = i % STARS_WIDE, hw.stars[n].y = (uint8_t) (i / STARS_WIDE), hw.stars[n++].color = ~shift >> 8 & 0x3F;
		}
	}
}

static bool tilesLoad(void) {
	const struct ArcMemory *const tiles = arcMemory("gfx1"), *const sprites = hw.kind == JUMPCOAS ? tiles : arcMemory("gfx2");
	const struct ArcMemory *const front = arcMemory("gfx3"), *const web = arcMemory("gfx4");
	if (!tiles || !sprites || (hw.kind == IMAGO && (!front || !web || sprites->size < 0x6000))) {
		return false;
	}
	struct ArcLayout small = { .width = 8, .height = 8, .planes = 3, .step = 64 }, large = { .width = 16, .height = 16, .planes = 3, .step = 256 };
	for (unsigned i = 0; i < 16; i++) {
		small.x[i & 7] = i & 7, small.y[i & 7] = 8 * (i & 7);
		large.x[i] = (i & 7) + (i >> 3) * 64, large.y[i] = 8 * (i & 7) + (i >> 3) * 128;
	}
	for (unsigned plane = 0; plane < 3; plane++) {
		small.plane[plane] = tiles->size / 3 * 8 * (2 - plane), large.plane[plane] = sprites->size / 3 * 8 * (2 - plane);
	}
	small.count = tiles->size / 24, large.count = hw.kind == IMAGO ? OWN_SPRITES : sprites->size / 96;
	bool good = arcTilesLoad(&hw.tiles, tiles, &small) && arcTilesLoad(&hw.sprites, sprites, &large);
	if (hw.kind == IMAGO) {
		for (unsigned plane = 0; plane < 3; plane++) {
			small.plane[plane] = front->size / 3 * 8 * (2 - plane);
		}
		small.count = front->size / 24;
		good &= arcTilesLoad(&hw.front, front, &small);
		small.planes = 1, small.plane[0] = 0, small.count = web->size / 8;
		good &= arcTilesLoad(&hw.web, web, &small);
	}
	return good;
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const audio = arcMemory("audiocpu"), *const proms = arcMemory("proms");
	static const char* const tags[2][4] = { { "BUTTONS", "JOYS", "DSW", "DSW" }, { "DSW1", "DSW2", "BUTTONS", "JOYS" } };
	memset(&hw, 0, sizeof(hw));
	hw.kind = !strcmp(set->machine, "jumpcoas") ? JUMPCOAS : !strcmp(set->machine, "imago") ? IMAGO : FASTFRED;
	for (unsigned i = 0; i < sizeof(ways) / sizeof(*ways); i++) {
		hw.way = strcmp(set->init, ways[i].init) ? hw.way : &ways[i];
	}
	if (!hw.way || !program || program->size < 0x10000 || (hw.kind != JUMPCOAS && (!audio || audio->size < 0x2000)) || !proms) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	if (!tilesLoad()) {
		unload();
		snprintf(problem, size, "Something of this set's picture (%s) is missing", set->machine);
		return false;
	}
	hw.rom = program->data, hw.audioRom = hw.kind == JUMPCOAS ? NULL : audio->data, hw.copied = hw.kind == IMAGO ? arcMemory("gfx2")->data : NULL;
	for (unsigned n = 0; n < 4; n++) {
		hw.port[n] = arcPort(tags[hw.kind == JUMPCOAS][n]);
	}
	colorsLoad(proms);
	starsMake();

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arcZ80Map(&bus, 0xC000, 0xC7FF, board.ram, board.ram);
	uint32_t const codes = hw.kind == JUMPCOAS ? 0xD800 : 0xD000, objects = hw.kind == JUMPCOAS ? 0xD000 : 0xD800;
	arcZ80Map(&bus, codes, codes + 0x3FF, board.codes, board.codes);
	arcZ80Map(&bus, objects, objects + (hw.kind == IMAGO ? 0xFF : 0x3FF), board.objects, board.objects);
	if (hw.kind == IMAGO) {
		arcZ80Map(&bus, 0x0000, 0x0FFF, hw.rom, NULL);
		arcZ80Map(&bus, 0x2000, 0x6FFF, hw.rom + 0x2000, NULL);
		arcZ80Map(&bus, 0xB000, 0xB3FF, board.more, board.more);
		arcZ80Map(&bus, 0xC800, 0xCBFF, board.front, board.front);
	} else {
		arcZ80Map(&bus, 0x0000, hw.kind == JUMPCOAS ? 0x7FFF : 0xBFFF, hw.rom, NULL);
		arcZ80Map(&bus, codes + 0x400, codes + 0x7FF, board.codes, board.codes);
	}
	if (hw.way->low) {
		arcZ80Map(&bus, 0xC000, 0xC0FF, NULL, board.ram);
	}
	memset(&audioBus, 0, sizeof(audioBus));
	audioBus.readOther = audioRead, audioBus.writeOther = audioWrite, audioBus.event = audioEvent;
	if (hw.audioRom) {
		arcZ80Map(&audioBus, 0x0000, 0x1FFF, hw.audioRom, NULL);
		arcZ80Map(&audioBus, 0x2000, 0x23FF, board.audioRam, board.audioRam);
	}

	arcOutput.width = WIDTH, arcOutput.height = SEEN;
	arcOutput.frameRate = RATE, arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.ram, RAM, 0xC000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.codes, MAP, codes };
	arcWatched[2] = (struct ArcWork) { board.objects, MAP, objects };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&sounds[0]);
	arcStreamPart(&sounds[1]);
	return true;
}

static void reset(void) {                  // its memories stay as they are
	arcZ80Reset(&board.cpu);
	arcZ80Reset(&board.audio);
	board.quiet = 0;
	for (unsigned i = 0; i < 8; i++) {
		latchWrite(i, 0);
	}
	for (unsigned n = 0; n < 2; n++) {
		for (unsigned i = 0; i < 14; i++) {
			psgAddress(&board.psg[n], (uint8_t) i);
			psgWrite(&board.psg[n], &wiring, 0);
		}
	}
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.audio);
	board.audio.event = NMI;
	for (unsigned n = 0; n < 2; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&sounds[n], SOUND_RATE, SOUND_RATE, 0.125);
	}
	if (hw.kind == IMAGO) {
		memset(hw.sprites.dots, 0, (size_t) OWN_SPRITES * 256);
	}
	reset();
	board.late = arcMameLike;              // (MAME's screens start at a blank that nobody is told of)
}

static void blank(void) {
	if (board.kicked && ++board.quiet >= PATIENCE) {
		reset();
	}
	board.cpu.nmi |= board.asks && !board.line;
	board.line |= board.asks;
}

static void frame(void) {
	clocksSet();
	if (!board.late) {
		blank();
	}
	board.late = 0;
	int64_t const cycles = arcCycles(&board.clock, FRAME);
	arcZ80Run(&board.cpu, &bus, cycles);
	audioTo(FRAME);
	show();

	static int32_t sums[2 * SOUNDS];
	memset(sums, 0, sizeof(sums));
	for (unsigned n = 0; n < (hw.audioRom ? 2 : 1); n++) {
		psgTo(&board.psg[n], &wiring, FRAME / STEP, &sounds[n]);
		arcStreamMix(&sounds[n], sums, SOUNDS);
		psgFrame(&board.psg[n], FRAME / STEP);
	}
	arcSoundFinish(sums, SOUNDS);
	arcClockFrame(&board.clock, FRAME);
	arcZ80Frame(&board.cpu, cycles);
	arcZ80Frame(&board.audio, hw.audioRom ? FRAME : 0);
}

static void mode(void) {
}

const struct ArcBoard fastfredBoard = { "Kaneko's board of 1982, and two like it", load, unload, power, frame, mode };
