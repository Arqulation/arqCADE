/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "fields.h"

#include <string.h>

bool fieldsAsked(const char* tag, uint8_t* asked) {
	const struct ArcInputList* const list = &arcInputs[arcGame.set->inputs];
	for (unsigned i = 0; i < list->count; i++) {
		const struct ArcPort* const p = &arcPorts[list->first + i];
		if (!strcmp(arcStrings[p->tag], tag)) {
			for (unsigned f = 0; asked && f < p->count; f++) {
				const struct ArcField* const field = &arcFields[p->first + f];
				*asked |= field->kind == ARC_FIELD_DEVICE ? (uint8_t) field->mask : 0;
			}
			return true;
		}
	}
	return false;
}
