/* Copyright (c) Raphael Nabet
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/machine/nandflash.cpp (BSD-3-Clause). */

// Samsung's K9F1G08U0M: a NAND flash memory of 65,536 pages, each of 2,048 bytes and 64 more, that comes in and goes out through one port of eight bits.

#ifndef ARQCADE_K9F1G08_H
#define ARQCADE_K9F1G08_H

#include <stdbool.h>
#include <stdint.h>

enum { K9F1G08_PAGE = 2048 + 64, K9F1G08_PAGES = 65536 };
struct K9f1g08 {                  // part of a board's state
	uint32_t page;
	uint16_t column;
	uint8_t mode, cycle;          // what the last command was, and how many bytes of its address have come
};

void k9f1g08Power(struct K9f1g08* f);
void k9f1g08Command(struct K9f1g08* f, uint8_t data);
void k9f1g08Address(struct K9f1g08* f, uint8_t data);
uint8_t k9f1g08Read(struct K9f1g08* f, const uint8_t* flash, uint32_t size);
void k9f1g08Loaded(struct K9f1g08* f);

#endif
