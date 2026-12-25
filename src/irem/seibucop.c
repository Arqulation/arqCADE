/* Copyright (c) Olivier Galibert, Angelo Salese, David Haywood, Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later AND GPL-2.0-or-later
 *
 * After MAME's seibu/seibucop.cpp, seibucop.h, seibucop_cmd.ipp, seibucop_dma.ipp and raiden2.cpp (LGPL-2.1+). */

#include "seibucop.h"
#include "../board.h"

#include <math.h>
#include <string.h>

#define PI 3.14159265358979323846
enum { DIVIDED = 7, BY_NOTHING = 0x8000 };     // the status after an angle or a division, and after one that can't be
// Where an object in the work RAM has its things: longwords with a fraction of 16 bits, but for the last ones
enum { FLAGS = 0x00, DOWN = 0x04, ACROSS = 0x08, SPEED_DOWN = 0x10, SPEED_ACROSS = 0x14, MOVED = 0x1E, FASTER_BY = 0x28, ANGLE_AT = 0x34, AMOUNT = 0x36, RESULT = 0x38 };

// --- The memory ---

static uint32_t longRead(const struct SeibuCopBus* b, uint32_t at) {
	uint32_t const first = b->read(at), second = b->read(at + 2);
	return b->big ? first << 16 | second : second << 16 | first;
}

static void longWrite(const struct SeibuCopBus* b, uint32_t at, uint32_t data) {
	b->write(at, (uint16_t) (b->big ? data >> 16 : data), 0xFFFF);
	b->write(at + 2, (uint16_t) (b->big ? data : data >> 16), 0xFFFF);
}

// Words and bytes of an object, which a 68000's board has at other places in the same longword
static uint16_t wordRead(const struct SeibuCopBus* b, uint32_t at) {
	return b->read(b->big ? at ^ 2 : at);
}

static void wordWrite(const struct SeibuCopBus* b, uint32_t at, uint16_t data) {
	b->write(b->big ? at ^ 2 : at, data, 0xFFFF);
}

static uint8_t byteAt(const struct SeibuCopBus* b, uint32_t at) {  // as the program sees it
	uint16_t const word = b->read(at & ~1u);
	return (uint8_t) ((at & 1) ^ b->big ? word >> 8 : word);
}

static void byteWrite(const struct SeibuCopBus* b, uint32_t at, uint8_t data) {
	at ^= b->big ? 3 : 0;
	b->write(at & ~1u, (uint16_t) (data * 0x0101), (at & 1) ^ b->big ? 0xFF00 : 0x00FF);
}

static uint8_t byteRead(const struct SeibuCopBus* b, uint32_t at) {
	return byteAt(b, b->big ? at ^ 3 : at);
}

// --- The commands ---

static uint16_t angleOf(struct SeibuCop* c, int down, int across) {  // a turn is 256
	if (!across) {
		c->status |= BY_NOTHING;
		return 0;
	}
	int const angle = (int) (atan((double) down / (double) across) * 128 / PI);
	return (uint16_t) (across < 0 ? angle + 0x80 : angle);
}

static void apart(const struct SeibuCop* c, const struct SeibuCopBus* b, int* down, int* across) {  // the second object, seen from the first
	*down = (int) (longRead(b, c->regs[1] + DOWN) - longRead(b, c->regs[0] + DOWN));
	*across = (int) (longRead(b, c->regs[1] + ACROSS) - longRead(b, c->regs[0] + ACROSS));
}

static void move(struct SeibuCop* c, const struct SeibuCopBus* b, unsigned axis) {  // 0205
	uint32_t const at = c->regs[0] + axis * 4;
	int32_t const old = (int32_t) longRead(b, at + DOWN), new = (int32_t) ((uint32_t) old + longRead(b, at + SPEED_DOWN));
	longWrite(b, at + DOWN, (uint32_t) new);
	wordWrite(b, at + MOVED, (uint16_t) (wordRead(b, at + MOVED) + (new >> 16) - (old >> 16)));
}

