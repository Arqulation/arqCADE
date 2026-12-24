/* Copyright (c) Nicola Salmoria, Manuel Abadia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/tmnt.cpp, tmnt2.cpp, gradius3.cpp, xmen.cpp and ultraman.cpp (BSD-3-Clause). */

// What Konami's boards of 1989 to 1994 with a 68000 have in common: the 052109's tiles, the sprites of the 051960, the 053245 or the 053247, and
// a sound side of their own. What else a board has, and what is where, is in its row of a table of machines, most of it in a table of places.
// (The later ones have other tiles: k156.h.)
//
// Times are in dots. On most boards everything on the picture's side comes from one crystal of 24 MHz: dots of 6 MHz, 384 to a line and 264 lines,
// of which 224 are seen.

#ifndef ARQCADE_KONAMI_K16_H
#define ARQCADE_KONAMI_K16_H

#include "k051316.h"
#include "k051960.h"
#include "k052109.h"
#include "k053245.h"
#include "k053247.h"
#include "k053251.h"
#include "k053936.h"
#include "k054000.h"
#include "konamisound.h"
#include "../adc0804.h"
#include "../eeprom.h"

enum { K16_DOT_HERTZ = 6000000, K16_LINE = 384, K16_LINES = 264, K16_BLANK = 240, K16_FIRST = 16, K16_SEEN = 224 };
enum { K16_RAM = 0x10000, K16_COLORS = 0x2000, K16_REGISTERS = 8, K16_ZOOMS = 3, K16_MEMORIES = 8 };
enum K16Port {
	K16_P1, K16_P2, K16_P3, K16_P4, K16_P1_P2, K16_P3_P4, K16_P1_P3, K16_P2_P4, K16_P5_P6, K16_P1_COINS, K16_P2_EEPROM, K16_COINS, K16_SYSTEM, K16_EEPROM,
	K16_DSW1, K16_DSW2, K16_DSW3, K16_DSW1_DSW2, K16_COINS_DSW3, K16_IN0, K16_IN1, K16_START, K16_SYSTEM_DSW1, K16_DSW, K16_INPUTS,
	K16_IN0_P1,
	K16_PORTS,
};
struct K16Time {                     // a board's picture
	uint32_t hertz;                  // dots in a second
	uint16_t line, lines;            // the dots of a line, and the lines of a picture, seen or not
	uint16_t blank, first, seen;     // the first line that isn't seen any more, the first that is again, and how many are
};

struct K16 {                         // the state
	struct Arc68k cpu, second;       // (the second of the one board that has it)
	struct ArcClock clock, secondClock;
	struct K052109 tiles;
	struct K051960 sprites;
	struct K053245 zoomed;
	struct K053247 packed;
	struct K053251 order;
	struct K053936 turned;
	struct K051316 zoom[K16_ZOOMS];
	struct K054000 boxes;
	struct Adc0804 converter;
	uint16_t ram[K16_RAM / 2];       // memories in the host's words, as the processors' all are
	uint16_t list[K053245_RAM * 8 / 2];  // what is around the 053245's list, and a copy of that
	uint16_t colors[K16_COLORS];
	uint16_t shown[K053247_SPRITES * K053247_WORDS];  // the 053247's list as it was when the picture began
	uint16_t registers[K16_REGISTERS];  // the board's
	uint8_t held[2], once[2];        // the levels of the interrupts that each processor is asked for: those that stay, and those that go once taken
	uint8_t late;                    // the first blank of all is one that nobody is told of (as MAME starts)
	uint8_t asks;                    // the last state of the line that tells the sound processor
	uint16_t quiet;                  // frames since the watchdog was last reset; 0 until it is for the first time
	uint8_t begins;                  // the second processor has been let go
	uint8_t timed;                   // the program has given the 053252 its numbers, by which MAME's picture goes from then on
	uint8_t spare[2];
	uint32_t event;                  // when in the frame the machine's `event` is to come, 0 for never
};
extern struct K16 k16;
extern struct Eeprom k16Eeprom;      // its contents aren't part of a state

