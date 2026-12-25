/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later AND BSD-3-Clause */

// Atari's POKEY as arqATR has it (src/common/pokey.c), with what a board needs around it: a clock, switches on its eight inputs, and what the parts
// behind its output make of the four channels, which follows MAME's sound/pokey.cpp (Brad Oliver, Eric Smith, Juergen Buchmueller, BSD-3-Clause).

#ifndef ARQCADE_POKEY_H
#define ARQCADE_POKEY_H

#include "board.h"

// POKEY: four sound channels clocked from the 1.79 MHz machine cycle through dividers and
// polynomial counters, eight pot inputs, a keyboard scanner, timers with interrupts and the random
// number register. The 5200 has one; some 7800 cartridges carry one for sound.

struct Pokey {
	uint8_t audf[4], audc[4], audctl, skctl, irqen, irqst;
	// The polynomial counters' shift registers (the 17-bit one's as its place in its sequence)
	uint32_t poly17;
	uint16_t poly9;
	uint8_t poly5, poly4;
	// Cycles since init mode began (counting to 16)
	uint8_t shutOff;
	// The 64 kHz and 15 kHz dividers, and each channel's counter and output flip-flops
	uint8_t div64, div15;
	int32_t counter[4];
	// Cycles until each counter's borrow (0 none); AUDF as the reload sees it, and the cycles
	// until a write reaches it; STIMER's progress
	uint8_t borrow[4], audfNow[4], audfWait[4], resetWait, resetStage;
	// Cycles until two-tone mode restarts timers 1 and 2 (0 none)
	uint8_t twoTone;
	bool output[4], highpass[2];
	// The pots: the console gives each one's position as the scan line count it stops at (0-228)
	uint8_t pot[8], potCount[8], allpot;
	bool scanning;
	uint16_t scanCycles;
	// The keyboard: the console sets the code and whether a key is down (and shift, break)
	uint8_t kbcode;
	bool keyDown, shiftDown;
	uint8_t serin;
	// A byte arrived while the last one's interrupt was still waiting (SKSTAT bit 5, until SKRES)
	bool serOverrun;
	// Cycles until the serial output register empties, 0 when idle (the consoles)
	uint16_t serial;
	// The computers' serial output: SEROUT, whether a byte waits there, the shift register, the
	// bits left to shift (0 idle), the transmit clock's phase and cycles until its tick
	uint8_t serout, serShift, serCount, serTick;
	bool serValid, serPhase;
	// The serial output line's level (mark true)
	bool serLine;
	// Time a byte out at the baud rate channels 3 and 4 set (the computers' serial bus); otherwise
	// a short fixed time, which is what 5200 and 7800 games use the interrupt for
	bool serialBaud;
	// The channels' volumes just now, four bits each
	uint32_t level;
	// Cycles to come in which nothing but the generators, the dividers and the counters' counting
	// can change, and the cycles gone by since, whose stepping and counting is owed (the generators
	// jump, the dividers and counters add up)
	uint16_t quiet;
	uint16_t owedCycles;
	// Fast (the console sets it): channels nothing hears stand still
	bool fast;
	// The cycles after the quiet ones before a timer could raise an interrupt
	uint16_t irqLater;
};

static inline void pokeyQuietCycle(struct Pokey* p) {
	p->quiet--;
	p->owedCycles++;
}

void pokeyReset(struct Pokey* p);
// A POKEY from a save state, brought into range
void pokeyLoaded(struct Pokey* p);
void pokeyFullCycle(struct Pokey* p);
// One machine cycle
static inline void pokeyClock(struct Pokey* p) {
	if (p->quiet) {
		pokeyQuietCycle(p);
	} else {
		pokeyFullCycle(p);
	}
}
// Runs up to cycles of the quiet ones to come at once, returning how many
static inline int pokeyQuietCycles(struct Pokey* p, int cycles) {
	int n = cycles < p->quiet ? cycles : p->quiet;
	p->quiet = (uint16_t) (p->quiet - n);
	p->owedCycles = (uint16_t) (p->owedCycles + n);
	return n;
}
uint8_t pokeyRead(struct Pokey* p, uint16_t address);
void pokeyWrite(struct Pokey* p, uint16_t address, uint8_t value);
// A key going down (with its code) or up; a key press raises the keyboard interrupt
void pokeyKey(struct Pokey* p, bool down, uint8_t code);
void pokeyBreak(struct Pokey* p);
// A byte arriving on the serial input: SERIN holds it and the input interrupt is raised
void pokeySerialIn(struct Pokey* p, uint8_t byte);
// The cycles to come in which POKEY can't change the interrupt line by itself
static inline int pokeyIrqQuiet(const struct Pokey* p) {
	return p->quiet + p->irqLater;
}
static inline bool pokeyIrq(const struct Pokey* p) {
	return (uint8_t) ~p->irqst & p->irqen;
}

// --- On a board ---

enum { POKEY_SAMPLE = 28, POKEY_FULL = 8192 };  // cycles to a sample; what the board's gain counts from is a fourth of a full scale
enum PokeyOut { POKEY_LINEAR, POKEY_PULLED, POKEY_AMPLIFIED };  // as MAME's: nothing behind it, a resistor to 5 V and a capacitor, or an amplifier
struct PokeyWiring {
	uint8_t (*all)(void);            // the switches on its eight inputs, as ALLPOT hands them on; or NULL
	uint8_t (*pot)(unsigned n);      // how far one of them counts; or NULL
	enum PokeyOut out;
	int32_t loud[16];                // a channel with each volume: the resistor behind the output, times what the channel lets through, of 65536
	int32_t leak, more;              // how fast the capacitor follows in a cycle, of 2^30: by itself, and for each 65536 of the above
	int32_t volts;                   // of 5, of 65536
	bool coupled;                    // set by the board, after pokeyWire: behind a capacitor that keeps a constant level away (20 Hz)
};
struct PokeySound {                  // part of a board's state, one for each chip
	int64_t at;                      // how far it has run, in cycles from the frame's start
	int64_t sum;                     // of the sample it is in
	int32_t low;                     // what the capacitor holds
	uint32_t have;
	int32_t constant, spare;         // the level that the capacitor keeps away
};

// What is behind the output: ohms and farads (0: no capacitor), as MAME's set_output_ functions have them. Resets the chip's switches to none
void pokeyWire(struct PokeyWiring* w, enum PokeyOut out, double ohms, double farads, double volts, double hertz);
void pokeyPower(struct Pokey* p, struct PokeySound* s);
void pokeyTo(struct Pokey* p, struct PokeySound* s, const struct PokeyWiring* w, int64_t cycle, struct ArcStream* to);
// After pokeyTo. An interrupt that a write or the time brings: pokeyIrq; when at the earliest the time does: pokeyNext
uint8_t pokeyBoardRead(struct Pokey* p, const struct PokeyWiring* w, unsigned which);
void pokeyBoardWrite(struct Pokey* p, const struct PokeyWiring* w, unsigned which, uint8_t data);
static inline int64_t pokeyNext(const struct Pokey* p, const struct PokeySound* s) {
	return s->at + 1 + pokeyIrqQuiet(p);
}
void pokeyBoardFrame(struct PokeySound* s, int64_t cycles);
void pokeySlice(int64_t cycle);     // one of the machine's timers in MAME, which ends a time slice there (see pokey.c)
void pokeyBoardLoaded(struct Pokey* p, struct PokeySound* s);

#endif
