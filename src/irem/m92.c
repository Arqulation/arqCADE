/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's irem/m92.cpp and m92_v.cpp (BSD-3-Clause). */

// Irem's M92 of 1991. A V33 has three maps of tiles, each 64 or 128 of them wide, that can scroll line by line, and sprites and colors that
// the board copies when it is told to, the sprites sorted by layer if that is asked for. A line that the program chooses interrupts it,
// so that it can scroll what is below by itself. The sound is made by a V35 (v35sound.h). A copy of one game has an MSM6295 for that,
// and other sprites.

#include "m92.h"
#include "../cpunec.h"
#include "../pic8259.h"
#include "msm6295.h"
#include "planes.h"
#include "v35sound.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 26666666,          // a tick: the crystal's, four to a dot
	DOT = 4, LINE = 424 * DOT, LINES = 262, BLANK = 248, TICKS_FRAME = LINE * LINES,
	TOP = 8, LEFT = 80, WIDTH = 320, HEIGHT = 240,
	MAIN_HERTZ = 9000000, OKI_HERTZ = 1000000, OKI_RATE = 48000, OKI_BANK = 0x40000,
	WORK = 0x10000, MAPS = 0x10000, KEPT = 0x2000, BANK = 0x20000,
	PALETTE = 0x2000, WAITING = 0x1000, LIST = 0x400,  // words: the colors, those that wait to be copied, and a list of sprites
	LAYERS = 3,
};
enum Port { PLAYERS12, COINS, SWITCHES, PLAYERS34, PORTS };
enum Kind {
	BANKED = 1, STORES = 2,         // 128 KiB of the program come in banks; an EEPROM keeps the best scores
	EARLY = 4,                      // the maps are lower down in memory
	LINES_FIRST = 8,                // sprites from ROMs of 16 bits
	COPY = 16,
};
static const struct Machine {
	const char* name;
	uint8_t cipher, kind;
} machines[] = {
	{ "gunforce", IREM_011, 0 }, { "bmaster", IREM_012, 0 }, { "lethalth", IREM_014, EARLY }, { "uccops", IREM_015, 0 }, { "mysticri", IREM_016, 0 },
	{ "majtitl2", IREM_017, BANKED | STORES }, { "majtitl2a", IREM_016, BANKED | STORES }, { "hook", IREM_018, 0 }, { "ppan", IREM_CIPHERS, COPY },
	{ "rtypeleo", IREM_019, 0 }, { "inthunt", IREM_020, 0 }, { "nbbatman", IREM_024, BANKED }, { "leaguemna", IREM_024, BANKED | LINES_FIRST },
	{ "psoldier", IREM_025, LINES_FIRST }, { "dsoccr94j", IREM_026, BANKED | LINES_FIRST }, { "gunforc2", IREM_014, BANKED }, { "geostorma", IREM_026, BANKED },
};

enum { SCROLL_Y, SCROLL_X = 2 };               // of a map's four registers
enum { LIST_SIZE, DIRECT, HOW, START = 4 };    // of the copying's eight: its size, what the program sees (bit 0 the copied sprites, bit 1 the colors), …
static struct {
	struct ArcNec cpu;
	struct ArcClock clock, soundClock;
	struct Pic8259 pic;
	struct Msm6295 oki;
	uint64_t okiAt, okiRest, mixRest;  // how far it has got; and what is left of its next sample, and of the output's
	int32_t raster;                    // the line that interrupts
	uint8_t work[WORK], maps[MAPS];
	uint16_t sprites[2 * LIST], copied[LIST], waiting[WAITING], palette[PALETTE];
	uint16_t scroll[LAYERS][4], master[4], copying[8], look;
	uint8_t bank, okiBank;
	uint8_t copies, late;
	uint8_t spare[6];
} board;
static uint8_t kept[KEPT];
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	uint8_t* program;
	const struct ArcMemory* samples;
	uint32_t mapsAt;
	struct ArcTiles tiles, bodies;
	uint16_t kinds[2][3][16];          // of the last map and the others, by a tile's group and a dot's number: CLEAR and HIDES
} hw;
static struct ArcNecBus bus;
static struct ArcStream spoken;            // the MSM6295's

static inline unsigned word(const uint8_t* at) {
	return at[0] | (unsigned) at[1] << 8;
}

static inline void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcNecNow());
}

static int64_t soundAt(uint64_t ticks) {
	return arcCycles(&board.soundClock, ticks);
}

