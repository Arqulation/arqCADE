/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k053246_k053247_k055673.cpp and .h (BSD-3-Clause). */

// Konami's 055673, which follows the 053247 beside a 053246: the same sprites (k053247.h), whose ROMs lie otherwise and can have five bits a dot,
// the fifth in ROMs of its own. The processor reads them through a window that is always open.

#ifndef ARQCADE_K055673_H
#define ARQCADE_K055673_H

#include "k053247.h"

bool k055673Load(struct K053247Wiring* w, const char* tag, bool fives);
uint16_t k055673Rom(const struct K053247* k, const struct K053247Wiring* w, bool fives, unsigned n);  // the word `n` of 8

#endif
