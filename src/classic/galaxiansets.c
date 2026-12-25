/* Copyright (c) Aaron Giles, Couriersud, Stephane Humbert, Robbbert, Nicola Salmoria, Norbert Kehrer, David Haywood, Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After the machine configurations in MAME's galaxian/galaxian.cpp, galaxold.cpp, scobra.cpp, scramble.cpp, scramble_a.cpp, 119.cpp and
 * galaxian_rockclim.cpp (BSD-3-Clause), and dambustr.cpp (GPL-2.0-or-later). */

#include "galaxiansets.h"

#include <string.h>

enum { KONAMI = 1789750, HIGH = 3072000, LOW = 1536000 };  // hertz: 14.318 MHz / 8, 18.432 MHz / 6 and / 12

const struct GalaxianSound galaxianSounds[GALAXIAN_SOUNDS] = {
	[NOISES_GALAXIAN] = { .noises = AS_GALAXIAN },
	[NOISES_MOONCRST] = { .noises = AS_MOONCRST },
	[NOISES_BONGO] = { .noises = AS_BONGO },
	[PSG_ZIGZAG] = { .psg = HIGH, .psgs = 1, .gain = .5f },
	[PSG_BONGO] = { .psg = LOW, .psgs = 1, .pins = { { PINS_SWITCHES } }, .gain = .5f },
	[PSG_FANTASTC] = { .psg = HIGH, .psgs = 2, .gain = .25f },
	[PSG_MSHUTTLE] = { .psg = LOW, .psgs = 1, .gain = .5f },
	[SN_BMXSTUNTS] = { .psg = HIGH, .gain = .5f },
	[BOARD_CHECKMAN] = { .noises = AS_MOONCRST, .processor = 1620000, .psg = KONAMI, .psgs = 1, .gain = .5f },
	[BOARD_CHECKMAJ] = { .processor = 1620000, .psg = 1620000, .psgs = 1, .pins = { { PINS_LATCH } }, .gain = 2 },
	[BOARD_JUNGSUB] = { .processor = HIGH, .psg = LOW, .psgs = 1, .gain = .5f },
	[BOARD_KINGBALL] = { .noises = AS_MOONCRST, .processor = 2500000 },
	[BOARD_SBHOEI] = { .noises = AS_SBHOEI },
	[BOARD_FROGGER] = { .processor = KONAMI, .psg = KONAMI, .psgs = 1, .pins = { { PINS_LATCH, PINS_CROSSED } }, .filtered = true, .mutes = true },
	[BOARD_KONAMI] = { .processor = KONAMI, .psg = KONAMI, .psgs = 2, .pins = { { PINS_LATCH, PINS_TIMER } }, .filtered = true, .mutes = true },
	[BOARD_QUAAK] = { .processor = KONAMI, .psg = KONAMI, .psgs = 2, .pins = { { PINS_LATCH, PINS_CROSSED } }, .filtered = true, .mutes = true },
	[BOARD_SCORPION] = { .processor = KONAMI, .psg = KONAMI, .psgs = 3, .pins = { { PINS_LATCH, PINS_TIMER } }, .filtered = true, .gain = .25f, .mutes = true },
	[BOARD_SFX] = { .processor = KONAMI, .psg = KONAMI, .psgs = 2, .pins = { { PINS_LATCH, PINS_TIMER } }, .filtered = true, .mutes = true },
	[BOARD_MONSTERZ] = { .processor = KONAMI, .psg = KONAMI, .psgs = 2, .pins = { { PINS_LATCH, PINS_TIMER } }, .filtered = true, .mutes = true },
	[BOARD_EXPLORER] = { .processor = 1500000, .psg = 1500000, .psgs = 2, .pins = { { PINS_TAKEN }, { PINS_TIMER } }, .gain = .25f },
	[BOARD_AMIGO2] = { .processor = 1500000, .psg = 1500000, .psgs = 2, .pins = { { PINS_LATCH, PINS_TIMER } }, .gain = .25f, .mutes = true },
	[BOARD_TAKEOFF] = { .processor = 1500000, .psg = 1500000, .psgs = 1, .pins = { { PINS_TAKEN } }, .gain = .25f },
	[BOARD_SCOBRA] = { .processor = KONAMI, .psg = KONAMI, .psgs = 2, .pins = { { PINS_NOTHING }, { PINS_LATCH, PINS_TIMER } }, .gain = .16f, .mutes = true },
	[BOARD_HUSTLER] = { .processor = KONAMI, .psg = KONAMI, .psgs = 1, .pins = { { PINS_LATCH, PINS_CROSSED } }, .gain = .33f, .mutes = true },
	[BOARD_MRKOUGAR] = { .processor = KONAMI, .psg = KONAMI, .psgs = 2, .pins = { { PINS_NOTHING }, { PINS_LATCH, PINS_TIMER } }, .gain = .16f },
	[BOARD_HOTSHOCK] = { .processor = KONAMI, .psg = KONAMI, .psgs = 2, .pins = { { PINS_NOTHING }, { PINS_TAKEN, PINS_TIMER } }, .gain = .33f },
	[BOARD_HAREM] = { .processor = KONAMI, .psg = KONAMI, .psgs = 3, .pins = { { PINS_NOTHING }, { PINS_LATCH, PINS_TIMER } }, .gain = .16f, .mutes = true },
	[BOARD_AD2083] = { .processor = KONAMI, .psg = KONAMI, .psgs = 2, .pins = { { PINS_TIMER }, { PINS_TAKEN } }, .gain = 1 },
	[BOARD_DKINGJRV] = { .processor = LOW, .psg = LOW, .psgs = 1, .gain = .5f },
	[BOARD_119] = { .processor = 4000000, .psg = 2000000, .psgs = 1, .gain = .25f },
	[PSG_TRIPLEP] = { .psg = LOW, .psgs = 1, .gain = 1 },
	[SN_RACKNROL] = { .psg = HIGH, .gain = 1 },
	[SN_HEXPOOLA] = { .psg = HIGH, .gain = 1 },
};