// What is at a place of a processor's
enum K16What {
	K16_END,
	// Memories that it has at hand; `from` is where in them that begins
	K16_ROM,                         // its program
	K16_WORK,                        // K16.ram
	K16_LIST,                        // K16.list, to read
	K16_MEMORY, K16_MEMORY_READ,     // the machine's own, `n` which; one only to read has another place at its address for what is written
	K16_PACKED,                      // the 053247's list
	K16_SCREEN,                      // the colors, a word each
	// The rest, by its bytes or, where nothing is said, by words
	K16_PORT,                        // `n` which
	K16_DOG,
	K16_SCREEN_BYTES,                // the colors, the upper half of each first
	K16_TILES,                       // the 052109: its upper 8 KB on a word's lower half, the lower 8 KB on the upper half (by words)
	K16_TILES_FAR,                   // the same without the address line A12 (by words)
	K16_TILES_BYTES,                 // all of it on one half
	K16_SPRITES, K16_SPRITES_SET,    // the 051960's list and the 051937's registers
	K16_ZOOMED,                      // the 053245's list, scattered over eight times its size (by words),
	K16_ZOOMED_LIST,                 // or as it is (by words)
	K16_ZOOMED_SET,                  // the 053244's registers
	K16_ZOOMED_SET_FAR,              // the same without the address line A1
	K16_ORDER,                       // the 053251
	K16_PACKED_SET, K16_PACKED_ROM,  // the 053246's registers, and what is read there
	K16_TURNED, K16_TURNED_LINES,    // the 053936's registers and lines (by words)
	K16_ZOOM, K16_ZOOM_SET,          // the 051316s: `n` which
	K16_BOXES,                       // the 054000
	K16_OPM,                         // the YM2151 of a board without a sound processor,
	K16_YMZ,                         // or its YMZ280B
	K16_KDSC,                        // the 053260's two bytes
	K16_BOTH,                        // the 054321
	K16_LATCH,                       // the sound processor's byte
	K16_ASK,                         // and its interrupt (any access)
	K16_SOUND_NMI,
	K16_OKI,                         // the MSM6295 of a board without a sound processor
	K16_OWN,                         // the machine's functions: `n` (by words)
};
enum K16Half { K16_WORDS, K16_LOW, K16_HIGH, K16_EACH };  // how a chip's bytes lie: on one half of the words, or on both
struct K16Spot {                     // sorted by address, up to one with K16_END; a port before what is written at its address
	uint32_t first, last;
	uint8_t what, half, n;
	uint32_t from;
};

struct K16Machine {
	const char* name;                // MAME's
	uint32_t hertz;                  // the 68000's
	const struct K16Time* time;      // NULL for the usual,
	const struct K16Time* mameTime;  // and what MAME has instead until k16Timed, in dots so small that the usual ones are a whole number of them
	uint16_t mameShows;              // the microseconds after the blank's start at which it draws the picture, for a board whose program changes it until then
	uint16_t left, width;            // what is seen of a line
	uint8_t behind;                  // how far the count of the maps' and sprites' chips is behind the lines that `time` has, for a board where MAME sees no difference
	uint16_t colors;
	bool rgb;                        // a color's highest bits are the red part, not the blue one
	bool wide;                       // a color is two words, a byte for each part, whose first is empty
	float dark;                      // how much a shadow leaves of a color; 0 where nobody has looked
	void (*shade)(uint32_t* colors, uint32_t* dark, uint32_t* bright);  // for boards that change that as they run
	uint8_t tilesLevel;              // the interrupt that the 052109 makes
	uint8_t soundLevel;              // and the YM2151 or the YMZ280B, on a board without a sound processor
	uint8_t planes;                  // of the 051960's ROMs: enum K051960Planes
	bool parts;                      // MAME draws the picture in parts, as the 052109 is written
	bool firstIgnored;               // the 053245's sprites with the place 0 aren't seen
	bool ownList;                    // the machine makes K16.shown, the list that the 053247 draws, itself
	bool saves;                      // it has an ER5911
	const char* tilesRom;            // the chips' ROMs, NULL for a board without them. (The 052109's tiles can be in a RAM, too.)
	const char* spritesRom;
	const char* zoomedRom;           // the 053245's,
	const struct ArcLayout* zoomedLayout;  // and where its dots are, if elsewhere than usual (MAME doesn't know of such a board's)
	const char* packedRom;           // the 053247's
	const char* zoomRom[K16_ZOOMS];
	void (*tile)(unsigned layer, unsigned bank, struct K052109Cell* c);
	void (*sprite)(struct K051960Cell* c);
	void (*zoomed)(struct K05324Cell* c);
	void (*packed)(struct K053247Cell* c);
	void (*zoom[K16_ZOOMS])(struct K051316Cell* c);
	int8_t spritesRight, spritesUp;  // how far the board's timing moves the sprites of the 053245 or the 053247,
	int8_t zoomRight, zoomDown;      // and the 051316s
	const struct K16Spot* spots;
	const struct K16Spot* secondSpots;
	bool (*load)(void);              // what else there is to do then
	void (*power)(void);             // the machine's own memories
	void (*reset)(void);             // the board's registers
	uint16_t (*port)(unsigned n, uint16_t value);  // for ports with lines of the board's own in them
	uint16_t (*read)(unsigned n, unsigned at, uint16_t mask);  // K16_OWN's: at the word `at` from the place's first
	void (*write)(unsigned n, unsigned at, uint16_t data, uint16_t mask);
	void (*line)(unsigned line);     // a line begins
	void (*event)(void);
	void (*show)(struct KonamiPicture* p);
	void (*mix)(const struct KonamiPicture* p, const uint32_t* colors);  // for boards that do more than look the colors up: from there into arcPicture
	void (*loaded)(void);            // a state is
	const struct KonamiSoundKind* sound;
	struct KonamiSoundRoms roms;
	uint32_t workAt, workSize;       // where the program has its RAM
};

