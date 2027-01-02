/* Copyright (c) Hau, Aaron Giles, Ville Linde
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/galastrm.cpp and devices/video/poly.h (BSD-3-Clause). */

// A Taito board of 1992 near the SZ system's (sz.c): a 68EC020, sprites that a ROM puts together from small pieces, the TC0480SCP's
// backgrounds, a TC0100SCN for text, and the F3's sound side (en.h). Its own are two TC0610, which turn the world around the
// picture's middle and size it: the backgrounds and most sprites. What belongs to the cockpit is drawn over that as it is.

#include "galastrm.h"
#include "../adc0808.h"
#include "../eeprom.h"
#include "en.h"
#include "tc0100scn.h"
#include "tc0480scp.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { BASE_HERTZ = 48000000, CPU_HERTZ = 32000000 / 2, TICKS_FRAME = BASE_HERTZ / 60, DOG_FRAMES = 180, ADC_HERTZ = 500000 };  // (60 pictures a second are a guess of MAME's)
enum { RAM = 0x20000, SPRITE_RAM = 0x4000, COLORS = 0x1000 };
enum { WORLD_X = 512, WORLD_Y = 400, LEFT = 96, TOP = 84, WIDTH = 320, HEIGHT = 232 };  // the world that is turned, and the part of it that is seen
enum { BLANK = 5, ADC = 6 };         // the interrupts' levels
enum { TURNERS = 2, TURNER_REGS = 8, TURN_X = 2, TURN_Y = 3 };
enum { PIECE = 16, TAKEN = 0x80 };

static struct {
	const uint32_t *system, *buttons, *more, *stick[2];
	const uint8_t* pieces;             // the sprites' 16 x 16 dots, a byte each
	uint32_t pieceCount;
	const uint16_t* lists;             // which pieces a sprite has
	struct Tc0480Rom big;
	struct Tc0100Rom text;
	bool cut;                          // the converter was started, whose end comes before this run's
} hw;

static struct {
	struct Arc68020 cpu;
	struct ArcClock clock;
	struct Adc0808 adc;
	uint16_t ram[RAM / 2], sprites[SPRITE_RAM / 2], color[COLORS];
	uint16_t colorAt;                  // the TC0110PCR's next one
	uint16_t turnerAt[TURNERS];
	int16_t turner[TURNERS][TURNER_REGS];
	uint8_t asks;                      // for the blank's interrupt
	uint8_t odd;                       // which half of the game's picture this is
	uint8_t late;                      // it was switched on between two blanks
	uint8_t dog;                       // frames since the program last said that it is well, 0xFF before it ever has
	uint8_t coins;
	uint8_t spare[5];
} board;
static struct Tc0480 big;
static struct Tc0100 text;
static struct Eeprom eeprom;
static struct Arc68020Bus bus;

// --- The bus ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68020Now());
}

static int32_t microseconds(uint64_t ticks) {
	return (int32_t) (ticks * 1000000 / BASE_HERTZ);
}

static void interrupts(void) {
	board.cpu.irq = board.adc.asks ? ADC : board.asks ? BLANK : 0;
}

static void acknowledge(int level) {
	board.asks = level == BLANK ? 0 : board.asks;
	interrupts();
}

static uint8_t ioRead(unsigned n) {
	switch (n) {
	case 2:
		return (*hw.system & 0xFD) | (uint8_t) (board.odd << 1);
	case 3:
		return (*hw.buttons & 0x7F) | (uint8_t) (eepromOut(&eeprom, microseconds(nowTicks())) << 7);
	case 4:
		return board.coins;
	case 5: case 6:
		return 0xFF;
	case 7:
		return (uint8_t) *hw.more;
	default:
		return 0;
	}
}

static void ioWrite(unsigned n, uint8_t data) {
	if (n == 0) {
		board.dog = 0;
	} else if (n == 3) {
		eepromSet(&eeprom, data & 0x10, data & 0x20, data & 0x40, microseconds(nowTicks()));
	} else if (n == 4) {
		board.coins = data;
		arcCoinLocks(3, ~data & 3);
	}
}

