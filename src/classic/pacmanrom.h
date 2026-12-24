/* Copyright (c) Nicola Salmoria, Stephane Humbert, smf, Mike Balfour, David Widel
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later */

// How the boards after Namco's maze game of 1980 scramble their ROMs

#ifndef ARQCADE_PACMANROM_H
#define ARQCADE_PACMANROM_H

#include <stdbool.h>
#include <stdint.h>

enum { PACMAN_DECODED = 0x10000 };
// Puts the loaded set's ROMs in order. `decoded` gets what a processor sees beside its ROM: opcodes that are scrambled apart from data, at their
// own addresses; or the whole space of 64 KiB with a second program; or the same 16 KiB four times, each decoded in its own way.
void pacmanRoms(const char* machine, const char* init, uint8_t* decoded);

#endif