// The name, flags; its maps: memory, opcodes, ports, a 2650's own ports, the sound processor's memory and ports; its sounds; what the second PPI
// reads; tiles; colors
static const struct GalaxianMachine machines[] = {
	{ "galaxian", 0, MAP_GALAXIAN, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "galartic", 0, MAP_GALARTIC, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "highroll", 0, MAP_HIGHROLL, MAP_MOONQSR_DECRYPTED_OPCODES, 0, 0, 0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "guttangt", 0, MAP_GUTTANGT, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "guttangts3", 0, MAP_GUTTANGTS3, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "bmxstunts", BOARD_6502 | BOARD_HALF | BOARD_INT, MAP_BMXSTUNTS, 0, 0, 0, 0, 0, SN_BMXSTUNTS, 0, 0, 0 },
	{ "victoryc", 0, MAP_VICTORYC, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "spactrai", 0, MAP_SPACTRAI, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "pisces", 0, MAP_PISCES, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "pacmanbl", 0, MAP_GALAXIAN, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, DOTS_GFX2, 0 },
	{ "ladybugg2", 0, MAP_PISCES, MAP_LADYBUGG2_OPCODES, 0, 0, 0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "tenspot", 0, MAP_TENSPOT, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, DOTS_TENSPOT, 0 },
	{ "devilfshg", BOARD_INT, MAP_GALAXIAN, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, DOTS_GFX2, 0 },
	{ "zigzag", BOARD_TWO_GENERATORS, MAP_ZIGZAG, 0, 0, 0, 0, 0, PSG_ZIGZAG, 0, DOTS_GFX2, 0 },
	{ "gmgalax", 0, MAP_GMGALAX, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, DOTS_16_COLORS, 0 },
	{ "fourplay", 0, MAP_FOURPLAY, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, DOTS_16_COLORS, 0 },
	{ "videight", 0, MAP_VIDEIGHT, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, DOTS_VIDEIGHT, 0 },
	{ "mooncrst", 0, MAP_MOONCRST, 0, 0, 0, 0, 0, NOISES_MOONCRST, 0, 0, 0 },
	{ "eagle", 0, MAP_MOONCRST, 0, 0, 0, 0, 0, NOISES_MOONCRST, 0, 0, COLORS_EAGLE },
	{ "moonqsr", 0, MAP_MOONCRST, MAP_MOONQSR_DECRYPTED_OPCODES, 0, 0, 0, 0, NOISES_MOONCRST, 0, 0, 0 },
	{ "thepitm", 0, MAP_THEPITM, 0, 0, 0, 0, 0, NOISES_MOONCRST, 0, 0, 0 },
	{ "bongo", 0, MAP_BONGO, 0, MAP_BONGO_IO, 0, 0, 0, PSG_BONGO, 0, 0, 0 },
	{ "bongog", 0, MAP_BONGOG, 0, 0, 0, 0, 0, NOISES_BONGO, 0, 0, 0 },
	{ "ckongg", 0, MAP_CKONGG, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "ckongmc", 0, MAP_CKONGMC, 0, 0, 0, 0, 0, NOISES_MOONCRST, 0, 0, 0 },
	{ "bigkonggx", 0, MAP_BIGKONGGX, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "bagmanmc", BOARD_INT, MAP_BAGMANMC, 0, MAP_BAGMANMC_IO, 0, 0, 0, NOISES_MOONCRST, 0, 0, 0 },
	{ "porter", 0, MAP_PORTER, 0, 0, 0, 0, 0, NOISES_MOONCRST, 0, 0, 0 },
	{ "skybase", 0, MAP_SKYBASE, 0, 0, 0, 0, 0, NOISES_MOONCRST, 0, 0, 0 },
	{ "kong", 0, MAP_KONG, 0, 0, 0, 0, 0, NOISES_MOONCRST, 0, 0, 0 },
	{ "fantastc", BOARD_TWO_LISTS, MAP_FANTASTC, 0, 0, 0, 0, 0, PSG_FANTASTC, 0, 0, 0 },
	{ "timefgtr", BOARD_TWO_LISTS | BOARD_FOUR_LISTS, MAP_FANTASTC, 0, 0, 0, 0, 0, PSG_FANTASTC, 0, 0, 0 },
	{ "jumpbug", BOARD_NO_DOG, MAP_JUMPBUG, 0, 0, 0, 0, 0, PSG_BONGO, 0, 0, 0 },
	{ "jumpbugbrf", BOARD_NO_DOG, MAP_JUMPBUGBRF, 0, 0, 0, 0, 0, SILENT, 0, 0, 0 },
	{ "checkman", 0, MAP_MOONCRST, 0, 0, 0, MAP_CHECKMAN_SOUND, MAP_CHECKMAN_SOUND_PORTMAP, BOARD_CHECKMAN, 0, 0, 0 },
	{ "checkmaj", 0, MAP_GALAXIAN_MAP_BASE, 0, 0, 0, MAP_CHECKMAJ_SOUND, 0, BOARD_CHECKMAJ, 0, 0, 0 },
	{ "mshuttle", BOARD_INT, MAP_MSHUTTLE, MAP_MSHUTTLE_DECRYPTED_OPCODES, MAP_MSHUTTLE_PORTMAP, 0, 0, 0, PSG_MSHUTTLE, 0, 0, 0 },
	{ "kingball", 0, MAP_KINGBALL, 0, 0, 0, MAP_KINGBALL_SOUND, MAP_KINGBALL_SOUND_PORTMAP, BOARD_KINGBALL, 0, 0, 0 },
	{ "frogger", 0, MAP_FROGGER, 0, 0, 0, MAP_FROGGER_SOUND, MAP_FROGGER_SOUND_PORTMAP, BOARD_FROGGER, ANSWER_SWITCHES, 0, 0 },
	{ "froggermc", 0, MAP_FROGGERMC, 0, 0, 0, MAP_FROGGER_SOUND, MAP_FROGGER_SOUND_PORTMAP, BOARD_FROGGER, 0, 0, 0 },
	{ "froggers", 0, MAP_THEEND, 0, 0, 0, MAP_FROGGER_SOUND, MAP_FROGGER_SOUND_PORTMAP, BOARD_FROGGER, ANSWER_SWITCHES, 0, 0 },
	{ "frogf", 0, MAP_FROGF, 0, 0, 0, MAP_FROGGER_SOUND, MAP_FROGGER_SOUND_PORTMAP, BOARD_FROGGER, ANSWER_SWITCHES, 0, 0 },
	{ "frogg", 0, MAP_FROGG, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "froggervd", 0, MAP_FROGGERVD, 0, 0, 0, MAP_FROGGER_SOUND, MAP_FROGGER_SOUND_PORTMAP, BOARD_FROGGER, ANSWER_SWITCHES, 0, 0 },
	{ "quaak", 0, MAP_SCOBRA, 0, 0, 0, MAP_KONAMI_SOUND, MAP_KONAMI_SOUND_PORTMAP, BOARD_QUAAK, ANSWER_SWITCHES, 0, 0 },
	{ "froggeram", 0, MAP_FROGGERAM, 0, 0, 0, MAP_KONAMI_SOUND, MAP_KONAMI_SOUND_PORTMAP, BOARD_KONAMI, ANSWER_SWITCHES, 0, 0 },
	{ "turtles", 0, MAP_TURTLES, 0, 0, 0, MAP_KONAMI_SOUND, MAP_KONAMI_SOUND_PORTMAP, BOARD_KONAMI, ANSWER_SWITCHES, 0, 0 },
	{ "turpins", 0, MAP_TURPINS, 0, 0, 0, MAP_TURPINS_SOUND, MAP_KONAMI_SOUND_PORTMAP, BOARD_KONAMI, ANSWER_SWITCHES, 0, 0 },
	{ "turpinnv", 0, MAP_TURPINNV, 0, 0, 0, MAP_KONAMI_SOUND, MAP_KONAMI_SOUND_PORTMAP, BOARD_KONAMI, ANSWER_SWITCHES, 0, 0 },
	{ "mandingarf", 0, MAP_MANDINGARF, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "amigo2", BOARD_SIDAM, MAP_AMIGO2, 0, 0, 0, MAP_KONAMI_SOUND, MAP_KONAMI_SOUND_PORTMAP, BOARD_AMIGO2, 0, 0, 0 },
	{ "scramble", BOARD_BLINKS, MAP_THEEND, 0, 0, 0, MAP_KONAMI_SOUND, MAP_KONAMI_SOUND_PORTMAP, BOARD_KONAMI, ANSWER_THEEND, 0, 0 },
	{ "mandinka", BOARD_BLINKS, MAP_MANDINKA, 0, 0, 0, MAP_KONAMI_SOUND, MAP_KONAMI_SOUND_PORTMAP, BOARD_KONAMI, ANSWER_SWITCHES, 0, 0 },
	{ "theend", 0, MAP_THEEND, 0, 0, 0, MAP_KONAMI_SOUND, MAP_KONAMI_SOUND_PORTMAP, BOARD_KONAMI, ANSWER_THEEND, 0, 0 },
	{ "takeoff", BOARD_SIDAM, MAP_EXPLORER, 0, 0, 0, MAP_TAKEOFF_SOUND, MAP_TAKEOFF_SOUND_PORTMAP, BOARD_TAKEOFF, 0, 0, 0 },
	{ "explorer", BOARD_SIDAM, MAP_EXPLORER, 0, 0, 0, MAP_KONAMI_SOUND, MAP_KONAMI_SOUND_PORTMAP, BOARD_EXPLORER, 0, 0, 0 },
	{ "scrammr", BOARD_BLINKS, MAP_THEEND, 0, 0, 0, MAP_KONAMI_SOUND, MAP_KONAMI_SOUND_PORTMAP, BOARD_KONAMI, ANSWER_SCRAMMR, 0, 0 },
	{ "astroamb", 0, MAP_ASTROAMB, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "ozon1", BOARD_NO_DOG, MAP_OZON1, 0, MAP_OZON1_IO, 0, 0, 0, PSG_BONGO, 0, 0, 0 },
	{ "ckongs", BOARD_BLINKS, MAP_CKONGS, 0, 0, 0, MAP_KONAMI_SOUND, MAP_KONAMI_SOUND_PORTMAP, BOARD_KONAMI, ANSWER_SWITCHES, 0, 0 },
	{ "jungsub", 0, MAP_JUNGSUB, 0, MAP_JUNGSUB_IO, 0, MAP_CHECKMAN_SOUND, MAP_CHECKMAN_SOUND_PORTMAP, BOARD_JUNGSUB, 0, 0, 0 },
	{ "scorpion", BOARD_BLINKS, MAP_SCORPION, 0, 0, 0, MAP_SCORPION_SOUND, MAP_SCORPION_SOUND_PORTMAP, BOARD_SCORPION, ANSWER_SCORPION, 0, 0 },
	{ "scorpnmc", 0, MAP_SCORPNMC, 0, 0, 0, 0, 0, NOISES_MOONCRST, 0, 0, 0 },
	{ "sfx", BOARD_NO_DOG | BOARD_NARROW | BOARD_BLINKS, MAP_SFX, 0, 0, 0, MAP_KONAMI_SOUND, MAP_KONAMI_SOUND_PORTMAP, BOARD_SFX, ANSWER_SWITCHES, 0, 0 },
	{ "monsterz", BOARD_NO_DOG | BOARD_NARROW | BOARD_BLINKS, MAP_MONSTERZ, 0, 0, 0, MAP_MONSTERZ_SOUND, MAP_MONSTERZ_SOUND_PORTMAP,
		BOARD_MONSTERZ, ANSWER_SWITCHES, 0, 0 },
	{ "scobra", BOARD_BLINKS, MAP_SCOBRA, 0, 0, 0, MAP_KONAMI_SOUND, MAP_KONAMI_SOUND_PORTMAP, BOARD_KONAMI, ANSWER_SWITCHES, 0, 0 },
	{ "moonwar", BOARD_BLINKS, MAP_SCOBRA, 0, 0, 0, MAP_KONAMI_SOUND, MAP_KONAMI_SOUND_PORTMAP, BOARD_KONAMI, ANSWER_SWITCHES, 0, COLORS_MOONWAR },
	{ "mimonkey", BOARD_BLINKS, MAP_MIMONKEY, 0, 0, 0, MAP_KONAMI_SOUND, MAP_KONAMI_SOUND_PORTMAP, BOARD_KONAMI, ANSWER_SWITCHES, 0, 0 },
	{ "mimonscr", BOARD_BLINKS, MAP_MIMONSCR, 0, 0, 0, MAP_KONAMI_SOUND, MAP_KONAMI_SOUND_PORTMAP, BOARD_KONAMI, ANSWER_SWITCHES, 0, 0 },
	{ "anteater", BOARD_BLINKS, MAP_SCOBRA, 0, 0, 0, MAP_KONAMI_SOUND, MAP_KONAMI_SOUND_PORTMAP, BOARD_KONAMI, ANSWER_SWITCHES, 0, 0 },
	{ "anteateruk", BOARD_BLINKS, MAP_ANTEATERUK, 0, 0, 0, MAP_KONAMI_SOUND, MAP_KONAMI_SOUND_PORTMAP, BOARD_KONAMI, ANSWER_SWITCHES, 0, 0 },
	{ "anteaterg", BOARD_BLINKS, MAP_ANTEATERG, 0, 0, 0, MAP_KONAMI_SOUND, MAP_KONAMI_SOUND_PORTMAP, BOARD_KONAMI, ANSWER_SWITCHES, 0, 0 },
	{ "anteatergg", 0, MAP_ANTEATERGG, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "namenayo", 0, MAP_NAMENAYO, 0, 0, 0, MAP_KONAMI_SOUND, MAP_KONAMI_SOUND_PORTMAP, BOARD_KONAMI, ANSWER_SWITCHES, DOTS_NAMENAYO, 0 },
	{ "sbhoei", BOARD_LONG_DOG, MAP_SBHOEI, 0, 0, 0, MAP_SBHOEI_SOUND, MAP_SBHOEI_SOUND_IO, BOARD_SBHOEI, 0, 0, COLORS_SBHOEI },
	{ "_119", BOARD_NO_DOG, MAP_PRG, 0, 0, 0, MAP_SOUND, MAP_SOUND_IO, BOARD_119, 0, DOTS_119, 0 },
	{ "rockclim", 0, MAP_ROCKCLIM, 0, 0, 0, 0, 0, NOISES_MOONCRST, 0, 0, 0 },
	// What MAME has among its older drivers
	{ "mooncrst", BOARD_OLD, MAP_OLD_MOONCRST, 0, 0, 0, 0, 0, NOISES_MOONCRST, 0, 0, 0 },
	{ "scramblb", BOARD_OLD, MAP_OLD_SCRAMBLB, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "scramb2", BOARD_OLD, MAP_OLD_SCRAMB2, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "scramb3", BOARD_OLD, MAP_OLD_SCRAMB3, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "scrambler", BOARD_OLD, MAP_OLD_SCRAMBLER, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "scrambleo", BOARD_OLD, MAP_OLD_SCRAMBLEO, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "_4in1", BOARD_OLD, MAP_OLD_4IN1, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, DOTS_4IN1, 0 },
	{ "dkongjrm", BOARD_OLD, MAP_OLD_DKONGJRM, 0, 0, 0, 0, 0, NOISES_MOONCRST, 0, 0, 0 },
	{ "dkongjrmc", BOARD_OLD, MAP_OLD_DKONGJRMC, 0, 0, 0, 0, 0, NOISES_MOONCRST, 0, 0, 0 },
	{ "tazzmang", BOARD_OLD, MAP_OLD_TAZZMANG, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "videotron", BOARD_OLD, MAP_OLD_HUSTLERB3, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "devilfshv", BOARD_OLD, MAP_OLD_DEVILFSHV, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, DOTS_GFX2, 0 },
	{ "dkingjrv", BOARD_OLD, MAP_OLD_DKINGJRV, 0, MAP_OLD_DKINGJRV_IO, 0, MAP_OLD_DKINGJRV_AUDIO, MAP_OLD_DKINGJRV_AUDIO_IO, BOARD_DKINGJRV, 0, DOTS_GFX2, 0 },
	{ "dingov", BOARD_OLD, MAP_OLD_DINGOV, 0, MAP_OLD_DKINGJRV_IO, 0, MAP_OLD_DKINGJRV_AUDIO, MAP_OLD_DKINGJRV_AUDIO_IO, BOARD_DKINGJRV, 0, 0, 0 },
	{ "junglekv", BOARD_OLD, MAP_OLD_JUNGLEKV, 0, MAP_OLD_DKINGJRV_IO, 0, MAP_OLD_DKINGJRV_AUDIO, MAP_OLD_DKINGJRV_AUDIO_IO, BOARD_DKINGJRV, 0, DOTS_GFX2, 0 },
	{ "hunchbkg", BOARD_OLD | BOARD_2650 | BOARD_HALF | BOARD_SENSE_ASKS, MAP_OLD_HUNCHBKG, 0, 0, MAP_OLD_HUNCHBKG_DATA, 0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "spcwarp", BOARD_OLD | BOARD_2650 | BOARD_HALF | BOARD_SENSE_ASKS, MAP_OLD_SPCWARP, 0, 0, MAP_OLD_HUNCHBKG_DATA, 0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "superbikg", BOARD_OLD | BOARD_2650 | BOARD_HALF | BOARD_SENSE_ASKS, MAP_OLD_SUPERBIKG, 0, MAP_OLD_SUPERBIKG_IO, MAP_OLD_SUPERBIKG_DATA,
		0, 0, NOISES_GALAXIAN, 0, 0, 0 },
	{ "drivfrcg", BOARD_OLD | BOARD_RATED | BOARD_2650 | BOARD_TAKEN | BOARD_SENSE_BLANK, MAP_OLD_DRIVFRCG_MAIN, 0, MAP_OLD_DRIVFRCG_IO, 0, 0, 0,
		NOISES_GALAXIAN, 0, DOTS_16_COLORS, 0 },
	{ "racknrol", BOARD_OLD | BOARD_2650 | BOARD_TAKEN | BOARD_SENSE_PICTURE, MAP_OLD_RACKNROL, 0, MAP_OLD_RACKNROL_IO, 0, 0, 0, SN_RACKNROL, 0, 0, 0 },
	{ "hexpoola", BOARD_OLD | BOARD_2650 | BOARD_TAKEN | BOARD_SENSE_PICTURE, MAP_OLD_RACKNROL, 0, MAP_OLD_HEXPOOLA_IO, MAP_OLD_HEXPOOLA_DATA,
		0, 0, SN_HEXPOOLA, 0, 0, 0 },
	{ "bullsdrtg", BOARD_OLD | BOARD_2650 | BOARD_TAKEN | BOARD_SENSE_PICTURE, MAP_OLD_RACKNROL, 0, MAP_OLD_HEXPOOLA_IO,
		MAP_OLD_BULLSDRTG_DATA, 0, 0, SN_HEXPOOLA, 0, 0, 0 },
	{ "type2", BOARD_OLD | BOARD_RATED, MAP_OLD_TYPE2, 0, 0, 0, MAP_OLD_SCOBRA_SOUND, MAP_OLD_SCOBRA_SOUND_IO, BOARD_SCOBRA, 0, 0, 0 },
	{ "tazmani3", BOARD_OLD | BOARD_RATED, MAP_OLD_TAZMANI3, 0, 0, 0, MAP_OLD_SCOBRA_SOUND, MAP_OLD_SCOBRA_SOUND_IO, BOARD_SCOBRA, 0, 0, 0 },
	{ "stratgyx", BOARD_OLD | BOARD_RATED, MAP_OLD_TYPE2, 0, 0, 0, MAP_OLD_SCOBRA_SOUND, MAP_OLD_SCOBRA_SOUND_IO, BOARD_SCOBRA, ANSWER_SWITCHES, 0, 0 },
	{ "darkplnt", BOARD_OLD | BOARD_RATED, MAP_OLD_TYPE2, 0, 0, 0, MAP_OLD_SCOBRA_SOUND, MAP_OLD_SCOBRA_SOUND_IO, BOARD_SCOBRA, 0, 0, COLORS_DARKPLNT },
	{ "rescue", BOARD_OLD | BOARD_RATED, MAP_OLD_TYPE1, 0, 0, 0, MAP_OLD_SCOBRA_SOUND, MAP_OLD_SCOBRA_SOUND_IO, BOARD_SCOBRA, 0, 0, 0 },
	{ "rescueb", BOARD_OLD | BOARD_RATED, MAP_OLD_TYPE1, 0, 0, 0, MAP_OLD_SCOBRA_SOUND, MAP_OLD_SCOBRA_SOUND_IO, BOARD_SCOBRA, ANSWER_RESCUEB, 0, 0 },
	{ "rescuefe", BOARD_OLD | BOARD_RATED, MAP_OLD_RESCUEFE, 0, 0, 0, MAP_OLD_SCOBRA_SOUND, MAP_OLD_SCOBRA_SOUND_IO, BOARD_SCOBRA, 0, 0, 0 },
	{ "minefld", BOARD_OLD | BOARD_RATED, MAP_OLD_TYPE1, 0, 0, 0, MAP_OLD_SCOBRA_SOUND, MAP_OLD_SCOBRA_SOUND_IO, BOARD_SCOBRA, 0, 0, 0 },
	{ "minefldfe", BOARD_OLD | BOARD_RATED, MAP_OLD_MINEFLDFE, 0, 0, 0, MAP_OLD_SCOBRA_SOUND, MAP_OLD_SCOBRA_SOUND_IO, BOARD_SCOBRA, 0, 0, 0 },
	{ "hustler", BOARD_OLD | BOARD_RATED, MAP_OLD_HUSTLER, 0, 0, 0, MAP_OLD_HUSTLER_SOUND, MAP_OLD_HUSTLER_SOUND_IO, BOARD_HUSTLER, 0, 0, 0 },
	{ "hustlerb", BOARD_OLD | BOARD_RATED, MAP_OLD_HUSTLERB, 0, 0, 0, MAP_OLD_HUSTLERB_SOUND, MAP_OLD_HUSTLERB_SOUND_IO, BOARD_HUSTLER, 0, 0, 0 },
	{ "hustlerb4", BOARD_OLD | BOARD_RATED, MAP_OLD_HUSTLERB, 0, 0, 0, MAP_OLD_HUSTLER_SOUND, MAP_OLD_HUSTLER_SOUND_IO, BOARD_HUSTLER, 0, 0, 0 },
	{ "hustlerb6", BOARD_OLD | BOARD_RATED | BOARD_NO_DOG, MAP_OLD_HUSTLERB6, 0, 0, 0, MAP_OLD_HUSTLER_SOUND, MAP_OLD_HUSTLER_SOUND_IO, BOARD_HUSTLER, 0, 0, 0 },
	{ "mimonkeyug", BOARD_OLD | BOARD_RATED, MAP_OLD_MIMONKEYUG, 0, 0, 0, 0, 0, SILENT, 0, 0, 0 },
	{ "triplep", BOARD_OLD | BOARD_RATED, MAP_OLD_TRIPLEP, 0, MAP_OLD_TRIPLEP_IO, 0, 0, 0, PSG_TRIPLEP, 0, 0, 0 },
	{ "mariner", BOARD_OLD | BOARD_RATED, MAP_OLD_TRIPLEP, 0, MAP_OLD_TRIPLEP_IO, 0, 0, 0, PSG_TRIPLEP, 0, 0, 0 },
	{ "mars", BOARD_OLD | BOARD_RATED, MAP_OLD_MARS, 0, 0, 0, MAP_OLD_SCRAMBLE_SOUND, MAP_OLD_SCRAMBLE_SOUND_IO, BOARD_SCOBRA, ANSWER_SWITCHES, 0, 0 },
	{ "devilfsh", BOARD_OLD | BOARD_RATED, MAP_OLD_MARS, 0, 0, 0, MAP_OLD_SCRAMBLE_SOUND, MAP_OLD_SCRAMBLE_SOUND_IO, BOARD_SCOBRA, ANSWER_SWITCHES, DOTS_DEVILFSH, 0 },
	{ "newsin7", BOARD_OLD | BOARD_RATED | BOARD_TAKEN, MAP_OLD_NEWSIN7, 0, 0, 0, MAP_OLD_SCRAMBLE_SOUND, MAP_OLD_SCRAMBLE_SOUND_IO, BOARD_SCOBRA,
		ANSWER_SWITCHES, DOTS_NEWSIN7, 0 },
	{ "mrkougar", BOARD_OLD | BOARD_RATED, MAP_OLD_MRKOUGAR, 0, 0, 0, MAP_OLD_SCRAMBLE_SOUND, MAP_OLD_SCRAMBLE_SOUND_IO, BOARD_MRKOUGAR, 0, DOTS_MRKOUGAR, 0 },
	{ "mrkougb", BOARD_OLD | BOARD_RATED, MAP_OLD_MRKOUGAR, 0, 0, 0, MAP_OLD_SCRAMBLE_SOUND, MAP_OLD_SCRAMBLE_SOUND_IO, BOARD_MRKOUGAR, 0, 0, 0 },
	{ "hotshock", BOARD_OLD | BOARD_RATED, MAP_OLD_HOTSHOCK, 0, 0, 0, MAP_OLD_SCRAMBLE_SOUND, MAP_OLD_HOTSHOCK_SOUND_IO, BOARD_HOTSHOCK, 0, 0, 0 },
	{ "hunchbks", BOARD_OLD | BOARD_RATED | BOARD_2650 | BOARD_TAKEN | BOARD_SENSE_BLANK, MAP_OLD_HUNCHBKS, 0, MAP_OLD_HUNCHBKS_READPORT, 0,
		MAP_OLD_SCRAMBLE_SOUND, MAP_OLD_SCRAMBLE_SOUND_IO, BOARD_SCOBRA, 0, 0, 0 },
	{ "hncholms", BOARD_OLD | BOARD_RATED | BOARD_2650 | BOARD_QUARTER | BOARD_TAKEN | BOARD_SENSE_BLANK, MAP_OLD_HUNCHBKS, 0, MAP_OLD_HUNCHBKS_READPORT, 0,
		MAP_OLD_SCRAMBLE_SOUND, MAP_OLD_SCRAMBLE_SOUND_IO, BOARD_SCOBRA, 0, 0, 0 },
	{ "cavelon", BOARD_OLD | BOARD_RATED, MAP_OLD_SCRAMBLE, 0, 0, 0, MAP_OLD_SCRAMBLE_SOUND, MAP_OLD_SCRAMBLE_SOUND_IO, BOARD_SCOBRA, 0, 0, 0 },
	{ "ad2083", BOARD_OLD | BOARD_RATED, MAP_OLD_AD2083, 0, 0, 0, MAP_OLD_AD2083_SOUND, MAP_OLD_AD2083_SOUND_IO, BOARD_AD2083, 0, 0, 0 },
	{ "harem", BOARD_OLD | BOARD_RATED, MAP_OLD_HAREM, MAP_OLD_DECRYPTED_OPCODES, 0, 0, MAP_OLD_HAREM_SOUND, MAP_OLD_HAREM_SOUND_IO, BOARD_HAREM, 0, 0, 0 },
	{ "dambustr", BOARD_OLD | BOARD_RATED, MAP_OLD_DAMBUSTR, 0, 0, 0, 0, 0, NOISES_GALAXIAN, 0, DOTS_GALAXIAN, COLORS_DAMBUSTR },
};