static uint8_t adcRead(void) {
	uint8_t const data = adc0808Read(&board.adc);
	interrupts();
	return data;
}

static uint32_t readOther(uint32_t address, uint32_t mask) {
	unsigned const n = address & 0x7FC;
	if (address >= 0x830000 && address < 0x830030) {
		return (uint32_t) big.control[n / 2] << 16 | big.control[n / 2 + 1];
	} else if (address >= 0xD20000 && address < 0xD20010) {
		return (uint32_t) text.control[n / 2] << 16 | text.control[n / 2 + 1];
	} else if (address >= 0x900000 && address < 0x900004) {
		return 0xFF0000u | board.color[board.colorAt];
	}
	unsigned const place = address >> 11;
	bool const io = address >= 0x400000 && address < 0x400008, adc = address >= 0x500000 && address < 0x500008, sound = place == 0x600000 >> 11;
	if (!io && !adc && !sound) {
		return 0;
	} else if (sound) {
		enTo(nowTicks());
	}
	uint32_t data = 0;
	for (unsigned i = 0; i < 4; i++) {
		data = data << 8 | (mask >> (24 - 8 * i) & 0xFF ? io ? ioRead(n + i) : adc ? adcRead() : enSharedRead(n + i) : 0);
	}
	return data;
}

static void writeOther(uint32_t address, uint32_t data, uint32_t mask) {
	unsigned const n = address & 0x7FC;
	if (address >= 0x830000 && address < 0x830030) {
		tc0480Write(&big, n / 2, (uint16_t) (data >> 16), (uint16_t) (mask >> 16));
		tc0480Write(&big, n / 2 + 1, (uint16_t) data, (uint16_t) mask);
	} else if (address >= 0xD20000 && address < 0xD20010) {
		tc0100Write(&text, n / 2, (uint16_t) (data >> 16), (uint16_t) (mask >> 16));
		tc0100Write(&text, n / 2 + 1, (uint16_t) data, (uint16_t) mask);
	} else if (address >= 0x900000 && address < 0x900004) {
		board.colorAt = mask >> 16 ? data >> 16 & (COLORS - 1) : board.colorAt;
		board.color[board.colorAt] = (uint16_t) (mask & 0xFFFF ? data : board.color[board.colorAt]);
	} else if ((address >= 0xB00000 && address < 0xB00004) || (address >= 0xC00000 && address < 0xC00004)) {
		unsigned const which = address >= 0xC00000;
		board.turnerAt[which] = (uint16_t) (mask >> 16 ? data >> 16 : board.turnerAt[which]);
		if (mask & 0xFFFF && board.turnerAt[which] < TURNER_REGS) {
			board.turner[which][board.turnerAt[which]] = (int16_t) data;
		}
	} else if (address >= 0x600000 && address < 0x600800) {
		enTo(nowTicks());
		for (unsigned i = 0; i < 4; i++) {
			if (mask >> (24 - 8 * i) & 0xFF) {
				enSharedWrite(n + i, (uint8_t) (data >> (24 - 8 * i)));
			}
		}
	} else {
		bool const io = address >= 0x400000 && address < 0x400008, adc = address >= 0x500000 && address < 0x500008;
		for (unsigned i = 0; i < 4; i++) {
			if (!(mask >> (24 - 8 * i) & 0xFF)) {
				continue;
			} else if (io) {
				ioWrite(n + i, (uint8_t) (data >> (24 - 8 * i)));
			} else if (adc) {
				adc0808Start(&board.adc, n + i, (int64_t) nowTicks(), (int64_t) ADC0808_CLOCKS * BASE_HERTZ / ADC_HERTZ);
				hw.cut = true;
				arc68020Stop();
			}
		}
	}
}

// --- Loading ---

static void clockSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arc68020Loaded(&board.cpu);
	board.cpu.held = 0;
	clockSet();
	board.clock.rest %= BASE_HERTZ;
	board.asks &= 1, board.odd &= 1, board.late &= 1, board.colorAt &= COLORS - 1;
	board.adc.done = board.adc.done < -TICKS_FRAME || board.adc.done > 2 * TICKS_FRAME ? 0 : board.adc.done;
	interrupts();
	eepromLoaded(&eeprom);
	enLoaded();
}