static void follow(struct SeibuCop* c, const struct SeibuCopBus* b, unsigned axis) {  // 2A05: as far as another one moved
	uint32_t const at = c->regs[0] + axis * 4;
	uint32_t const by = b->read(c->regs[1] + MOVED + axis * 4);
	longWrite(b, at + DOWN + 2, b->read(at + DOWN + 2) + by);
	longWrite(b, at + MOVED, b->read(at + MOVED) + by);
}

static void angle(struct SeibuCop* c, const struct SeibuCopBus* b, bool keep, uint8_t back) {  // 130E, 338E; from the other one, by half a turn
	int down, across;
	apart(c, b, &down, &across);
	c->status = DIVIDED;
	c->angle = angleOf(c, down, across) & 0xFF;
	if (keep) {
		byteWrite(b, c->regs[0] + ANGLE_AT, (uint8_t) (c->angle ^ back));
	}
}

static void angleOfSpeed(struct SeibuCop* c, const struct SeibuCopBus* b, bool keep) {  // 2288 (both without their signs, as MAME has them)
	c->angle = angleOf(c, b->read(c->regs[0] + SPEED_DOWN + 2), b->read(c->regs[0] + SPEED_ACROSS + 2));
	if (keep) {
		byteWrite(b, c->regs[0] + ANGLE_AT, (uint8_t) c->angle);
	}
}

static void distance(struct SeibuCop* c, const struct SeibuCopBus* b, bool keep, uint32_t to) {  // 3BB0
	int down, across;
	apart(c, b, &down, &across);
	down >>= 16, across >>= 16;
	c->distance = (uint16_t) sqrt((double) (down * down + across * across));
	if (keep) {
		wordWrite(b, c->regs[0] + to, c->distance);
	}
}

static void divide(struct SeibuCop* c, const struct SeibuCopBus* b) {  // 42C2
	int const by = wordRead(b, c->regs[0] + AMOUNT);
	if (!by) {
		c->status |= BY_NOTHING;
		wordWrite(b, c->regs[0] + RESULT, 0);
		return;
	}
	c->status = DIVIDED;
	wordWrite(b, c->regs[0] + RESULT, (uint16_t) ((c->distance << (5 - c->scale)) / by));
}

static void divideBack(struct SeibuCop* c, const struct SeibuCopBus* b) {  // 4AA0
	int const by = b->read(c->regs[0] + RESULT);
	c->status = DIVIDED;
	b->write(c->regs[0] + AMOUNT, (uint16_t) ((c->distance << (5 - c->scale)) / (by ? by : 1)), 0xFFFF);
}

static void turn(struct SeibuCop* c, const struct SeibuCopBus* b) {  // 6200: an angle a step nearer to another
	uint8_t now = byteRead(b, c->regs[0] + ANGLE_AT);
	uint16_t flags = wordRead(b, c->regs[0] + FLAGS) & ~4;
	c->target &= 0xFF, c->step &= 0xFF;
	int by = now - c->target;
	by += by >= 128 ? -256 : by < -128 ? 256 : 0;
	if (by < 0 ? by >= -c->step : by <= c->step) {
		now = (uint8_t) c->target, flags |= 4;
	} else {
		now = (uint8_t) (by < 0 ? now + c->step : now - c->step);
	}
	wordWrite(b, c->regs[0] + FLAGS, flags);
	if (b->big) {
		wordWrite(b, c->regs[0] + ANGLE_AT, now);
	} else {
		byteWrite(b, c->regs[0] + ANGLE_AT, now);
	}
}

static void speed(struct SeibuCop* c, const struct SeibuCopBus* b, bool across) {  // 8100, 8900: along its angle
	unsigned const at = wordRead(b, c->regs[0] + ANGLE_AT) & 0xFF;
	double const angle = at * PI / 128, size = (65536 >> 5) * (wordRead(b, c->regs[0] + AMOUNT) & 0xFF) * (at == (across ? 0x80 : 0xC0) ? 2 : 1);
	uint32_t const by = (uint32_t) (int) (size * (across ? cos(angle) : sin(angle)));
	longWrite(b, c->regs[0] + (across ? SPEED_ACROSS : SPEED_DOWN), by << c->scale);
}

