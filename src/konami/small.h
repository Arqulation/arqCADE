/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What Konami's boards of 1981 to 1991 that have no board helper of their own have in common: up to four processors, which are 6809s, some of them
// with encrypted opcodes, Z80s, 68000s, 6800s, an 8039 and Konami's own; a picture a frame; a watchdog; and a sound side of a few chips. What is
// where is each board's own.
//
// Times are in dots of the picture from the frame's start. A frame goes from the first line that isn't seen to the next such.

#ifndef ARQCADE_KONAMI_SMALL_H
#define ARQCADE_KONAMI_SMALL_H

#include "picture.h"
#include "smallsound.h"
#include "../cpu6801.h"
#include "../cpu6809.h"
#include "../cpu8048.h"
#include "../cpukonami.h"

enum { SMALL_CPUS = 4, SMALL_68000S = 2, SMALL_6800S = 2, SMALL_RAM = 0x10000, SMALL_REGISTERS = 32, SMALL_PORTS = 16, SMALL_COLORS = 0x1000 };
enum { SMALL_SWITCHES = SMALL_REGISTERS - 1 };           // the register that holds an LS259's
enum { SMALL_ALARMS = 4, SMALL_ALARM_CHIP = SMALL_ALARMS - 1 };  // the last is the sound side's
#define SMALL_NEVER INT64_MAX
enum { SMALL_HERTZ = 6000000, SMALL_DOTS = 384, SMALL_LINES = 264 };  // of most
enum { SMALL_HERTZ_18 = 6144000 };                       // of those whose crystal is one of 18.432 MHz
enum { SMALL_MAME_LINES = 256, SMALL_MAME_HERTZ = 60 * SMALL_MAME_LINES * SMALL_DOTS };  // 60 pictures a second

struct Small {                       // the state
	struct Arc6809 m6809[SMALL_CPUS];
	struct ArcZ80 z80[SMALL_CPUS];
	struct Arc8048 mcs;              // of which there is one at most
	struct Arc6801 m6800[SMALL_6800S];
	struct Arc68k m68000[SMALL_68000S];
	struct Arc68020 m68020;          // one at most
	struct ArcClock clock[SMALL_CPUS];
	uint64_t gone[SMALL_CPUS];       // the cycles of each before this frame, since the board was switched on
	int64_t beat[SMALL_CPUS];        // the cycle of its next one
	int64_t alarm[SMALL_ALARMS];     // when something happens that isn't at a line's beginning
	int64_t kicked;                  // when the watchdog was last reset
	uint8_t level[SMALL_CPUS], once[SMALL_CPUS];  // what holds a Z80's interrupt line: the board, or until it is taken
	uint8_t nmiLine[SMALL_CPUS];     // the levels of lines whose edges count
	uint8_t asks[SMALL_CPUS], asksOnce[SMALL_CPUS];  // a 68000's levels: those that stay, and those that go once taken
	uint8_t watched;                 // the watchdog runs
	uint8_t blanks;                  // and how many it has seen since
	uint8_t late;                    // the first blank of all is one that nobody is told of (as MAME starts)
	uint8_t odd;                     // every second frame
	uint8_t timed;                   // the program has given a timing chip its numbers, by which MAME's picture goes from then on
	uint8_t spare[7];
	uint8_t registers[SMALL_REGISTERS];  // the board's: what each is, only it knows
	uint8_t ram[SMALL_RAM];          // as much of it as the machine says
};
extern struct Small small;

enum SmallCpuKind {
	SMALL_NONE, SMALL_6809, SMALL_KONAMI1, SMALL_Z80, SMALL_8039,
	SMALL_6800,                      // or a 6802; two at most
	SMALL_68000,                     // of which there are two at most. Its ROM and all that is mapped is in the host's words
	SMALL_052001,                    // one at most
	SMALL_68020,                     // a 68EC020, one at most, mapped and asked for its levels like a 68000
};
enum { SMALL_BUS, SMALL_P1, SMALL_P2, SMALL_T0, SMALL_T1 };  // an 8039's ports and pins
struct SmallCpu {
	uint8_t kind;
	uint32_t hertz;                  // a 6809's cycles, each of which is four of its crystal's; an 8039's crystal
	const char* rom;                 // its region
	uint8_t (*read)(uint16_t address);  // where no memory is mapped
	void (*write)(uint16_t address, uint8_t data);
	uint8_t (*in)(uint16_t port);    // a Z80's ports, or an 8039's (whose `read` and `write` are what it does with MOVX)
	void (*out)(uint16_t port, uint8_t data);
	bool held;                       // it is in reset until the board lets it go
	uint16_t (*read16)(uint32_t address, uint16_t mask);  // a 68000's `read` and `write`
	void (*write16)(uint32_t address, uint16_t data, uint16_t mask);
	uint32_t (*read32)(uint32_t address, uint32_t mask);  // a 68020's
	void (*write32)(uint32_t address, uint32_t data, uint32_t mask);
	void (*lines)(uint8_t data);     // the eight pins of a 052001
	uint16_t beats;                  // every so many of its cycles, whether it runs or not,
	void (*beat)(void);              // something happens that is counted from its clock
};