// The bits of a dot are in the four words of its line, the highest first.
static bool piecesLoad(struct ArcMemory* rom) {
	size_t const rows = rom->size / 8;
	uint8_t* const to = calloc(rows, PIECE);
	for (size_t r = 0; to && r < rows; r++) {
		for (unsigned i = 0; i < 4; i++) {
			const uint8_t* const two = rom->data + 8 * r + 2 * i;
			unsigned const bits = (unsigned) two[0] << 8 | two[1];
			for (unsigned x = 0; x < PIECE; x++) {
				to[PIECE * r + x] |= (uint8_t) ((bits >> (15 - x) & 1) << (3 - i));
			}
		}
	}
	if (to) {
		free(rom->data);               // (these take its place)
		hw.pieceCount = (uint32_t) (rows / PIECE);
		hw.pieces = rom->data = to, rom->size = rows * PIECE;
	}
	return to != NULL;
}

static bool load(char* problem, size_t size) {
	struct ArcMemory *const program = arcMemory("maincpu"), *const pieces = arcMemory("sprites");
	const struct ArcMemory *const lists = arcMemory("sprmaprom"), *const back = arcMemory("tc0480scp"), *const first = arcMemory("eeprom");
	static const uint8_t noText[256];  // (the board has no ROM for the TC0100SCN)
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x100000 || !pieces || pieces->size < 0x1000 || !lists || lists->size < 0x80000 || !back
			|| !tc0480RomSet(&hw.big, back->data, (uint32_t) back->size) || !tc0100RomSet(&hw.text, noText, sizeof(noText), false)) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	} else if (!piecesLoad(pieces)) {
		snprintf(problem, size, "There isn't enough memory for this set");
		return false;
	}
	hw.system = arcPort("IN0"), hw.buttons = arcPort("IN1"), hw.more = arcPort("IN2"), hw.stick[0] = arcPort("STICKX"), hw.stick[1] = arcPort("STICKY");
	hw.lists = (const uint16_t*) (const void*) lists->data;
	hw.big.x = -40, hw.big.y = -3, hw.text.x = -48, hw.text.y = -56;
	arcWordsToHost(program->data, program->size);
	if (!enLoad(BASE_HERTZ, problem, size)) {
		return false;
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68020Map(&bus, 0x000000, 0x0FFFFF, program->data, NULL);
	arc68020Map(&bus, 0x200000, 0x21FFFF, board.ram, board.ram);
	arc68020Map(&bus, 0x300000, 0x303FFF, board.sprites, board.sprites);
	arc68020Map(&bus, 0x800000, 0x80FFFF, big.ram, big.ram);
	arc68020Map(&bus, 0xD00000, 0xD0FFFF, text.ram, text.ram);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = enRate();
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(board.ram), RAM, 0x200000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) big.ram, sizeof(big.ram), 0x800000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) text.ram, 0x10000, 0xD00000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.sprites, SPRITE_RAM, 0x300000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0x900000 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.turner, sizeof(board.turner), 0xB00000 };

	memset(eeprom.data, 0xFF, sizeof(eeprom.data));
	if (first && first->size == sizeof(eeprom.data)) {
		memcpy(eeprom.data, first->data, sizeof(eeprom.data));
	}
	arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
	arcStatePart(&eeprom, offsetof(struct Eeprom, data), NULL);
	arcStatePart(&text, sizeof(text), NULL);
	arcStatePart(&big, sizeof(big), NULL);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static void soundPower(void) {
	enPower();
	enHold(false);                     // (nothing holds it on this board)
}

// --- The picture ---

static uint16_t world[WORLD_Y][WORLD_X], turned[WORLD_Y][WORLD_X], picture[WORLD_Y][WORLD_X];
static uint8_t over[WORLD_Y][WORLD_X];  // the background that is there: 1, 2, 4 or 8, and what else is under it; or TAKEN once a sprite is, seen or not

struct Area {
	int left, top, right, bottom;
};

