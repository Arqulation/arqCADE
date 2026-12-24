/* Copyright (c) Bryan McPhail, Manuel Abadia, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/thunderx.cpp, aliens.cpp, ajax.cpp, parodius.cpp and rollerg.cpp (BSD-3-Clause). */

// What Konami's boards of 1987 to 1992 with an 8-bit processor have in common: that processor, the 052109's tiles, the sprites of the 051960, the
// 053245 or the 053247, and a sound side of their own. What else a board has, and what is where, is in its row of a table of machines.
//
// Everything on the picture's side comes from one crystal of 24 MHz: dots of 6 MHz, 384 to a line and 264 lines, of which 224 or 240 are seen,
// and a processor of 3 MHz. Times are in dots.

#ifndef ARQCADE_KONAMI_K8_H
#define ARQCADE_KONAMI_K8_H

#include "k051316.h"
#include "k051733.h"
#include "k051960.h"
#include "k052109.h"
#include "k053245.h"
#include "k053247.h"
#include "k053251.h"
#include "k053252.h"
#include "k054000.h"
#include "konamisound.h"
#include "mixprom.h"
#include "../adc0804.h"
#include "../cpukonami.h"

enum { K8_DOT_HERTZ = 6000000, K8_HERTZ = 3000000, K8_LINE = 384, K8_LINES = 264, K8_RAM = 0x4000, K8_COLORS = 0x1000 };
enum K8Port {
	K8_P1, K8_P2, K8_P3, K8_P4, K8_SYSTEM, K8_DSW1, K8_DSW2, K8_DSW3, K8_IN0, K8_IN1, K8_IN2, K8_IN3, K8_IN4, K8_COIN, K8_TEST, K8_SERVICE, K8_EEPROM, K8_PORTS,
};

struct K8 {                          // the state
	struct Arc6809 cpu, second;      // (the second of the one board that has it)
	struct ArcClock clock, secondClock;
	struct K052109 tiles;
	struct K051960 sprites;
	struct K053245 zoomed;
	struct K053247 packed;
	struct K053251 order;
	struct K051316 turned[2];
	struct K051733 maths;
	struct K054000 boxes;
	struct K053252 timing;
	uint8_t ram[K8_RAM], colors[K8_COLORS];
	uint8_t shared[0x2000];          // what the two processors have in common, or other memory of the board
	uint8_t bank;                    // the first processor's own pins, or the board's register for them
	uint8_t secondBank;
	uint8_t video, test, more[4];    // the board's registers
	struct Adc0804 converter;
	uint8_t nmiLines;                // which of the chips hold the NMI line now
	uint8_t late;                    // the first blank of all is one that nobody is told of (as MAME starts)
	uint16_t quiet;                  // frames since the watchdog was last reset; 0 until it is for the first time
	uint8_t waits;                   // something of the board's is done at `due`, in the first processor's cycles
	uint8_t spare[3];
	int64_t due;
};
extern struct K8 k8;

// Where the chips' interrupt lines go
enum K8Wires { K8_TILES_IRQ = 1, K8_TILES_NMI = 2, K8_SPRITES_IRQ = 4, K8_SPRITES_NMI = 8, K8_TILES_IRQ_SECOND = 16 };
// The sources of an interrupt, as bits of the processors' irq and firq
enum K8Sources { K8_BY_TILES = 1, K8_BY_SPRITES = 2, K8_BY_BOARD = 4 };

