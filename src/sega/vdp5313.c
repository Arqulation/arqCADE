/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "vdp5313.h"
#include "../simd.h"

#include <string.h>

enum { HIGH = 0x80 };  // in the layers' lines: before those that aren't; bits 0-5 the color, none where bits 0-3 are 0

void vdp5313Power(struct Vdp5313* v) {
	memset(v, 0, sizeof(*v));
}

void vdp5313Loaded(struct Vdp5313* v) {
	v->address &= 0x1FFFF;
	v->code &= 0x3F;
}

// --- The ports ---

static void store(struct Vdp5313* v, uint16_t data) {
	uint32_t const at = v->address;
	switch (v->code & 15) {
	case 1:
		if (at < 0x10000) {
			v->vram[at >> 1] = (uint16_t) (at & 1 ? data << 8 | data >> 8 : data);
		}
		break;
	case 3:
		v->cram[at >> 1 & 63] = data & 0xEEE;
		break;
	case 5:
		if ((at >> 1 & 63) < 40) {
			v->vsram[at >> 1 & 63] = data & 0x7FF;
		}
		break;
	default:
		break;
	}
	v->address = (at + v->regs[15]) & 0x1FFFF;
}

static void byteStore(struct Vdp5313* v, uint32_t at, uint8_t data) {
	uint16_t* const word = &v->vram[at >> 1 & 0x7FFF];
	*word = (uint16_t) (at & 1 ? (*word & 0xFF00) | data : (*word & 0x00FF) | data << 8);
}

static uint32_t transferLength(struct Vdp5313* v) {
	uint32_t const length = v->regs[0x13] | (uint32_t) v->regs[0x14] << 8;
	v->regs[0x13] = v->regs[0x14] = 0;
	return length ? length : 0x10000;
}

static void transfer(struct Vdp5313* v, Vdp5313Fetch fetch) {
	uint32_t source = v->regs[0x15] | (uint32_t) v->regs[0x16] << 8, length;
	switch (v->regs[0x17] >> 6) {
	case 2:
		v->fill = 1;
		return;
	case 3:
		for (length = transferLength(v); length; length--) {
			byteStore(v, v->address, (uint8_t) (v->vram[source >> 1 & 0x7FFF] >> (source & 1 ? 0 : 8)));
			source = (source + 1) & 0xFFFF;
			v->address = (v->address + v->regs[15]) & 0x1FFFF;
		}
		break;
	default: {
		uint32_t const bank = (uint32_t) (v->regs[0x17] & 0x7F) << 17;
		for (length = transferLength(v); length; length--) {
			store(v, fetch(bank | source << 1));
			source = (source + 1) & 0xFFFF;
		}
		break;
	}
	}
	v->regs[0x15] = (uint8_t) source, v->regs[0x16] = (uint8_t) (source >> 8);
}

void vdp5313Write(struct Vdp5313* v, unsigned n, uint16_t data, Vdp5313Fetch fetch) {
	switch (n >> 1 & 3) {
	case 0:
		v->second = 0;
		store(v, data);
		if (v->fill) {
			v->fill = 0;
			for (uint32_t length = transferLength(v); length; length--) {
				if ((v->code & 15) == 1) {
					byteStore(v, v->address ^ 1, (uint8_t) (data >> 8));
					v->address = (v->address + v->regs[15]) & 0x1FFFF;
				} else {
					store(v, data);
				}
			}
		}
		break;
	case 1:
		if (v->second) {
			v->second = 0;
			v->address = (v->address & 0x3FFF) | (uint32_t) (data & 7) << 14;
			v->code = (uint8_t) ((v->code & 3) | (data >> 2 & 0x3C));
			if ((v->code & 0x20) && (v->regs[1] & 0x10)) {
				transfer(v, fetch);
			}
		} else if ((data & 0xC000) == 0x8000) {
			unsigned const reg = data >> 8 & 31;
			if (reg < 0x18) {
				v->regs[reg] = (uint8_t) data;
			}
			v->code &= 0x3C;
		} else {
			v->second = 1;
			v->address = (v->address & 0x1C000) | (data & 0x3FFF);
			v->code = (uint8_t) ((v->code & 0x3C) | data >> 14);
		}
		break;
	default:
		break;
	}
}

