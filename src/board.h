/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What boards are made of. A board is a struct ArcBoard: its functions, and whatever it registers when a set
// is loaded. The processors, the sound chips, the clocks, the ports and the save states are shared, with one
// compiled copy of each processor however many a board has.
//
// Time. A board counts in ticks of its own choosing (CPS1: dots). Each part has a struct ArcClock, which
// gives its own cycles for a time in ticks. Times are counted from the start of the frame, so nothing grows
// without end, and what is left over at a frame's end is carried on: no part drifts against another.

#ifndef ARQCADE_BOARD_H
#define ARQCADE_BOARD_H

#include "arcade.h"
#define M68K_FAULTS  // address errors, in every file that sees the struct
#include "m68k.h"
#include "m68020.h"
#include "z80.h"

struct ArcClock {
	uint64_t hertz, base;  // cycles a second, ticks a second
	uint64_t rest;         // what the last frames left over, in 1/base of a cycle
};
static inline void arcClockSet(struct ArcClock* c, uint64_t hertz, uint64_t base) {
	c->hertz = hertz, c->base = base, c->rest = 0;
}
static inline void arcClockRate(struct ArcClock* c, uint64_t hertz, uint64_t base) {  // the same while it runs, or for one from a state
	c->hertz = hertz, c->base = base, c->rest %= base;
}
// The cycles from the frame's start to a time (what the frame before this one had left to do is before that: it is due at once)
static inline int64_t arcCycles(const struct ArcClock* c, uint64_t ticks) {
	return (int64_t) ticks < 0 ? 0 : (int64_t) ((ticks * c->hertz + c->rest) / c->base);
}
// And the other way: the first time at which it has run that many cycles
static inline uint64_t arcTicks(const struct ArcClock* c, int64_t cycles) {
	uint64_t const wanted = (uint64_t) (cycles > 0 ? cycles : 0) * c->base;
	return wanted <= c->rest ? 0 : (wanted - c->rest + c->hertz - 1) / c->hertz;
}
// The first cycle that isn't before a time, which may be one before the frame's start
static inline int64_t arcCycleFrom(const struct ArcClock* c, int64_t ticks) {
	int64_t const sum = ticks * (int64_t) c->hertz + (int64_t) c->rest, base = (int64_t) c->base;
	return sum > 0 ? (sum - 1) / base + 1 : sum / base;
}
// The frame ends at a time: gives its cycles, for the part to count its own from the next one's start.
static inline int64_t arcClockFrame(struct ArcClock* c, uint64_t ticks) {
	uint64_t const sum = ticks * c->hertz + c->rest;
	c->rest = sum % c->base;
	return (int64_t) (sum / c->base);
}

// --- The 68000 (src/cpu68k.c) ---

