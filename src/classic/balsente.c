/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's bally/balsente.cpp, balsente_m.cpp and balsente_v.cpp (BSD-3-Clause). */

// Sente's SAC-I of 1984, whose games come as cartridges: a 6809 that draws into a picture of 16 colors and has 40 sprites over it, each of whose dots
// picks a color by the picture's below it. The sound is a board of its own behind a serial line (sente6vb.h). Time is in ticks of 40 MHz.

#include "balsente.h"
#include "sente6vb.h"
#include "../cpu6809.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	WIDTH = 256, HEIGHT = 240, FIRST = 16, LINES = 264, BLANK = 256, LINE = 2560, DARK = 2048, FRAME = LINES * LINE, CYCLE = 32,  // FIRST: the picture's first line
	SHRIKE_CYCLE = 5, SAMPLES = 812, CONVERTS = 2000, IRQ_LINES = 64,
	SPRITE_RAM = 0x800, VIDEO = HEIGHT * WIDTH / 2, PALETTE = 0x1000, COLORS = 1024, BANK = 0x2000, NOVRAM = 0x100, SHARED = 0x1000, IO = 0x20,
	RANDOM_BITS = 17, CRTC_CHARACTER = 32, CRTC_REGS = 18,
};
enum { RANDOM = (1 << RANDOM_BITS) - 1, TILTS = 32 };      // TILTS: the converter's values as they are
enum Kind { PLAIN, TEAMHT, GRUDGE, ST1002, SPIKER, SHRIKE, RESCRAID, TRIVIAMB };
enum Port { SWH, SWG, IN0, IN1, AN0, AN1, AN2, AN3, EX0, EX1, EX2, EX3, FAKEX, FAKEY, PORTS };
enum { TURNS = 3, PIA = 4 };

static const struct Cartridge {
	const char* init;
	uint8_t banks;                                         // which of the banks have a second half of their own
	bool swapped;                                          // the halves of each ROM
	uint8_t shift;                                         // how far the converter's values are spread
} cartridges[] = {
	{ "sentetst", 0, false, 0 }, { "cshift", 0, false, 0 }, { "gghost", 0, false, 1 }, { "hattrick", 0, false, 0 }, { "otwalls", 0, false, 0 },
	{ "snakepit", 0, false, 1 }, { "snakjack", 0, false, 1 }, { "stocker", 0, false, 0 }, { "triviag1", 0, false, 0 }, { "triviag2", 0x3F, false, 0 },
	{ "triviaes", 0x3F, true, 0 }, { "triviaes2", 0x3F, false, 0 }, { "gimeabrk", 0, false, 1 }, { "minigolf", 0x3F, false, 2 }, { "minigolf2", 0x0C, false, 2 },
	{ "toggle", 0, false, 0 }, { "nametune", 0x3F, true, 0 }, { "nstocker", 0x3F, true, 1 }, { "sfootbal", 0, true, 0 }, { "spiker", 0, true, 1 },
	{ "stompin", 0x0C, true, TILTS }, { "rescraid", 0x3F, false, 0 }, { "grudge", 0x3F, false, 0 }, { "shrike", 0, false, TILTS },
};

static struct {
	struct Arc6809 cpu;
	struct Arc68k mover;                                   // shrike's
	struct ArcClock clock;
	struct SenteSerial line;
	int64_t cycles;                                        // of the 6809, until this frame's start: the noise's place hangs on them
	int64_t converted;                                     // when the converter will be ready
	uint8_t spriteRam[SPRITE_RAM], video[VIDEO], palette[PALETTE], keeps[2][NOVRAM];
	uint16_t shared[SHARED / 2], io[IO / 2];
	uint8_t bankAb, bankCd, bankEf;
	uint8_t colors, sprites;                               // the picture's colors, and which half of the sprites' ROMs is used
	uint8_t select, value;                                 // of the converter
	uint8_t lever[4];
	uint8_t team;
	uint8_t spreadBits, spreadOn, spreadOff;               // spiker's
	uint8_t way, wayWas[TURNS];                            // grudge's
	uint8_t aimX, aimY, aim;                               // nstocker's
	uint8_t latch;
	uint8_t late;
	uint8_t pia[PIA][2], piaControl[2];
	uint8_t crtc[CRTC_REGS], crtcAt;
	uint8_t spare[1];
} board;
static uint8_t kept[2 * NOVRAM + SPRITE_RAM];              // what the cartridge's and the board's memories keep without power; triviamb: its RAM
static struct {
	enum Kind kind;
	const struct Cartridge* is;
	const uint8_t *program, *sprites;
	size_t programSize, spriteSize;
	uint8_t* sound;
	bool aims;                                             // nstocker: with a light gun
	const uint32_t* port[PORTS];
	uint8_t random[RANDOM + 1];
	uint32_t colors[COLORS];
	uint16_t dots[HEIGHT][WIDTH];
	unsigned drawn, line;                                  // not in the state, as they are only there while a frame runs
	int64_t lineEnd;
} hw;
static struct Arc6809Bus bus;
static struct Arc68kBus moverBus;

