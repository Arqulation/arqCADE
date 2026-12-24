/* Copyright (c) Nicola Salmoria, Manuel Abadia, Ernesto Corvi, Bryan McPhail, Olivier Galibert, R. Belmont, Acho A. Tang, Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After the sound maps of MAME's konami/thunderx.cpp, aliens.cpp, crimfght.cpp, ajax.cpp, 88games.cpp, blockhl.cpp, bottom9.cpp, chqflag.cpp,
 * mainevt.cpp, parodius.cpp, rollerg.cpp, simpsons.cpp, spy.cpp, surpratk.cpp, vendetta.cpp, tmnt.cpp, tmnt2.cpp, gradius3.cpp, xmen.cpp,
 * ultraman.cpp, asterix.cpp, gijoe.cpp, xexex.cpp, moo.cpp and mystwarr.cpp, and MAME's devices/sound/k054321.cpp (BSD-3-Clause). */

// The sound of Konami's boards from 1987 on: a Z80 with a YM2151 beside it, or a YM3812, and one or two 007232s or 054539s, a 053260, or a chip
// that speaks; or a YM2151, an MSM6295 or a YMZ280B alone. What is where is a table of the board's. Times are in the board's ticks from the frame's
// start, in the Z80's cycles, and in each chip's own clocks.

#ifndef ARQCADE_KONAMISOUND_H
#define ARQCADE_KONAMISOUND_H

#include "../board.h"

enum { KONAMI_SOUND_HERTZ = 3579545, KONAMI_SOUND_SAMPLE = 64 };

enum KonamiSoundWhat {
	KONAMI_S_END,
	KONAMI_S_OPM,        // the YM2151's two ports
	KONAMI_S_OPL,        // the YM3812's
	KONAMI_S_LATCH,      // the main processor's byte
	KONAMI_S_LATCH_ENDS, // the same, and reading it ends the interrupt
	KONAMI_S_LATCH_2,    // a second one
	KONAMI_S_PCM_0,      // the 007232s
	KONAMI_S_PCM_1,
	KONAMI_S_BANKS,      // a write goes to `banks`
	KONAMI_S_VOLUME,     // and to `volume`
	KONAMI_S_KDSC,       // the 053260
	KONAMI_S_ARM,        // its next sample makes an NMI
	KONAMI_S_ROM,        // a bank of the program
	KONAMI_S_RAM,        // more of the RAM than what lies in one piece (`ramSize` counts from `ram` to its end)
	KONAMI_S_SPEECH,     // the number of what is to be said
	KONAMI_S_SPEAK,      // the speech chips' lines
	KONAMI_S_BUSY,
	KONAMI_S_TITLE,      // music from a ROM of its own
	KONAMI_S_ADPCM_0,    // the 054539s' voices,
	KONAMI_S_ADPCM_1,
	KONAMI_S_ADPCM_0_KEYS, // and their registers from 200 on
	KONAMI_S_ADPCM_1_KEYS,
	KONAMI_S_BOTH,       // the 054321, between the two processors
	KONAMI_S_OKI,        // the MSM6295
	KONAMI_S_NMI_ON,     // whether konamiSoundNmi's request gets through
	KONAMI_S_READY,      // bit 7: a processor whose program is missing could take the number of a sound
};
struct KonamiSoundSpot {
	uint16_t first, last;
	uint8_t what;
};
enum KonamiSoundWire {   // to two speakers; both halves, or the left one, to both; or each to the other's speaker
	KONAMI_S_NONE, KONAMI_S_SIDES, KONAMI_S_TIED, KONAMI_S_LEFT, KONAMI_S_SWAPPED,
};
struct KonamiSoundOut {
	uint8_t wire;
	double gain;
};
struct KonamiSoundKind {
	const struct KonamiSoundSpot* spots;
	uint32_t z80, chips;          // the clocks of the processor and of what plays beside it, if they aren't 3,579,545 Hz. (The sound is made at a 64th.)
	uint32_t okiHertz;
	uint32_t okiWindow;           // how much of what the MSM6295 plays from is a bank, at its end; 0 for the usual 64 KB
	bool okiPin7;
	uint16_t rom, ram, ramLast;   // where the program ends, and where the RAM begins and ends; no `rom`: there is no Z80
	uint16_t ramSize;             // 0 for the usual 2 KB
	uint8_t romBanks;             // how many of 16 KB there are at 8000, from the program's beginning on
	bool romLast;                 // the same, but eight, and only the last six of them, from 10000 on
	uint8_t waits;                // cycles for which each access to the ROM and to the RAM holds up the Z80
	struct KonamiSoundOut opm, pcm[2], kdsc, speech[2], opl, adpcm[2], oki, title, ymz;
	const float* voices[2];       // how loud each of the 054539s' eight voices is beside the others; NULL where they are alike
	void (*banks)(uint8_t data);
	void (*volume)(uint8_t data);
	void (*pins)(unsigned pins);          // the YM2151's two
	void (*ports[2])(uint8_t data);       // the 007232s' eight
	void (*speak)(uint8_t data);
	bool speechHeld;                      // the speech chip is in reset until the program lets it go
	bool opmNmi;                          // the YM2151's timers make the NMI,
	bool opmIrq;                          // or hold the interrupt
	bool oplNmi;                          // or the YM3812's
	bool adpcmNmi;                        // or the first 054539's,
	bool nmiLatched;                      // through a latch, which bit 4 of the byte for KONAMI_S_ROM lets go while it is set, and else holds at rest
	bool opmPlaced;                       // the YM2151 goes through that one, which places it between left and right
	bool kdscIrq;                         // the 053260's pin TIM2 makes the interrupt
	bool latchAsks;                       // the byte's arrival is the interrupt
	bool nmiHeld;                         // konamiSoundNmi's line stays until the lowest bit of KONAMI_S_SPEAK is 0
	bool nmiGated;                        // or it is a request that KONAMI_S_NMI_ON lets through, and that a write to port 0 ends
	bool mutes;                           // the main processor can silence everything, and it is so when the board starts
};
extern const struct KonamiSoundKind konamiSoundThunderx, konamiSoundScontra, konamiSoundAliens, konamiSoundCrimfght, konamiSoundAjax, konamiSound88games,
	konamiSoundBlockhl, konamiSoundBottom9, konamiSoundChqflag, konamiSoundMainevt, konamiSoundDevstors, konamiSoundParodius, konamiSoundSimpsons,
	konamiSoundVendetta, konamiSoundSpy, konamiSoundRollerg, konamiSoundSurpratk, konamiSoundCuebrick, konamiSoundMia, konamiSoundTmnt, konamiSoundTmntucbl,
	konamiSoundPunkshot, konamiSoundLgtnfght, konamiSoundBlswhstl, konamiSoundTmnt2, konamiSoundSsriders, konamiSoundGlfgreat, konamiSoundThndrx2,
	konamiSoundPrmrsocr, konamiSoundSunsetbl, konamiSoundGradius3, konamiSoundXmen, konamiSoundXmenabl, konamiSoundUltraman, konamiSoundAsterix,
	konamiSoundGijoe, konamiSoundXexex, konamiSoundMoo, konamiSoundDbz, konamiSoundBishi, konamiSoundLethal, konamiSoundMystwarr, konamiSoundViostorm,
	konamiSoundViostormbl, konamiSoundMetamrph, konamiSoundMartchmp, konamiSoundGaiapols;

