/* Copyright (c) Mathis Rosenhauer
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's video/avgdvg.cpp (BSD-3-Clause). */

#include "avgdvg.h"

#include <string.h>

enum { AT_ONCE = 10000, STEP = 8, MOST = 10000, FIRST_POINTS = 10, WINDOW = 0xFF };  // clocks that it is ahead of the board, and those of a step
#define NEVER INT64_MAX

static struct AvgWiring wiring;
static struct { int32_t x, y; uint32_t light; } waiting[MOST];  // light: the brightness, then the color; WINDOW and one more for a window
static int32_t middleX, middleY;

// --- What it draws ---

static void add(struct Avg* v, int32_t x, int32_t y, uint32_t color, unsigned light) {
	if (v->count < MOST) {
		waiting[v->count].x = x, waiting[v->count].y = y;
		waiting[v->count++].light = light << 24 | color;
	}
}

static void window(struct Avg* v, int32_t left, int32_t top, int32_t right, int32_t bottom) {
	if (v->count + 1 < MOST) {
		add(v, left, top, 0, WINDOW);
		add(v, right, bottom, 0, WINDOW);
	}
}

static int32_t across(int32_t at, int32_t from, int32_t to, int32_t rise) {
	return (int32_t) ((int64_t) at * rise / (to - from));
}

// All that waits goes to the monitor, cut to the window
static void flush(struct Avg* v) {
	int32_t left = 0, top = 0, right = 0x5000000, bottom = 0x5000000;
	unsigned i = 0;
	while (i < v->count && waiting[i].light >> 24 == WINDOW) {
		i++;
	}
	int32_t x = i < v->count ? waiting[i].x : 0, y = i < v->count ? waiting[i].y : 0;
	for (i = 0; i < v->count; i++) {
		if (waiting[i].light >> 24 == WINDOW) {
			int32_t const x0 = waiting[i].x, y0 = waiting[i].y, x1 = waiting[i + 1].x, y1 = waiting[i + 1].y;
			left = x0 < x1 ? x0 : x1, right = x0 < x1 ? x1 : x0;
			top = y0 < y1 ? y0 : y1, bottom = y0 < y1 ? y1 : y0;
			i++;
			continue;
		}
		int32_t x0 = x, y0 = y, x1 = waiting[i].x, y1 = waiting[i].y;
		x = x1, y = y1;
		if ((x0 < left && x1 < left) || (x0 > right && x1 > right)) {
			continue;
		}
		if (x0 < left || x0 > right) {
			int32_t const edge = x0 < left ? left : right;
			y0 += across(edge - x0, x0, x1, y1 - y0);
			x0 = edge;
		}
		if (x1 < left || x1 > right) {
			int32_t const edge = x1 < left ? left : right;
			y1 += across(edge - x1, x0, x1, y1 - y0);
			x1 = edge;
		}
		if ((y0 < top && y1 < top) || (y0 > bottom && y1 > bottom)) {
			continue;
		}
		if (y0 < top || y0 > bottom) {
			int32_t const edge = y0 < top ? top : bottom;
			x0 += across(edge - y0, y0, y1, x1 - x0);
			y0 = edge;
		}
		if (y1 < top || y1 > bottom) {
			int32_t const edge = y1 < top ? top : bottom;
			x1 += across(edge - y1, y0, y1, x1 - x0);
			y1 = edge;
		}
		uint32_t const color = waiting[i].light & 0xFFFFFF;
		arcVectorAdd(x0, y0, color, 0);
		arcVectorAdd(x1, y1, color, (int) (waiting[i].light >> 24));
	}
	v->count = 0;
}

static uint32_t ofEight(unsigned color) {
	return (color & 4 ? 0xFF0000u : 0) | (color & 2 ? 0xFF00u : 0) | (color & 1 ? 0xFFu : 0);
}

// --- The digital one ---

static void digitalTo(struct Avg* v, int x, int y, unsigned light) {
	x = v->flipX ? 2 * middleX - x : x, y = v->flipY ? 2 * middleY - y : y;
	if (!((x | y) & 0x400)) {
		add(v, (wiring.area.left + x - 512) * 65536, (wiring.area.top + 512 - y) * 65536, 0xFFFFFF, light << 4);
	}
}