// --- The picture ---

enum { CLEAR = 0x8000, HIDES = 0x4000, FREE = 0x8000, NUMBER = PALETTE - 1 };  // a map's dot isn't there, or is above sprites; a sprite's that nothing is above
static uint16_t bodies[HEIGHT][WIDTH], dots[HEIGHT][WIDTH];
static uint32_t hues[PALETTE];
static int drawn;                          // the lines that are, since the last blank

static void hueSet(unsigned at) {
	uint32_t const c = board.palette[at];
	uint32_t const rgb = (c & 31) << 16 | (c >> 5 & 31) << 8 | (c >> 10 & 31);
	hues[at] = rgb << 3 | (rgb >> 2 & 0x070707);
}

// The switch alone turns the picture round
static bool turned(void) {
	return !arcMameLike && !(*hw.port[SWITCHES] & 0x100);
}

static void bodyDraw(struct ArcCanvas* c) {
	bool const copy = hw.machine->kind & COPY, order = board.look & 0x2000 || copy;
	const uint16_t* const list = copy ? board.sprites : board.copied;
	unsigned const end = copy ? (list[0] & 0xFFu) * 4 + 4 : LIST;
	uint16_t starts[LIST / 4 + 1];
	unsigned count = 0;
	for (unsigned at = copy ? 4 : 0; at < end; at += 4u << (list[at] >> 11 & 3)) {
		starts[count++] = (uint16_t) at;
	}
	while (count--) {                      // (the first is above the others)
		const uint16_t* const s = list + starts[count];
		int const w = 1 << (s[0] >> 11 & 3), h = 1 << (s[0] >> 9 & 3);
		int const left = (copy ? s[3] & 511 : (s[3] - 16) & 511) - LEFT;
		int top = 384 - 16 * h - (s[0] & 511) - TOP;
		if (copy) {
			top += 512 * (384 - 16 - 7 - 128 < (s[0] & 511)) - 7 - 128;
		}
		if (top >= c->bottom || top + 16 * h <= c->top) {
			continue;
		}
		bool const flipX = s[2] & 0x100, flipY = s[2] & 0x200;
		unsigned const color = (s[2] & (order ? 0x7Fu : 0xFFu)) | (board.look >> 7 & 0x100);
		uint16_t pens[16] = { ARC_CLEAR };
		for (unsigned i = 1; i < 16; i++) {
			pens[i] = (uint16_t) (color << 4 | i | (order && s[2] & 0x80 ? FREE : 0));
		}
		for (int x = 0; x < w; x++) {
			for (int y = 0; y < h; y++) {
				unsigned const tile = s[1] + 8u * (unsigned) (flipX ? w - 1 - x : x) + (unsigned) (flipY ? h - 1 - y : y);
				arcDraw(c, &hw.bodies, tile, pens, flipX, flipY, left + 16 * x, top + 16 * y);
				arcDraw(c, &hw.bodies, tile, pens, flipX, flipY, left + 16 * x - 512, top + 16 * y);
			}
		}
	}
}

static void mapLine(uint16_t* to, unsigned layer, unsigned line) {
	unsigned const how = board.master[layer];
	bool const wide = how & 4, copy = hw.machine->kind & COPY;
	if (how & 0x10) {
		for (int x = 0; x < WIDTH; x++) {
			to[x] = CLEAR;
		}
		return;
	}
	unsigned const down = (line + (copy ? 8 : 128) + board.scroll[layer][SCROLL_Y]) & 511;
	unsigned const moved = how & 0x40 ? word(board.maps + 0xF400 + 0x400 * layer + 2 * down) : board.scroll[layer][SCROLL_X];
	unsigned across = moved + iremDot(turned(), LEFT, WIDTH, 2 * (int) layer) - (copy ? 11 : 0) + (wide ? 256 : 0);
	unsigned const row = (how & 3) * 0x4000 + (down >> 3) * (wide ? 512 : 256), last = wide ? 127 : 63, high = (board.look >> 7 & 0x180u) << 4;
	for (int x = 0; x < WIDTH;) {
		const uint8_t* const cell = board.maps + ((row + (across >> 3 & last) * 4) & (MAPS - 1));
		unsigned const look = word(cell + 2), code = word(cell) | (look & 0x8000) << 1, color = (look & 0x7F) << 4 | high;
		const uint16_t* const kinds = hw.kinds[layer == LAYERS - 1][look & 0x100 ? 2 : look >> 7 & 1];
		const uint8_t* const from = hw.tiles.dots + (size_t) (code % hw.tiles.count) * 64 + (look & 0x400 ? ~down & 7 : down & 7) * 8;
		int n = 8 - (int) (across & 7), at = look & 0x200 ? (int) (~across & 7) : (int) (across & 7);
		int const move = look & 0x200 ? -1 : 1;
		n = n < WIDTH - x ? n : WIDTH - x;
		for (int i = 0; i < n; i++, at += move) {
			to[x + i] = (uint16_t) (color | from[at] | kinds[from[at]]);
		}
		x += n, across += (unsigned) n;
	}
}