static void piece(uint16_t (*to)[WORLD_X], const struct Area* a, uint32_t number, uint16_t color, bool flipX, bool flipY, int x, int y, int w, int h, unsigned under) {
	if (w < 1 || h < 1 || x >= a->right || y >= a->bottom || x + w <= a->left || y + h <= a->top) {
		return;
	}
	const uint8_t* const from = hw.pieces + (size_t) (number % hw.pieceCount) * (PIECE * PIECE);
	int const stepX = (PIECE << 16) / w, stepY = (PIECE << 16) / h;
	for (int j = y < a->top ? a->top - y : 0; j < h && y + j < a->bottom; j++) {
		const uint8_t* const row = from + ((flipY ? h - 1 - j : j) * stepY >> 16) * PIECE;
		for (int i = x < a->left ? a->left - x : 0; i < w && x + i < a->right; i++) {
			uint8_t const dot = row[(flipX ? w - 1 - i : i) * stepX >> 16];
			if (dot) {
				uint8_t* const mark = &over[y + j][x + i];
				to[y + j][x + i] = *mark < under ? color | dot : to[y + j][x + i];
				*mark = TAKEN;
			}
		}
	}
}

// Four longwords each: the number, how wide it is and whether it is turned round; nothing; its priority, color and place; and how high
// it is, of how many pieces, whether it is upside down and its line. The first of them are in front. Those of priority 0 are the cockpit's.
static void sprites(uint16_t (*to)[WORLD_X], const struct Area* a, bool cockpit) {
	static const uint8_t under[4] = { 2, 4, 8, TAKEN };  // the first background that hides it
	for (unsigned at = 0; at < SPRITE_RAM / 2; at += 8) {
		const uint16_t* const w = board.sprites + at;
		unsigned const number = w[1] & 0x7FFF, priority = w[4] >> 2 & 3;
		if (!number || !priority != cockpit) {
			continue;
		}
		bool const straight = w[0] >> 7 & 1, down = w[6] >> 1 & 1;
		int const wide = (w[0] & 0x7F) + 1, high = ((w[6] & 1) << 6 | w[7] >> 10) + 1, across = w[6] >> 2 & 1 ? 4 : 2;
		uint16_t const color = (uint16_t) (((w[4] & 3u) << 6 | w[5] >> 10) << 4);
		int x = w[5] & 0x3FF, y = w[7] & 0x3FF;
		x -= x > 713 ? 1024 : 0, y += y < 117 ? 512 : 0;
		x += LEFT - 42, y = (-y & 0x3FF) - 571 + 60 + (down ? 128 - high : 0);
		for (int j = 0; j < across; j++) {
			int const top = y + j * high / across, tall = y + (j + 1) * high / across - top;
			for (int i = 0; i < across; i++) {
				int const left = x + i * wide / across, broad = x + (i + 1) * wide / across - left;
				uint16_t const code = hw.lists[(number << 2) + (unsigned) ((down ? across - 1 - j : j) * across + (straight ? across - 1 - i : i))];
				if (code != 0xFFFF) {
					piece(to, a, code, color, !straight, down, left, top, broad, tall, cockpit ? TAKEN : under[priority]);
				}
			}
		}
	}
}

// How often a step of (x, y) 4096ths goes into a length
static int steps(int x, int y, int length) {
	float const one = sqrtf((float) x * (float) x + (float) y * (float) y) / 4096.0f;
	int n = (int) ((float) length / one) - 1;
	n = n < 0 ? 0 : n;
	while (sqrtf(powf((float) (n * x) / 4096.0f, 2.0f) + powf((float) (n * y) / 4096.0f, 2.0f)) < (float) length) {
		n++;
	}
	return n;
}

static int nearest(float value) {      // (a half goes down)
	float const whole = floorf(value);
	return (int) whole + (value - whole > 0.5f);
}

struct Corner {
	float x, y, u, v;
};
struct Edge {
	const struct Corner *from, *to;
	float x, u, v;                     // how much they grow with a line
};

static struct Edge edgeOf(const struct Corner* from, const struct Corner* to) {
	float const by = 1.0f / (to->y - from->y);
	return (struct Edge) { from, to, (to->x - from->x) * by, (to->u - from->u) * by, (to->v - from->v) * by };
}

