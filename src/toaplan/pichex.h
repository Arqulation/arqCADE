/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// A PIC's program where it was read out as Intel's lines of text: a colon, the number of bytes, two of address, the kind of the line (0: data) and the bytes, each
// in two digits; a word has its low byte first. The word at FFF is the fuses.

#ifndef ARQCADE_PICHEX_H
#define ARQCADE_PICHEX_H

#include "../board.h"

enum { PIC_FUSES = 0xFFF, PIC_WATCHDOG = 4 };

static inline int picDigits(const uint8_t* text, unsigned count) {
	int value = 0;
	for (unsigned i = 0; i < count; i++) {
		int const c = text[i] | 0x20, digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
		if (digit < 0) {
			return -1;
		}
		value = value << 4 | digit;
	}
	return value;
}

// Gives the fuses, 0 where the text has none
static inline uint16_t picHexRead(const struct ArcMemory* text, uint16_t* program, unsigned words) {
	uint16_t fuses = 0;
	for (size_t at = 0; at + 9 < text->size; at++) {
		const uint8_t* const line = text->data + at;
		int const bytes = line[0] == ':' ? picDigits(line + 1, 2) : -1, address = picDigits(line + 3, 4);
		if (bytes < 0 || address < 0 || picDigits(line + 7, 2) || at + 9 + 2 * (size_t) bytes > text->size) {
			continue;
		}
		for (int i = 0; i + 1 < bytes; i += 2) {
			int const low = picDigits(line + 9 + 2 * i, 2), high = picDigits(line + 11 + 2 * i, 2);
			unsigned const word = (unsigned) (address + i) / 2;
			if (low >= 0 && high >= 0 && word < words) {
				program[word] = (uint16_t) (high << 8 | low);
			} else if (low >= 0 && high >= 0 && word == PIC_FUSES) {
				fuses = (uint16_t) (high << 8 | low);
			}
		}
	}
	return fuses;
}

#endif