// Its memory in pages of 4 KiB: pointers for plain memory (words in the host's order), and the board's
// functions for the rest. The masks have ff00 for the upper byte and 00ff for the lower.
enum { ARC_68K_PAGE = 12, ARC_68K_PAGES = 1 << (24 - ARC_68K_PAGE) };
struct Arc68kBus {
	const uint8_t* read[ARC_68K_PAGES];
	uint8_t* write[ARC_68K_PAGES];
	uint16_t (*readOther)(uint32_t address, uint16_t mask);
	void (*writeOther)(uint32_t address, uint16_t data, uint16_t mask);
	void (*acknowledge)(int level);     // an interrupt is taken (autovectored); NULL for nothing to do
	int (*vector)(int level);           // or the number of the vector that what asked for it puts on the bus; NULL where nothing does
	bool encrypted;                     // the program is read from other pages than data (arc68kEncrypted)
	const uint8_t* fetch[ARC_68K_PAGES];
	const uint8_t* (*opcodes)(uint32_t page);  // a page of the encrypted program that fetch has NULL for; may be NULL
	void (*key)(int change);            // an FD1094's key changes; NULL for another processor
	void (*resets)(void);               // its RESET instruction is about to run, which resets what is around it; may be NULL.
	                                    // (No processor of this kind may be run or reset from here: arc68kStop, and do it after.)
	bool isTen;                         // it is an MC68010
	// Whether a word that readOther or writeOther gets may be read, or written with the same again, any number of times until the run's end, and it is as
	// if it were once; NULL: none may
	bool (*still)(uint32_t address, bool isWrite);
};
enum { ARC_68K_KEY_RETURN = -1, ARC_68K_KEY_INTERRUPT = -2 };  // or the word its program gave
struct Arc68k {
	struct M68000 cpu;
	int64_t clock;      // the cycles it has run from the frame's start
	uint32_t phase;     // what brings clock in step with its E clock, modulo 10
	int32_t irq;        // the level asked for
	uint16_t bus;       // the last word on its data bus
	uint8_t held;       // held in reset
	uint8_t unmasked;   // the level went up to 7, which is taken once whatever the mask is
	uint8_t over;       // by how many cycles its last run came past its end, up to 255
	uint8_t later;      // the interrupt that came waits for one more instruction
	uint8_t took;       // the cycles of its last instruction, up to 255
	uint8_t puts;       // beside MAME: what that one has yet to write, after its run's end
	struct Arc68kPut {
		uint32_t address;  // with /UDS and /LDS in its two highest bits
		uint16_t data;
		uint16_t early;    // the cycles from there to the instruction's end
	} put[8];
	uint32_t vectors;   // an MC68010's vector base register, and its two function codes
	uint8_t codes[2], spares[2];
};
void arc68kMap(struct Arc68kBus* b, uint32_t start, uint32_t end, const void* read, void* write);  // end: its last byte
// After the last arc68kMap that changes what is read: the program is encrypted apart from data, and reads as these words
// from address 0 on, a whole number of pages.
void arc68kEncrypted(struct Arc68kBus* b, const void* opcodes, uint32_t size);
void arc68kPower(struct Arc68k* p, struct Arc68kBus* b);
void arc68kReset(struct Arc68k* p, struct Arc68kBus* b);
void arc68kRun(struct Arc68k* p, struct Arc68kBus* b, int64_t until);
uint8_t arc68kByteRead(struct Arc68kBus* b, uint32_t address);  // for another processor on its bus
void arc68kByteWrite(struct Arc68kBus* b, uint32_t address, uint8_t data);
// While one runs, for the board's functions: its time, its IRQ level changed, and its run ended after this
// instruction.
int64_t arc68kNow(void);
uint32_t arc68kPc(void);     // the program counter of the one that runs, as it stands: 8 bytes behind the start of an instruction that reads from a long address
void arc68kIrq(struct Arc68k* p, int level);
void arc68kStop(void);
void arc68kWait(unsigned cycles);  // from what answers a read or a write: the 68000 is kept waiting
void arc68kFrame(struct Arc68k* p, int64_t cycles);
void arc68kLoaded(struct Arc68k* p);

// --- The 68EC020 (src/cpu68020.c) ---

// Its memory is mapped in the 68000s' pages, words in the host's order like theirs. The rest is asked for a longword of the bus
// at a time, with the bytes wanted in the mask: what crosses a longword comes as two.
struct Arc68020Bus {
	const uint8_t* read[ARC_68K_PAGES];
	uint8_t* write[ARC_68K_PAGES];
	uint32_t (*readOther)(uint32_t address, uint32_t mask);
	void (*writeOther)(uint32_t address, uint32_t data, uint32_t mask);
	void (*acknowledge)(int level);  // an interrupt is taken (autovectored); NULL for nothing to do
	// Whether a longword that readOther or writeOther gets may be read, or written with the same again, any number of times until the run's end, and it is
	// as if it were once; NULL: none may
	bool (*still)(uint32_t address, bool isWrite);
};
struct Arc68020 {
	struct M68020 cpu;
	int64_t clock;      // the cycles it has run from the frame's start
	int32_t irq;        // the level asked for
	uint8_t held;       // held in reset
	uint8_t spare[3];
};
void arc68020Map(struct Arc68020Bus* b, uint32_t start, uint32_t end, const void* read, void* write);  // end: its last byte
void arc68020Power(struct Arc68020* p, struct Arc68020Bus* b);
void arc68020Reset(struct Arc68020* p, struct Arc68020Bus* b);
void arc68020Run(struct Arc68020* p, struct Arc68020Bus* b, int64_t until);
// While it runs, for the board's functions: its time, its run ended after this instruction, and kept waiting
int64_t arc68020Now(void);
void arc68020Stop(void);
void arc68020Wait(unsigned cycles);
void arc68020Frame(struct Arc68020* p, int64_t cycles);
void arc68020Loaded(struct Arc68020* p);