static unsigned digitalLine(struct Avg* v) {
	unsigned scale = v->scale + v->op;
	if (v->op == 15) {
		scale = v->scale + ((v->dy & 0x800) >> 11 | (v->dx & 0x800 ? 4 : 2));
		v->dy &= 0xF00, v->dx &= 0xF00;
	}
	unsigned const steps = (2u << (scale & 15)) & 0x7FF;
	int const right = v->dx & 0x400 ? -1 : 1, up = v->dy & 0x400 ? -1 : 1;
	unsigned const wide = v->dx << 2 & 0xFFF, high = v->dy << 2 & 0xFFF;
	int x = v->x, y = v->y;
	for (unsigned i = 0; i < steps; i++) {  // twelve bits say in which steps it moves: the highest in each second one, the next in each fourth...
		unsigned bit = 11;
		for (unsigned rest = i; rest & 1; rest >>= 1) {
			bit--;
		}
		if (wide >> bit & 1) {
			int const next = x + right;
			if (!(y & 0x400) && (x ^ next) & 0x400) {  // over the picture's edge
				if (next & 0x400) {
					digitalTo(v, x, y, v->light);
				} else {
					digitalTo(v, next & 0xFFF, y, 0);
				}
			}
			x = next & 0xFFF;
		}
		if (high >> bit & 1) {
			int const next = y + up;
			if (!(x & 0x400) && (y ^ next) & 0x400) {
				if (next & 0x400) {
					digitalTo(v, x, y, v->light);
				} else {
					digitalTo(v, x, next & 0xFFF, 0);
				}
			}
			y = next & 0xFFF;
		}
	}
	v->x = x, v->y = y;
	digitalTo(v, x, y, v->light);
	return 8 * steps;
}

static void digitalHigh(struct Avg* v) {
	v->dx = (uint16_t) ((v->dx & 0xFF) | (v->data & 15) << 8);
	v->light = (uint8_t) (v->data >> 4);
}

static unsigned digital(struct Avg* v) {
	switch (v->state & 7) {
	case 0:
		if (!(v->op & 1)) {
			v->sp = (v->sp + 1) & 15;
			v->stack[v->sp & 3] = v->pc;
		}
		return 0;
	case 1:
		if (v->op & 1) {
			v->pc = v->stack[v->sp & 3];
			v->sp = (v->sp - 1) & 15;
		} else {
			v->pc = v->dy;
		}
		return 0;
	case 2: return digitalLine(v);
	case 3:
		v->halt = v->op & 1;
		if (!v->halt) {
			v->x = v->dx & 0xFFF, v->y = v->dy & 0xFFF;
			digitalTo(v, v->x, v->y, 0);
		}
		return 0;
	case 4:
		v->dy &= 0xF00;
		if (v->op == 15) {
			digitalHigh(v);
		} else {
			v->dy = (v->dy & 0xF00) | (v->data & 0xFF);
		}
		v->pc++;
		return 0;
	case 5:
		v->dy = (uint16_t) ((v->dy & 0xFF) | (v->data & 15) << 8);
		v->op = (uint8_t) (v->data >> 4);
		if (v->op == 15) {
			v->dx &= 0xF00, v->dy &= 0xF00;
		}
		return 0;
	case 6:
		v->dx &= 0xF00;
		if (v->op != 15) {
			v->dx = (v->dx & 0xF00) | (v->data & 0xFF);
		}
		if ((v->op & 10) == 10) {
			v->scale = v->light;
		}
		v->pc++;
		return 0;
	default:
		digitalHigh(v);
		return 0;
	}
}

// --- The analog one ---

static unsigned lightOf(const struct Avg* v) {
	return (v->latch >> 1 == 1 ? v->light : v->latch & 14u) << 4;
}

static void center(struct Avg* v) {
	v->x = middleX, v->y = middleY;
	add(v, v->x, v->y, 0, 0);
}

static int32_t moved(int32_t from, int64_t by) {
	return (int32_t) (uint32_t) (from + by);
}

static void half(struct Avg* v) {           // a vector of half the length takes half the time
	v->timer >>= 1;
	v->timer |= wiring.kind == AVG_WORDS ? 0x2000 : 0x4000 | (v->op & 2) << 6;
}

static uint32_t mixed(unsigned color) {
	unsigned const data = ~(unsigned) wiring.colors[color];
	bool const b0 = data & 1, b1 = data & 2, b2 = data & 4, b3 = data & 8;
	unsigned red, green, blue;
	switch (wiring.kind) {
	case AVG_SIDEWAYS: red = b1 * 0xF3 + b0 * 0x0C, green = b3 * 0xF3, blue = b2 * 0xF3; break;
	case AVG_WORDS: red = b3 * 0xCE, green = b1 * 0xAA + b0 * 0x54, blue = b2 * 0xCE; break;
	default: red = b3 * 0xCB + b2 * 0x34, green = b1 * 0xCB, blue = b0 * 0xCB; break;
	}
	return red << 16 | green << 8 | blue;
}