static void lineDraw(int y) {
	uint16_t line[LAYERS][WIDTH];
	for (unsigned l = 0; l < LAYERS; l++) {
		mapLine(line[l], l, (unsigned) y + TOP);
	}
	for (int x = 0; x < WIDTH; x++) {
		uint16_t const a = line[0][x], b = line[1][x], c = line[2][x], body = bodies[y][x];
		uint16_t const dot = !(a & CLEAR) ? a : !(b & CLEAR) ? b : c & CLEAR ? 0 : c;
		dots[y][x] = (body && (body & FREE || !((a | b | c) & HIDES)) ? body : dot) & NUMBER;
	}
}

static void paint(int from, int to) {
	if (arcPictureSkipped) {
		return;
	}
	bool const round = turned();
	for (int y = from; y < to; y++) {
		uint32_t* const line = arcPicture + (round ? HEIGHT - 1 - y : y) * WIDTH;
		for (int x = 0; x < WIDTH; x++) {
			line[round ? WIDTH - 1 - x : x] = hues[dots[y][x]];
		}
	}
}

static void drawTo(int until) {
	until = until < HEIGHT ? until : HEIGHT;
	if (until <= drawn) {
		return;
	}
	int const from = turned() ? HEIGHT - until : drawn, end = turned() ? HEIGHT - drawn : until;
	drawn = until;
	struct ArcCanvas canvas = { .dots = bodies[0], .width = WIDTH, .height = HEIGHT, .left = 0, .top = from, .right = WIDTH, .bottom = end };
	memset(bodies[from], 0, sizeof(bodies[0]) * (size_t) (end - from));
	if (!(board.look & 0x80)) {
		bodyDraw(&canvas);
	}
	for (int y = from; y < end; y++) {
		lineDraw(y);
	}
	if (!arcMameLike) {
		paint(from, end);
	}
}

// Before something changes that the picture is made of: what the screen has shown is drawn. (MAME draws at the lines that interrupt, and
// has one set of colors for the whole of a picture.)
static void changes(void) {
	if (!arcMameLike) {
		uint64_t const now = nowTicks();
		drawTo((int) (now / LINE) - (LINES - BLANK) - TOP + (now % LINE >= LEFT * DOT));
	}
}

// --- Copying ---

// The sprites of a layer after those of the one before, or all of them as they come; the last layer's only if that is asked for
static void spritesCopy(unsigned most) {
	const uint16_t* const from = board.sprites + (board.look & 8 ? LIST : 0);
	bool const sorts = board.copying[HOW] & 1, last = board.copying[HOW] & 8;
	unsigned to = 0;
	for (unsigned layer = 0; layer < 8; layer++) {
		for (unsigned at = 0, step; at < LIST; at += step) {
			unsigned const own = from[at] >> 13;
			step = 4u << (from[at] >> 11 & 3);
			if ((!sorts || own == layer) && (own != 7 || last)) {
				memcpy(board.copied + to, from + at, 4 * sizeof(from[0]));
				to += step;
				if (to >= most) {
					return;
				}
			}
		}
		if (layer == 6 && !last) {
			return;
		}
	}
}

static void interrupts(void) {
	board.cpu.irq = pic8259Irq(&board.pic);
}

static void copyStart(void) {
	unsigned const from = board.look << 6 & 0xC00, to = board.copying[HOW] << 2 & 0x1C00;
	unsigned words = 0x400;
	changes();
	for (unsigned i = 0; i < 0x400; i++) {
		board.palette[to | i] = board.waiting[from | i];
		hueSet(to | i);
	}
	memset(board.copied, 0, sizeof(board.copied));
	if (board.copying[LIST_SIZE] & 0xFF) {
		unsigned const most = (0x100 - (board.copying[LIST_SIZE] & 0xFFu)) * 4;
		words += most;
		spritesCopy(most);
	}
	board.copies = 1;                      // (for half a dot a word, as MAME supposes)
	board.cpu.event = arcCycles(&board.clock, nowTicks() + words * (DOT / 2));
	pic8259Line(&board.pic, 1, false);
	interrupts();
}

