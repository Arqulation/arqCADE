/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "crossed.h"

#include <stdlib.h>
#include <string.h>

bool romUncross(uint8_t* data, size_t size, const uint8_t* lines, unsigned count) {
	uint8_t* const copy = size >> count << count == size ? malloc(size) : NULL;
	if (!copy) {
		return false;
	}
	memcpy(copy, data, size);
	for (size_t i = 0; i < size; i++) {
		size_t from = i >> count << count;
		for (unsigned k = 0; k < count; k++) {
			from |= (i >> lines[k] & 1) << k;
		}
		data[i] = copy[from];
	}
	free(copy);
	return true;
}
