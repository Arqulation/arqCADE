/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/sega16sp.cpp (BSD-3-Clause). */

#include "scaler.h"
#include "../simd.h"

#include <stdbool.h>
#include <string.h>

static inline void put(uint16_t* row, int x, unsigned look, unsigned dot) {
	if ((unsigned) x < SCALER_WIDTH && dot && dot != 15) {
		row[x] = (uint16_t) (look | dot);
	}
}

// Eight dots of a ROM of 32-bit words, the first in the highest bits
static inline uint32_t eight(const uint8_t* at) {
	return (uint32_t) at[3] << 24 | (uint32_t) at[2] << 16 | (uint32_t) at[1] << 8 | at[0];
}

// The two kinds on boards of plain logic: a sprite is from a row to another, and only shrinks. The place in the ROM has 16
// bits of which the highest turns the sprite around, and a sum that carries into it does so too: games count on that.
static void shrinking(uint16_t* sprite, unsigned words, const struct ScalerRom* rom, bool wide, ScalerDots dots) {
	unsigned const count = wide ? 8 : 4;
	memset(dots, 0xFF, sizeof(ScalerDots));
	for (unsigned n = 0; n + 8 <= words; n += 8) {
		uint16_t* const s = sprite + n;
		int const bottom = s[0] >> 8, top = s[0] & 0xFF;
		if (bottom > 0xF0) {
			break;
		}
		unsigned look, across, down, bank = s[1] >> 12 & (wide ? 7 : 15);
		int pitch;
		if (wide) {
			look = (s[2] >> 8 & 0xFFu) << 4, across = (s[4] >> 8 & 0x3Fu) << 1, down = s[4] & 0x3F;
			pitch = ((s[2] & 0x7F) ^ 0x40) - 0x40;
		} else {
			look = (s[4] >> 8 & 0x3Fu) << 4 | (s[4] & 3u) << 10, down = s[4] >> 2 & 0x3F, across = down << 1;
			pitch = (int16_t) s[2];
		}
		uint16_t place = s[3];
		s[7] = place;
		if (top >= bottom || !rom->banks) {
			continue;
		}
		const uint8_t* const data = rom->data + (size_t) (bank % rom->banks) * (wide ? 0x20000 : 0x10000);
		const uint8_t* skip = rom->zoom + ((down & 0x38) << 5);
		for (int line = top; line < bottom; line++) {
			place = (uint16_t) (place + pitch * (*skip++ >> (down & 7) & 1 ? 2 : 1));
			int const y = line + 1;
			if (y >= SCALER_HEIGHT) {
				continue;
			}
			bool const backward = place & 0x8000;
			uint16_t at = (uint16_t) (backward ? place + 1 : place - 1);
			unsigned part = 0, dot = 0;
			for (int x = (s[1] & 0x1FF) - 189; x < SCALER_WIDTH && dot != 15;) {
				at = (uint16_t) (backward ? at - 1 : at + 1);
				uint32_t group = wide ? eight(data + (at & 0x7FFFu) * 4) : (uint32_t) data[(at & 0x7FFFu) * 2] << 8 | data[(at & 0x7FFFu) * 2 + 1];
				for (unsigned i = 0; i < count; i++) {
					dot = group >> 4 * (backward ? i : count - 1 - i) & 15;
					part = (part & 0xFF) + across;
					if (part < 0x100) {
						put(dots[y], x++, look, dot);
					}
				}
			}
			s[7] = at;
		}
	}
}

void scalerHangon(uint16_t* sprite, unsigned words, const struct ScalerRom* rom, ScalerDots dots) {
	shrinking(sprite, words, rom, false, dots);
}

void scalerSharrier(uint16_t* sprite, unsigned words, const struct ScalerRom* rom, ScalerDots dots) {
	shrinking(sprite, words, rom, true, dots);
}

// Which of eight dots each of eight is
static inline Dots picked(Dots from, Dots which) {
#ifdef __clang__
	Dots to;
	for (unsigned i = 0; i < 8; i++) {
		to[i] = from[which[i] & 7];
	}
	return to;
#else
	return __builtin_shuffle(from, which);
#endif
}