static void copyEnd(int64_t now) {
	(void) now;
	board.cpu.event = INT64_MAX;
	board.copies = 0;
	pic8259Line(&board.pic, 1, true);
	interrupts();
}

// --- The main processor's bus ---

static uint16_t* spriteAt(unsigned at) {
	return board.copying[DIRECT] & 1 && !(hw.machine->kind & COPY) ? board.copied + at : board.sprites + (at | (board.look << 10 & 0x400));
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	if (address >= 0xF8000 && address < 0xF8800) {
		return *spriteAt(address >> 1 & 0x3FF);
	}
	if (address >= 0xF8800 && address < 0xF9000) {
		unsigned const at = address >> 1 & 0x3FF;
		return board.copying[DIRECT] & 2 || hw.machine->kind & COPY ? board.palette[at | (board.look << 2 & 0x1C00)] : board.waiting[at | (board.look << 9 & 0xC00)];
	}
	return hw.machine->kind & STORES && address >= 0xF0000 && address < 0xF4000 ? kept[address >> 1 & (KEPT - 1)] : 0;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	unsigned const at = address >> 1 & 0x3FF;
	bool const copy = hw.machine->kind & COPY;
	if (address >= 0xF8000 && address < 0xF8800) {
		put(spriteAt(at), data, mask);
	} else if (address >= 0xF8800 && address < 0xF9000) {
		if (board.copying[DIRECT] & 2 || copy) {
			unsigned const to = at | (board.look << 2 & 0x1C00);
			changes();
			put(&board.palette[to], data, mask);
			hueSet(to);
		} else {
			put(&board.waiting[at | (board.look << 9 & 0xC00)], data, mask);
		}
	} else if (address >= 0xF9000 && address < 0xF9010 && !copy) {
		put(&board.copying[address >> 1 & 7], data, mask);
		if ((address >> 1 & 7) == START) {     // (whatever is written)
			copyStart();
		}
	} else if (address == 0xF9800 && !copy) {
		changes();
		put(&board.look, data, mask);
	} else if (hw.machine->kind & STORES && address >= 0xF0000 && address < 0xF4000 && mask & 0x00FF) {
		kept[address >> 1 & (KEPT - 1)] = (uint8_t) data;
	}
}

static void bankSet(void) {
	if (hw.machine->kind & BANKED) {
		arcNecMap(&bus, 0xA0000, 0xBFFFF, hw.program + 0x80000 + board.bank * BANK, NULL);
	}
}

static void answered(void) {
	pic8259Line(&board.pic, 3, v35SoundAnswers());
	interrupts();
}

static inline uint8_t okiByte(const struct ArcMemory* m, uint32_t at) {
	at += board.okiBank * OKI_BANK;
	return at < m->size ? m->data[at] : 0;
}
#define MSM6295_NAME(x) m92Oki##x
#define MSM6295_BUS const struct ArcMemory
#define MSM6295_ROM(m, s, a) okiByte((m), (a))
#include "msm6295.inc"

static void okiTo(uint64_t ticks) {
	uint64_t const each = (uint64_t) m92OkiDivider(&board.oki) * BASE_HERTZ;
	board.okiRest += ticks > board.okiAt ? (ticks - board.okiAt) * OKI_HERTZ : 0;
	board.okiAt = ticks;
	for (; board.okiRest >= each; board.okiRest -= each) {
		int32_t level;
		if (!m92OkiRun(hw.samples, &board.oki, &level, 1)) {
			level = 0;
		}
		arcStreamAdd(&spoken, level, level);
	}
}