static void bodyRead(struct SeibuCop* c, const struct SeibuCopBus* b, unsigned n, bool swaps) {  // A100, A900
	struct SeibuCopBody* const body = &c->bodies[n];
	uint32_t const at = c->regs[n];
	body->swaps = swaps, body->flags = wordRead(b, at + 2);
	for (unsigned i = 0; i < 3; i++) {
		body->place[i] = (int16_t) wordRead(b, at + 6 + 4 * i);
	}
}

static void bodyTouch(struct SeibuCop* c, const struct SeibuCopBus* b, unsigned n, unsigned axes) {  // B100, B900
	struct SeibuCopBody* const body = &c->bodies[n];
	const struct SeibuCopBody* const one = &c->bodies[0];
	const struct SeibuCopBody* const two = &c->bodies[1];
	uint32_t at = b->read(c->regs[2 + n]) | (uint32_t) c->hitPage << 16;
	uint8_t outside = axes == 3 ? 7 : 3;
	for (unsigned i = 0; i < 3; i++) {
		body->apart[i] = 0, body->size[i] = 0;
	}
	for (unsigned i = 0; i < axes; i++, at += 2) {
		body->apart[i] = (int8_t) byteRead(b, b->big ? at ^ 2 : at);
		body->size[i] = byteRead(b, (b->big ? at ^ 2 : at) + 1);
	}
	for (unsigned i = 0; i < axes; i++) {
		if (body->swaps && (body->flags >> i & 1)) {
			body->to[i] = (int16_t) (body->place[i] - body->apart[i]);
			body->from[i] = (int16_t) (body->to[i] - body->size[i]);
		} else {
			body->from[i] = (int16_t) (body->place[i] + body->apart[i]);
			body->to[i] = (int16_t) (body->from[i] + body->size[i]);
		}
		if (one->to[i] > two->from[i] && one->from[i] < two->to[i]) {
			outside &= (uint8_t) ~(1 << i);
		}
		c->hitApart[i] = (int16_t) (one->place[i] - two->place[i]);
	}
	c->hits = c->hitsToo = outside;
}

// grainbow's sprites: where the next part lies in its sprite, and the part's entry for the list
static void partFind(struct SeibuCop* c, const struct SeibuCopBus* b, unsigned at) {  // 6980
	uint16_t const place = b->read(c->partsFrom + 4 + at);
	c->partAcross = (uint8_t) place, c->partDown = (uint8_t) (place >> 8);
}

static void partMake(struct SeibuCop* c, const struct SeibuCopBus* b, unsigned at) {  // C480
	uint16_t const head = (uint16_t) (b->read(c->partsFrom + at) + (c->partsHow & 0x3F));
	int const wide = ((head >> 10 & 7) + 1) * 16, x = (c->partAcross & 0x78) - (c->partAcross & 0x80), y = (c->partDown & 0x78) - (c->partDown & 0x80);
	int const left = b->read(c->regs[0] + ACROSS) - c->partsAcross, top = b->read(c->regs[0] + DOWN) - c->partsDown;
	b->write(c->regs[4] + at, head, 0xFFFF);
	if (c->partsHow & 0x20000) {               // it lies further back
		b->write(c->regs[4] + at + 2, b->read(c->regs[4] + at + 2) | 0x8000, 0xFFFF);
	}
	c->partX = (int16_t) (head & 0x4000 ? left - x - wide : left + x);
	b->write(c->regs[4] + at + 4, (uint16_t) c->partX, 0xFFFF);
	b->write(c->regs[4] + at + 6, (uint16_t) (head & 0x2000 ? top - y : top + y), 0xFFFF);
}