struct SmallMachine {
	const char* name;                // MAME's
	const char* init;                // and its init's, for a machine that is another one with that; it stands behind the usual one
	struct SmallCpu cpus[SMALL_CPUS];  // in the order in which they take their turns
	uint8_t turns;                   // how many a line; 0 for 1
	uint32_t hertz;                  // dots a second; 0 for the usual, as the two below
	uint16_t dots, lines;            // of a line, and of the picture
	uint32_t mameHertz;              // what MAME has where nobody has told it the real numbers, or 0: only to be compared with it
	uint16_t mameLines;
	uint16_t mameLine;               // or only until smallTimed: the length of its lines then, in dots so small that the real ones are a whole number of them
	uint16_t left, width, first, seen;  // what is seen
	uint16_t mameSeen;               // what MAME shows until smallTimed, where that isn't what is seen then: its lines are other ones then, too
	uint8_t mameDots;                // how many dots of MAME's picture stand for one of them, where it isn't one
	uint32_t ram;                    // how much of small.ram there is
	uint32_t dog;                    // dots until the watchdog bites, if it counts by itself,
	uint8_t dogBlanks;               // or blanks
	bool dogWaits;                   // it begins when it is reset for the first time
	const char* ports[SMALL_PORTS];
	const struct SmallChip* chips;   // the sound side's; ends with one of no kind
	const struct SmallCircuit* circuit;  // what some of them go through, or NULL
	double soundRate;                // what is heard; 0 for the first chip's
	bool (*load)(void);              // what else there is to do then
	void (*unload)(void);
	void (*power)(void);             // the board's memories, where zeros aren't right
	void (*reset)(void);             // the board's registers, which are zeros by then
	void (*map)(void);               // the processors' memory, whenever a bank may have changed (NULL: there is none)
	void (*line)(unsigned line);     // a line begins
	void (*alarms[SMALL_ALARMS - 1])(void);  // what smallAlarm has set the time of
	void (*colors)(uint32_t* colors);  // for boards that can change them
	float shade;                     // what a shadow leaves of a color, where there are any
	void (*show)(struct KonamiPicture* p);  // the lines that p says
	void (*paint)(uint32_t* picture);  // or all of it at once in red, green and blue, for a board that mixes them
	void (*loaded)(void);            // a state is in place
	uint16_t ramAt;                  // where the first program has its RAM
};

extern struct SmallHw {              // what loading makes
	const struct SmallMachine* machine;
	struct Arc6809Bus bus6809[SMALL_CPUS];
	struct ArcZ80Bus busZ80[SMALL_CPUS];
	struct Arc6801Bus bus6800[SMALL_6800S];
	struct Arc8048Bus bus8048;
	struct Arc68kBus bus68000[SMALL_68000S];
	struct Arc68020Bus bus68020;
	struct ArcKonamiBus busKonami;
	uint8_t slot[SMALL_CPUS];        // which of the 68000s or the 6800s one is
	uint8_t* written[SMALL_6800S][256];  // a 6800's RAM, in pages
	const uint8_t* rom[SMALL_CPUS];
	uint32_t romSize[SMALL_CPUS];
	uint8_t* decoded[SMALL_CPUS];    // the KONAMI-1's opcodes
	const uint32_t* port[SMALL_PORTS];
	uint32_t colors[SMALL_COLORS], dark[SMALL_COLORS];  // as they are, and under a shadow
	struct KonamiPicture picture;
	uint32_t hertz;
	unsigned dots, lines, blank;     // to a line, of the picture, and the first line that isn't seen
	bool turnX, turnY;               // the picture is shown the other way round
} smallHw;

bool smallLoad(const struct SmallMachine* machines, unsigned count, char* problem, size_t size);
void smallUnload(void);
void smallPower(void);
void smallFrame(void);
void smallMode(void);
void smallTimed(void);               // the picture's timing chip has all its numbers now

// --- For the machines ---

static inline uint8_t smallPort(unsigned n) {
	return (uint8_t) *smallHw.port[n];
}
const uint8_t* smallRom(unsigned cpu, uint32_t at, uint32_t size);  // a piece of its region, or NULL if it isn't that large
void smallMap(unsigned cpu, unsigned start, unsigned end, const uint8_t* read, uint8_t* write);  // whole pages, up to end
void smallMap16(unsigned cpu, uint32_t start, uint32_t end, const void* read, void* write);  // a 68000's, up to end
uint64_t smallNow(void);                 // the time of the processor that is running
uint64_t smallCycles(unsigned cpu);      // how many a processor has had since the board was switched on: what counters behind its clock show
unsigned smallLine(void);                // where the beam is then
void smallTo(unsigned cpu);              // brings another one up to it
bool smallDecode(unsigned cpu);          // makes a KONAMI-1's opcodes again, when a machine's own loading has changed its ROM
void smallIrq(unsigned cpu, bool on);    // its lines; off lets go of one that is held until the interrupt is taken, too
void smallFirq(unsigned cpu, bool on);
void smallNmi(unsigned cpu, bool on);
void smallIrqOnce(unsigned cpu);         // held until the interrupt is taken
void smallFirqOnce(unsigned cpu);
void smallLevel(unsigned cpu, unsigned level, bool on);  // a 68000's interrupts; off lets go of one that is held until it is taken, too
void smallLevelOnce(unsigned cpu, unsigned level);
void smallHold(unsigned cpu, bool held);  // in reset
void smallWatchdog(void);                // is reset
static inline bool smallIsOn(unsigned n) {  // an LS259: eight switches, all of them off after a reset
	return small.registers[SMALL_SWITCHES] >> (n & 7) & 1;
}
bool smallSwitch(unsigned n, uint8_t data);  // one of them is as the data's lowest bit says; false if it was already
void smallAlarm(unsigned n, int64_t time);  // from the frame's start, as smallNow; SMALL_NEVER takes one back. It is gone once it has happened
void smallDrawTo(unsigned line);         // the lines before that one, counted from the first that is seen, as things stand
void smallDraw(void);                    // the lines up to the one that the beam is in are drawn as things stand: before a change that is seen from the next on
void smallChange(void);                  // the same, but not for MAME, which makes the whole picture at its end

#endif