static int64_t ticksNow(void) {
	return (int64_t) arcTicks(&board.clock, board.cpu.clock);
}

static unsigned beam(void) {
	unsigned const line = (unsigned) ((board.cpu.clock >= hw.lineEnd ? hw.line + 1 : hw.line)) + BLANK;
	return line % LINES;
}

// --- The picture ---

static void colorSet(unsigned i) {
	if (hw.kind == TRIVIAMB) {
		unsigned const c = board.palette[i], red = c & 7, green = c >> 3 & 7, blue = c >> 6;
		hw.colors[i] = (red << 5 | red << 2 | red >> 1) << 16 | (green << 5 | green << 2 | green >> 1) << 8 | blue * 0x55u;
	} else {
		const uint8_t* const c = board.palette + 4 * i;
		hw.colors[i] = (c[0] & 15) * 0x110000u | (c[1] & 15) * 0x1100u | (c[2] & 15) * 0x11u;
	}
}

static void show(unsigned y) {
	uint32_t* const to = arcPicture + y * WIDTH;
	for (unsigned x = 0; x < WIDTH; x++) {
		to[x] = hw.colors[hw.dots[y][x]];
	}
}

static void spritesDraw(unsigned from, unsigned to, unsigned colors) {
	for (unsigned i = 0; i < 40; i++) {
		const uint8_t* const s = board.spriteRam + ((0xE0 + 4 * i) & 0xFF);
		unsigned const image = (s[1] | (s[0] & 7u) << 8) * 64;
		const uint8_t* const dots = hw.sprites + (image + (hw.kind == SHRIKE && board.sprites ? 0x10000 : 0)) % hw.spriteSize;
		for (unsigned row = 0; row < 16; row++) {
			unsigned const first = s[2] + 33u + row, line = first & 0xFF, y = line - 16;  // (the picture's first lines have none)
			if (line < 32 || (!row && first > 0xFF) || y < from || y >= to) {
				continue;
			}
			const uint8_t* const four = dots + 4 * (s[0] & 0x80 ? 15 - row : row);
			const uint8_t* const below = board.video + y * (WIDTH / 2);
			uint16_t* const on = hw.dots[y];
			for (unsigned x = 0; x < 8 && s[3] + x < WIDTH; x++) {
				unsigned const at = s[0] & 0x40 ? 7 - x : x, dot = at & 1 ? four[at >> 1] & 15 : four[at >> 1] >> 4;
				if (dot) {
					unsigned const place = s[3] + x;
					on[place] = (uint16_t) (colors | dot << 4 | (place & 1 ? below[place >> 1] & 15 : below[place >> 1] >> 4));
				}
			}
		}
	}
}

static void drawTo(unsigned to) {
	to = to > HEIGHT ? HEIGHT : to;
	if (hw.drawn >= to) {
		return;
	}
	unsigned const colors = board.colors * 256u;
	for (unsigned y = hw.drawn; y < to; y++) {
		const uint8_t* const from = board.video + y * (WIDTH / 2);
		uint16_t* const on = hw.dots[y];
		for (unsigned x = 0; x < WIDTH / 2; x++) {
			on[2 * x] = (uint16_t) (colors | from[x] >> 4), on[2 * x + 1] = (uint16_t) (colors | (from[x] & 15));
		}
	}
	spritesDraw(hw.drawn, to, colors);
	for (unsigned y = hw.drawn; y < to && !arcMameLike; y++) {
		show(y);
	}
	hw.drawn = to;
}