uint16_t vdp5313Read(struct Vdp5313* v, unsigned n, unsigned line, unsigned dot) {
	bool const wide = v->regs[12] & 1;
	switch (n >> 1 & 3) {
	case 0: {
		uint32_t const at = v->address;
		v->second = 0;
		v->address = (at + v->regs[15]) & 0x1FFFF;
		switch (v->code & 15) {
		case 0: return at < 0x10000 ? v->vram[at >> 1] : 0;
		case 4: return (at >> 1 & 63) < 40 ? v->vsram[at >> 1 & 63] : 0;
		case 8: return v->cram[at >> 1 & 63];
		default: return 0;
		}
	}
	case 1: {
		bool const blank = line >= (v->regs[1] & 8 ? 240 : 224) || !(v->regs[1] & 0x40);
		uint16_t const status = (uint16_t) (0x3600 | (line >= 224 ? 0x80 : 0) | v->flags | (blank ? 8 : 0) | (dot >= 320 ? 4 : 0));
		v->second = 0, v->flags = 0;
		return status;
	}
	default: {
		// The counters skip numbers where nothing is shown, so that 8 bits do for each.
		unsigned const last = v->regs[1] & 8 ? 0x102 : 0xEA;
		unsigned const y = line <= last ? line : line + 0x200 - 262;
		unsigned const x = dot * (wide ? 420 : 342) / 400 / 2;
		return (uint16_t) ((y & 0xFF) << 8 | (x <= (wide ? 0xB6u : 0x93u) ? x : x + 0x100 - (wide ? 210 : 171)));
	}
	}
}

// --- A line ---

static void tileRow(const struct Vdp5313* v, uint16_t name, unsigned y, uint8_t dots[8]) {
	unsigned const at = (name & 0x7FFu) << 4 | (name & 0x1000 ? 7 - y : y) << 1;
	uint32_t const row = (uint32_t) v->vram[at] << 16 | v->vram[at + 1];
	uint16_t const high = name >> 8 & HIGH, color = name >> 9 & 0x30;
	typedef uint8_t Bytes __attribute__((vector_size(8)));
	Dots const dot = dotsOf(row, !(name & 0x800));
	Bytes const all = __builtin_convertvector(dot | high | ((Dots) (dot != 0) & color), Bytes);
	memcpy(dots, &all, sizeof(all));
}

// Where the window is on this line, in dots
static void windowOf(const struct Vdp5313* v, unsigned y, unsigned width, unsigned* from, unsigned* to) {
	unsigned const down = (v->regs[0x12] & 31u) * 8, across = (v->regs[0x11] & 31u) * 16;
	if (v->regs[0x12] & 0x80 ? y >= down : y < down) {
		*from = 0, *to = width;
	} else if (v->regs[0x11] & 0x80) {
		*from = across < width ? across : width, *to = width;
	} else {
		*from = 0, *to = across < width ? across : width;
	}
}

static void plane(const struct Vdp5313* v, unsigned which, unsigned y, unsigned width, uint8_t* out) {
	static const uint8_t sizes[4] = { 32, 64, 32, 128 };
	unsigned const across = sizes[v->regs[0x10] & 3], down = sizes[v->regs[0x10] >> 4 & 3];
	uint32_t const table = which ? (v->regs[4] & 7u) << 12 : (v->regs[2] & 0x38u) << 9;  // in words
	static const uint8_t lines[4] = { 0, 7, 0xF8, 0xFF };
	uint32_t const places = (v->regs[13] & 0x3Fu) << 9;
	unsigned const right = v->vram[(places + (y & lines[v->regs[11] & 3]) * 2 + which) & 0x7FFF] & 0x3FF;
	bool const columns = v->regs[11] & 4;
	uint8_t line[VDP5313_WIDTH + 16];            // whole tiles, the first of which may begin 7 dots before the line
	unsigned const before = (0 - right) & 7;
	for (unsigned at = 0; at < before + width; at += 8) {
		unsigned const x = at > before ? at - before : 0, vx = (x - right) & (across * 8 - 1);
		// (With columns of their own scroll, a part of one at the left's edge has what the last has.)
		unsigned column = x < (right & 15) ? 19 : (x - (right & 15)) / 16;
		column = columns ? column : 0;
		unsigned const vy = (y + v->vsram[column * 2 + which]) & (down * 8 - 1);
		tileRow(v, v->vram[(table + (vy >> 3) * across + (vx >> 3)) & 0x7FFF], vy & 7, line + at);
	}
	memcpy(out, line + before, width);
}