static uint16_t portIn(uint16_t port, uint16_t mask) {
	bool const low = mask & 0x00FF, copy = hw.machine->kind & COPY;
	switch (port) {
	case 0x00: return (uint16_t) *hw.port[PLAYERS12];
	case 0x02: return (uint16_t) ((*hw.port[COINS] & 0xFF7F) | (board.copies ? 0 : 0x80));
	case 0x04: return (uint16_t) *hw.port[SWITCHES];
	case 0x06: return (uint16_t) *hw.port[PLAYERS34];
	case 0x08:
		if (low && !copy) {
			uint8_t const data = v35SoundAnswer(soundAt(nowTicks()));
			answered();
			return data;
		}
		return 0;
	case 0x18:
		if (low && copy) {
			okiTo(nowTicks());
			return m92OkiRead(&board.oki);
		}
		return 0;
	case 0x40: case 0x42:
		if (low) {
			uint8_t const data = pic8259Read(&board.pic, port >> 1 & 1);
			interrupts();
			return data;
		}
		return 0;
	default: return 0;
	}
}

static void portOut(uint16_t port, uint16_t data, uint16_t mask) {
	bool const low = mask & 0x00FF, copy = hw.machine->kind & COPY;
	if (port >= 0x80 && port < 0xA0) {
		unsigned const at = port >> 1 & 3, layer = (port - 0x80u) >> 3;
		changes();
		put(layer < LAYERS ? &board.scroll[layer][at] : &board.master[at], data, mask);
		if (port == 0x9E) {
			board.raster = (board.master[3] & 0x1FF) - 128;
			pic8259Line(&board.pic, 2, false);
			interrupts();
		}
		return;
	}
	switch (port) {
	case 0x00:
		if (low && !copy) {
			v35SoundSend(soundAt(nowTicks()), (uint8_t) data);
		}
		break;
	case 0x10:
		if (low && copy) {
			okiTo(nowTicks());
			board.okiBank = data & 3;
		}
		break;
	case 0x18:
		if (low && copy) {
			okiTo(nowTicks());
			m92OkiWrite(hw.samples, &board.oki, (uint8_t) data);
		}
		break;
	case 0x20:
		if (low) {
			board.bank = data >> 1 & 3;
			bankSet();
		}
		break;
	case 0x40: case 0x42:
		if (low) {
			pic8259Write(&board.pic, port >> 1 & 1, (uint8_t) data);
			interrupts();
		}
		break;
	case 0xC0:
		if (!copy) {
			v35SoundReset(soundAt(nowTicks()), !(data & mask));
		}
		break;
	default:
		break;
	}
}

static uint8_t vector(void) {
	uint8_t const number = pic8259Acknowledge(&board.pic);
	interrupts();
	return number;
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
	board.soundClock.hertz = V35SOUND_HERTZ, board.soundClock.base = (uint64_t) BASE_HERTZ * V35SOUND_DIVIDER;
}