static void changes(void) {                                // of the whole picture's: what was before shows down to here
	unsigned const line = beam();
	if (line < BLANK) {
		drawTo(line);                                      // (MAME counts the lines so: the change is seen a few later than the beam is)
	}
}

// --- The program's banks ---

static void banksMap(void) {
	size_t const other = hw.is->swapped ? 0x2000 : 0, half = board.bankAb & 8 && hw.programSize > 0x20000 ? 0x20000 : 0;
	size_t const halfCd = board.bankCd & 8 && hw.programSize > 0x20000 ? 0x20000 : 0, halfEf = board.bankEf ? 0x20000 : 0;
	unsigned const cd = board.bankCd & 7;
	size_t const second = cd < 6 && hw.is->banks >> cd & 1 ? 0x10000 + (BANK * cd ^ other) : 0x1C000 ^ other;
	arc6809Map(&bus, 0xA000, 0xBFFF, hw.program + half + (BANK * (board.bankAb & 7u) ^ other), NULL);
	arc6809Map(&bus, 0xC000, 0xDFFF, hw.program + halfCd + second, NULL);
	arc6809Map(&bus, 0xE000, 0xFFFF, hw.program + halfEf + (0x1E000 ^ other), NULL);
}

static void bankSelect(uint8_t data) {
	board.bankAb = board.bankCd = data >> 4 & 7;
	board.bankEf = 0;
	banksMap();
}

static void bankSelect2(uint8_t data) {
	uint8_t const bank = (uint8_t) ((data & 7) | (hw.programSize > 0x20000 ? data >> 4 & 8 : 0));
	board.bankAb = bank;
	board.bankCd = data & 0x20 ? 6 : bank;
	board.bankEf = data & 0x20 ? 0 : bank >> 3;
	banksMap();
}

// --- Inputs ---

static uint8_t converter(void) {
	if (board.converted <= ticksNow()) {
		unsigned const which = board.select;
		board.converted = INT64_MAX;
		if (hw.is->shift == TILTS) {
			board.value = which < 4 ? board.lever[which] : 0;
		} else {                                           // (a little is added, as most games have a dead middle)
			int at = (int8_t) board.lever[which >> 1] * (1 << hw.is->shift);
			at = at < 0 ? at - 8 : at > 0 ? at + 8 : 0;
			int const far = at < 0 ? -at : at;
			board.value = (uint8_t) (which & 1 ? far > 255 ? 255 : far : at < 0 ? 0xFF : 0);
		}
	}
	return board.value;
}

static void converterStart(unsigned which) {
	converter();
	board.select = (uint8_t) which, board.converted = ticksNow() + CONVERTS;
}

static void wheelsTurn(void) {                             // grudge's three, of which the program sees whether and where to they have turned
	uint8_t way = 0xFF;
	for (unsigned i = 0; i < TURNS; i++) {
		uint8_t const at = (uint8_t) *hw.port[AN0 + i];
		int const by = (int8_t) (at - board.wayWas[i]);
		board.wayWas[i] = at;
		way ^= (uint8_t) ((by ? by > 0 ? 3 : 1 : 0) << 2 * i);
	}
	board.way = way;
}

static uint8_t fetched(uint16_t at) {
	const uint8_t* const page = bus.read[at >> 8];
	return page ? page[at & 0xFF] : 0;
}
// Which of its instruction's cycles the read of this address is, the first being 1: told by the instruction, that the program counter is behind
static unsigned readCycle(uint16_t at) {
	static const uint8_t stepped[16] = { 2, 3, 2, 3, 0, 1, 1, 0, 1, 4, 0, 4, 1, 5, 0, 5 };
	uint16_t const pc = board.cpu.cpu.pc, operand = (uint16_t) (fetched((uint16_t) (pc - 2)) << 8 | fetched((uint16_t) (pc - 1)));
	uint8_t const op = fetched((uint16_t) (pc - 3)), before = fetched((uint16_t) (pc - 4)), how = fetched((uint16_t) (pc - 1));
	if (op >> 4 == 0x0B || op >> 4 == 0x0F || op >> 4 == 0x07) {
		unsigned const second = (uint16_t) (at - operand);
		if (second < 2) {
			return 5 + second + ((before & 0xFE) == 0x10);
		}
	}
	return 4u + (how & 0x80 ? stepped[how & 15] : 1);      // (by a register, without more bytes)
}
static uint8_t noise(uint16_t from) {                      // 100 kHz, taken eight times over
	uint64_t const at = (uint64_t) (board.cycles + board.cpu.clock + readCycle(from));
	uint32_t const c = (uint32_t) at;
	return hw.random[((c << 3) + (c << 2) + (c >> 1)) & RANDOM];
}