static void lit(struct Avg* v) {              // the beam has come to a place
	int32_t const x = v->flipX ? 2 * middleX - v->x : v->x, y = v->flipY ? 2 * middleY - v->y : v->y;
	switch (wiring.kind) {
	case AVG_SIDEWAYS: add(v, y - middleY + middleX, x - middleX + middleY, mixed(v->color), lightOf(v)); break;
	case AVG_WORDS: add(v, y - middleY + middleX, x - middleX + middleY, mixed(v->color), (v->latch == 2 ? v->light : v->latch & 15u) << 4); break;
	case AVG_SPARKLING: add(v, x, y, mixed(v->color), lightOf(v)); break;
	case AVG_BRIGHT: add(v, v->x, v->y, ofEight(v->color), ((v->latch >> 1) * v->light) >> 3); break;
	case AVG_WINDOW: add(v, v->x, v->y, 0xFFFFFF, lightOf(v)); break;
	default: add(v, x, y, ofEight(v->color), lightOf(v)); break;
	}
}

static unsigned analogLine(struct Avg* v) {
	unsigned clocks = 0, most = wiring.kind == AVG_WORDS ? 0x4000 : 0x8000;
	v->halt = v->op & 1;
	if (!(v->op & 5)) {
		bool const isWords = wiring.kind == AVG_WORDS;
		clocks = v->op & 2 && !isWords ? 0x100u - (v->timer & 0xFFu) : most - v->timer;
		v->timer = 0;
		int64_t const dx = ((int) ((isWords ? (v->dx & 0xFFF) >> 2 : v->dx >> 3) ^ v->across) - 0x200) * (v->scale ^ 0xFF);
		int64_t const dy = ((int) ((isWords ? (v->dy & 0xFFF) >> 2 : v->dy >> 3) ^ 0x200) - 0x200) * (v->scale ^ 0xFF);
		if (wiring.kind == AVG_SPARKLING && v->sparkles) {
			for (unsigned i = 0; i < clocks / 8; i++) {
				uint8_t const s = v->sparkle;
				v->x = moved(v->x, dx / 2), v->y = moved(v->y, -(dy / 2));
				int32_t const x = v->flipX ? 2 * middleX - v->x : v->x, y = v->flipY ? 2 * middleY - v->y : v->y;
				add(v, x, y, mixed(15 + ((s & 1) << 3 | (s >> 2 & 1) << 2 | (s >> 4 & 1) << 1 | (s >> 6 & 1))), lightOf(v));
				v->sparkle = (uint8_t) (((s >> 6 ^ s >> 5 ^ 1) & 1) | s << 1);
				v->sparkle = (v->sparkle & 0x7F) == 0x7F ? 0 : v->sparkle;
			}
		} else {
			v->x = moved(v->x, (dx * clocks) >> 4), v->y = moved(v->y, -((dy * clocks) >> 4));
			lit(v);
		}
	}
	if (v->op & 4) {
		clocks = most - v->timer;
		v->timer = 0;
		center(v);
	}
	return clocks & 0xFFFF;
}

static unsigned luck(struct Avg* v) {          // MAME's numbers
	v->luck = 1664525 * v->luck + 1013904223;
	return v->luck >> 16 | v->luck << 16;
}

static void words(struct Avg* v) {              // the first steps of the one that reads 16 bits at a time
	switch (v->state & 7) {
	case 1:
		v->dy = v->data & 0x1FFF;
		v->top = v->data >> 12 & 1;
		v->op = (uint8_t) (v->data >> 13);
		v->latch = 0, v->dx = 0;
		break;
	case 3:
		v->latch = (uint8_t) (v->data >> 12);
		v->dx = v->data & 0xFFF;
		break;
	default: break;
	}
	v->pc++;
}

