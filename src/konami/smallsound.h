/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The sound chips of Konami's boards with 8-bit processors, as a list: whoever writes to one or reads it says which by its place there, and it is
// brought up to the time of that processor first.

#ifndef ARQCADE_KONAMI_SMALLSOUND_H
#define ARQCADE_KONAMI_SMALLSOUND_H

#include "../board.h"
#include "../discrete/discrete.h"
#include "../k007232.h"

enum { SMALL_CHIPS = 8, SMALL_CAPS = 3 };
enum { SMALL_AGAIN = 0x80, SMALL_SILENT = 0xFF };
enum SmallChipKind {
	SMALL_S_END,
	SMALL_S_PSG,      // an AY-3-8910: port 0 takes a register's number, 1 its data
	SMALL_S_SN,       // an SN76489A or SN76496
	SMALL_S_OPN,      // a YM2203
	SMALL_S_OPNA,     // a YM2608: its drums are in a file of the chip's own (without that there are none), its other samples in `rom`
	SMALL_S_OPM,      // a YM2151
	SMALL_S_OPL,      // a YM3812
	SMALL_S_PCM,      // a 007232: a port to each register
	SMALL_S_SPEECH,   // a µPD7759 with its own ROM: 0 is what to say, 1 /ST, 2 /RESET, and 3 the ROM's bank; reads as 1 while it speaks
	SMALL_S_VLM,      // a VLM5030: 0 is its data, 1 ST, 2 RST, 3 VCU, and 4 which 64 KB of the ROM it has; reads as 1 while it speaks
	SMALL_S_DAC,      // of 8 bits. With `sides` there are two: port 0 is the left speaker's and 1 the right one's
	SMALL_S_SCC,      // a 051649: port n is its address n
	SMALL_S_WAVES,    // a 005289: 0 and 1 are its voices' pins, 2 and 3 TG1 and TG2; LD1 with an address is 1000 and that, LD2 2000 and that
	SMALL_S_OKI,      // an MSM6295
	SMALL_S_ADPCM,    // an MSM5205 with S1 high and S2 low: 0 is the nibble at its pins, and bit 7 its reset; reads as 1 once for each one that it has taken
	SMALL_S_ADM,      // a TC8830F: 0 takes a nibble, 1 is its reset
	SMALL_S_RECORDED, // recorded sounds (src/samples.h) for circuits that nobody has measured, in one row at most: port n starts one on channel n: its
	                  // number, and with SMALL_AGAIN over and over; SMALL_SILENT stops it. Reads as 1 while the channel plays
	SMALL_S_OWN,      // one that only this board has, and that the board runs and saves itself
};
struct SmallChip {
	uint8_t kind;
	bool sides;                                // its two outputs go to two speakers,
	bool swapped;                              // the left one to the right speaker
	bool tied;                                 // a PSG's three are one wire
	uint32_t hertz;
	double gain;                               // as in MAME, whose handbook of levels this follows
	double music;                              // the FM of a YM2203 or a YM2608, where `gain` is its PSG's
	const char* rom;                           // samples, or the pack of recorded sounds. (A VLM5030 without one reads what smallSoundMemory says.)
	const char* const* names;                  // the files in that pack
	uint32_t most;                             // how much of them a VLM5030 can reach; 0 for all
	bool pin7;                                 // an MSM6295's is high
	uint8_t (*in)(unsigned port);              // what drives the ports of a PSG or a YM2203 (a YM2608's only drive)
	void (*out)(unsigned port, uint8_t data);  // and what they drive, or a 007232's pins (port 0)
	void (*asks)(bool on);                     // the interrupt of a YM2203, a YM2608 or a YM3812, for one chip at most
	double ohms;                               // the filter behind each output of a PSG or a YM2203's, or behind an SN76489A: its resistor,
	double farads[SMALL_CAPS];                 // and the capacitors that the board can switch to it, or the one that is always there
	bool filtered;                             // (that one)
	uint32_t load;                             // the resistor from each output of a PSG to ground, where it isn't of 1 k: its level isn't one between
	                                           // silence and the loudest then, but what is on the wire,
	bool curve;                                // by the curves of the transistors in the chip
	bool fine;                                 // each of its steps is a sample, for a circuit that minds when one comes
	void (*run)(struct ArcStream* to, int64_t clocks);  // moves a SMALL_S_OWN on by so many of its clocks,
	uint16_t clocks;                           // of which a sample of it takes so many
	uint8_t stream;                            // for one whose sound goes through the board's circuit: which stream it is there, from 1. The three
};                                             // outputs of a PSG are three streams, and a YM2203's FM is the fourth.
struct SmallCircuit {                          // parts simulated by src/discrete
	const struct ArcNodeEntry* nodes;
	double gain;                               // as in MAME
	bool sides;                                // its first output is for the right speaker and its second for the left
};

// Sets arcOutput.soundRate. What recorded sounds aren't there, problem says: the board runs without them.
bool smallSoundLoad(const struct SmallChip* chips, const struct SmallCircuit* circuit, double rate, char* problem, size_t size);
void smallSoundUnload(void);
void smallSoundMemory(unsigned chip, const uint8_t* data, uint32_t size);  // while a machine is loaded
void smallSoundPower(void);                    // also at the board's reset
void smallSoundWrite(unsigned chip, unsigned port, uint8_t data);
uint8_t smallSoundRead(unsigned chip, unsigned port);
void smallSoundAlarm(void);                    // the time has come at which that chip's interrupt may change
void smallSoundTo(unsigned chip);               // brings it up to now: before a SMALL_S_OWN is changed or asked
void smallSoundVolume(unsigned chip, unsigned voice, uint8_t first, uint8_t second);  // of a 007232
void smallSoundBanks(unsigned chip, unsigned first, unsigned second);
void smallSoundFilter(unsigned chip, unsigned output, unsigned caps);  // a bit for each capacitor that is switched on
void smallSoundNode(int node, uint8_t data);   // an input of the circuit
void smallSoundMute(bool mute);                // nothing is heard, at the amplifier
unsigned smallSoundFrame(uint64_t ticks, int32_t* sums);  // the frame ends: its samples added to sums, and how many they are
void smallSoundLoaded(void);

#endif