static uint8_t input(unsigned which) {
	uint8_t data = (uint8_t) *hw.port[which];
	if (which == IN1) {
		data = (uint8_t) ((data & 0x7F) | (beam() >= BLANK || beam() < FIRST ? 0x80 : 0));
	} else if (which == IN0 && hw.aims) {
		data = (uint8_t) ((data & 0xF0) | board.aim);
	}
	return data;
}

static uint8_t spread(void) {
	uint8_t const bits = (uint8_t) ((board.spreadBits << 1 & 0xEE) | (board.spreadBits >> 3 & 0x11));
	uint8_t const left = bits & 0x10 ? board.spreadOn : board.spreadOff, right = bits & 1 ? board.spreadOn : board.spreadOff;
	board.spreadBits = bits, board.spreadOff = 0;
	return (uint8_t) ((left & 0xF0) | (right & 0x0F));
}

// --- The 6809's memory ---

static void lineAsks(void) {
	board.cpu.firq = senteSerialAsks(&board.line);
}

static uint8_t inputsRead(uint16_t at) {
	if (at == 0x9400 && hw.kind == GRUDGE) {
		return board.way |= 0x80;
	} else if (at == 0x9400 || at == 0x9401) {
		return converter();
	} else if (at == 0x9404 && hw.kind == TEAMHT) {
		return board.team;
	} else if (at >= 0x9900 && at < 0x9904) {
		return input(at & 3);
	} else if (at >= 0x9A00 && at < 0x9A04) {
		return noise(at);
	} else if (at == 0x9A04 || at == 0x9A05) {
		uint8_t const data = senteSerialRead(&board.line, at & 1);
		lineAsks();
		return data;
	} else if (at >= 0x9B00 && at < 0x9C00) {
		return (uint8_t) (kept[at & 0xFF] | (hw.kind == RESCRAID ? kept[NOVRAM + (at & 0xFF)] << 4 : 0));
	} else if (at >= 0x9C00 && at < 0x9D00 && hw.kind != RESCRAID) {
		return kept[NOVRAM + (at & 0xFF)];
	} else if (at >= 0x9F80 && at < 0x9F90 && hw.kind == SPIKER) {
		return spread();
	} else if (at >= 0x9E00 && hw.kind == SHRIKE) {        // (its motors' state says that all is well)
		uint16_t const word = board.shared[(at & 0x1FF) >> 1];
		return at == 0x9E06 ? 0 : (uint8_t) (at & 1 ? word : word >> 8);
	}
	return 0;
}

static void latchWrite(unsigned which, bool on) {          // the lamps, and what has the kept memories read back
	uint8_t const was = board.latch;
	board.latch = (uint8_t) ((was & ~(1u << which)) | (unsigned) on << which);
	if (was & 0x80 && !(board.latch & 0x80)) {
		memcpy(kept, board.keeps, sizeof(board.keeps));
	}
}

static void inputsWrite(uint16_t at, uint8_t data) {
	if (at >= 0x9000 && at < 0x9008) {
		if (hw.kind != TEAMHT) {
			converterStart(at & 7);
		} else if (at & 4) {
			board.team = (uint8_t) *hw.port[EX0 + (at & 3)];
		}
	} else if (at >= 0x9800 && at < 0x9880) {
		latchWrite(at >> 2 & 7, data >> 7);
	} else if (at >= 0x98A0 && at < 0x98C0) {
		bankSelect(data);
	} else if (at >= 0x98C0 && at < 0x98E0) {
		if (board.colors != (data & 3)) {
			changes();
			board.colors = data & 3;
		}
	} else if (at == 0x9A04 || at == 0x9A05) {
		senteSerialWrite(&board.line, SENTE_GAME, at & 1, data, ticksNow());
		lineAsks();
		arc6809Stop();
	} else if (at >= 0x9B00 && at < 0x9C00) {
		kept[at & 0xFF] = data & 15;
		if (hw.kind == RESCRAID) {
			kept[NOVRAM + (at & 0xFF)] = data >> 4;
		}
	} else if (at >= 0x9C00 && at < 0x9D00 && hw.kind != RESCRAID) {
		kept[NOVRAM + (at & 0xFF)] = data & 15;
	} else if (at == 0x9F00 && (hw.kind == ST1002 || hw.kind == SPIKER)) {
		bankSelect2(data);
	} else if (at >= 0x9F80 && at < 0x9F90 && hw.kind == SPIKER) {
		switch (at & 15) {
		case 0: board.spreadBits = data; break;
		case 1: board.spreadOff = data; break;
		case 2: board.spreadOn = data; break;
		}
	} else if (at >= 0x9E00 && at < 0xA000 && hw.kind == SHRIKE) {
		uint16_t* const word = &board.shared[(at & 0x1FF) >> 1];
		if (at == 0x9E01 && board.sprites != !(data & 1)) {
			changes();
			board.sprites = !(data & 1);
		}
		*word = (uint16_t) (at & 1 ? (*word & 0xFF00) | data : (*word & 0xFF) | data << 8);
	}
}

