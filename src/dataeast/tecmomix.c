/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tecmo/tecmo_mix.cpp (BSD-3-Clause). */

#include "tecmomix.h"

static uint32_t sum(uint32_t a, uint32_t b) {
	uint32_t out = 0;
	for (unsigned at = 0; at < 24; at += 8) {
		uint32_t const both = (a >> at & 0xFF) + (b >> at & 0xFF);
		out |= (both > 0xFF ? 0xFF : both) << at;
	}
	return out;
}

uint32_t tecmoMixDot(const struct TecmoMix* m, const uint32_t* hues, uint16_t rear, uint16_t front, uint16_t text, uint16_t sprite) {
	enum { ALL = 3, OVER_FRONT = 2, OVER_REAR = 1 };
	bool const object = sprite & 15, thin = sprite >> m->blendAt & 1, thinFront = front & 0x100;
	bool const hasText = text & 15, hasFront = front & 15, hasRear = rear & 15;
	unsigned const level = (sprite >> m->priorityAt ^ (m->lowest ? ALL : 0)) & 3, own = (sprite & 15) | (sprite >> m->colorAt & 15) << 4;
	rear &= 0xFF, front &= 0xFF, text &= 0xFF;
	uint32_t const far = hues[hasRear ? rear + m->rearLit : m->floorLit];
	if (hasText && !(object && level == ALL)) {
		return hues[text + m->text];
	}
	if (object && (level >= OVER_FRONT || (!hasFront && (level || !hasRear)) || (level == OVER_REAR && thinFront))) {
		if (thin) {
			uint32_t const under = hasText ? hues[text + m->textLit] : hasFront && level >= OVER_FRONT ? hues[front + m->frontLit] : far;
			return sum(under, hues[own + m->spritesThin]);
		}
		return hasFront && level == OVER_REAR ? sum(hues[front + m->frontThin], hues[own + m->spritesLit]) : hues[own + m->sprites];
	}
	if (hasFront) {
		return thinFront ? sum(hues[front + m->frontThin], far) : hues[front + m->front];
	}
	return hues[hasRear ? rear + m->rear : m->floor];
}
