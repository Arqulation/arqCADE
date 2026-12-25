/* Copyright (c) Bryan McPhail, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seibu/sei80bu.cpp (BSD-3-Clause). */

// Seibu's SEI80BU, which stands between a Z80 and a ROM whose bytes are encrypted by their addresses, opcodes and data each their own way.

#ifndef ARQCADE_IREM_SEI80BU_H
#define ARQCADE_IREM_SEI80BU_H

#include <stdint.h>

void sei80buDecrypt(const uint8_t* from, uint32_t size, uint8_t* data, uint8_t* opcodes);  // (data may be from itself)

#endif