static void stateLoaded(void) {
	board.clock.rest %= BASE_HERTZ, board.soundClock.rest %= (uint64_t) BASE_HERTZ * V35SOUND_DIVIDER;
	clocksSet();
	board.bank &= 3, board.okiBank &= 3, board.copies &= 1, board.late &= 1;
	bankSet();
	arcNecLoaded(&board.cpu, &bus);
	pic8259Loaded(&board.pic);
	if (hw.machine->kind & COPY) {
		m92OkiLoaded(&board.oki);
		arcStreamLoaded(&spoken);
		board.okiRest %= (uint64_t) 165 * BASE_HERTZ, board.mixRest %= BASE_HERTZ, board.okiAt = 0;
	}
	for (unsigned i = 0; i < PALETTE; i++) {
		hueSet(i);
	}
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1_P2", "COINS_DSW3", "DSW", "P3_P4" };
	struct ArcMemory* const program = arcMemory("maincpu");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, arcGame.set->machine) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	unsigned const kind = m ? m->kind : 0;
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = kind & COPY ? OKI_RATE : V35SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	bool good = m && program && program->size >= (kind & BANKED ? 0x100000 : kind & EARLY ? 0x80000 : 0xC0000);
	good = good && iremPlanes(&hw.tiles, "gfx1", IREM_TILES) && iremPlanes(&hw.bodies, "gfx2", kind & LINES_FIRST ? IREM_BODIES_LINES : IREM_BODIES);
	hw.samples = arcMemory("oki");
	good = good && (kind & COPY ? hw.samples != NULL : v35SoundLoad((enum IremCipher) m->cipher));
	if (!good) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned last = 0; last < 2; last++) {
		for (unsigned dot = 0; dot < 16; dot++) {
			uint16_t const nothing = dot || last ? 0 : CLEAR;
			hw.kinds[last][0][dot] = nothing;
			hw.kinds[last][1][dot] = dot >= 8 ? HIDES : nothing;
			hw.kinds[last][2][dot] = dot ? HIDES : nothing;
		}
	}

	hw.program = program->data;
	hw.mapsAt = kind & EARLY ? 0x80000 : 0xD0000;
	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_V33;
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.vector = vector, bus.event = copyEnd;
	arcNecMap(&bus, 0x00000, kind & EARLY ? 0x7FFFF : kind & BANKED ? 0x9FFFF : 0xBFFFF, program->data, NULL);
	if (!(kind & EARLY)) {
		arcNecMap(&bus, 0xC0000, 0xCFFFF, program->data, NULL);  // (one game looks for its program here)
	}
	arcNecMap(&bus, hw.mapsAt, hw.mapsAt + MAPS - 1, board.maps, board.maps);
	arcNecMap(&bus, 0xE0000, 0xEFFFF, board.work, board.work);
	arcNecMap(&bus, 0xFFC00, 0xFFFFF, program->data + 0x7FC00, NULL);
	bankSet();

	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, 0xE0000 };
	arcWatched[1] = (struct ArcWork) { board.maps, MAPS, hw.mapsAt };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) (kind & COPY ? board.sprites : board.copied), sizeof(board.copied), 0xF8000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.palette, sizeof(board.palette), 0xF8800 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.master, sizeof(board.master), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	if (kind & COPY) {
		arcStreamPart(&spoken);
	}
	if (kind & STORES) {
		const struct ArcMemory* const first = arcMemory("eeprom");
		memset(kept, 0xFF, sizeof(kept));
		if (first) {
			memcpy(kept, first->data, first->size < KEPT ? first->size : KEPT);
		}
		arcKept = (struct ArcKept) { kept, KEPT };
		arcStatePart(kept, KEPT, NULL);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	pic8259Reset(&board.pic);
	board.raster = -1;
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of, and these boards' lines count from the top on)
	for (unsigned i = 0; i < PALETTE; i++) {
		hueSet(i);
	}
	bankSet();
	arcNecPower(&board.cpu, &bus);
	board.cpu.event = INT64_MAX;
	if (hw.machine->kind & COPY) {
		m92OkiPower(&board.oki, true);
		arcStreamSet(&spoken, (double) OKI_HERTZ / m92OkiDivider(&board.oki), OKI_RATE, 16);
	} else {
		v35SoundPower(false);
	}
}

static int interrupting(void) {  // the line that does, and what planes.h says of it
	return turned() ? 255 - board.raster : board.raster;
}

// From one blank's start to the next
static void frame(void) {
	bool const copy = hw.machine->kind & COPY;
	clocksSet();
	drawn = 0;
	for (int n = 0; n < LINES; n++) {
		int const line = (BLANK + n) % LINES;
		uint64_t const end = (uint64_t) (n + 1) * LINE;
		if (!board.late || line < BLANK) {
			if (line == interrupting() && arcMameLike && line < BLANK) {
				drawTo(line + 1 - TOP);
			}
			pic8259Line(&board.pic, 2, line == interrupting());
			pic8259Line(&board.pic, 0, line == BLANK);
			interrupts();
		}
		arcNecRun(&board.cpu, &bus, arcCycles(&board.clock, end));
		if (!copy) {
			v35SoundTo(soundAt(end));
			answered();
		}
	}
	board.late = 0;
	drawTo(HEIGHT);
	if (arcMameLike) {
		paint(0, HEIGHT);
	}
	arcNecFrame(&board.cpu, &bus, arcClockFrame(&board.clock, TICKS_FRAME));
	if (copy) {
		static int32_t sums[2 * ARC_SOUND_MAX];
		okiTo(TICKS_FRAME);
		board.okiAt = 0;
		uint64_t const due = (uint64_t) TICKS_FRAME * OKI_RATE + board.mixRest;
		unsigned const n = (unsigned) (due / BASE_HERTZ);
		board.mixRest = due % BASE_HERTZ;
		memset(sums, 0, 2 * n * sizeof(sums[0]));
		arcStreamMix(&spoken, sums, n);
		arcSoundFinish(sums, n);
	} else {
		int64_t const end = soundAt(TICKS_FRAME);
		v35SoundFrame(end, arcClockFrame(&board.soundClock, TICKS_FRAME));
	}
}

static void mode(void) {
}

const struct ArcBoard m92Board = { "Irem's M92", load, unload, power, frame, mode };
