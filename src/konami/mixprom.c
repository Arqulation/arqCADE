/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "mixprom.h"

#include "../board.h"
#include "../simd.h"

enum { ROM = 0x100, WHO = 3, UNDIMMED = 4, SOLID = 32, SHADOW = KONAMI_DARK / MIX_COLORS };

bool konamiMixerLoad(struct KonamiMixer* m, const struct KonamiMixWiring* w, const struct KonamiPicture* p) {
	const struct ArcMemory* const proms = arcMemory("proms");
	const struct ArcMemory* const rom = proms ? proms : arcMemory("priority");  // (blockhl's)
	unsigned lines = w->shadow | w->turned;
	for (unsigned i = 0; i < MIX_PARTS; i++) {
		lines |= w->solid[i];
		m->dots[i] = w->dots[i];
		for (unsigned n = 0; n < 64; n++) {
			unsigned holds = (n & SOLID ? w->solid[i] : 0u) | (n & SHADOW ? w->shadow : 0u);
			for (unsigned bit = 0; bit < MIX_BITS; bit++) {
				holds |= n >> bit & 1 ? w->bits[i][bit] : 0u;
				lines |= w->bits[i][bit];
			}
			m->lines[i][n] = (uint16_t) holds;
		}
	}
	unsigned const size = lines >= ROM ? 2 * ROM : ROM;
	if (!rom || rom->size < w->at + size) {
		return false;
	}
	for (unsigned i = 0; i < MIX_PARTS; i++) {
		if (!konamiPictureLoad(&m->part[i], p->left, p->top, p->width, p->height)) {
			return false;
		}
	}
	m->rom = rom->data + w->at, m->turned = w->turned;
	return true;
}

void konamiMixerFree(struct KonamiMixer* m) {
	for (unsigned i = 0; i < MIX_PARTS; i++) {
		konamiPictureFree(&m->part[i]);
	}
	m->rom = NULL;
}

static void mixed(struct KonamiPicture* p, const struct KonamiMixer* m, unsigned lines, size_t at, size_t end) {
	for (; at < end; at++) {
		unsigned address = 0;
		for (unsigned i = 0; i < MIX_PARTS; i++) {
			unsigned const dot = m->part[i].dots[at];
			address |= m->lines[i][dot / MIX_COLORS | (dot & m->dots[i] ? SOLID : 0)];
		}
		unsigned const says = m->rom[(address ^ m->turned) | lines];
		p->dots[at] = (uint16_t) ((m->part[says & WHO].dots[at] & (MIX_COLORS - 1)) | (says & UNDIMMED ? 0 : KONAMI_DARK));
	}
}

void konamiMix(struct KonamiPicture* p, const struct KonamiMixer* m, unsigned lines) {
	size_t const end = (size_t) p->width * (size_t) p->to;
	size_t at = (size_t) p->width * (size_t) p->from;
	for (; at + 8 <= end; at += 8) {
		Dots dots[MIX_PARTS], apart = { 0 };
		unsigned address = 0;
		for (unsigned i = 0; i < MIX_PARTS; i++) {
			dots[i] = dotsLoad(m->part[i].dots + at);
			Dots const which = dots[i] / MIX_COLORS | ((Dots) ((dots[i] & m->dots[i]) != 0) & SOLID);
			apart |= which ^ which[0];
			address |= m->lines[i][which[0]];
		}
		uint64_t half[2];
		memcpy(half, &apart, sizeof(half));
		if (half[0] | half[1]) {
			mixed(p, m, lines, at, at + 8);
			continue;
		}
		unsigned const says = m->rom[(address ^ m->turned) | lines];  // the PROM is asked the same for all eight
		dotsStore(p->dots + at, (dots[says & WHO] & (MIX_COLORS - 1)) | (uint16_t) (says & UNDIMMED ? 0 : KONAMI_DARK));
	}
	mixed(p, m, lines, at, end);
}