// The world's four corners go around its middle as far as the chip's registers say, and its dots between them.
static void turn(const struct Area* a) {
	enum { CORNERS = 4, MIDDLE_X = WORLD_X / 2, MIDDLE_Y = WORLD_Y / 2 };
	int const dx = board.turner[1][TURN_X], dy = board.turner[1][TURN_Y];
	memset(turned, 0, sizeof(turned));
	if (!dx && !dy) {
		return;
	}
	int const countX = steps(dx, dy, MIDDLE_X), countY = steps(dx, dy, MIDDLE_Y);
	float const sine = (float) (countY * -dy) / 4096.0f / (float) MIDDLE_Y, cosine = (float) (countX * dx) / 4096.0f / (float) MIDDLE_X;
	struct Corner corners[CORNERS];
	int lowest = 0, highest = 0;
	for (int i = 0; i < CORNERS; i++) {
		bool const right = i >= 2, bottom = i == 1 || i == 2;
		float const x = (float) (right ? countX - 1 : -countX), y = (float) (bottom ? countY - 1 : -countY);
		corners[i] = (struct Corner) { x * cosine - y * sine + MIDDLE_X, x * sine + y * cosine + MIDDLE_Y,
			right ? (WORLD_X - 1) * 65536.0f : 0.0f, bottom ? (WORLD_Y - 1) * 65536.0f : 0.0f };
		lowest = corners[i].y < corners[lowest].y ? i : lowest;
		highest = corners[i].y > corners[highest].y ? i : highest;
	}
	struct Edge edges[2][CORNERS];
	for (int side = 0; side < 2; side++) {
		int count = 0;
		for (int i = lowest; i != highest; i = (i + (side ? CORNERS - 1 : 1)) % CORNERS) {
			const struct Corner *const from = &corners[i], *const to = &corners[(i + (side ? CORNERS - 1 : 1)) % CORNERS];
			if (from->y != to->y) {
				edges[side][count++] = edgeOf(from, to);
			}
		}
		if (!count) {
			return;
		}
	}
	bool const shared = edges[0][0].from == edges[1][0].from;
	bool const firstIsLeft = shared ? edges[0][0].x < edges[1][0].x : edges[0][0].from->x < edges[1][0].from->x;
	const struct Edge *left = edges[!firstIsLeft], *right = edges[firstIsLeft];
	float const end = corners[highest].y;
	int const first = nearest(corners[lowest].y), last = nearest(end);
	for (int y = first < a->top ? a->top : first; y < last && y < a->bottom; y++) {
		float const at = (float) y + 0.5f;
		while (at > left->to->y && at < end) {
			left++;
		}
		while (at > right->to->y && at < end) {
			right++;
		}
		float const downL = at - left->from->y, downR = at - right->from->y;
		float const startX = left->from->x + downL * left->x, endX = right->from->x + downR * right->x, by = 1.0f / (endX - startX);
		float const u = left->from->u + downL * left->u, v = left->from->v + downL * left->v;
		float const stepU = (right->from->u + downR * right->u - u) * by, stepV = (right->from->v + downR * right->v - v) * by;
		int x = nearest(startX), stop = nearest(endX);
		if (x > stop) {
			int const swap = x;
			x = stop, stop = swap;
		}
		float const in = (float) x + 0.5f - startX;
		float fromU = u + in * stepU, fromV = v + in * stepV;
		if (x < a->left) {
			fromU += (float) (a->left - x) * stepU, fromV += (float) (a->left - x) * stepV, x = a->left;
		}
		stop = stop > a->right ? a->right : stop;
		if (x >= stop) {
			continue;
		}
		int32_t atU = (int32_t) fromU, atV = (int32_t) fromV;
		for (; x < stop; x++, atU += (int32_t) stepU, atV += (int32_t) stepV) {
			turned[y][x] = world[(unsigned) (atV >> 16) < WORLD_Y ? atV >> 16 : 0][atU >> 16 & (WORLD_X - 1)];
		}
	}
}

