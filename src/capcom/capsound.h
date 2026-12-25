/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The sound half of Capcom's boards from before the CPS: a Z80 with 2 KiB of RAM that takes the main program's bytes from a latch or two,
// and two chips: YM2203s, or on the oldest PSGs, one of which is a PSG and two SN76489As on a few. One board has the PSGs on its only Z80. Later
// ones have a YM2151 there instead, and other makers' on the same boards that or an MSM6295. Copies of the CPS1 have the one or the other, or a pair
// of MSM5205s for what its MSM6295 says.

#ifndef ARQCADE_CAPCOM_CAPSOUND_H
#define ARQCADE_CAPCOM_CAPSOUND_H

#include "../board.h"
#include "../dac.h"
#include "../msm5205.h"
#include "../oki6295.h"
#include "../psg.h"
#include "../sn.h"
#include "../ym2151.h"
#include "../ym2203.h"

enum { CAPSOUND_RAM = 0x800 };
struct CapSound {                         // part of a board's state
	struct ArcZ80 cpu;
	struct ArcClock clock, chipClock, okiClock;
	struct Ym2203 opn[2];
	struct Psg psg[2];
	struct Sn sn[2];
	struct Ym2151 opm;
	struct Oki6295 oki;
	uint8_t ram[CAPSOUND_RAM];
	int64_t askRest;                      // what its interrupts' period has left over, in 1/of of a cycle
	uint8_t latch[2];
	uint8_t full;                         // whether the first is still to be read
	uint8_t okiLow;                       // pin 7 of the MSM6295 beside the others
	uint8_t spare[4];
	struct ArcDac dac;                    // the MSM5205s'
	struct Msm5205 msm[2];
	int64_t edge, due;                    // ticks: when their VCK turns next, and when they take their nibbles; INT64_MAX while it's high
	int16_t said[2];
	uint8_t bytes[2];
	uint8_t vck, second;                  // and which nibble comes
	uint8_t off;                          // a bit for each: it is in reset
	uint8_t spare2[7];
};
enum CapChips { CAPSOUND_OPN, CAPSOUND_PSG, CAPSOUND_PSG_SN, CAPSOUND_OPM, CAPSOUND_OKI, CAPSOUND_NONE };  // (none: the board has others, and chipHertz is the samples a second)
// The MSM5205s get a byte each for two nibbles, and the second is an NMI for the Z80: the low nibble comes first and is there until the next one,
// or a flip-flop that the VCK turns picks one of the two, the high one with the NMI.
enum CapPair { CAPSOUND_NO_PAIR, CAPSOUND_PAIR, CAPSOUND_PAIR_PICKED };
struct CapSoundWiring {
	enum CapChips chips;
	uint32_t hertz, chipHertz;            // its Z80's clock (0: it has none) and that of its chips (an SN76489A's is twice as fast)
	uint16_t programEnd, ram;             // the program's last byte, and where the RAM is
	uint16_t latch[2], chip[2];           // where it reads the latches, and where each chip's two places are: 0 for one that isn't there
	uint8_t latches;
	bool ports;                           // it has I/O ports: above, port n is at 0x100 + n
	bool nmi;                             // a byte in the first latch is an NMI for it
	bool waits;                           // or its interrupt, until it is read
	bool stereo;                          // a YM2151's two outputs aren't on one speaker
	bool asks;                            // the first chip interrupts it
	uint64_t every, of;                   // or a timer does, every `every`/`of` of its cycles; 0 for the board itself, by capSoundIrq
	uint32_t ohms;                        // as in PsgWiring
	double fm, psg, sn, oki;              // how loud each is: of a full scale (fm: a YM2151 too)
	uint16_t also;                        // where an MSM6295 beside the other chips is written; 0 for none
	uint32_t okiHertz;                    // that one's clock
	struct Oki6295Rom voices;             // the MSM6295's
	bool okiLow;                          // its pin 7
	uint8_t (*read)(uint16_t at);         // what else is on its bus; NULL for nothing
	void (*write)(uint16_t at, uint8_t data);  // (I/O port n at 0x100 + n, whether `ports` is set or not)
	enum CapPair pair;                    // whether it has two MSM5205s, on one clock
	uint32_t pairHertz;
	double pairGain;
	uint16_t taken;                       // a write here tells that the first latch has been read; 0: reading it does
	bool okiMirrored;                     // the MSM6295 beside the others has its data lines the other way round
	uint8_t* more;                        // its RAM, where that isn't the 2 KiB above,
	uint16_t moreSize;                    // and how much that is
	int64_t (*next)(void);                // what else the board has there that does something at times of its own: when it next does (ticks; INT64_MAX: never),
	void (*due)(uint64_t ticks);          // that has come,
	void (*heard)(uint64_t ticks, int32_t* sums, unsigned n);  // and the frame ends: it adds n samples of its own, and its times go back by the frame
};

void capSoundWire(struct CapSound* state, const struct CapSoundWiring* how, const uint8_t* program, uint64_t base);  // at load; both stay where they are
double capSoundRate(void);                // samples a second
void capSoundPower(void);
void capSoundTo(uint64_t ticks);          // before the calls below
void capSoundWrite(unsigned latch, uint8_t data);
void capSoundIrq(void);
void capSoundNmi(void);
void capSoundHold(bool held);             // in reset
void capSoundChip(uint64_t ticks, unsigned chip, unsigned port, uint8_t data);  // for a board that has the chips on its first Z80
uint8_t capSoundVoices(uint64_t ticks);  // and which voices an MSM6295 there says are playing
void capSoundChipsReset(void);
void capSoundOkiBank(uint32_t bank);      // from its own bus, or right after capSoundTo: Oki6295.bank, from now on
void capSoundOkiPin7(bool high);          // from there too, for one beside other chips
void capSoundPair(unsigned chip, uint8_t data);  // and these: an MSM5205's next byte,
void capSoundPairReset(uint8_t off);      // and which of them are in reset, a bit each
void capSoundMap(uint16_t first, uint16_t last, const uint8_t* program);  // a bank of its program, at any time; to be done again after loading a state
uint64_t capSoundNow(void);               // the time, for what is on its bus
unsigned capSoundFrame(uint64_t ticks, int32_t* sums);  // the frame ends: gives how many samples it has, in pairs, for arcSoundFinish
void capSoundLoaded(void);

#endif
