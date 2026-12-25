/* Copyright (c) Aaron Giles, Couriersud, Stephane Humbert, Robbbert, Nicola Salmoria, Norbert Kehrer, David Haywood, Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later */

// What each of the boards of galaxian.c is made of.

#ifndef ARQCADE_GALAXIANSETS_H
#define ARQCADE_GALAXIANSETS_H

#include "galaxianmaps.h"
#include "galaxianvideo.h"

enum GalaxianSounds {          // rows of galaxianSounds
	SILENT, NOISES_GALAXIAN, NOISES_MOONCRST, NOISES_BONGO, PSG_ZIGZAG, PSG_BONGO, PSG_FANTASTC, PSG_MSHUTTLE, SN_BMXSTUNTS, BOARD_CHECKMAN, BOARD_CHECKMAJ,
	BOARD_JUNGSUB, BOARD_KINGBALL, BOARD_SBHOEI, BOARD_FROGGER, BOARD_KONAMI, BOARD_QUAAK, BOARD_SCORPION, BOARD_SFX, BOARD_MONSTERZ, BOARD_EXPLORER, BOARD_AMIGO2,
	BOARD_TAKEOFF, BOARD_SCOBRA, BOARD_HUSTLER, BOARD_MRKOUGAR, BOARD_HOTSHOCK, BOARD_HAREM, BOARD_AD2083, BOARD_DKINGJRV, BOARD_119, PSG_TRIPLEP, SN_RACKNROL,
	SN_HEXPOOLA, GALAXIAN_SOUNDS
};
enum GalaxianNoises { QUIET, AS_GALAXIAN, AS_MOONCRST, AS_BONGO, AS_SBHOEI };  // circuits without a processor
enum GalaxianPins {            // what reads at a PSG's port
	PINS_NOTHING, PINS_LATCH, PINS_TAKEN,  // the sound command; and one whose reading takes the interrupt back
	PINS_TIMER, PINS_CROSSED,              // the sound board's clock; with two of its bits exchanged
	PINS_SWITCHES,
};
struct GalaxianSound {
	uint8_t noises;            // enum GalaxianNoises
	uint32_t processor, psg;   // their clocks
	uint8_t psgs;
	uint8_t pins[2][2];        // enum GalaxianPins: what is at the ports of the first two
	bool filtered;             // Konami's switched capacitors come after them
	float gain;                // of a PSG's channel, or of the SN76489's
	bool mutes;                // the sound control turns everything off
};
extern const struct GalaxianSound galaxianSounds[GALAXIAN_SOUNDS];

enum {                         // flags of a machine
	BOARD_OLD = 1,             // MAME has it among its older drivers
	BOARD_2650 = 2, BOARD_6502 = 4,  // instead of a Z80
	BOARD_HALF = 8, BOARD_QUARTER = 0x10,  // its processor has half the usual 3.072 MHz, or a quarter
	BOARD_SIDAM = 0x20,        // made from 12 MHz
	BOARD_INT = 0x40,          // the blank gives INT, not NMI
	BOARD_TAKEN = 0x80,        // every blank gives INT, which goes when it is taken
	BOARD_SENSE_ASKS = 0x100, BOARD_SENSE_BLANK = 0x200, BOARD_SENSE_PICTURE = 0x400,  // what a 2650's sense input shows
	BOARD_NO_DOG = 0x800, BOARD_LONG_DOG = 0x1000,  // no watchdog, or one of 20 blanks
	BOARD_NARROW = 0x2000,     // five columns of the picture aren't seen
	BOARD_TWO_LISTS = 0x4000, BOARD_FOUR_LISTS = 0x8000,  // of sprites, with the shots elsewhere; four times over
	BOARD_TWO_GENERATORS = 0x10000,  // two lists of sprites, and no shots
	BOARD_BLINKS = 0x20000,    // a 555 turns some of its stars off and on
	BOARD_RATED = 0x40000,     // MAME gives its screen by its pictures a second, not by its dots: its blank comes on time (blank.h)
};
enum GalaxianAnswer {          // what the second PPI's port C reads
	ANSWER_NOTHING, ANSWER_SWITCHES, ANSWER_THEEND, ANSWER_SCRAMMR, ANSWER_SCORPION, ANSWER_RESCUEB,
};
struct GalaxianMachine {
	const char* name;
	uint32_t flags;
	uint8_t map, opcodes, ports, own;   // the main processor's: own is for the two ports that a 2650 names in one byte
	uint8_t soundMap, soundPorts;
	uint8_t sounds, answer;
	uint8_t dots, colors;               // enum GalaxianDots, enum GalaxianColors
};
const struct GalaxianMachine* galaxianMachine(const char* machine, const char* set);  // NULL for one that isn't here
// Its look, and the areas that a set adds to its map by its way: `more` for memory, `ports` for ports (or MAP_NONE)
bool galaxianLook(const struct GalaxianMachine* m, const char* way, struct GalaxianLook* look, uint8_t* more, uint8_t* ports);

#endif