static uint32_t five(unsigned x) {
	return (x & 31) << 3 | (x >> 2 & 7);
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	static const struct Area all = { 0, 0, WORLD_X, WORLD_Y }, seen = { LEFT, TOP, LEFT + WIDTH, TOP + HEIGHT };
	uint16_t const order = tc0480Order(&big);
	memset(world, 0, sizeof(world)), memset(over, 0, sizeof(over)), memset(picture, 0, sizeof(picture));
	for (int y = 0; y < WORLD_Y; y++) {
		for (unsigned i = 0; i < 4; i++) {
			// (In two of the orders other backgrounds hide the sprites: rules of MAME's authors, from what is seen.)
			tc0480Line(&big, &hw.big, order >> (12 - 4 * i) & 15, y, WORLD_X, false, world[y], over[y], (uint8_t) (order == 0x0321 && i ? 4 : 1 << i));
		}
		for (int x = 0; order == 0x3012 && x < WORLD_X; x++) {
			over[y][x] |= !(over[y][x] & 2) && world[y][x] ? 4 : 0;
		}
	}
	sprites(world, &all, false);
	if (arcMameLike) {                 // (it shows what was turned for the picture before)
		memcpy(picture, turned, sizeof(picture));
		turn(&seen);
	} else {
		turn(&seen);
		memcpy(picture, turned, sizeof(picture));
	}
	memset(over, 0, sizeof(over));
	sprites(picture, &seen, true);

	static uint32_t shown[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.color[i];
		shown[i] = five(c >> 10) << 16 | five(c >> 5) << 8 | five(c);
	}
	for (int y = TOP; y < TOP + HEIGHT; y++) {
		tc0480Line(&big, &hw.big, TC0480_TEXT, y, WORLD_X, false, picture[y], over[y], 0);
		tc0100Line(&text, &hw.text, TC0100_TEXT, y, WORLD_X, false, picture[y], over[y], 0);
		for (int x = 0; x < WIDTH; x++) {
			arcPicture[(y - TOP) * WIDTH + x] = shown[picture[y][LEFT + x] & (COLORS - 1)];
		}
	}
}

// --- A frame, from one blank's start to the next's ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(&big, 0, sizeof(big));
	memset(&text, 0, sizeof(text));
	memset(turned, 0, sizeof(turned));
	clockSet();
	eepromPower(&eeprom, true);
	soundPower();
	board.dog = 0xFF;
	hw.cut = false;
	arc68020Power(&board.cpu, &bus);
	board.late = arcMameLike;          // (its screens of this kind start at a blank that nobody is told of)
}

static void frame(void) {
	uint64_t const length = TICKS_FRAME;
	clockSet();
	if (board.dog != 0xFF && ++board.dog > DOG_FRAMES) {  // the program is lost: it all starts again, with its RAM as it is
		board.dog = 0xFF, board.asks = 0;
		memset(&board.adc, 0, sizeof(board.adc));
		interrupts();
		arc68020Reset(&board.cpu, &bus);
		soundPower();
	}
	if (!board.late) {
		board.asks = 1, board.odd ^= 1;
	}
	board.late = 0;
	interrupts();
	for (uint64_t now = 0; now < length;) {
		uint64_t next = length;
		if (board.adc.busy && board.adc.done < (int64_t) next) {
			next = board.adc.done > (int64_t) now ? (uint64_t) board.adc.done : now;
		}
		hw.cut = false;
		arc68020Run(&board.cpu, &bus, arcCycles(&board.clock, next));
		if (hw.cut) {
			uint64_t const at = arcTicks(&board.clock, board.cpu.clock);
			next = at < next ? at : next;
		}
		now = next;
		if (board.adc.busy && (int64_t) now >= board.adc.done) {
			adc0808Done(&board.adc, board.adc.input < 2 ? (uint8_t) *hw.stick[board.adc.input] : 0xFF);
			interrupts();
		}
	}
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, enFrame(length, sums));
	eepromFrame(&eeprom, microseconds(length));
	board.adc.done -= board.adc.busy ? (int64_t) length : board.adc.done;
	arc68020Frame(&board.cpu, arcClockFrame(&board.clock, length));
}

static void mode(void) {
}

const struct ArcBoard galastrmBoard = { "galastrm", load, unload, power, frame, mode };
