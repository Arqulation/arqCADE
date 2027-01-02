/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/atarijsa.cpp, atariscom.cpp, gauntlet.cpp and atarisy1.cpp (BSD-3-Clause). */

// The sound boards that Atari's 68000 boards of 1987 to 1993 share: a 6502 with a YM2151, and either a POKEY and a TMS5220C (JSA I) or one or two
// MSM6295s (II, III). It takes a byte from the main processor by an NMI and answers with another; and the coin slots are on it. The boards of 1984
// to 1986 have the parts of JSA I on themselves, at other addresses: GAUNTLET's, and those of System 1, whose speech chip is behind a 6522.
//
// It takes part in the main board's turns (turns.h), and its times are in the main board's units from the frame's start.

#ifndef ARQCADE_ATARIJSA_H
#define ARQCADE_ATARIJSA_H

#include "../cpu6502.h"
#include "../oki6295.h"
#include "../pokey.h"
#include "../tms5220.h"
#include "../via6522.h"
#include "../ym2151.h"

enum { ATARI_JSA_CRYSTAL = 3579545 };
// SAC has a 68000 for samples beside it instead of a chip, which is the board's own here (struct AtariSac).
// BADLANDS has it on the main board, without samples and levels, and with its interrupts from the picture; IIIS has a second MSM6295, on the right
enum AtariJsaKind { ATARI_GAUNTLET, ATARI_SYSTEM1, ATARI_JSA_I, ATARI_JSA_II, ATARI_BADLANDS, ATARI_JSA_III, ATARI_JSA_IIIS, ATARI_SAC };
enum AtariJsaSides { ATARI_JSA_STEREO, ATARI_JSA_CROSSED, ATARI_JSA_ONE };        // how its two outputs are wired; ONE: both on one speaker
struct AtariSac {                             // SAC's: what its 6502 does to the 68000
	void (*put)(int64_t at, uint8_t data);
	uint8_t (*take)(void);
	uint8_t (*waits)(void);                   // bit 7: what it put wasn't taken yet; bit 6: there is something for it
	void (*hold)(int64_t at, bool held);
};
struct AtariJsaWiring {
	enum AtariJsaKind kind;
	enum AtariJsaSides sides;
	bool hasPokey, hasSpeech;                 // the first kind's sockets that are filled
	bool noSamples;                           // the third kind's MSM6295 isn't there
	double gain;                              // of all of it
	bool (*tested)(void);                     // whether the cabinet's test switch is on, which it sees too; or NULL
	// It answers, which the main processor gets once it has come to this time (atariJsaAnswered); and the main processor's interrupt line for that
	void (*answers)(int64_t at, uint8_t data);
	void (*asks)(bool on);
	const struct AtariSac* sac;
};
struct AtariJsaPace {
	int64_t second;                           // the units it has
	int32_t cycle;                            // and those that the 6502's cycle has
};

struct AtariJsa {                             // part of the main board's state
	struct Arc6502 cpu;
	int64_t at, early;                        // the 6502's clock at its usual pace, and the part of a cycle that the frame before left
	struct ArcClock crystal;
	int64_t timed;                            // when it is interrupted next, in the crystal's clocks
	struct Ym2151 fm;
	struct Pokey pokey;
	struct PokeySound pokeySound;
	struct Tms5220 speech;
	struct Via6522 via;
	int64_t speechAt, speechFrom;             // the speech chip's clocks when its crystal's divider was last set, and the crystal's then
	struct Oki6295 oki[2];
	int64_t okiSteps, okiEarly;               // of a quarter or a fifth of a sample, as pin 7 says; and the part of one that the frame before left
	int32_t okiHeld[2];
	uint8_t okiPart, okiHigh;
	uint8_t ram[0x2000];
	uint8_t command, answer, commandWaits, answerWaits;
	uint8_t timedAsks, control, mix, whole;   // (the interrupt that comes by the clock; the outputs for its own chips)
	uint8_t bank, okiBank[2], isHeard, fmStands;
	uint8_t spare[3];
};

bool atariJsaLoad(struct AtariJsa* j, const struct AtariJsaWiring* w, char* problem, size_t size);  // false, with the reason
void atariJsaUnload(void);
void atariJsaPower(const struct AtariJsaPace* pace);
void atariJsaPace(const struct AtariJsaPace* pace);  // after a state was loaded as well
void atariJsaLoaded(void);
void atariJsaRun(int64_t until);              // for TurnsCpu
int64_t atariJsaNext(void);                   // when the next thing happens on it by itself
void atariJsaHappen(int64_t now);
// What the main processor does, once both have come to this time
void atariJsaCommand(uint8_t data);
void atariJsaHold(int64_t now, bool held);    // the 6502's reset line
void atariJsaAsk(void);                       // GAUNTLET's and BADLANDS' 6502 is interrupted by the picture
void atariJsaReset(int64_t now);
void atariJsaRestart(void);                   // the whole cabinet starts anew, at a frame's start
void atariJsaAnswered(uint8_t data);
uint8_t atariJsaPort(void);                   // its coins and states, which some main boards see as well
uint8_t atariJsaAnswer(void);                 // the main processor reads it, whenever it does
void atariJsaMix(int32_t* sums, unsigned n, int64_t frame);  // at the frame's end: adds its sound, and
void atariJsaFrame(int64_t frame);            // goes on to the next one

#endif