extern struct K16Hw {                // what loading makes
	const struct K16Machine* machine;
	struct K16Time time;
	const uint8_t* program;          // of both processors, in the host's words
	uint32_t programSize;
	const uint8_t* secondProgram;
	uint32_t secondSize;
	struct Arc68kBus bus[2];
	uint8_t places[2][ARC_68K_PAGES];  // for each page: 1 + the first spot in it, 0 for none
	struct K16Memory {
		void* data;
		uint32_t size;
	} memory[K16_MEMORIES];
	struct K052109Wiring tiles;
	struct K051960Wiring sprites;
	struct K053245Wiring zoomed;
	struct K053247Wiring packed;
	struct K051316Wiring zoom[K16_ZOOMS];
	struct KonamiPicture picture;
	const uint32_t* port[K16_PORTS];
} k16Hw;

bool k16Load(const struct K16Machine* machines, unsigned count, char* problem, size_t size);
void k16Unload(void);
void k16Power(void);
void k16Frame(void);
void k16Mode(void);

// --- For the machines ---

uint64_t k16Now(void);                         // the time of the processor that runs
void k16Hold(unsigned which, unsigned level, bool on);   // a processor's interrupt, for as long as its line is held
void k16Ask(unsigned which, unsigned level);   // or until it is taken
void k16SecondHold(bool on);                   // the second processor is held in reset, or let go
void k16Change(void);                          // something that is seen is about to change: what the beam has passed is drawn first
void k16SoundAsk(void);
void k16SoundAskOn(bool line, bool wanted);    // its interrupt comes when a line goes to `wanted`
void k16SoundTo(void);                         // brings the sound side up to the present
void k16TilesRead(bool on);                    // the 052109's pin RMRD
unsigned k16Line(void);                        // where the beam is
bool k16InBlank(void);
void k16ListWrite(unsigned at, uint16_t data, uint16_t mask);  // K16_LIST's and K16_ZOOMED's: the word `at` from its first
void k16SaveWrite(unsigned lines);             // the ER5911's: 1 its data, 2 its select line and 4 its clock
unsigned k16Save(void);                        // 1 for the bit it gives, and 2 if it is ready
void k16Watchdog(void);                        // is reset
void k16EventIn(unsigned microseconds);        // from the frame's start
void k16Timed(void);                           // the picture's timing chip has all its numbers now
uint16_t k16Read(uint32_t address);            // a word where the first processor has it, for chips that go there themselves
void k16Write(uint32_t address, uint16_t data);
static inline uint16_t k16Mixed(uint16_t old, uint16_t data, uint16_t mask) {
	return (uint16_t) ((old & ~mask) | (data & mask));
}

#endif
