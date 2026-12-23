/* Copyright (c) Nicola Salmoria, David Widel, David Haywood (MAME)
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause */

// NEC's MC-8123: a Z80 whose program is encrypted by a key of 8 KiB in it, one way for opcodes and another for data

#ifndef ARQCADE_MC8123_H
#define ARQCADE_MC8123_H

#include <stdint.h>

void mc8123Decrypt(const uint8_t* key, uint8_t* rom, uint8_t* opcodes, uint32_t length);

#endif