static void partNext(struct SeibuCop* c) {
	bool const seen = arcMameLike ? c->partX >= 0 && c->partX < 320 : c->partX >= -160 && c->partX < 320;  // (MAME means the same, but has no sign)
	c->regs[4] += seen ? 8 : 0;
	c->partsFrom += 6, c->partsLeft--;
	c->status = (uint16_t) ((c->status & ~2) | (c->partsLeft > 0 ? 0 : 2));
}

enum Deed {
	NOTHING, MOVE, FASTER, ANGLE, ANGLE_BACK, ANGLE_SPEED, FOLLOW, DISTANCE, DIVIDE, DIVIDE_BACK, COPY_FIRST, COPY_DOWN, TURN, BANK, SINE, COSINE,
	BODY, BODY_SECOND, TOUCH, TOUCH_SECOND, LESS, ROOT, AVERAGE, PART_FIND, PART_MAKE,
};
static const struct Command {
	uint16_t number;                           // of the V30's games
	uint8_t deed;
} commands[] = {
	{ 0x0205, MOVE }, { 0x0904, FASTER }, { 0x0905, FASTER }, { 0x130E, ANGLE }, { 0x138E, ANGLE }, { 0x330E, ANGLE }, { 0x338E, ANGLE },
	{ 0x2208, ANGLE_SPEED }, { 0x2288, ANGLE_SPEED }, { 0x2A05, FOLLOW }, { 0x39B0, DISTANCE }, { 0x3B30, DISTANCE }, { 0x3BB0, DISTANCE },
	{ 0x42C2, DIVIDE }, { 0x4AA0, DIVIDE_BACK }, { 0x5205, COPY_FIRST }, { 0x5A05, COPY_FIRST }, { 0x6200, TURN }, { 0x7E05, BANK }, { 0x8100, SINE },
	{ 0x8900, COSINE }, { 0xA100, BODY }, { 0xA180, BODY }, { 0xA900, BODY_SECOND }, { 0xA980, BODY_SECOND }, { 0xB100, TOUCH }, { 0xB900, TOUCH_SECOND },
	{ 0xF205, COPY_DOWN }, { 0xFC84, LESS }, { 0xF790, ROOT }, { 0xEDE5, AVERAGE },
};
static const struct Steps {
	uint16_t steps[8];                         // as the 68000's games upload them
	uint8_t deed;
} known[] = {
	{ { 0x188, 0x282, 0x082, 0xB8E, 0x98E }, MOVE }, { { 0x194, 0x288, 0x088 }, FASTER }, { { 0xB9A, 0xB88, 0x888 }, SINE }, { { 0xB9A, 0xB8A, 0x88A }, COSINE },
	{ { 0x984, 0xAA4, 0xD82, 0xAA2, 0x39B, 0xB9A, 0xB9A, 0xA9A }, ANGLE }, { { 0x984, 0xAA4, 0xD82, 0xAA2, 0x39B, 0xB9A, 0xB9A, 0xB9A }, ANGLE_BACK },
	{ { 0xF9C, 0xB9C, 0xB9C, 0xB9C, 0xB9C, 0xB9C, 0xB9C, 0x99C }, DISTANCE }, { { 0xF9A, 0xB9A, 0xB9C, 0xB9C, 0xB9C, 0x29C }, DIVIDE },
	{ { 0xB80, 0xB82, 0xB84, 0xB86 }, BODY }, { { 0xBA0, 0xBA2, 0xBA4, 0xBA6 }, BODY_SECOND }, { { 0xB40, 0xBC0, 0xBC2 }, TOUCH },
	{ { 0xB60, 0xBE0, 0xBE2 }, TOUCH_SECOND }, { { 0xB80, 0xBA0 }, PART_FIND }, { { 0x080, 0x882 }, PART_MAKE },
	{ { 0x380, 0x39A, 0x380, 0xA80, 0x29A }, TURN },
};