const struct GalaxianMachine* galaxianMachine(const char* machine, const char* set) {
	bool const older = !strcmp(set, "vpool");  // (two machines have one name, and only this set is of the older)
	const struct GalaxianMachine* found = NULL;
	for (unsigned i = 0; i < sizeof(machines) / sizeof(*machines); i++) {
		if (!strcmp(machine, machines[i].name) && (!found || older)) {
			found = &machines[i];
		}
	}
	return found;
}

// How it is drawn: by a set's way for the newer family, by the machine for the older. After the name: where more bits of a tile's and of a sprite's
// number are from, shots, background, flags; then for the older family how many sprites there are, and where; for the newer one what its map has more
static const struct Way {
	const char* name;
	struct { uint8_t tiles, sprites, shots, back, flags; } look;
	uint8_t more, ports;
} ways[] = {
	{ "nolock", { 0, 0, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, MAP_NOLOCK_MORE, 0 },
	{ "warofbugg", { 0, 0, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, MAP_NOLOCK_MORE, 0 },
	{ "pacmanbl", { 0, 0, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, MAP_NOLOCK_MORE, 0 },
	{ "ghostmun", { 0, 0, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, MAP_NOLOCK_MORE, 0 },
	{ "crazym", { 0, EXTRA_UPPER, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, MAP_NOLOCK_MORE, 0 },
	{ "azurian", { 0, 0, SHOTS_SCRAMBLE, BACK_GALAXIAN, 0 }, MAP_NOLOCK_MORE, 0 },
	{ "gmgalax", { EXTRA_BAGMANMC, EXTRA_BAGMANMC, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0 },
	{ "bagmanmc", { EXTRA_BAGMANMC, EXTRA_BAGMANMC, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0 },
	{ "pisces", { EXTRA_PISCES, EXTRA_PISCES, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0 },
	{ "fourplay", { EXTRA_PISCES, EXTRA_PISCES, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0 },
	{ "videight", { EXTRA_VIDEIGHT, EXTRA_VIDEIGHT, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0 },
	{ "batman2", { EXTRA_BATMAN2, EXTRA_UPPER, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0 },
	{ "ladybugg2", { EXTRA_BATMAN2, EXTRA_UPPER, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0 },
	{ "bmxstunts", { 0, EXTRA_BMXSTUNTS, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0 },
	{ "guttangt", { 0, EXTRA_UPPER, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0 },
	{ "guttangts3", { 0, EXTRA_UPPER, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0 },
	{ "sbhoei", { EXTRA_SBHOEI, EXTRA_SBHOEI, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0 },
	{ "mooncrst", { EXTRA_MOONCRST, EXTRA_MOONCRST, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0 },
	{ "mooncrsu", { EXTRA_MOONCRST, EXTRA_MOONCRST, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0 },
	{ "mooncrgx", { EXTRA_MOONCRST, EXTRA_MOONCRST, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, MAP_MOONCRGX_MORE, 0 },
	{ "moonqsr", { EXTRA_MOONQSR, EXTRA_MOONQSR, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0 },
	{ "checkman", { EXTRA_MOONCRST, EXTRA_MOONCRST, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, MAP_CHECKMAN_MORE, MAP_COMMAND_IO_MORE },
	{ "dingoe", { EXTRA_MOONCRST, EXTRA_MOONCRST, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, MAP_DINGOE_MORE, MAP_COMMAND_IO_MORE },
	{ "checkmaj", { 0, 0, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, MAP_CHECKMAJ_MORE, 0 },
	{ "dingo", { 0, 0, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, MAP_DINGO_MORE, 0 },
	{ "zigzag", { 0, 0, SHOTS_NONE, BACK_GALAXIAN, 0 }, 0, 0 },
	{ "jumpbug", { EXTRA_JUMPBUG, EXTRA_JUMPBUG, SHOTS_SCRAMBLE, BACK_JUMPBUG, 0 }, 0, 0 },
	{ "jumpbugbc", { EXTRA_JUMPBUG, EXTRA_JUMPBUG, SHOTS_SCRAMBLE, BACK_JUMPBUG, 0 }, 0, 0 },
	{ "kong", { 0, EXTRA_UPPER, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0 },
	{ "mshuttle", { EXTRA_MSHUTTLE, EXTRA_MSHUTTLE, SHOTS_MSHUTTLE, BACK_GALAXIAN, 0 }, 0, 0 },
	{ "mshuttlj", { EXTRA_MSHUTTLE, EXTRA_MSHUTTLE, SHOTS_MSHUTTLE, BACK_GALAXIAN, 0 }, 0, 0 },
	{ "fantastc", { 0, EXTRA_UPPER, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0 },
	{ "timefgtr", { 0, EXTRA_UPPER, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0 },
	{ "theend", { 0, 0, SHOTS_THEEND, BACK_GALAXIAN, 0 }, 0, 0 },
	{ "scramble", { 0, 0, SHOTS_SCRAMBLE, BACK_SCRAMBLE, 0 }, 0, 0 },
	{ "scobra", { 0, 0, SHOTS_SCRAMBLE, BACK_SCRAMBLE, 0 }, 0, 0 },
	{ "scobrae", { 0, 0, SHOTS_SCRAMBLE, BACK_SCRAMBLE, 0 }, 0, 0 },
	{ "losttomb", { 0, 0, SHOTS_SCRAMBLE, BACK_SCRAMBLE, 0 }, 0, 0 },
	{ "superbon", { 0, 0, SHOTS_SCRAMBLE, BACK_SCRAMBLE, 0 }, 0, 0 },
	{ "jungsub", { 0, 0, SHOTS_SCRAMBLE, BACK_SCRAMBLE, 0 }, 0, 0 },
	{ "mandingaeg", { 0, 0, SHOTS_SCRAMBLE, BACK_SCRAMBLE, 0 }, MAP_MANDINGAEG_MORE, 0 },
	{ "mandinga", { 0, 0, SHOTS_SCRAMBLE, BACK_SCRAMBLE, 0 }, MAP_MANDINGA_MORE, 0 },
	{ "atlantis", { 0, 0, SHOTS_SCRAMBLE, BACK_SCRAMBLE, 0 }, MAP_ATLANTIS_MORE, 0 },
	{ "calipso", { 0, EXTRA_CALIPSO, SHOTS_SCRAMBLE, BACK_SCRAMBLE, 0 }, 0, 0 },
	{ "ckongs", { 0, EXTRA_MSHUTTLE, SHOTS_SCRAMBLE, BACK_SCRAMBLE, 0 }, 0, 0 },
	{ "ckonggx", { 0, EXTRA_MSHUTTLE, SHOTS_SCRAMBLE, BACK_SCRAMBLE, 0 }, 0, 0 },
	{ "bigkonggx", { 0, EXTRA_MSHUTTLE, SHOTS_SCRAMBLE, BACK_SCRAMBLE, 0 }, 0, 0 },
	{ "mimonkey", { EXTRA_MIMONKEY, EXTRA_MIMONKEY, SHOTS_SCRAMBLE, BACK_SCRAMBLE, 0 }, 0, 0 },
	{ "mimonkeyb", { EXTRA_MIMONKEY, EXTRA_MIMONKEY, SHOTS_SCRAMBLE, BACK_SCRAMBLE, 0 }, 0, 0 },
	{ "scorpion", { EXTRA_BATMAN2, EXTRA_UPPER, SHOTS_SCRAMBLE, BACK_SCRAMBLE, 0 }, 0, 0 },
	{ "sfx", { EXTRA_UPPER, 0, SHOTS_SFX, BACK_SFX, LOOK_ROWS }, 0, 0 },
	{ "monsterz", { EXTRA_UPPER, 0, SHOTS_SFX, BACK_GALAXIAN, LOOK_ROWS }, 0, 0 },
	{ "explorer", { 0, 0, SHOTS_SCRAMBLE, BACK_BLACK, 0 }, 0, 0 },
	{ "frogger", { EXTRA_FROGGER, EXTRA_FROGGER, SHOTS_GALAXIAN, BACK_FROGGER, LOOK_NIBBLES }, 0, 0 },
	{ "froggrs", { EXTRA_FROGGER, EXTRA_FROGGER, SHOTS_GALAXIAN, BACK_FROGGER, 0 }, 0, 0 },
	{ "froggers", { EXTRA_FROGGER, EXTRA_FROGGER, SHOTS_GALAXIAN, BACK_FROGGER, 0 }, 0, 0 },
	{ "froggermc", { EXTRA_FROGGER, EXTRA_FROGGER, SHOTS_GALAXIAN, BACK_FROGGER, 0 }, 0, 0 },
	{ "frogg", { EXTRA_FROGGER, EXTRA_FROGGER, SHOTS_GALAXIAN, BACK_FROGGER, 0 }, 0, 0 },
	{ "quaak", { EXTRA_FROGGER, EXTRA_FROGGER, SHOTS_GALAXIAN, BACK_FROGGER, 0 }, 0, 0 },
	{ "turtles", { 0, 0, SHOTS_GALAXIAN, BACK_TURTLES, 0 }, 0, 0 },
	{ "anteater", { 0, 0, SHOTS_SCRAMBLE, BACK_ANTEATER, 0 }, 0, 0 },
	{ "anteateruk", { 0, 0, SHOTS_SCRAMBLE, BACK_ANTEATER, 0 }, 0, 0 },
	{ "namenayo", { EXTRA_NAMENAYO, EXTRA_NAMENAYO, SHOTS_SCRAMBLE, BACK_NAMENAYO, 0 }, 0, 0 },
	{ "119", { EXTRA_119, EXTRA_119, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0 },
	{ "rockclim", { EXTRA_MOONCRST, EXTRA_ROCK, SHOTS_GALAXIAN, BACK_ROCK, 0 }, 0, 0 },
};
static const struct Older {
	const char* name;
	struct { uint8_t tiles, sprites, shots, back, flags; } look;
	uint8_t count, at, second;  // sprites to a list, and where the lists are, in fours of bytes
} older[] = {
	{ "mooncrst", { EXTRA_MOONCRST, EXTRA_MOONCRST, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0, 0 },
	{ "videotron", { EXTRA_MOONCRST, EXTRA_MOONCRST, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0, 0 },
	{ "devilfshv", { EXTRA_MOONCRST, EXTRA_MOONCRST, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0, 0 },
	{ "dkingjrv", { EXTRA_PISCES, EXTRA_DKINGJRV, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0, 0 },
	{ "dingov", { EXTRA_PISCES, EXTRA_DKINGJRV, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0, 0 },
	{ "junglekv", { EXTRA_PISCES, EXTRA_DKINGJRV, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0, 0 },
	{ "_4in1", { EXTRA_PISCES, EXTRA_PISCES, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0, 0 },
	{ "hotshock", { EXTRA_PISCES, EXTRA_PISCES, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0, 0 },
	{ "dkongjrm", { EXTRA_PISCES, EXTRA_DKONGJRM, SHOTS_NONE, BACK_BLACK, 0 }, 16, 0x10, 0x30 },
	{ "dkongjrmc", { EXTRA_PISCES, EXTRA_DKONGJRMC, SHOTS_NONE, BACK_BLACK, 0 }, 64, 0x40, 0 },
	{ "tazzmang", { 0, 0, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0, 0 },
	{ "superbikg", { 0, 0, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 0, 0, 0 },
	{ "hunchbkg", { 0, 0, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 16, 0, 0 },
	{ "spcwarp", { 0, 0, SHOTS_GALAXIAN, BACK_GALAXIAN, 0 }, 16, 0, 0 },
	{ "drivfrcg", { EXTRA_DRIVFRCG, EXTRA_DRIVFRCG, SHOTS_NONE, BACK_BLACK, 0 }, 16, 0, 0 },
	{ "racknrol", { EXTRA_RACKNROL, 0, SHOTS_NONE, BACK_BLACK, 0 }, 32, 0, 0 },
	{ "hexpoola", { EXTRA_RACKNROL, 0, SHOTS_NONE, BACK_BLACK, 0 }, 32, 0, 0 },
	{ "bullsdrtg", { EXTRA_RACKNROL, 0, SHOTS_NONE, BACK_BLACK, 0 }, 32, 0, 0 },
	{ "hustler", { 0, 0, SHOTS_SCRAMBLE, BACK_SCRAMBLE, LOOK_BLACK }, 0, 0, 0 },
	{ "hustlerb", { 0, 0, SHOTS_SCRAMBLE, BACK_SCRAMBLE, LOOK_BLACK }, 0, 0, 0 },
	{ "hustlerb4", { 0, 0, SHOTS_SCRAMBLE, BACK_SCRAMBLE, LOOK_BLACK }, 0, 0, 0 },
	{ "hustlerb6", { 0, 0, SHOTS_SCRAMBLE, BACK_SCRAMBLE, LOOK_BLACK }, 0, 0, 0 },
	{ "mimonkeyug", { EXTRA_MIMONKEY, EXTRA_MIMONKEY, SHOTS_SCRAMBLE, BACK_SCRAMBLE, 0 }, 0, 0, 0 },
	{ "rescue", { 0, 0, SHOTS_RESCUE, BACK_RESCUE, 0 }, 0, 0, 0 },
	{ "rescueb", { 0, 0, SHOTS_RESCUE, BACK_RESCUE, 0 }, 0, 0, 0 },
	{ "rescuefe", { 0, 0, SHOTS_RESCUE, BACK_RESCUE, 0 }, 0, 0, 0 },
	{ "minefld", { 0, 0, SHOTS_RESCUE, BACK_MINEFLD, 0 }, 0, 0, 0 },
	{ "minefldfe", { 0, 0, SHOTS_RESCUE, BACK_MINEFLD, 0 }, 0, 0, 0 },
	{ "stratgyx", { 0, 0, SHOTS_SCRAMBLE, BACK_STRATGYX, 0 }, 0, 0, 0 },
	{ "darkplnt", { 0, 0, SHOTS_DARKPLNT, BACK_BLACK, 0 }, 0, 0, 0 },
	{ "triplep", { 0, 0, SHOTS_SCRAMBLE, BACK_SCRAMBLE, LOOK_BLACK }, 0, 0, 0 },
	{ "mars", { 0, 0, SHOTS_SCRAMBLE, BACK_SCRAMBLE, LOOK_BLACK }, 0, 0, 0 },
	{ "devilfsh", { 0, 0, SHOTS_SCRAMBLE, BACK_SCRAMBLE, LOOK_BLACK }, 0, 0, 0 },
	{ "newsin7", { 0, 0, SHOTS_SCRAMBLE, BACK_SCRAMBLE, LOOK_BLACK }, 0, 0, 0 },
	{ "mrkougar", { 0, 0, SHOTS_SCRAMBLE, BACK_SCRAMBLE, LOOK_BLACK }, 0, 0, 0 },
	{ "mrkougb", { 0, 0, SHOTS_SCRAMBLE, BACK_SCRAMBLE, LOOK_BLACK }, 0, 0, 0 },
	{ "hunchbks", { 0, 0, SHOTS_SCRAMBLE, BACK_SCRAMBLE, LOOK_BLACK }, 0, 0, 0 },
	{ "hncholms", { 0, EXTRA_UPPER, SHOTS_SCRAMBLE, BACK_SCRAMBLE, LOOK_BLACK }, 0, 0, 0 },
	{ "cavelon", { 0, EXTRA_MSHUTTLE, SHOTS_SCRAMBLE, BACK_SCRAMBLE, LOOK_BLACK }, 0, 0, 0 },
	{ "mariner", { EXTRA_MARINER, 0, SHOTS_SCRAMBLE, BACK_MARINER, 0 }, 0, 0, 0 },
	{ "ad2083", { EXTRA_DRIVFRCG, EXTRA_AD2083, SHOTS_SCRAMBLE, BACK_AD2083, 0 }, 0, 0, 0 },
	{ "harem", { EXTRA_HAREM, EXTRA_HAREM, SHOTS_NONE, BACK_BLACK, LOOK_OPAQUE }, 0, 0, 0 },
	{ "dambustr", { EXTRA_DAMBUSTR, EXTRA_DAMBUSTR, SHOTS_DAMBUSTR, BACK_DAMBUSTR, 0 }, 0, 0, 0 },
};
static const struct { const char* way; uint8_t more; } olderMaps[] = {  // what a set of the older family adds to its map
	{ "scobra", MAP_OLD_SCOBRA_BLUE_MORE }, { "rescue", MAP_OLD_SCOBRA_BLUE_MORE }, { "minefld", MAP_OLD_SCOBRA_BLUE_MORE },
	{ "stratgyx", MAP_OLD_STRATGYX_MORE },
	{ "tazmani2", MAP_OLD_TAZMANI2_MORE }, { "tazmaniet", MAP_OLD_TAZMANI2_MORE }, { "mariner", MAP_OLD_MARINER_MORE }, { "darkplnt", MAP_OLD_DARKPLNT_MORE },
	{ "cavelon", MAP_OLD_CAVELON_MORE }, { "newsin7a", MAP_OLD_NEWSIN7A_MORE },
};

bool galaxianLook(const struct GalaxianMachine* m, const char* way, struct GalaxianLook* look, uint8_t* more, uint8_t* ports) {
	enum { FIRST = 0x10, SECOND = 0x18, SHOTS = 0x18, SHOTS_LATER = 0x30, SPRITES = 8 };
	*look = (struct GalaxianLook) { .shots = SHOTS_GALAXIAN, .back = BACK_GALAXIAN, .lists = 1, .sprite = SPRITES, .list = { FIRST, SECOND }, .shot = SHOTS };
	*more = *ports = MAP_NONE;
	bool found = !(m->flags & BOARD_OLD);
	if (m->flags & BOARD_OLD) {
		for (unsigned i = 0; i < sizeof(older) / sizeof(*older); i++) {
			const struct Older* const o = &older[i];
			if (!strcmp(m->name, o->name)) {
				look->tiles = o->look.tiles, look->sprites = o->look.sprites, look->shots = o->look.shots, look->back = o->look.back, look->flags = o->look.flags | LOOK_OLD;
				look->sprite = o->count ? o->count : SPRITES, look->lists = o->second ? 2 : 1;
				look->list[0] = o->at ? o->at : FIRST, look->list[1] = o->second;
				found = true;
			}
		}
		if (!found) {              // (the boards of three machines that need nothing else)
			look->shots = SHOTS_SCRAMBLE, look->back = BACK_SCRAMBLE, look->flags = LOOK_OLD, found = true;
		}
		for (unsigned i = 0; i < sizeof(olderMaps) / sizeof(*olderMaps); i++) {
			*more = strcmp(way, olderMaps[i].way) ? *more : olderMaps[i].more;
		}
	} else {
		for (unsigned i = 0; i < sizeof(ways) / sizeof(*ways); i++) {
			const struct Way* const w = &ways[i];
			if (!strcmp(way, w->name)) {
				look->tiles = w->look.tiles, look->sprites = w->look.sprites, look->shots = w->look.shots, look->back = w->look.back, look->flags = w->look.flags;
				*more = w->more, *ports = w->ports;
			}
		}
	}
	look->dots = m->dots, look->colors = m->colors;
	if (m->flags & (BOARD_TWO_LISTS | BOARD_TWO_GENERATORS)) {
		look->lists = 2;
	}
	if (m->flags & BOARD_TWO_LISTS) {
		look->shot = SHOTS_LATER;
	}
	if (m->flags & BOARD_FOUR_LISTS) {
		look->flags |= LOOK_SPLIT;
	}
	return found;
}