static void window(const struct Vdp5313* v, unsigned y, unsigned width, uint8_t* out) {
	bool const wide = width == 320;
	unsigned from, to;
	windowOf(v, y, width, &from, &to);
	uint32_t const table = (v->regs[3] & (wide ? 0x3Cu : 0x3Eu)) << 9;
	for (unsigned x = from; x < to; x += 8) {
		tileRow(v, v->vram[(table + (y >> 3) * (wide ? 64 : 32) + (x >> 3)) & 0x7FFF], y & 7, out + x);
	}
}

static void sprites(struct Vdp5313* v, unsigned y, unsigned width, uint8_t* out) {
	bool const wide = width == 320;
	uint32_t const table = (v->regs[5] & (wide ? 0x7Eu : 0x7Fu)) << 8;
	unsigned next = 0, seen = 0, dotsLeft = width;
	bool later = false;  // one was seen on this line whose place isn't 0
	for (unsigned n = 0; n < width / 4; n++) {
		const uint16_t* const s = v->vram + ((table + next * 4) & 0x7FFC);
		unsigned const high = (s[1] >> 8 & 3) + 1, across = (s[1] >> 10 & 3) + 1;
		unsigned row = y + 128 - (s[0] & 0x1FF);
		if (row < high * 8) {
			if (seen++ >= width / 16) {
				v->flags |= 0x40;
				return;
			}
			unsigned const place = s[3] & 0x1FF;
			if (!place && later) {
				return;  // it hides the rest of the line's
			}
			later |= place != 0;
			uint16_t const name = s[2];
			row = name & 0x1000 ? high * 8 - 1 - row : row;
			for (unsigned c = 0; c < across; c++) {
				if (!dotsLeft) {
					v->flags |= 0x40;
					return;
				}
				dotsLeft -= 8;
				uint8_t dots[8];
				unsigned const column = name & 0x800 ? across - 1 - c : c;
				tileRow(v, (uint16_t) ((name & 0xE800) | ((name + column * high + row / 8) & 0x7FF)), row & 7, dots);
				for (unsigned i = 0; i < 8; i++) {
					unsigned const x = place + 8 * c + i - 128;
					if (x < width && (dots[i] & 15)) {
						if (out[x] & 15) {
							v->flags |= 0x20;
						} else {
							out[x] = dots[i];
						}
					}
				}
			}
		}
		next = s[1] & 0x7F;
		if (!next || next >= width / 4) {
			return;
		}
	}
}

void vdp5313Line(struct Vdp5313* v, unsigned y, uint8_t out[VDP5313_WIDTH]) {
	memset(out, v->regs[7] & VDP5313_COLOR, VDP5313_WIDTH);
	if (!(v->regs[1] & 0x40)) {
		return;
	}
	unsigned const width = v->regs[12] & 1 ? 320 : 256;
	uint8_t front[VDP5313_WIDTH], back[VDP5313_WIDTH], over[VDP5313_WIDTH] = { 0 };
	plane(v, 0, y, width, front);
	plane(v, 1, y, width, back);
	window(v, y, width, front);
	sprites(v, y, width, over);
	typedef uint8_t Sixteen __attribute__((vector_size(16)));
	const uint8_t* const layers[3] = { back, front, over };
	for (unsigned x = 0; x < width; x += sizeof(Sixteen)) {
		Sixteen low = { 0 }, high = { 0 };           // from the back to the front, those that are before all others by themselves
		for (unsigned i = 0; i < 3; i++) {
			Sixteen d;
			memcpy(&d, layers[i] + x, sizeof(d));
			Sixteen const there = (Sixteen) ((d & 15) != 0), first = there & (Sixteen) (d >= HIGH);
			low = (d & there) | (low & ~there), high = (d & first) | (high & ~first);
		}
		Sixteen const before = (Sixteen) (high != 0), dot = high | (low & ~before), there = (Sixteen) (dot != 0);
		Sixteen o;
		memcpy(&o, out + x, sizeof(o));
		o = (((dot & VDP5313_COLOR) | VDP5313_SOLID) & there) | (o & ~there);
		memcpy(out + x, &o, sizeof(o));
	}
}