// Eight dots of the ROM as `count` of the picture, all of which and the rest of the last eight are inside its row. The nth of them shows the dot that
// `part` is in after n times `wide`, 200h for each.
static inline void spread(uint16_t* row, uint32_t group, bool backward, unsigned look, unsigned part, unsigned wide, int count, bool leftward) {
	static const Dots steps = { 0, 1, 2, 3, 4, 5, 6, 7 };
	Dots const from = dotsOf(group, !backward);
	Dots places = steps * (uint16_t) wide + (uint16_t) part;
	for (; count > 0; count -= 8, places += (uint16_t) (8 * wide), row += leftward ? -8 : 8) {
		Dots const which = places >> 9, dots = picked(from, which);
		Dots const seen = (Dots) (which < 8) & (Dots) (dots != 0) & (Dots) (dots != 15), now = dots | (uint16_t) look;
		uint16_t* const to = leftward ? row - 7 : row;
		dotsStore(to, leftward ? dotsPick(dotsReversed(seen), dotsReversed(now), dotsLoad(to)) : dotsPick(seen, now, dotsLoad(to)));
	}
}

void scalerChip(uint16_t* sprite, unsigned words, const struct ScalerRom* rom, int xboard, ScalerDots dots) {
	int const left = xboard ? 190 : 189;
	memset(dots, 0xFF, sizeof(ScalerDots));
	for (unsigned n = 0; n + 8 <= words && !(sprite[n] & 0x8000); n += 8) {
		uint16_t* const s = sprite + n;
		uint16_t place = s[1];
		s[7] = place;
		if ((s[0] & 0x5000) || !rom->banks) {
			continue;
		}
		int const top = (s[0] & 0x1FF) - 0x100, height = (xboard ? s[5] & 0xFFF : s[5] >> 8) + 1;
		int const pitch = (int16_t) (s[2] >> 1 | (s[4] & 0x1000) << 3) >> 8;
		int const down = s[4] & 0x8000 ? 1 : -1, across = s[4] & 0x2000 ? 1 : -1;
		bool const backward = !(s[4] & 0x4000);
		unsigned const tall = (s[3] & 0x7FF) < 0x40 ? 0x40 : s[3] & 0x7FF, wide = (s[4] & 0x7FF) < 0x40 ? 0x40 : s[4] & 0x7FF;
		unsigned const whole = 0x1000 / wide, left8 = 0x1000 % wide;
		unsigned const look = (xboard ? s[6] & 0xFFu : s[5] & 0x7Fu) << 4 | (s[3] >> 12 & 7u) << 12;
		// (From where a place is one to the right of the picture is a guess of MAME's, which two games bound.)
		int const start = (s[2] & 0x1FF) + ((s[2] & 0x1FF) < 0x80 && across < 0 ? 0x200 : 0) - left;
		const uint8_t* const data = rom->data + (size_t) ((s[0] >> 9 & 7) % rom->banks) * 0x40000;
		unsigned rows = 0;
		for (int line = 0, y = top; line < height; line++, y += down) {
			if ((unsigned) y < SCALER_HEIGHT) {
				uint16_t* const row = dots[y];
				unsigned part = 0;
				uint16_t at = place;
				bool last = false;
				for (int x = start; !last && (across > 0 ? x < SCALER_WIDTH : x >= 0);) {
					uint32_t const group = eight(data + (size_t) at * 4);
					at = (uint16_t) (backward ? at - 1 : at + 1);
					last = (backward ? group >> 24 & 15 : group >> 4 & 15) == 15;  // (the last but one of the eight)
					// Eight dots are 1000h of `part`, and as many dots of the picture as `wide` is in what is left of it.
					int const count = (int) (whole + (left8 > part)), end = x + across * count;
					if (!group || (across > 0 ? end <= 0 : end >= SCALER_WIDTH - 1)) {
						part += (unsigned) count * wide - 0x1000, x = end;
					} else if (across > 0 ? x >= 0 && x + ((count + 7) & ~7) <= SCALER_WIDTH : x < SCALER_WIDTH && x - ((count + 7) & ~7) >= -1) {
						spread(row + x, group, backward, look, part, wide, count, across < 0);
						part += (unsigned) count * wide - 0x1000, x = end;
					} else if (x >= 0 && end >= 0 && x < SCALER_WIDTH && end <= SCALER_WIDTH) {
						for (unsigned i = 0; i < 8; i++) {
							unsigned const dot = group >> 4 * (backward ? i : 7 - i) & 15;
							bool const seen = dot && dot != 15;
							for (; part < 0x200; part += wide, x += across) {
								row[x] = seen ? (uint16_t) (look | dot) : row[x];
							}
							part -= 0x200;
						}
					} else {
						for (unsigned i = 0; i < 8; i++) {
							unsigned const dot = group >> 4 * (backward ? i : 7 - i) & 15;
							for (; part < 0x200; part += wide, x += across) {
								put(row, x, look, dot);
							}
							part -= 0x200;
						}
					}
				}
				s[7] = at;
			}
			rows += tall;
			place = (uint16_t) (place + pitch * (int) (rows >> 9));
			rows &= 0x1FF;
		}
	}
}