// --- The Z80 (src/cpuz80.c) ---

struct ArcZ80Bus {
	const uint8_t* read[256];    // pages of 256 bytes
	const uint8_t* fetch[256];   // the same for opcodes, where they are encrypted apart
	uint8_t* write[256];
	uint8_t (*readOther)(uint16_t address);
	void (*writeOther)(uint16_t address, uint8_t data);
	uint8_t (*in)(uint16_t port);
	void (*out)(uint16_t port, uint8_t data);
	void (*event)(int64_t now);  // called when the clock gets to ArcZ80.event, which it sets anew
	void (*acknowledge)(void);   // the interrupt is taken
	void (*returned)(void);      // and its program returned from (RETI), which a chain of Zilog's chips waits for; may be NULL
	uint8_t longer, longerOf;    // boards that hold up opcode fetches: each from a page of `fetch` takes longer/longerOf cycles more
};
enum { ARC_Z80_LATE = 32 };      // cycles that an event may wait at most for the end of an instruction, so be late by at a frame's end
struct ArcZ80 {
	struct Z80 cpu;
	int64_t clock, event;
	uint8_t irq;        // the INT line
	uint8_t nmi;        // an edge on NMI waits
	uint8_t vector;     // what is on the bus when INT is taken
	uint8_t held;       // held in reset, or off its bus
	uint8_t longer;     // what the fetches' longer times have added up to
	uint8_t spare[3];
};
void arcZ80Map(struct ArcZ80Bus* b, uint16_t start, uint16_t end, const void* read, void* write);
void arcZ80Power(struct ArcZ80* p);
void arcZ80Reset(struct ArcZ80* p);  // from its own bus's `event` too, but none of its other calls
void arcZ80Run(struct ArcZ80* p, struct ArcZ80Bus* b, int64_t until);  // may be called from another's bus, never its own
int64_t arcZ80Now(void);
uint16_t arcZ80Pc(void);          // where its program is: behind what it has fetched of the instruction that asks
uint16_t arcZ80Hl(void);          // what its HL holds then
uint16_t arcZ80Bc(void);          // and its BC
void arcZ80Wait(int64_t cycles);  // for a board's functions, which it calls: it waits for so long before it goes on
void arcZ80Stop(void);            // or ends its run after this instruction
void arcZ80Frame(struct ArcZ80* p, int64_t cycles);
void arcZ80Loaded(struct ArcZ80* p);

// --- Sound (src/sound.c) ---

// A chip's samples of one frame at the chip's own rate, and how far the mix has read them. The chip fills it
// as it runs; the mix reads between two samples in proportion.
enum { ARC_STREAM_MAX = 4096 };
struct ArcStream {
	uint64_t step;      // the chip's samples for each of the mix's, in 2^-32
	uint64_t at;
	int32_t gain;       // 65536 for a full scale of 32768 on the output
	uint32_t count;
	int32_t left[ARC_STREAM_MAX], right[ARC_STREAM_MAX];
};
void arcStreamSet(struct ArcStream* s, double rate, double mixRate, double gain);
void arcStreamRate(struct ArcStream* s, double rate, double mixRate);  // a chip whose rate changes as it runs
// Has the state keep what the stream carries from one frame to the next.
void arcStreamPart(struct ArcStream* s);
void arcStreamPartFast(struct ArcStream* s);  // besides: for one that a circuit reads, which can have more left where its chip makes over three for each of the circuit's
void arcStreamLoaded(struct ArcStream* s);
static inline void arcStreamAdd(struct ArcStream* s, int32_t left, int32_t right) {
	if (s->count < ARC_STREAM_MAX) {
		s->left[s->count] = left, s->right[s->count++] = right;
	}
}
// Adds n of the mix's samples to sums (pairs), and moves on.
void arcStreamMix(struct ArcStream* s, int32_t* sums, unsigned n);
void arcSoundFinish(const int32_t* sums, unsigned n);  // clipped into arcSound

