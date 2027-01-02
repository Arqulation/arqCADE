/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The 93C46, a serial EEPROM of 1024 bits, as 128 bytes or 64 words by its ORG pin. After the makers' data
// sheets (Microchip's 93C46, DS21749): with CS high, a start bit, two bits of opcode and the address come in
// on DI at CLK's rising edges, and what is read goes out on DO at the same edges after a zero. CS goes low between two
// instructions. A write keeps the chip busy for a while: it takes no instruction then, and DO is low once it is selected
// again. The sheets give the longest times; those here are MAME's (devices/machine/eeprom.cpp), which lie below them.
//
// The ER5911 holds as much and works the same way, with three differences: two bits more before the address, no instruction to erase a single cell
// (that code writes, too), and a pin of its own that says whether it is busy, which DO doesn't.
//
// The 93C56 and 93C66 are 93C46s with two and four times as much, as bytes or as words, and two bits of address more, of which the 93C56 leaves the first alone:
// a struct Eeprom66, whose chip is what the functions take.

#ifndef ARQCADE_EEPROM_H
#define ARQCADE_EEPROM_H

#include <stdbool.h>
#include <stdint.h>

enum EepromKind { EEPROM_BYTES, EEPROM_WORDS, EEPROM_ER5911, EEPROM_56_BYTES, EEPROM_66_BYTES, EEPROM_66_WORDS, EEPROM_56_WORDS };  // the 93C46 as either, then the others

struct Eeprom {
	uint32_t in;          // the bits taken since the start bit
	uint32_t out;         // the bits still to go out, the next one the highest of outBits
	int32_t busy;         // until when it writes, in microseconds from the frame's start
	uint16_t address;
	uint8_t bits, outBits;
	uint8_t selected, clock, started, reading;
	uint8_t writable, line, kind;
	uint8_t over;         // an instruction is, and CS hasn't gone low since
	uint8_t data[128];    // words are kept high byte first
};
struct Eeprom66 {
	struct Eeprom chip;   // with the first quarter of the data, which goes on behind it
	uint8_t more[512 - 128];
};
enum { EEPROM56_SIZE = 256, EEPROM66_SIZE = 512 };

void eepromPower(struct Eeprom* e, enum EepromKind kind);  // the data stays
// now: microseconds from the frame's start
void eepromSet(struct Eeprom* e, bool select, bool clock, bool in, int32_t now);
static inline bool eepromOut(const struct Eeprom* e, int32_t now) {
	return e->line && (!e->selected || e->started || e->reading || e->over || e->kind == EEPROM_ER5911 || now >= e->busy);
}
static inline bool eepromReady(const struct Eeprom* e, int32_t now) {  // the ER5911's own pin for it
	return now >= e->busy;
}
void eepromFrame(struct Eeprom* e, int32_t length);
void eepromLoaded(struct Eeprom* e);

#endif