static enum Deed deedOf(const struct SeibuCop* c, uint16_t number, bool big) {
	for (unsigned i = 0; !big && i < sizeof(commands) / sizeof(commands[0]); i++) {
		if (commands[i].number == number) {
			return commands[i].deed;
		}
	}
	for (unsigned entry = 0; big && entry < 0x20; entry++) {
		if (c->trigger[entry] && !((c->trigger[entry] ^ number) & 0xF800)) {
			for (unsigned i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
				if (!memcmp(known[i].steps, &c->program[entry * 8], sizeof(known[i].steps))) {
					return known[i].deed;
				}
			}
		}
	}
	return NOTHING;
}

static void command(struct SeibuCop* c, const struct SeibuCopBus* b, unsigned axis, uint16_t what) {
	uint32_t const parts = c->regs[4], at = c->regs[0] + axis * 4;
	bool const keep = what & 0x80;
	unsigned const axes = what & 0x100 ? 3 : 2;
	c->status &= b->big ? 0xFFFF : 0x7FFF;
	switch (deedOf(c, what, b->big)) {
	case MOVE: move(c, b, axis); break;
	case FASTER: {                             // or slower
		uint32_t const by = longRead(b, at + FASTER_BY), old = longRead(b, at + SPEED_DOWN);
		longWrite(b, at + SPEED_DOWN, what & 1 ? old + by : old - by);
		break;
	}
	case ANGLE: angle(c, b, keep, 0); break;
	case ANGLE_BACK: angle(c, b, keep, 0x80); break;
	case ANGLE_SPEED: angleOfSpeed(c, b, keep); break;
	case FOLLOW: follow(c, b, axis); break;
	case DISTANCE: distance(c, b, keep, what & 0x200 ? RESULT + 2 : RESULT); break;
	case DIVIDE: divide(c, b); break;
	case DIVIDE_BACK: divideBack(c, b); break;
	case COPY_FIRST: longWrite(b, c->regs[1], longRead(b, c->regs[0])); break;
	case COPY_DOWN: longWrite(b, c->regs[2], longRead(b, c->regs[0] + DOWN)); break;
	case TURN: turn(c, b); break;
	case BANK: byteWrite(b, 0x470, byteRead(b, parts)); break;  // (raidendx')
	case SINE: speed(c, b, false); break;
	case COSINE: speed(c, b, true); break;
	case BODY: bodyRead(c, b, 0, keep); break;
	case BODY_SECOND: bodyRead(c, b, 1, keep); break;
	case TOUCH: bodyTouch(c, b, 0, axes); break;
	case TOUCH_SECOND: bodyTouch(c, b, 1, axes); break;
	case LESS: longWrite(b, parts + 8, longRead(b, parts) - longRead(b, parts + 4)); break;
	case ROOT: c->distance = (uint16_t) sqrt((double) longRead(b, parts + 8)); break;
	case AVERAGE: {
		int64_t const sum = (int32_t) (longRead(b, parts + 8) + longRead(b, parts + 12)), by = (int32_t) longRead(b, parts + 16);
		if (by) {
			wordWrite(b, parts + 22, (uint16_t) (sum / by));
		}
		break;
	}
	case PART_FIND: partFind(c, b, axis * 4); break;
	case PART_MAKE: partMake(c, b, axis * 4); break;
	case NOTHING: default: break;              // (not known)
	}
}

// --- The transfers ---

static unsigned faded(unsigned level, unsigned by) {  // both of 5 bits
	unsigned const high = level << 5;
	return (by * (high | level) + 0x210) >> 10;
}

static uint16_t mixed(uint16_t color, uint16_t other, unsigned by) {  // all of the first at 0, and of the other at 31
	unsigned data = 0;
	for (unsigned shift = 0; shift < 15; shift += 5) {
		data |= ((faded(color >> shift & 31, by ^ 31) + faded(other >> shift & 31, by)) & 31) << shift;
	}
	return (uint16_t) data;
}

