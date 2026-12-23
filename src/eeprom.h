/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The 93C46, a serial EEPROM of 1024 bits, as 128 bytes or 64 words by its ORG pin. After the makers' data
// sheets (Microchip's 93C46, DS21749): with CS high, a start bit, two bits of opcode and the address come in
// on DI at CLK's rising edges, and what is read goes out on DO at the same edges after a zero. CS goes low between two
// instructions. A write keeps the chip busy for a while: it takes no instruction then, and DO is low once it is selected
// again. The sheets give the longest times; those here are MAME's (devices/machine/eeprom.cpp), which lie below them.

#ifndef ARQCADE_EEPROM_H
#define ARQCADE_EEPROM_H

#include <stdbool.h>
#include <stdint.h>

struct Eeprom {
	uint32_t in;          // the bits taken since the start bit
	uint32_t out;         // the bits still to go out, the next one the highest of outBits
	int32_t busy;         // until when it writes, in microseconds from the frame's start
	uint16_t address;
	uint8_t bits, outBits;
	uint8_t selected, clock, started, reading;
	uint8_t writable, line, wide;
	uint8_t over;         // an instruction is, and CS hasn't gone low since
	uint8_t data[128];    // words are kept high byte first
};

void eepromPower(struct Eeprom* e, bool wide);  // the data stays
// now: microseconds from the frame's start
void eepromSet(struct Eeprom* e, bool select, bool clock, bool in, int32_t now);
static inline bool eepromOut(const struct Eeprom* e, int32_t now) {
	return e->line && (!e->selected || e->started || e->reading || e->over || now >= e->busy);
}
void eepromFrame(struct Eeprom* e, int32_t length);
void eepromLoaded(struct Eeprom* e);

#endif
