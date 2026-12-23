/* Copyright (c) Olivier Galibert, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/rf5c68.cpp (BSD-3-Clause). */

#include "rf5c68.h"

#include <string.h>

void rf5c68Power(struct Rf5c68* r) {
	memset(r, 0, sizeof(*r));
	memset(r->ram, 0xFF, sizeof(r->ram));
}

void rf5c68Write(struct Rf5c68* r, unsigned address, uint8_t data) {
	if (address & 0x1000) {
		r->ram[(r->bank & 15u) << 12 | (address & 0xFFF)] = data;
		return;
	}
	unsigned const n = r->voice & 7;
	switch (address & 15) {
	case 0: r->voices[n].volume = data; break;
	case 1: r->voices[n].pan = data; break;
	case 2: r->voices[n].step = (uint16_t) ((r->voices[n].step & 0xFF00) | data); break;
	case 3: r->voices[n].step = (uint16_t) ((r->voices[n].step & 0x00FF) | data << 8); break;
	case 4: r->voices[n].loop = (uint16_t) ((r->voices[n].loop & 0xFF00) | data); break;
	case 5: r->voices[n].loop = (uint16_t) ((r->voices[n].loop & 0x00FF) | data << 8); break;
	case 6:
		r->voices[n].start = data;
		if (!r->voices[n].on) {
			r->voices[n].at = (uint32_t) data << 19;
		}
		break;
	case 7:
		r->on = data >> 7;
		if (data & 0x40) {
			r->voice = data & 7;
		} else {
			r->bank = data & 15;
		}
		break;
	case 8:
		for (unsigned i = 0; i < 8; i++) {
			r->voices[i].on = !(data >> i & 1);
			if (!r->voices[i].on) {
				r->voices[i].at = (uint32_t) r->voices[i].start << 19;
			}
		}
		break;
	default:
		break;
	}
}

uint8_t rf5c68Read(const struct Rf5c68* r, unsigned address) {
	return address & 0x1000 ? r->ram[(r->bank & 15u) << 12 | (address & 0xFFF)] : 0xFF;
}

static int32_t tenBits(int32_t v) {
	v = v & ~0x3F;
	return v < -32768 ? -32768 : v > 32767 ? 32767 : v;
}

void rf5c68Clock(struct Rf5c68* r, int32_t out[2]) {
	int32_t left = 0, right = 0;
	for (unsigned n = 0; r->on && n < 8; n++) {
		if (!r->voices[n].on) {
			continue;
		}
		uint8_t sample = r->ram[r->voices[n].at >> 11 & 0xFFFF];
		if (sample == 0xFF) {
			r->voices[n].at = (uint32_t) r->voices[n].loop << 11;
			sample = r->ram[r->voices[n].loop];
			if (sample == 0xFF) {
				continue;  // (it goes round to nothing)
			}
		}
		r->voices[n].at += r->voices[n].step;
		int32_t const size = (sample & 0x7F) * r->voices[n].volume, l = size * (r->voices[n].pan & 15) >> 5, rr = size * (r->voices[n].pan >> 4) >> 5;
		left += sample & 0x80 ? l : -l, right += sample & 0x80 ? rr : -rr;
	}
	out[0] = tenBits(left), out[1] = tenBits(right);
}