static uint32_t sizeOf(const struct SeibuCop* c) {  // in words
	return ((((uint32_t) c->size[c->mode] << 5) - ((uint32_t) c->to[c->mode] << 6) + 0x20) & 0x1FFFFF) / 2;
}

static void fadeAll(struct SeibuCop* c, const struct SeibuCopBus* b) {
	uint32_t from = (uint32_t) c->from[c->mode] << 6, to = (uint32_t) c->to[c->mode] << 6;
	for (uint32_t n = sizeOf(c); n; n--, from += 2, to += 2) {
		uint16_t color = b->read(from);
		if (c->fadeHow == 5 && !(color & 0x8000)) {
			color = mixed(color, b->read(from + c->other * 0x400u), c->fade & 31);
		} else if (c->fadeHow == 4) {
			uint16_t const other = b->read(from + c->other * 0x400u);
			color = c->fade == 0x10 || c->fade == 0xFFFF ? other & 0x7FFF : mixed(color, other, c->fade * 2 & 31);
		}
		b->write(to, color, 0xFFFF);
	}
}

static void transfer(struct SeibuCop* c, const struct SeibuCopBus* b) {
	unsigned const mode = c->mode;
	uint32_t from = (uint32_t) c->from[mode] << 6, to = (uint32_t) c->to[mode] << 6;
	if (mode == 0x14) {                        // the maps go to the memory that the picture is made from
		from = from == 0xCFC0 ? 0xD000 : from;  // (raiden2 asks for that)
		for (unsigned i = 0; i < 0x1400; i++) {
			b->tile(i, b->read(from + 2 * i));
		}
	} else if (mode == 0x15) {                 // and the colors
		for (unsigned i = 0; i < 0x800; i++) {
			b->color(i, b->read(from + 2 * i));
		}
	} else if (mode == 0x09 || mode == 0x0E) {
		for (uint32_t n = sizeOf(c); n; n--, from += 2, to += 2) {
			b->write(to, b->read(from), 0xFFFF);
		}
	} else if (mode >> 3 == 0x10) {
		fadeAll(c, b);
	} else if (mode == 0x116 || (mode >> 3 == 0x23 && !to)) {
		uint32_t const size = (c->size[mode] + 1u) << (mode == 0x116 ? 4 : 5);
		for (uint32_t i = 0; i < size; i += 4) {
			longWrite(b, from + i, c->fill[0] | (uint32_t) c->fill[1] << 16);
		}
	}
}

static void sort(struct SeibuCop* c, const struct SeibuCopBus* b, unsigned count) {  // a list of places in the work RAM, by what is there
	enum { MOST = 0x1000 };
	static struct Entry {
		int32_t key;
		uint16_t at;
	} lists[2][MOST];
	struct Entry *from = lists[0], *to = lists[1];
	count = count < MOST ? count : MOST;
	for (unsigned i = 0; i < count; i++) {
		from[i].at = b->read(c->list + 2 * i);
		from[i].key = (int32_t) longRead(b, c->keys + from[i].at);
	}
	bool const falling = c->sortHow == 2, rising = c->sortHow == 1;
	for (unsigned run = 1; run < count && (falling || rising); run *= 2) {  // (equal ones stay in their order)
		for (unsigned start = 0; start < count; start += 2 * run) {
			unsigned one = start, two = start + run < count ? start + run : count, n = start;
			unsigned const middle = two, end = start + 2 * run < count ? start + 2 * run : count;
			while (one < middle || two < end) {
				bool const second = one == middle || (two < end && (falling ? from[two].key > from[one].key : from[two].key < from[one].key));
				to[n++] = second ? from[two++] : from[one++];
			}
		}
		struct Entry* const swap = from;
		from = to, to = swap;
	}
	for (unsigned i = 0; i < count; i++) {
		b->write(c->list + 2 * i, from[i].at, 0xFFFF);
	}
}

// --- The registers ---

