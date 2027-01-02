/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/atarigen.cpp, vindictr.cpp, klax.cpp, blstroid.cpp, xybots.cpp, toobin.cpp and eprom.cpp (BSD-3-Clause). */

// What Atari's 68000 boards of 1987 to 1992 have in common: one or two 68000s or 68010s, mostly a sound board (atarijsa.h), a map of tiles or two,
// a map of letters and motion objects (atarimo.h), and an EEPROM that has to be unlocked for every byte. Each kind of board is an AtariMachine.

#ifndef ARQCADE_ATARIGEN_H
#define ARQCADE_ATARIGEN_H

#include "atarijsa.h"
#include "atarimo.h"
#include "turns.h"
#include "../board.h"
#include "../slapstic.h"

enum { ATARI_MAINS = 2, ATARI_WORDS = 0x8000, ATARI_PALETTE = 0x1000, ATARI_KEPT = 0x1000, ATARI_COLORS = 0x4000, ATARI_SAMPLES = 801 };
enum { ATARI_STRIP = 64 };                    // lines that are drawn at once, unless something changes
#define ATARI_NEVER INT64_MAX

struct AtariPace {
	int64_t second;                           // the units of time that it has
	int32_t dot, main, sound;                 // and those that a dot of the picture has, a main processor's cycle, and a cycle of the sound board's
};
// The usual ones, of 14.318 MHz: with the dots at half of that or all of it. Beside MAME its whole numbers of hertz.
#define ATARI_PACE       { .second = 14318181ll * 4, .dot = 8, .main = 8, .sound = 32 }
#define ATARI_PACE_MAME  { .second = 7159090ll * 1789772, .dot = 1789772, .main = 1789772, .sound = 7159090 }

// A SLAPSTIC on the first processor's bus: one of the four banks of its ROM is seen all over its range, which a machine leaves unmapped
struct AtariGuard {
	struct SlapsticWiring w;
	const uint16_t* rom;
	uint32_t size;                            // of a bank, in bytes
};

struct AtariMachine {
	const char* name;                         // MAME's
	struct AtariPace pace, mame;
	double dots;                              // in a second
	uint16_t width, height, lineDots, lines;  // of the picture, and with what isn't seen
	bool isPair;                              // its picture is those of two monitors side by side
	bool isTen;                               // its processors are 68010s
	bool isTwenty;                            // the only main one is a 68EC020, whose board is asked for longwords (atariTwentyBus)
	uint8_t mains;                            // how many there are
	bool levelsAdd;                           // two interrupts at once ask with the sum of their levels, not with the higher one
	uint32_t turns, perfect;                  // the turns a second that its processors take at least (0: 60); and beside MAME, if they are other ones
	uint8_t dog;                              // frames until the watchdog bites; 0 for three seconds from the first time that it is kicked
	uint16_t kept;                            // the EEPROM's bytes
	uint16_t open;                            // what is read where nothing is
	const struct AtariJsaWiring* sound;       // or NULL
	unsigned soundLevel;                      // its interrupt
	bool isPlain;                             // it has no objects: beside MAME its picture is drawn at once, as it is their chip there that asks for strips
	bool colorsAtOnce;                        // a change of the palette is seen from the strip under way on, instead of in the whole frame
	uint16_t palette;                         // its words
	void (*color)(unsigned at, uint32_t* colors);            // word `at` of the palette is another now
	void (*paint)(int top, int bottom);       // or NULL: it makes these lines of arcPicture itself, after draw
	void (*draw)(struct ArcCanvas* c, struct ArcCanvas* o);  // draws the lines from c->top to c->bottom; o is for the objects
	bool (*load)(void);                       // maps the memory; false if something isn't there
	uint16_t (*read)(uint32_t at, uint16_t mask);            // for what isn't mapped
	void (*write)(uint32_t at, uint16_t data, uint16_t mask);
	// All of these may be NULL
	void (*unload)(void);
	void (*power)(void);                      // the board's memory is all 0
	void (*reset)(void);
	void (*blank)(void);                      // the picture ends
	uint8_t every;                            // line() is called where one of every so many lines begins
	void (*line)(int line);
	int64_t (*next)(void);                    // when something else of its own happens
	void (*happen)(int64_t now);
	void (*others)(struct Turns* t);          // adds its other processors
	void (*mix)(int32_t* sums, unsigned n, int64_t frame);  // at the frame's end: adds other sounds, and goes on to the next one
};