static unsigned analog(struct Avg* v) {
	unsigned const step = v->state & 7;
	if (step < 4) {
		if (step == 1 && wiring.kind == AVG_SPARKLING) {
			if (!v->left) {
				window(v, 0, v->y, wiring.area.right * 65536, wiring.area.bottom * 65536);
			}
			v->left = 1;
		} else if (step == 1 && wiring.kind == AVG_WINDOW) {
			if (!v->right) {
				v->window[2] = v->x, v->window[1] = v->y;
			}
			if (!v->left) {
				v->window[0] = v->x, v->window[3] = v->y;
			}
			if (!v->left || !v->right) {
				window(v, v->window[0], v->window[1], v->window[2], v->window[3]);
			}
			v->left = v->right = 1;
		} else if (wiring.kind == AVG_WORDS) {
			words(v);
			return 0;
		}
	}
	uint8_t const data = (uint8_t) v->data;
	switch (step) {
	case 0:
		v->dy = (v->dy & 0x1F00) | data;
		v->pc++;
		return 0;
	case 1:
		v->top = data >> 4 & 1;
		v->op = data >> 5;
		v->latch = 0;
		v->dy = (uint16_t) (v->top << 12 | (data & 15) << 8);
		v->dx = 0;
		v->pc++;
		return 0;
	case 2:
		v->dx = (v->dx & 0x1F00) | data;
		v->pc++;
		return 0;
	case 3:
		v->latch = data >> 4;
		v->dx = (uint16_t) ((v->latch & 1) << 12 | (data & 15) << 8 | (v->dx & 0xFF));
		v->pc++;
		return 0;
	case 4:                                  // short vectors are made longer, and drawn for less time
		if (v->op & 1) {
			v->stack[v->sp & 3] = v->pc;
		} else {
			unsigned const sign = wiring.kind == AVG_WORDS ? 0x800 : 0x1000;
			for (unsigned i = 0; !((v->dy ^ v->dy << 1) & sign) && !((v->dx ^ v->dx << 1) & sign) && i < 16; i++) {
				if (wiring.kind == AVG_WORDS) {
					v->dy = v->dy << 1 & 0xFFF, v->dx = v->dx << 1 & 0xFFF;
				} else {
					v->dy = (v->dy & 0x1000) | (v->dy << 1 & 0x1FFF), v->dx = (v->dx & 0x1000) | (v->dx << 1 & 0x1FFF);
				}
				half(v);
			}
			if (v->op & 2 && wiring.kind != AVG_WORDS) {
				v->timer &= 0xFF;
			}
		}
		return 0;
	case 5:
		if (v->op & 4) {
			v->sp = (v->op & 2 ? v->sp - 1 : v->sp + 1) & 15;
		} else {
			for (unsigned i = v->shift; i > 0; i--) {
				half(v);
			}
			if (v->op & 2 && wiring.kind != AVG_WORDS) {
				v->timer &= 0xFF;
			}
		}
		return 0;
	case 6:
		if (v->op & 4) {
			if (v->op & 1) {
				v->pc = (uint16_t) (v->dy << 1);
				if (!v->dy) {               // its list's end: what it has drawn so far is all
					arcVectorClear();
					flush(v);
				}
			} else {
				v->pc = v->stack[v->sp & 3];
			}
			return 0;
		} else if (v->top) {
			v->left = wiring.kind == AVG_SPARKLING && v->dy & 0x800 ? 0 : v->left;
			v->scale = v->dy & 0xFF;
			v->shift = v->dy >> 8 & 7;
			return 0;
		}
		switch (wiring.kind) {
		case AVG_SIDEWAYS:
			if (v->dy & 0x800) {
				v->color = v->dy & 15;
			} else {
				v->light = v->dy >> 4 & 15;
			}
			break;
		case AVG_SPARKLING:
			v->color = v->dy & 15, v->light = v->dy >> 4 & 15;
			v->map = v->dy >> 8 & 3;
			v->sparkles = v->dy >> 11 & 1;
			if (v->sparkles) {
				v->sparkle = (uint8_t) ((v->dy & 1) << 3 | (v->dy & 2) << 1 | (v->dy & 4) >> 1 | (v->dy & 8) >> 3 | (luck(v) & 7) << 4);
			}
			v->across = v->dy & 0x400 ? 0x1FF : 0x200;
			break;
		case AVG_BRIGHT: v->light = v->dy & 0xFF, v->color = v->dy >> 8 & 15; break;
		case AVG_WORDS:
			if (v->dy & 0x800) {
				v->color = v->dy & 15, v->light = v->dy >> 4 & 15;
			}
			break;
		case AVG_WINDOW:
			v->light = v->dy >> 4 & 15;
			if (!(v->dy & 0x400)) {
				v->left = v->dy >> 9 & 1, v->right = !v->left;
			}
			break;
		default: v->color = v->dy & 7, v->light = v->dy >> 4 & 15; break;
		}
		return 0;
	default: return analogLine(v);
	}
}