static void digitsSet(struct SeibuCop* c) {
	uint32_t rest = c->number;
	for (unsigned i = 0; i < 9; i++, rest /= 10) {
		c->digits[i] = (uint8_t) (!rest && i ? c->digitsHow == 3 ? 0x30 : 0x20 : 0x30 | rest % 10);
	}
	c->digits[9] = 0;
}

static void combine(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static void combineHigh(uint32_t* to, uint16_t data, uint16_t mask) {
	*to = (*to & ~((uint32_t) mask << 16)) | (uint32_t) (data & mask) << 16;
}

static void combineLow(uint32_t* to, uint16_t data, uint16_t mask) {
	*to = (*to & ~(uint32_t) mask) | (data & mask);
}

static bool partsWrite(struct SeibuCop* c, unsigned at, uint16_t data) {
	switch (at) {
	case 0x400: combineLow(&c->partsHow, data, 0xFFFF); return true;
	case 0x402: combineHigh(&c->partsHow, data, 0xFFFF); return true;
	case 0x40C: c->partsLeft = data; return true;
	case 0x410:
		if (!data) {
			partNext(c);
		}
		return true;
	case 0x412: combineHigh(&c->partsFrom, data, 0xFFFF); return true;
	case 0x414: combineLow(&c->partsFrom, data, 0xFFFF); return true;
	case 0x48C: c->partsDown = data; return true;
	case 0x48E: c->partsAcross = data; return true;
	default: return false;
	}
}

bool seibuCopWrite(struct SeibuCop* c, const struct SeibuCopBus* b, unsigned at, uint16_t data, uint16_t mask) {
	at &= 0x7FE;
	if (at >= 0x4A0 && at < 0x4AE) {
		combineHigh(&c->regs[(at - 0x4A0) >> 1], data, mask);
		return true;
	}
	if (at >= 0x4C0 && at < 0x4CE) {
		combineLow(&c->regs[(at - 0x4C0) >> 1], data, mask);
		return true;
	}
	if (b->big && partsWrite(c, at, data)) {
		return true;
	}
	switch (at) {
	case 0x41C: combine(&c->target, data, mask); break;
	case 0x41E: combine(&c->step, data, mask); break;
	case 0x420: combineLow(&c->number, data, mask); digitsSet(c); break;
	case 0x422: combineHigh(&c->number, data, mask); digitsSet(c); break;
	case 0x424: combine(&c->digitsHow, data, mask); break;
	case 0x428: combine(&c->fill[0], data, mask); break;
	case 0x42A: combine(&c->fill[1], data, mask); break;
	case 0x42C: combine(&c->most, data, mask); break;
	case 0x432:
		c->program[c->at] = data;
		c->trigger[c->at >> 3] = c->newTrigger, c->value[c->at >> 3] = c->newValue, c->mask[c->at >> 3] = c->newMask;
		break;
	case 0x434: c->at = data & 0xFF; break;
	case 0x436: combine(&c->hitPage, data, mask); break;
	case 0x438: c->newValue = data; break;
	case 0x43A: c->newMask = data; break;
	case 0x43C: c->newTrigger = data; break;
	case 0x444:
		combine(&c->scale, data, mask);
		c->scale &= 3;
		break;
	case 0x450: combineHigh(&c->keys, data, 0xFFFF); break;
	case 0x452: combineLow(&c->keys, data, 0xFFFF); break;
	case 0x454: combineHigh(&c->list, data, 0xFFFF); break;
	case 0x456: combineLow(&c->list, data, 0xFFFF); break;
	case 0x458: c->sortHow = data; break;
	case 0x45A: combine(&c->fade, data, mask); break;
	case 0x45C: combine(&c->fadeHow, data, mask); break;
	case 0x476: combine(&c->other, data, mask); break;
	case 0x478: combine(&c->from[c->mode], data, mask); break;
	case 0x47A: combine(&c->size[c->mode], data, mask); break;
	case 0x47C: combine(&c->to[c->mode], data, mask); break;
	case 0x47E:
		combine(&c->mode, data, mask);
		c->mode &= 0x1FF;
		break;
	case 0x500: case 0x502: case 0x504: command(c, b, (at - 0x500) >> 1, data); break;
	case 0x6FC: transfer(c, b); break;
	case 0x6FE: sort(c, b, data); break;
	default: return false;
	}
	return true;
}

bool seibuCopRead(struct SeibuCop* c, const struct SeibuCopBus* b, unsigned at, uint16_t* data) {
	at &= 0x7FE;
	if (at >= 0x4A0 && at < 0x4AE) {
		*data = (uint16_t) (c->regs[(at - 0x4A0) >> 1] >> 16);
	} else if (at >= 0x4C0 && at < 0x4CE) {
		*data = (uint16_t) c->regs[(at - 0x4C0) >> 1];
	} else if (at >= 0x590 && at < 0x59A) {
		*data = (uint16_t) (c->digits[at - 0x590] | c->digits[at - 0x590 + 1] << 8);
	} else if (at >= 0x5A0 && at < 0x5A8) {
		*data = (uint16_t) (b->clock() % (c->most + 1u));
	} else {
		switch (at) {
		case 0x42C: *data = b->big ? c->most : 0; break;
		case 0x47E: *data = c->mode; break;
		case 0x580: *data = c->hits; break;
		case 0x582: case 0x584: case 0x586: *data = (uint16_t) c->hitApart[(at - 0x582) >> 1]; break;
		case 0x588: *data = c->hitsToo; break;
		case 0x5B0: *data = c->status; break;
		case 0x5B2: *data = c->distance; break;
		case 0x5B4: *data = c->angle; break;
		default: return false;
		}
	}
	return true;
}

void seibuCopPower(struct SeibuCop* c) {
	memset(c, 0, sizeof(*c));
}

void seibuCopLoaded(struct SeibuCop* c) {
	c->at &= 0xFF, c->mode &= 0x1FF, c->scale &= 3;
}

// --- The sprites' list ---

static void objectShow(struct SeibuObjects* o, const struct SeibuCopBus* b, uint16_t offset) {
	uint32_t const at = ((uint32_t) o->segment << 4) + offset;
	uint16_t const head = b->read(at + o->head), tile = b->read(at + o->head + 2);
	int const wide = ((head >> 8 & 7) + 1) * 16, high = ((head >> 12 & 7) + 1) * 16;
	int const x = (int16_t) (b->read(at + ACROSS + 2) - o->left) - wide / 2, y = (int16_t) (b->read(at + DOWN + 2) - o->top) - high / 2;
	bool const seen = x > -wide && x < o->wide + wide && y > -high && y < 256 + high;
	b->write(at, (uint16_t) ((b->read(at) & ~1) | seen), 0xFFFF);
	if (seen) {
		uint16_t const words[4] = { head, tile, (uint16_t) x, (uint16_t) y };
		for (unsigned i = 0; i < 4; i++) {
			b->write(o->place + 2 * i, words[i], 0xFFFF);
		}
		o->place += 8;
	}
}

bool seibuObjectsRead(const struct SeibuObjects* o, unsigned at, uint16_t* data) {
	switch (at & 0x7FE) {
	case 0x6C0: *data = o->head; return true;
	case 0x6C2: *data = o->segment; return true;
	case 0x6DC: *data = o->wide; return true;
	case 0x762: *data = o->place; return true;
	default: return false;
	}
}

bool seibuObjectsWrite(struct SeibuObjects* o, const struct SeibuCopBus* b, unsigned at, uint16_t data) {
	switch (at & 0x7FE) {
	case 0x6C0: o->head = data; return true;
	case 0x6C2: o->segment = data; return true;
	case 0x6C6: o->place = data; return true;
	case 0x6D8: o->left = data; return true;
	case 0x6DA: o->top = data; return true;
	case 0x6DC: o->wide = data; return true;
	case 0x6DE: objectShow(o, b, data); return true;
	default: return false;
	}
}