struct K8Machine {
	const char* name;                // MAME's
	bool own;                        // Konami's own processor, and not a 6809
	bool after;                      // what is shown is what the memories hold at the blank's end: the program changes them in the blank
	uint8_t wires;
	uint16_t left, width;            // what is seen of a line
	uint16_t first, seen;            // and which lines; 0 for the usual 224 from the 16th on
	uint16_t total;                  // of how many; 0 for the usual 264
	uint16_t colors;
	const uint8_t* words;            // where they are, if not in k8.colors
	float dark;                      // how much a shadow leaves of a color; 0 where nobody has looked
	void (*shade)(uint32_t* colors, uint32_t* dark, uint32_t* bright);  // for boards that change that as they run
	uint8_t planes;                  // of the 051960's ROMs: enum K051960Planes
	bool far, lights;                // struct K051960Wiring's
	int8_t zoomRight, zoomDown;      // struct K051316Wiring's
	const char* tilesRom;            // the chips' ROMs, NULL for a board without them
	const char* spritesRom;
	const char* zoomedRom;           // the 053245's,
	const struct ArcLayout* zoomedLayout;  // with its dots in another order than the usual one
	const char* packedRom;           // the 053247's
	const char* zoomRom[2];
	uint8_t zoomBits[2], zoomHalves[2];
	void (*tile)(unsigned layer, unsigned bank, struct K052109Cell* c);
	void (*sprite)(struct K051960Cell* c);
	void (*zoom[2])(struct K051316Cell* c);
	void (*zoomed)(struct K05324Cell* c);
	void (*packed)(struct K053247Cell* c);
	int8_t spritesRight, spritesUp;  // how far the board's timing moves the sprites of these two
	bool (*load)(void);              // what else there is to do then
	void (*reset)(void);             // the board's registers
	void (*map)(void);               // the processors' memory, whenever a bank may have changed
	uint8_t (*read)(uint16_t address);
	void (*write)(uint16_t address, uint8_t data);
	void (*lines)(uint8_t data);     // its own processor's pins
	uint8_t (*secondRead)(uint16_t address);
	void (*secondWrite)(uint16_t address, uint8_t data);
	void (*line)(unsigned line);     // a line begins
	void (*done)(void);              // what k8Due asked for
	void (*show)(struct KonamiPicture* p);
	const struct KonamiMixWiring* mixer;             // for boards with a PROM that mixes, and what they show by it: MAME, and so our MAME-like mode,
	void (*mixed)(struct KonamiPicture* p);          // has rules of its own instead
	const struct KonamiSoundKind* sound;
	struct KonamiSoundRoms roms;
	uint16_t ramAt;                  // where the program has its RAM
};
enum { K8_FIRST = 16, K8_SEEN = 224 };

extern struct K8Hw {                 // what loading makes
	const struct K8Machine* machine;
	const uint8_t* program;
	uint32_t programSize;
	const uint8_t* secondProgram;
	uint32_t secondSize;
	struct ArcKonamiBus bus;
	struct Arc6809Bus secondBus;
	struct K052109Wiring tiles;
	struct K051960Wiring sprites;
	struct K053245Wiring zoomed;
	struct K053247Wiring packed;
	struct K051316Wiring turned[2];
	struct KonamiPicture picture;
	struct KonamiMixer mixer;
	const uint32_t* port[K8_PORTS];
	unsigned first, blank;           // the first line that is seen, and the first that isn't again
	unsigned lines;
} k8Hw;

bool k8Load(const struct K8Machine* machines, unsigned count, char* problem, size_t size);
void k8Unload(void);
void k8Power(void);
void k8Frame(void);
void k8Mode(void);

// --- For the machines ---

static inline uint8_t k8Port(enum K8Port which) {
	return (uint8_t) *k8Hw.port[which];
}
static inline void k8Map(unsigned start, unsigned end, const uint8_t* read, uint8_t* write) {
	arc6809Map(&k8Hw.bus.memory, start, end, read, write);
}
const uint8_t* k8Rom(uint32_t at, uint32_t size);  // a piece of the first program, or NULL if it isn't that large
uint64_t k8Now(void);                              // the first processor's time
static inline bool k8Mixing(void) {
	return k8Hw.mixer.rom && !arcMameLike;  // the PROM is what mixes now
}
void k8Mix(struct KonamiPicture* p, unsigned lines);  // for `mixed`: all four pictures, and the lines of the PROM that the board holds
void k8ShadeRed(uint32_t* colors, uint32_t* dark, uint32_t* bright);  // for `shade`: a shadow takes from the red alone there
uint8_t k8ChipsRead(unsigned n);                   // the window of 16 KB with the 052109 and the 051960 in it
void k8ChipsWrite(unsigned n, uint8_t data);
void k8Latch(uint8_t data);                        // the sound side's byte
void k8LatchSecond(uint8_t data);                  // or its second
void k8LatchAsk(uint8_t data);                     // the same, and it is told
void k8SoundAsk(void);                             // it is told
void k8Watchdog(void);                             // is reset
unsigned k8Line(void);                             // where the beam is
void k8Due(unsigned cycles);                       // the machine's done() is to be called so much later
void k8DueDots(unsigned dots);                     // the same, from line(): so many dots after the line's beginning
void k8DueAfter(unsigned dots);                    // from done(): once more, so many dots after the time it was asked for
void k8SecondTo(uint64_t now);                     // brings the second processor up to now

#endif
