/* Copyright (c) Aaron Giles, Couriersud, Stephane Humbert, Robbbert, Nicola Salmoria, David Haywood, Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause */

// Where everything is on the boards of galaxian.c: for each address map a list of areas, of which the last one that an address lies in counts, for
// reads and for writes apart.

#ifndef ARQCADE_GALAXIANMAPS_H
#define ARQCADE_GALAXIANMAPS_H

#include <stdbool.h>
#include <stdint.h>

enum GalaxianKind {  // what an area is, and what its number means
	NONE,         // (the area isn't for this direction)
	SAME,         // as in that map
	OPEN,         // reads as what nothing drives
	NOTHING,      // a write that nothing takes
	ROM,          // from there on in the processor's own
	DECODED,      // opcodes, decoded apart
	RAM,          // from there on in the board's
	VIDEO,        // the map's codes
	OBJECT,       // columns, sprites and bullets, from there on
	BANK,         // which bank of ROM
	PORT,         // which of galaxianPorts
	BITS,         // the same, a bit of it to an address
	WATCHDOG,
	PPI,          // which, and in bits 4 to 7 how the address picks its register
	PPIS,         // both at once: which way they are wired
	PSG,          // which one: its data
	PSG_DATA,
	PSG_ADDRESS,
	PSG_EVEN,     // its register's number at the even address
	PSG_ODD,      // or at the odd one
	PSGS,         // all at once: which way they are wired
	LATCH,        // the sound command
	TIMER,        // the sound board's clock
	GUARD,        // enum GalaxianGuard
	VALUE,        // always this
	CONTROL,      // the sound processor's interrupt
	FILTER,       // the switches of Konami's sound board
	ASKS,         // the interrupt let through
	STARS,
	FLIP,         // 1 left and right, 2 up and down
	TILE_BANK,
	BACK,         // 0 on, 1 to 3 a color
	LOCK,         // the coin slots
	LFO,          // one bit of the hum's speed
	NOISE,        // from this output of the noises on
	PITCH,
	OTHER,        // enum GalaxianOther
};
enum GalaxianOther {  // what only some board has
	IS_BANKS, IS_BANK_0, IS_BANK_1, IS_CAVELON, IS_COLUMN_BANKS, IS_COMMAND, IS_DAC, IS_DAM_COLORS, IS_DAM_SPLIT, IS_DKINGJR, IS_FOURIN1, IS_FOURPLAY,
	IS_GUTTANGT, IS_HAREM_BIT, IS_HAREM_CLK, IS_HAREM_RST, IS_K119, IS_K119_NMI, IS_KINGBALL1, IS_KINGBALL2, IS_KINGBALL3, IS_LOWER, IS_ROCK,
	IS_ROCK_SCROLL, IS_ROWS, IS_SAMPLE_RATE, IS_SAMPLE_START, IS_SAMPLE_VOLUME, IS_SBHOEI, IS_SBHOEI_BUSY, IS_SFX, IS_SHIFTER1, IS_SHIFTER2,
	IS_SHOT_COLOR, IS_SHUTTLE_ADDRESS, IS_SHUTTLE_DATA, IS_SHUTTLE_PSG, IS_SN, IS_SPEECH, IS_SUPERBIK, IS_TALKER, IS_TEN_BANK, IS_TEN_SWITCHES,
	IS_VIDEIGHT1, IS_VIDEIGHT2, IS_ZIGZAG_BANKS, IS_ZIGZAG_PSG,
};
enum GalaxianGuard {  // a program checks that it is on its own board
	BY_BULLSDRT, BY_CHECKMAJ, BY_DRIVFRCG, BY_HEXPOOLA, BY_HNCHOLMS, BY_JUMPBUG, BY_SCRAMBLB1, BY_SCRAMBLB2, BY_TRIPLEP1, BY_TRIPLEP2,
};

struct GalaxianArea {
	uint16_t start, end, mirror;   // mirror: the address lines that aren't looked at
	uint8_t reads;
	uint16_t from;
	uint8_t writes;
	uint16_t to;
};
struct GalaxianMap {
	const struct GalaxianArea* areas;
	uint8_t count;
	bool high;                     // what no area answers reads as ones
	uint16_t lines;                // the address lines that there are
};