// --- Ports (src/ports.c) ---

// Where this frame's value of a port is kept, or a place that always reads as ones for a tag the cabinet
// hasn't. Good until the game is unloaded.
const uint32_t* arcPort(const char* tag);
// The name of the (n + 1)th port with something on it that the board hasn't asked for since the game was loaded; NULL where there is none. (For tests)
const char* arcPortUnread(int n);
// The bits of a port that the board itself answers, for one whose sets have them in many places: how many, and `lines` filled with `most` at most.
struct ArcPortLine {
	const char* name;  // of what answers it in MAME's list, as "coin_status_r"
	uint32_t mask;
	bool low;          // the bit is 0 while the line is 1
};
unsigned arcPortLines(const char* tag, struct ArcPortLine* lines, unsigned most);
// The coin slots' locks, a bit a slot from the first on: those of `slots` are now as `locked` says. A locked one gives its coins back.
void arcCoinLocks(unsigned slots, unsigned locked);
// Whose hands a list's trackballs and levers are in: each player's own; or two players of the list to a pad, its left
// stick (and trigger) the first's and its right the second's.
enum ArcHands { ARC_HANDS_OWN, ARC_HANDS_PAIRS };
void arcPortsHands(enum ArcHands which);
void arcPortsLoad(const struct ArcInputList* list);
void arcPortsUpdate(void);

// --- Save states (src/arcade.c) ---

// Part of the state, saved and loaded as it is. loaded (or NULL) is called once all of a state is in place, in
// the order they were registered, and brings anything out of range back into it.
void arcStatePart(void* data, size_t size, void (*loaded)(void));

struct ArcBoard {
	const char* name;
	bool (*load)(char* problem, size_t size);  // the game is in arcGame: set arcOutput, register the state
	void (*unload)(void);
	void (*power)(void);
	void (*frame)(void);
	void (*mode)(void);                        // arcMode, arcThreads or arcScreens changed (called at load too)
};
extern const struct ArcBoard* const arcBoards[ARC_BOARDS];
extern int arcMode;
extern bool arcThreads, arcMameLike;
extern bool arcEvenRandom;                     // the comparison's: chips give a series that MAME's are made to give too (pokey.c)
extern unsigned arcCpuPercent;
extern int arcScreens;
int64_t arcTime(void);
// What the board keeps without power, and its work RAM: set at load
extern struct ArcKept { uint8_t* data; size_t size; } arcKept;
extern struct ArcWork { uint8_t* data; size_t size; uint32_t address; } arcWork;
// Of a big-endian processor's memory that is kept as words of the host's: its bytes lie in it with their places' last bits turned over
extern unsigned arcWorkTurn;
// A processor's table of the pages that it writes to, told of as memory is put there. The main processor's, which has arcWork in it, leads to its other
// memories (arcWorkByte). pages: how many, a power of two; shift: the bits of an address inside one. byteAt: a byte of its bus between two
// frames, wherever it is, by the board's own functions where it is no plain memory (arcByteRead, arcByteWrite)
void arcPagesOf(uint8_t* const* write, unsigned shift, uint32_t pages, void* bus, void (*byteAt)(void* bus, uint32_t address, uint8_t* data, bool write));
#define ARC_BIG(words) (arcWorkTurn = sizeof(*(words)) - 1, (uint8_t*) (words))
// 16-bit memories and registers that arcrun can write out every frame, to find where a set parts from MAME
enum { ARC_WATCHED = 8 };
extern struct ArcWork arcWatched[ARC_WATCHED];

void arcWordsToHost(uint8_t* data, size_t size);  // big-endian words turned into the host's

#endif
