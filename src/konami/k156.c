/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "k156.h"
#include "../simd.h"

#include <string.h>

enum { ROAD_WORDS = K053250_RAM - 1, SHADOWS = 3, NUMBER = KONAMI_MIXED - 1 };

struct K156 k156;
struct K156Hw k156Hw;

static void loaded(void) {
	k156.road.next &= 1;
}

bool k156Load(const char* tiles, const struct ArcLayout* layout, const char* road) {
	memset(&k156Hw, 0, sizeof(k156Hw));
	k16Hw.memory[0] = (struct K16Memory) { k156.ram, sizeof(k156.ram) };
	arcStatePart(&k156, sizeof(k156), loaded);
	return (layout ? k056832Load(&k156Hw.tiles, tiles, layout) : k056832LoadFives(&k156Hw.tiles, tiles)) && (!road || k053250Load(&k156Hw.road, road));
}

void k156Unload(void) {
	k056832Free(&k156Hw.tiles);
	k16Unload();
}

void k156Power(void) {
	memset(&k156, 0, sizeof(k156));
	k056832Power(&k156.tiles);
	k053250Power(&k156.road);
}

void k156FrameBegins(void) {
	k156.road.taken = 0;
}

// --- The 68000's side ---

uint16_t k156Read(unsigned n, unsigned at, uint16_t mask) {
	(void) mask;
	switch (n) {
	case K156_TILES: return *k056832Word(&k156.tiles, at);
	case K156_TILES_SECOND: return *k056832Word(&k156.tiles, 2 * at + 1);
	case K156_ROM: return k056832Rom(&k156.tiles, &k156Hw.tiles, at);
	case K156_ROAD: return k156.road.ram[at & ROAD_WORDS];
	case K156_ROAD_SET: return k156.road.registers[at & (K053250_REGISTERS - 1)];
	case K156_ROAD_ROM: return k053250Rom(&k156.road, &k156Hw.road, at);
	case K156_BEAM: return k053252Read(&k156.beam, at, k16Line());
	default: return 0;
	}
}

void k156Change(uint16_t* word, uint16_t data, uint16_t mask) {
	uint16_t const now = k16Mixed(*word, data, mask);
	if (now != *word) {
		if (!arcMameLike) {
			k16Change();
		}
		*word = now;
	}
}

void k156Write(unsigned n, unsigned at, uint16_t data, uint16_t mask) {
	switch (n) {
	case K156_TILES: k156Change(k056832Word(&k156.tiles, at), data, mask); break;
	case K156_TILES_SECOND: k156Change(k056832Word(&k156.tiles, 2 * at + 1), data, mask); break;
	case K156_SET: k156Change(&k156.tiles.registers[at & (K056832_REGISTERS - 1)], data, mask); break;
	case K156_MORE: k056832WriteMore(&k156.tiles, at, data, mask); break;
	case K156_MIXER: k156Change(&k156.mixer.registers[at & (K054338_REGISTERS - 1)], data, mask); break;
	case K156_CHOOSER: {
		uint8_t* const byte = &k156.chooser.registers[at & (K055555_REGISTERS - 1)];
		uint8_t const value = (uint8_t) (mask == 0x00FF ? data : data >> 8);
		if (*byte != value && !arcMameLike) {
			k16Change();
		}
		*byte = value;
		break;
	}
	case K156_ROAD: k156.road.ram[at & ROAD_WORDS] = k16Mixed(k156.road.ram[at & ROAD_WORDS], data, mask); break;
	case K156_ROAD_SET:
		if (mask & 0xFF) {
			k053250Write(&k156.road, at & (K053250_REGISTERS - 1), (uint8_t) data);
		}
		break;
	case K156_BEAM:
		if (mask & 0xFF) {
			k053252Write(&k156.beam, at, (uint8_t) data);
			if (k053252Complete(&k156.beam)) {
				k16Timed();
			}
		}
		break;
	default: break;
	}
}

// --- The picture ---