enum GalaxianMapName {
	MAP_NONE, MAP_GALAXIAN_MAP_DISCRETE, MAP_GALAXIAN_MAP_BASE, MAP_GALAXIAN, MAP_GALARTIC, MAP_PISCES, MAP_LADYBUGG2_OPCODES, MAP_FROGG, MAP_MANDINGARF,
	MAP_BMXSTUNTS, MAP_VICTORYC, MAP_HIGHROLL, MAP_MOONCRST_MAP_DISCRETE, MAP_MOONCRST_MAP_BASE, MAP_MOONQSR_DECRYPTED_OPCODES, MAP_MOONCRST, MAP_FROGGERMC,
	MAP_THEPITM, MAP_PORTER, MAP_SKYBASE, MAP_KONG, MAP_SCORPNMC, MAP_BONGO, MAP_BONGOG, MAP_BONGO_IO, MAP_CKONGG_MAP_BASE, MAP_CKONGG, MAP_BIGKONGGX,
	MAP_CKONGMC, MAP_BAGMANMC, MAP_BAGMANMC_IO, MAP_FANTASTC, MAP_ZIGZAG, MAP_GMGALAX, MAP_OZON1, MAP_OZON1_IO, MAP_THEEND, MAP_NAMENAYO, MAP_FROGGERVD,
	MAP_MANDINKA, MAP_EXPLORER, MAP_ASTROAMB, MAP_SCOBRA, MAP_MIMONKEY, MAP_MIMONSCR, MAP_SCORPION, MAP_CKONGS, MAP_ANTEATERUK, MAP_SPACTRAI, MAP_ANTEATERG,
	MAP_ANTEATERGG, MAP_JUNGSUB, MAP_JUNGSUB_IO, MAP_FROGGER, MAP_TURTLES, MAP_TURPINNV, MAP_AMIGO2, MAP_TURPINS, MAP_SFX, MAP_MONSTERZ, MAP_JUMPBUGBRF,
	MAP_JUMPBUG, MAP_FROGF, MAP_MSHUTTLE, MAP_MSHUTTLE_DECRYPTED_OPCODES, MAP_MSHUTTLE_PORTMAP, MAP_FOURPLAY, MAP_VIDEIGHT, MAP_TENSPOT,
	MAP_SBHOEI_MAP_DISCRETE, MAP_SBHOEI, MAP_FROGGERAM, MAP_GUTTANGT, MAP_GUTTANGTS3, MAP_FROGGER_SOUND, MAP_FROGGER_SOUND_PORTMAP, MAP_KONAMI_SOUND,
	MAP_KONAMI_SOUND_PORTMAP, MAP_MONSTERZ_SOUND, MAP_MONSTERZ_SOUND_PORTMAP, MAP_MONSTERZ_SAMPLE, MAP_CHECKMAN_SOUND, MAP_CHECKMAN_SOUND_PORTMAP,
	MAP_CHECKMAJ_SOUND, MAP_TAKEOFF_SOUND, MAP_TAKEOFF_SOUND_PORTMAP, MAP_SCORPION_SOUND, MAP_SCORPION_SOUND_PORTMAP, MAP_TURPINS_SOUND, MAP_KINGBALL,
	MAP_KINGBALL_SOUND, MAP_KINGBALL_SOUND_PORTMAP, MAP_SFX_SAMPLE, MAP_SFX_SAMPLE_PORTMAP, MAP_SBHOEI_SOUND, MAP_SBHOEI_SOUND_IO, MAP_OLD_MOONCRST,
	MAP_OLD_HUSTLERB3, MAP_OLD_DEVILFSHV, MAP_OLD_JUNGLEKV, MAP_OLD_DKINGJRV, MAP_OLD_DKINGJRV_IO, MAP_OLD_DKINGJRV_AUDIO, MAP_OLD_DKINGJRV_AUDIO_IO,
	MAP_OLD_DINGOV, MAP_OLD_SCRAMBLB, MAP_OLD_SCRAMB_COMMON, MAP_OLD_SCRAMB2, MAP_OLD_SCRAMB3, MAP_OLD_SCRAMBLER, MAP_OLD_SCRAMBLEO, MAP_OLD_4IN1,
	MAP_OLD_DKONGJRM, MAP_OLD_DKONGJRMC, MAP_OLD_TAZZMANG, MAP_OLD_HUNCHBKG, MAP_OLD_SPCWARP, MAP_OLD_HUNCHBKG_DATA, MAP_OLD_SUPERBIKG, MAP_OLD_SUPERBIKG_IO,
	MAP_OLD_SUPERBIKG_DATA, MAP_OLD_DRIVFRCG_MAIN, MAP_OLD_DRIVFRCG_IO, MAP_OLD_RACKNROL, MAP_OLD_RACKNROL_IO, MAP_OLD_HEXPOOLA_IO, MAP_OLD_HEXPOOLA_DATA,
	MAP_OLD_BULLSDRTG_DATA, MAP_OLD_TYPE1, MAP_OLD_TYPE2, MAP_OLD_TAZMANI3, MAP_OLD_HUSTLER, MAP_OLD_HUSTLERB, MAP_OLD_HUSTLERB6, MAP_OLD_MIMONKEYUG,
	MAP_OLD_RESCUEFE, MAP_OLD_MINEFLDFE, MAP_OLD_SCOBRA_SOUND, MAP_OLD_SCOBRA_SOUND_IO, MAP_OLD_HUSTLER_SOUND, MAP_OLD_HUSTLER_SOUND_IO,
	MAP_OLD_HUSTLERB_SOUND, MAP_OLD_HUSTLERB_SOUND_IO, MAP_OLD_SCRAMBLE, MAP_OLD_SCRAMBLE_SOUND, MAP_OLD_SCRAMBLE_SOUND_IO, MAP_OLD_MARS, MAP_OLD_NEWSIN7,
	MAP_OLD_MRKOUGAR, MAP_OLD_HOTSHOCK, MAP_OLD_HUNCHBKS, MAP_OLD_AD2083, MAP_OLD_TRIPLEP, MAP_OLD_TRIPLEP_IO, MAP_OLD_HOTSHOCK_SOUND_IO,
	MAP_OLD_HUNCHBKS_READPORT, MAP_OLD_HAREM, MAP_OLD_DECRYPTED_OPCODES, MAP_OLD_HAREM_SOUND, MAP_OLD_HAREM_SOUND_IO, MAP_OLD_AD2083_SOUND,
	MAP_OLD_AD2083_SOUND_IO, MAP_OLD_DAMBUSTR, MAP_PRG, MAP_SOUND, MAP_SOUND_IO, MAP_ROCKCLIM, MAP_NOLOCK_MORE, MAP_MOONCRGX_MORE, MAP_CHECKMAN_MORE,
	MAP_COMMAND_IO_MORE, MAP_CHECKMAJ_MORE, MAP_DINGO_MORE, MAP_DINGOE_MORE, MAP_MANDINGAEG_MORE, MAP_MANDINGA_MORE, MAP_ATLANTIS_MORE,
	MAP_OLD_SCOBRA_BLUE_MORE, MAP_OLD_STRATGYX_MORE, MAP_OLD_TAZMANI2_MORE, MAP_OLD_MARINER_MORE, MAP_OLD_DARKPLNT_MORE, MAP_OLD_CAVELON_MORE,
	MAP_OLD_NEWSIN7A_MORE,
	GALAXIAN_MAPS
};
extern const struct GalaxianMap galaxianMaps[GALAXIAN_MAPS];
enum { GALAXIAN_PORTS = 11, GALAXIAN_RAM = 0x1000 };
extern const char* const galaxianPorts[GALAXIAN_PORTS];

// The last area that an address is in, for reads or for writes; NULL for none
const struct GalaxianArea* galaxianArea(const struct GalaxianMap* map, uint16_t address, bool writes);
static inline uint16_t galaxianOffset(const struct GalaxianMap* map, const struct GalaxianArea* a, uint16_t address) {
	return (uint16_t) ((address & map->lines & ~a->mirror) - a->start);
}

#endif