extern struct AtariGen {
	struct Arc68k main[ATARI_MAINS];
	struct Arc68020 twenty;
	struct AtariJsa sound;
	int64_t at[ATARI_MAINS], early[ATARI_MAINS];  // the processors' clocks at their usual pace, and the part of a cycle that the frame before left
	int64_t fineUntil;                        // the processors talk to one another
	struct Later later;
	struct Slapstic guard;
	uint16_t ram[ATARI_WORDS], video[ATARI_WORDS], palette[ATARI_PALETTE];
	uint8_t kept[ATARI_KEPT];
	uint8_t asks[ATARI_MAINS];                // a bit a level
	uint8_t unlocked, dog, late, spare;
	int16_t line, drawn;                      // the next one that begins with something to do; and up to which one the picture is drawn
} atari;
extern struct Arc68kBus atariBus[ATARI_MAINS];
extern struct Arc68020Bus atariTwentyBus;
extern const char* atariChip;                   // a file with a chip's own program that a board can't do without, while it looks for it

// The time of the access or the event under way, from the frame's start (which is the picture's end), and where the picture is then
int64_t atariNow(void);
int64_t atariFrame(void);                     // the units it has
const struct AtariPace* atariPace(void);
// Another chip's clock: both of its numbers without what they have in common, since a frame has so many units that the product would be too large
void atariClock(struct ArcClock* c, uint64_t hertz, bool isNew);
int atariLine(void);
int atariDot(void);
bool atariBlank(void);
bool atariLineBlank(void);                    // whether the line under way is over
int64_t atariNext(int line, int dot);         // when it is there next

void atariAsk(unsigned main, unsigned level, bool on);
void atariHold(unsigned main, bool held);     // its reset line, once all have come to this time
void atariHaltToBlank(void);                  // the first processor waits for the line's end
void atariStop(void);                         // ends the turn: the others come to this time
void atariKick(void);                         // the watchdog
void atariDrawTo(int line);                   // up to it, without it
void atariColorsOld(void);                    // all of the colors have to be made again
bool atariWords(uint16_t* to, const char* tag, uint32_t bytes);  // a program as the 68000s want it
void atariGuard(const struct AtariGuard* guard);  // from load(), when the memory is mapped
void atariPut(uint16_t* to, uint16_t data, uint16_t mask);

// Tiles of 8 x 8 dots with 16 colors: with the four bits of a dot next to one another, or each in a quarter of the ROMs of its own
bool atariPackedLoad(struct ArcTiles* t, const char* tag);
bool atariSixLoad(struct ArcTiles* t);        // those of G42 and its successors, with 64 colors
bool atariPlanesLoad(struct ArcTiles* t, const char* tag, bool lastFirst);  // lastFirst: a dot's highest bit is in the last quarter, not in the first
// A color of five bits each, with one more at the low end that they share
uint32_t atariColorBright(uint16_t word);         // one of 4 bits each, as bright as the four highest bits say
uint32_t atariColor(uint16_t word);
extern uint16_t atariPens[ATARI_COLORS];      // the colors of a map's tiles, that follow one another: their own numbers
// The letters, which have four colors, and those from the color `first` on: [1] with their background, [0] without it
bool atariLettersLoad(struct ArcTiles* t, const char* tag, unsigned first);
extern uint16_t atariLetters[2][64][4];
void atariLettersSet(unsigned first);         // the colors alone

uint16_t atariKeptRead(uint32_t at);
void atariKeptWrite(uint32_t at, uint16_t data, uint16_t mask);
void atariKeptUnlock(void);

// The sound board
void atariSoundCommand(uint16_t data, uint16_t mask);
uint16_t atariSoundAnswer(uint16_t mask);
void atariSoundReset(void);
void atariSoundHold(bool held, bool all);     // its 6502's reset line; all: the whole board starts anew with it
void atariSoundAnswers(int64_t at, uint8_t data);  // for its wiring
void atariSoundAsks(bool on);

extern const struct AtariMachine vindictrMachine, klaxMachine, klaxBootleg, blstroidMachine, xybotsMachine, toobinMachine, epromMachine, epromKlax, epromGuts;
extern const struct AtariMachine g42x200, g42x400, gx2x200, gx2x400;
extern const struct AtariMachine tmekMachine, primrageMachine, primrage20Machine;
extern const struct AtariMachine cyberbalMachine, cyberbal2pMachine, cyberbaltMachine;
extern const struct AtariMachine batmanMachine, thunderjMachine, reliefMachine, shuuzMachine, offtwallMachine, skullxboMachine, badlandsMachine, rampartMachine, arcadeclMachine, sparkzMachine;
extern const struct AtariMachine marblmd2Machine, hydraMachine, hydrapMachine, pfslap111, pfslap112, pfslap113, pfslap114, pitfightbMachine;
extern const struct AtariMachine gauntletMachine, gauntletTwo, gauntletSecond, vindctr2Machine;
extern const struct AtariMachine marbleMachine, peterpakMachine, indytempMachine, roadrunnMachine, roadb109Machine, roadb110Machine, reliefs1Machine;

#endif