static uint8_t readOther(uint16_t at) {
	return at >= 0x9000 && at < 0xA000 ? inputsRead(at) : 0;
}

static void colorWrite(unsigned at, uint8_t data) {
	board.palette[at] = data;
	unsigned const i = hw.kind == TRIVIAMB ? at : at >> 2;
	if (!arcMameLike) {
		changes();
	}
	colorSet(i);
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0x8000 && at < 0x9000) {
		colorWrite(at - 0x8000, data);
	} else if (at >= 0x9000 && at < 0xA000) {
		inputsWrite(at, data);
	}
}

// --- Maibesa's board with the same picture (its sound board isn't known) ---

static uint8_t crtcStatus(void) {                          // whether its own counting is in the blank
	unsigned const across = board.crtc[0] + 1u, tall = (board.crtc[9] & 31) + 1u, lines = ((board.crtc[4] & 127) + 1u) * tall + (board.crtc[5] & 31);
	uint64_t const characters = (uint64_t) (board.cycles + board.cpu.clock);
	return characters / across % lines >= (board.crtc[6] & 127) * tall ? 0x20 : 0;
}

static uint8_t triviaRead(uint16_t at) {
	switch (at) {
	case 0x100: case 0x101: case 0x102: case 0x103: return input(at & 3);
	case 0x320: case 0x321: case 0x322: case 0x323: {
		unsigned const side = at & 1, what = at >> 1 & 1;
		uint8_t const pins = side ? 0 : 0xFF, out = board.pia[side][1];
		return what ? board.piaControl[side] & 0x3F : board.piaControl[side] & 4 ? (uint8_t) ((board.pia[side][0] & out) | (pins & ~out)) : out;
	}
	case 0x340: return crtcStatus();
	case 0x380: return noise(at);
	default: return 0;
	}
}

static void triviaWrite(uint16_t at, uint8_t data) {
	if (at >= 0x8000 && at < 0x8400) {
		colorWrite(at - 0x8000, data);
		return;
	}
	switch (at) {
	case 0x320: case 0x321: board.pia[at & 1][board.piaControl[at & 1] & 4 ? 0 : 1] = data; break;
	case 0x322: case 0x323: board.piaControl[at & 1] = data; break;
	case 0x340: board.crtcAt = data & 31; break;
	case 0x341:
		if (board.crtcAt < CRTC_REGS) {
			board.crtc[board.crtcAt] = data;
		}
		break;
	case 0x3A0: bankSelect(data); break;
	case 0x3C0:
		if (board.colors != (data & 3)) {
			changes();
			board.colors = data & 3;
		}
		break;
	}
}

// --- shrike's 68000, for the motors of its seat ---

static uint16_t moverRead(uint32_t at, uint16_t mask) {
	if (at >= 0x10000 && at < 0x10000 + IO) {
		return (uint16_t) ((board.io[(at - 0x10000) >> 1] & mask) >> (8 & ~mask));
	}
	return 0xFFFF;
}

static void moverWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (at >= 0x10000 && at < 0x10000 + IO) {
		uint16_t* const to = &board.io[(at - 0x10000) >> 1];
		*to = (uint16_t) ((*to & ~mask) | (data & mask));
	}
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) SENTE_HERTZ / CYCLE * arcCpuPercent / 100, SENTE_HERTZ);
}

