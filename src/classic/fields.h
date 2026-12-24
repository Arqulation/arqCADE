/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef ARQCADE_FIELDS_H
#define ARQCADE_FIELDS_H

#include "../sets.h"

// Whether the set's cabinet has a port of this name; adds to `asked`, unless that is NULL, those of its lines that the board itself has to answer
bool fieldsAsked(const char* tag, uint8_t* asked);

#endif
