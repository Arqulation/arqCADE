/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Puts a ROM in order whose address lines are crossed. lines: which of the address's lines each of the ROM's lowest ones is on, the lowest first; those
// above count are where they belong.
bool romUncross(uint8_t* data, size_t size, const uint8_t* lines, unsigned count);