// --- Both ---

static void run(struct Avg* v) {
	unsigned clocks = 0;
	bool const isDigital = wiring.kind == AVG_DIGITAL;
	while (clocks < AT_ONCE) {
		unsigned const at = (v->state & 0x10 ? 0 : 0x80) | (isDigital ? (v->op & 8 ? v->op & 7u : 0) : v->op & 7u) << 4 | (v->state & 15);
		uint8_t const step = wiring.steps[at] & 15;
		if (v->halt && v->state == (0x10 | step) && !(step & 8)) {  // it stands, and will until it is started again
			clocks += (AT_ONCE - clocks + STEP - 1) / STEP * STEP;
			break;
		}
		v->state = (v->state & 0x10) | step;
		if (step & 8) {
			if (isDigital) {
				v->data = wiring.read((unsigned) v->pc << 1 | (step & 1));
				clocks += digital(v);
			} else {
				if (wiring.kind == AVG_SPARKLING && v->pc & 0x2000) {
					v->data = wiring.bank[(unsigned) v->map << 13 | ((v->pc ^ 1) & 0x1FFF)];
				} else {
					v->data = wiring.read(wiring.kind == AVG_WORDS || wiring.kind == AVG_BRIGHT ? v->pc : v->pc ^ 1u);
				}
				clocks += analog(v);
			}
		}
		if (v->halt && !(v->state & 0x10)) {
			v->halts = v->runs + clocks;
		}
		v->state = (uint8_t) (v->halt << 4 | (v->state & 15));
		clocks += STEP;
	}
	v->runs += clocks;
}

void avgTo(struct Avg* v, int64_t now) {
	while (avgNext(v) <= now) {
		if (v->halts <= v->runs) {
			v->halts = NEVER;
			v->halt = v->done = 1;
		} else {
			run(v);
		}
	}
}

void avgGo(struct Avg* v, int64_t now) {
	if (wiring.kind == AVG_DIGITAL) {
		v->dy = 0, v->op = 0;
	} else {
		v->pc = 0, v->sp = 0;
		v->count = wiring.kind == AVG_WORDS ? 0 : v->count;
	}
	if (v->done && v->count > FIRST_POINTS) {
		arcVectorClear();
	}
	flush(v);
	v->halt = v->done = 0;
	v->runs = now;
}

void avgReset(struct Avg* v) {
	v->state = 0;
	if (wiring.kind == AVG_DIGITAL) {
		v->dy = 0, v->op = 0;
	} else {
		v->shift = v->scale = v->color = 0;
		v->sparkles = 0;
	}
	v->halt = v->done = 1;
}

void avgPower(struct Avg* v) {
	memset(v, 0, sizeof(*v));
	v->runs = v->halts = NEVER;
	v->luck = 0x9D14ABD7;
	v->across = 0x200;
	memset(waiting, 0, sizeof(waiting));
	arcVectorClear();
}

void avgFrame(struct Avg* v, int64_t clocks) {
	v->runs -= v->runs == NEVER ? 0 : clocks;
	v->halts -= v->halts == NEVER ? 0 : clocks;
}

void avgLoaded(struct Avg* v) {
	v->count = v->count > MOST ? 0 : v->count;
	if (v->count && waiting[v->count - 1].light >> 24 == WINDOW) {  // (each window is two)
		unsigned windows = 0;
		for (unsigned i = v->count; i > 0 && waiting[i - 1].light >> 24 == WINDOW; i--) {
			windows++;
		}
		v->count -= windows & 1;
	}
	v->runs = v->runs < -65536 ? 0 : v->runs;    // (a step may be left from the frame before)
	v->halts = v->halts < -65536 ? 0 : v->halts;
	v->sp &= 15, v->state &= 31, v->halt &= 1, v->done &= 1, v->map &= 3, v->op &= 15, v->shift &= 7, v->color &= 15;
	v->dx &= 0x1FFF, v->dy &= 0x1FFF;
}

void avgLoad(const struct AvgWiring* w) {
	wiring = *w;
	bool const isDigital = w->kind == AVG_DIGITAL;
	middleX = isDigital ? 512 : (w->area.right - w->area.left) / 2 * 65536;
	middleY = isDigital ? 512 : (w->area.bottom - w->area.top) / 2 * 65536;
	arcVectorLoad(&w->area, ARC_VECTOR_POINTS, true, 0);
	arcStatePart(waiting, sizeof(waiting), NULL);
}