void k156List(const uint16_t* from, unsigned far, unsigned apart, uint16_t wanted) {
	uint16_t* to = k16.shown;
	for (unsigned i = 0; i < K053247_SPRITES; i++, from += far) {
		if ((from[0] & 0x8000) && (from[0] & wanted)) {
			for (unsigned k = 0; k < K053247_WORDS; k++) {
				*to++ = from[k * apart];
			}
		}
	}
	for (; to < k16.shown + sizeof(k16.shown) / sizeof(k16.shown[0]); to += K053247_WORDS) {
		to[0] = 0;
	}
}

// Eight dots of which some are mixed, where no shadow falls; false if one does
static inline bool eightMix(struct K054338Mix mix, const uint32_t* colors, uint32_t behind, const uint16_t* dots, const uint16_t* beneath, uint32_t* to) {
	uint32_t front[8], back[8], both[8];
	uint8_t one[32], two[32], out[32];
	unsigned shadows = 0;
	for (unsigned i = 0; i < 8; i++) {
		unsigned const dot = dots[i], under = dot & KONAMI_MIXED ? beneath[i] : 0;
		shadows |= (dot | under) >> KONAMI_SHADES;
		front[i] = (dot & NUMBER) == K156_BEHIND ? behind : colors[dot & NUMBER];
		back[i] = (under & NUMBER) == K156_BEHIND ? behind : colors[under & NUMBER];
	}
	if (shadows) {
		return false;
	}
	memcpy(one, front, sizeof(one)), memcpy(two, back, sizeof(two));
	uint16_t const share = mix.share, rest = mix.adds ? K054338_WHOLE : (uint16_t) (K054338_WHOLE - mix.share);
	for (unsigned i = 0; i < 32; i++) {                                // (as k054338Mixed, for each part of each color)
		uint16_t const part = (uint16_t) ((uint16_t) (one[i] * share + two[i] * rest + K054338_WHOLE / 2) / K054338_WHOLE);
		out[i] = (uint8_t) (part > 255 ? 255 : part);
	}
	memcpy(both, out, sizeof(both));
	for (unsigned i = 0; i < 8; i++) {
		to[i] = dots[i] & KONAMI_MIXED ? both[i] & 0xFFFFFF : front[i];
	}
	return true;
}

void k156Mix(const struct KonamiPicture* p, const uint32_t* colors) {
	struct K054338Mix const mix = k054338Mix(&k156.mixer, 1);
	struct K054338Shadow shadows[1 + SHADOWS] = { { .around = false } };
	uint32_t const behind = k054338Behind(&k156.mixer);
	for (unsigned i = 1; i <= SHADOWS; i++) {
		shadows[i] = k054338Shadow(&k156.mixer, i);
	}
	for (int y = p->from; y < p->to; y++) {
		size_t const first = (size_t) y * (size_t) p->width;
		uint32_t* const to = arcPicture + first;
		for (int x = 0; x < p->width; x++) {
			if (!(x & 7) && x + 8 <= p->width) {               // mostly nothing is mixed, and no shadow falls
				const uint16_t* const eight = p->dots + first + (size_t) x;
				Dots const more = dotsLoad(eight) & (uint16_t) ~NUMBER;
				uint64_t some[2];
				memcpy(some, &more, sizeof(some));
				if (!(some[0] | some[1])) {
					for (unsigned i = 0; i < 8; i++) {
						to[(unsigned) x + i] = eight[i] == K156_BEHIND ? behind : colors[eight[i]];
					}
					x += 7;
					continue;
				}
				if (p->beneath && !arcMameLike && eightMix(mix, colors, behind, eight, p->beneath + first + (size_t) x, to + x)) {
					x += 7;
					continue;
				}
			}
			unsigned const dot = p->dots[first + (size_t) x], shadow = dot >> KONAMI_SHADES;
			uint32_t color = (dot & NUMBER) == K156_BEHIND ? behind : colors[dot & NUMBER];
			if (dot & KONAMI_MIXED) {
				unsigned const under = p->beneath[first + (size_t) x], fell = under >> KONAMI_SHADES;
				uint32_t back = (under & NUMBER) == K156_BEHIND ? behind : colors[under & NUMBER];
				back = fell ? k054338Shade(&shadows[fell], back, arcMameLike) : back;
				color = (arcMameLike ? k054338MixedMame : k054338Mixed)(mix, color, back);
			}
			to[x] = shadow ? k054338Shade(&shadows[shadow], color, arcMameLike) : color;
		}
	}
}