static void stateLoaded(void) {
	clocksSet();
	arc6809Loaded(&board.cpu);
	arc68kLoaded(&board.mover);
	senteSerialLoaded(&board.line);
	board.bankAb &= 15, board.bankCd &= 15, board.bankEf &= hw.programSize > 0x20000;
	board.colors &= 3, board.sprites &= 1, board.select &= 7, board.aim &= 15, board.crtcAt &= 31;
	for (unsigned i = 0; i < COLORS; i++) {
		colorSet(i);
	}
	banksMap();
}

static void unload(void) {
	free(hw.sound);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const kinds[] = { "balsente", "teamht", "grudge", "st1002", "spiker", "shrike", "rescraid", "triviamb" };
	static const char* const tags[PORTS] = { "SWH", "SWG", "IN0", "IN1", "AN0", "AN1", "AN2", "AN3", "EX0", "EX1", "EX2", "EX3", "FAKEX", "FAKEY" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sprites = arcMemory("gfx1"), *const mover = arcMemory("68k");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
		hw.kind = !strcmp(arcGame.set->machine, kinds[i]) ? (enum Kind) i : hw.kind;
	}
	for (size_t i = 0; i < sizeof(cartridges) / sizeof(cartridges[0]); i++) {
		hw.is = !strcmp(cartridges[i].init, arcGame.set->init) ? &cartridges[i] : hw.is;
	}
	if (!hw.is || !program || program->size < 0x20000 || !sprites || sprites->size < 0x2000 || (hw.kind == SHRIKE && (!mover || mover->size < 0x4000))) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.program = program->data, hw.programSize = program->size >= 0x40000 ? 0x40000 : 0x20000;
	hw.aims = !strcmp(hw.is->init, "nstocker");
	hw.sprites = sprites->data, hw.spriteSize = sprites->size;
	uint32_t x = 0;
	for (unsigned i = 0; i < RANDOM; i++) {
		hw.random[i] = (uint8_t) (x >> 3);
		x = ((x << 7) + (x >> 10) + 0x18000) & RANDOM;
	}

	memset(&bus, 0, sizeof(bus));
	if (hw.kind == TRIVIAMB) {
		bus.readOther = triviaRead, bus.writeOther = triviaWrite;
		arc6809Map(&bus, 0x0000, 0x00FF, board.spriteRam, board.spriteRam);
		arc6809Map(&bus, 0x8000, 0x83FF, board.palette, NULL);
		arc6809Map(&bus, 0x8800, 0x8FFF, kept, kept);
	} else {
		bus.readOther = readOther, bus.writeOther = writeOther;
		arc6809Map(&bus, 0x0000, 0x07FF, board.spriteRam, board.spriteRam);
		arc6809Map(&bus, 0x8000, 0x8FFF, board.palette, NULL);
		hw.sound = arcChipFile("sente6vb", 0x4DD0A525, 0x2000);
		if (!hw.sound) {
			snprintf(problem, size, "the program of the sound board is missing: sente6vb.zip belongs beside the game's zip");
			return false;
		}
	}
	arc6809Map(&bus, 0x0800, 0x7FFF, board.video, board.video);
	if (hw.kind == SHRIKE) {
		memset(&moverBus, 0, sizeof(moverBus));
		moverBus.readOther = moverRead, moverBus.writeOther = moverWrite;
		arcWordsToHost(mover->data, 0x4000);
		arc68kMap(&moverBus, 0x000000, 0x003FFF, mover->data, NULL);
		arc68kMap(&moverBus, 0x018000, 0x018FFF, board.shared, board.shared);
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) SENTE_HERTZ / FRAME;
	arcOutput.soundRate = arcOutput.frameRate * SAMPLES;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.spriteRam, SPRITE_RAM, 0 };
	arcWatched[1] = (struct ArcWork) { board.video, VIDEO, 0x800 };
	arcWatched[2] = (struct ArcWork) { board.palette, PALETTE, 0x8000 };
	arcWatched[3] = (struct ArcWork) { senteRam, sizeof(senteRam), 0x2000 };
	memset(kept, hw.kind == TRIVIAMB ? 0 : 0xFF, sizeof(kept));
	arcKept = (struct ArcKept) { kept, hw.kind == TRIVIAMB ? SPRITE_RAM : 2 * NOVRAM };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(kept, sizeof(kept), NULL);
	if (hw.sound) {
		senteLoad(hw.sound);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcClockSet(&board.clock, (uint64_t) SENTE_HERTZ / CYCLE * arcCpuPercent / 100, SENTE_HERTZ);
	if (hw.kind != TRIVIAMB) {
		for (unsigned i = 0; i < 2 * NOVRAM; i++) {
			kept[i] &= 15;
		}
		memcpy(board.keeps, kept, sizeof(board.keeps));
		sentePower(arcOutput.soundRate);
	}
	senteSerialPower(&board.line);
	banksMap();
	arc6809Power(&board.cpu, &bus);
	if (hw.kind == SHRIKE) {
		arc68kPower(&board.mover, &moverBus);
	}
	board.converted = INT64_MAX, board.late = arcMameLike;
	for (unsigned i = 0; i < COLORS; i++) {
		colorSet(i);
	}
}