struct KonamiSoundRoms {
	const char* program;
	const char* pcm[2];
	const char* kdsc;
	const char* speech[2];
	const char* adpcm[2];
	const char* oki;
	const char* title;
	const char* ymz;
};
bool konamiSoundLoad(const struct KonamiSoundKind* kind, const struct KonamiSoundRoms* roms, uint64_t ticksSecond);  // sets arcOutput.soundRate
void konamiSoundPower(void);
void konamiSoundTo(uint64_t ticks);
// After konamiSoundTo:
void konamiSoundLatch(unsigned which, uint8_t data);
void konamiSoundAsk(void);        // the interrupt
void konamiSoundNmi(void);        // for boards whose picture makes it
uint8_t konamiSoundMasks(void);   // the last write to KONAMI_S_SPEAK
uint32_t konamiSoundOpm(unsigned n, uint8_t data);  // the YM2151 of a board without a Z80: a write. (How many of its clocks a timer has to go that this has
                                                // started, or 0),
uint8_t konamiSoundOpmRead(void);
bool konamiSoundIrq(void);                      // the line of such a board's YM2151, or YMZ280B, now
void konamiSoundOpmSoon(void);                  // its timers end now if they would within two clocks
uint64_t konamiSoundIrqNext(void);              // and a time before which it isn't pulled, UINT64_MAX for never
void konamiSoundYmz(unsigned n, uint8_t data);  // the YMZ280B's two ports
uint8_t konamiSoundYmzRead(unsigned n);
void konamiSoundOki(uint8_t data);              // the MSM6295 of such a board
uint8_t konamiSoundOkiRead(void);
void konamiSoundMute(bool on);                  // of a board that can silence everything
void konamiSoundOkiBank(unsigned bank);         // the one at the end of what it plays from
uint8_t konamiSoundMainRead(unsigned n);        // the 053260's other side
void konamiSoundMainWrite(unsigned n, uint8_t data);
uint8_t konamiSoundBothRead(unsigned n);        // the 054321's
void konamiSoundBothWrite(unsigned n, uint8_t data);
unsigned konamiSoundFrame(uint64_t ticks, int32_t* sums);  // the frame ends: its samples added to sums, and how many they are
void konamiSoundLoaded(void);

#endif
