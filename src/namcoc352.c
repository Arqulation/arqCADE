// Copyright (c) 2026 Magnominus
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "namcoc352.h"

static inline void sampleOut(struct ArcC352Out* to, int16_t frontLeft, int16_t frontRight, int16_t rearLeft, int16_t rearRight) {
	arcStreamAdd(to->front, frontLeft, frontRight);
	if (to->rear) {
		arcStreamAdd(to->rear, rearLeft, rearRight);
	}
}

#define C352_NAME(x) arcC352##x
#define C352_TO struct ArcC352Out
#define C352_OUT sampleOut
#include "c352.inc"