static void runTo(int64_t ticks) {                         // everything; at most SENTE_SLICE further
	int64_t const until = arcCycles(&board.clock, (uint64_t) ticks);
	while (board.cpu.clock < until) {
		int64_t const now = ticksNow();
		int64_t next = senteSerialNext(&board.line);
		if (next <= now) {
			senteSerialTo(&board.line, SENTE_GAME, &senteLine, now);
			next = senteSerialNext(&board.line);
		}
		lineAsks();
		int64_t const cycle = next < ticks ? arcCycles(&board.clock, (uint64_t) (next > 0 ? next : 0)) : until;
		arc6809Run(&board.cpu, &bus, cycle > board.cpu.clock ? cycle < until ? cycle : until : board.cpu.clock + 1);
	}
	if (hw.sound) {
		senteTo(ticks, &board.line);
	}
	if (hw.kind == SHRIKE) {
		arc68kRun(&board.mover, &moverBus, ticks / SHRIKE_CYCLE);
	}
}

static void lineStarts(unsigned line) {
	if (line % IRQ_LINES || (board.late ? line == BLANK : !line)) {  // (the one of the first line comes only once, at the very start)
		return;
	}
	board.cpu.irq = 1;
	if (board.way & 0x80) {
		wheelsTurn();
	}
	if (line == IRQ_LINES) {
		board.aimX = (uint8_t) *hw.port[FAKEX], board.aimY = (uint8_t) *hw.port[FAKEY];
	}
	if (line) {                                            // (the light gun's place comes two bits of each at a time)
		unsigned const by = line / IRQ_LINES - 1;
		unsigned const across = (unsigned) board.aimX << by, down = (unsigned) board.aimY << by;
		board.aim = (uint8_t) ((across >> 4 & 8) | (across >> 1 & 4) | (down >> 6 & 2) | (down >> 3 & 1));
	}
}

static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	hw.drawn = 0;
	for (unsigned i = 0; i < 4; i++) {
		board.lever[i] = (uint8_t) *hw.port[AN0 + i];
	}
	for (unsigned i = 0; i < LINES; i++) {
		int64_t const ticks = (int64_t) i * LINE;
		hw.line = i, hw.lineEnd = arcCycles(&board.clock, (uint64_t) (ticks + LINE));
		lineStarts((BLANK + i) % LINES);
		for (unsigned part = SENTE_SLICE; part <= LINE; part += SENTE_SLICE) {
			if (part == LINE) {
				runTo(ticks + DARK);
				board.cpu.irq = 0;
			}
			runTo(ticks + part);
		}
	}
	board.late = 0;
	drawTo(HEIGHT);
	for (unsigned y = 0; y < HEIGHT && arcMameLike; y++) {
		show(y);
	}

	memset(sums, 0, 2 * SAMPLES * sizeof(sums[0]));
	if (hw.sound) {
		senteFrame(FRAME, sums, SAMPLES);
	}
	arcSoundFinish(sums, SAMPLES);
	board.converted -= board.converted == INT64_MAX ? 0 : FRAME;
	int64_t const cycles = arcClockFrame(&board.clock, FRAME);
	board.cpu.clock -= cycles, board.cycles += cycles;
	if (hw.kind == SHRIKE) {
		arc68kFrame(&board.mover, FRAME / SHRIKE_CYCLE);
	}
	senteSerialFrame(&board.line, FRAME);
}

static void mode(void) {
}

const struct ArcBoard balsenteBoard = { "Sente's SAC-I", load, unload, power, frame, mode };
