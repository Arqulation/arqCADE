/* Copyright (c) Nicola Salmoria, Tormod Tjaberg, Mirko Buffoni, Lee Taylor, Valerio Verrando, Zsolt Vasvari, Aaron Giles, Jonathan Gevaryahu, hap, Robbbert,
 *               Derrick Renaud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's midw8080/8080bw.cpp, 8080bw_a.cpp, 8080bw_v.cpp, mw8080bw.cpp, mw8080bw_a.cpp and mw8080bw_v.cpp (BSD-3-Clause). The colored films are those
 * of its layouts (CC0-1.0). */

// Midway's and Taito's board of 1978 and what others made of it: an 8080, and a picture of 224 lines of 256 dots that the program draws dot by dot into
// its RAM, with a shifter to help it. The screen is white with colored films on it, or has a color for each 8 by 8 or 8 by 4 dots, out of a PROM or RAM.

#include "blank.h"
#include "invaders.h"
#include "fields.h"
#include "invaderscircuits.h"
#include "../cpu6801.h"
#include "../cpu8080.h"
#include "../dac.h"
#include "../eeprom.h"
#include "../psg.h"
#include "../samples.h"
#include "../sn76477.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	WIDTH = 260, COLUMNS = 32, MIDDLE = 96, BOTTOM = 224,  // the lines at whose start the program is interrupted
	RAM = 0x2000, COLORS = 0x800, STEP_HERTZ = SN76477_HERTZ, STEPS = SN76477_STEPS, SOUND_RATE = STEP_HERTZ / STEPS, SOUNDS = 806,
	STARS = (1 << 17) - 1, FOREVER = 1 << 30, PSG_HERTZ = 1000000, NMI = 512, SWITCHES = 32, ANSWERS = 4,
	VOLT = 1 << 28, ABOVE = VOLT / 20 * 7,            // an SN76477's voltages; how far its oscillator goes above the one that steers it
};
enum Processor { NORMAL, TEN, FAST, SLOW, IS_6800 };                        // an 8080 with 1.9968, 2, 2 (on another crystal) or 1.8 MHz
enum Map { ROOT, OPEN, ESCAPES, CHASES, ROLLS, COSMIC, DARK, SHUTTLES, BANKED, FLUSHES };
enum Look { WHITE, STAYS_WHITE, FROM_PROM, FROM_PROM_BLUE, CHASE, CHASE_CV, FROM_RAM, FROM_RAM_LOW, TWO_RAMS, CLOUDS, SEA, WITH_STARS, TWISTED, SHUTTLE, COMMAND };
enum Pens { RBG, RGB, ROLLING, SEA_PENS, STAR_PENS };
enum Voice { SILENT = 0, SAUCER = 1, RECORDED = 2, SPEAKER = 4, CIRCUIT = 8, REVENGE = 16, HEARD = 32 };  // HEARD: an SN76477 that only the circuit hears
enum Dog { NO_DOG, BLANKS, TIME, LATER };                                   // 255 blanks, their time, or three seconds from when it is first fed
enum Seat { CABINET, BIT_2, BIT_6, ALWAYS, NEVER };                         // what lets the program turn the picture
enum Ask {                                                                  // what some lines of the input ports are on
	ASK_SW67, ASK_BOTH, ASK_SW5, ASK_FIRST, ASK_SECOND, ASK_SECOND_GATE, ASK_COUPLED_1, ASK_COUPLED_2, ASK_CABINET, ASK_GAME, ASK_LINE, ASK_GUN, ASK_BLANK, ASKS
};
static const char* const askNames[ASKS] = {
	"invaders_sw6_sw7_r", "invaders_in0_control_r", "invaders_sw5_r", "invaders_in1_control_r", "invaders_in2_control_r", "sicv_in2_control_r",
	"invadpt2_in1_control_r", "invadpt2_in2_control_r", "cosmicmo_cab_r", "game_select_r", "sflush_80_r", "gun_on_r", "screen:vblank",
};
enum Read { UNREAD, READ_0, READ_1, READ_2, READ_3, SHIFTED, CV_2, CLOUDS_0, INDIAN_0, INDIAN_1, SHUTTLE_1, GUN_LOW, GUN_HIGH };
enum Write {
	PT2_1, PT2_2, COSMO_2, RANGER_2, WARS_1, RESCUE_1, RESCUE_2, BOMB_1, BOMB_2, INDIANS_1, INDIANS_2, BRAZIL_1, BRAZIL_2, ROLLING_0, CV_SOUND_1, CV_SOUND_2, YOSAKU_1,
	YOSAKU_2, SHUTTLE_S1, DARK_0, DARK_8, LUPIN_1, LUPIN_2, MRAKER_0, BOARD_1, BOARD_2, REVENGE_5, SHUTTLE_LAMPS, USES,
	UNWRITTEN, COUNT, DATA, KICK, SHUTTLE_S2, OZMA_3, OZMA_4, OZMA_5, BOMB_MUSIC, INDIAN_MUSIC, CHASE_1, CHASE_2, CRASH_3, CRASH_5, CLOUDS_1, CLOUDS_2, CLOUDS_3,
	STEEL_3, REVENGE_3, CANE_1, CANE_MUSIC,
};
struct Wire { uint8_t port, what; };
struct Machine {
	const char* name;
	uint8_t cpu, map, look, pens, voices, dog, seat;
	uint8_t readMask, writeMask;                                            // which lines of a port's address count; 0 for all
	struct Wire in[6], out[8];
};
#define TAITO_IN { { 0, READ_0 }, { 1, READ_1 }, { 2, READ_2 }, { 3, SHIFTED } }
#define MIDWAY_OUT { { 2, COUNT }, { 3, BOARD_1 }, { 4, DATA }, { 5, BOARD_2 }, { 6, KICK } }
static const struct Machine machines[] = {
	{ "invaders", NORMAL, ROOT, WHITE, RBG, SAUCER | CIRCUIT, TIME, CABINET, 3, 7, TAITO_IN, MIDWAY_OUT },
	{ "invnomb", NORMAL, ROOT, WHITE, RBG, SAUCER | CIRCUIT, TIME, CABINET, 3, 7, { { 0, READ_0 }, { 1, READ_1 }, { 2, READ_2 } },
		{ { 3, BOARD_1 }, { 5, BOARD_2 }, { 6, KICK } } },
	{ "cosmicbat", TEN, ROOT, WHITE, RBG, SAUCER | CIRCUIT, TIME, CABINET, 3, 7, TAITO_IN, MIDWAY_OUT },
	{ "cosmicmo", NORMAL, ROOT, WHITE, RBG, SAUCER | CIRCUIT, BLANKS, BIT_2, 3, 7, TAITO_IN, MIDWAY_OUT },
	{ "invasion", NORMAL, ROOT, WHITE, RBG, SAUCER | CIRCUIT, BLANKS, NEVER, 3, 7, { { 0, READ_0 }, { 1, READ_1 }, { 2, READ_2 }, { 3, READ_3 } },
		{ { 3, BOARD_1 }, { 5, BOARD_2 }, { 6, KICK } } },
	{ "astropal", NORMAL, ROOT, WHITE, RBG, SAUCER | CIRCUIT, TIME, CABINET, 3, 7, { { 0, READ_0 }, { 1, READ_1 }, { 3, READ_3 } },
		{ { 3, BOARD_1 }, { 5, BOARD_2 }, { 6, KICK } } },
	{ "invmulti", NORMAL, BANKED, WHITE, RBG, SAUCER | CIRCUIT, TIME, CABINET, 3, 7, TAITO_IN, MIDWAY_OUT },
	{ "claybust", NORMAL, ROOT, WHITE, RBG, SAUCER | CIRCUIT, TIME, CABINET, 0, 0, { { 1, READ_1 }, { 2, GUN_LOW }, { 3, SHIFTED }, { 6, GUN_HIGH } },
		{ { 1, COUNT }, { 2, DATA }, { 4, KICK } } },
	{ "vortex", NORMAL, ROOT, TWISTED, RBG, SAUCER | CIRCUIT, TIME, CABINET, 0xFB, 0, { { 0, READ_2 }, { 1, SHIFTED }, { 2, READ_0 }, { 3, READ_1 } },
		{ { 0, COUNT }, { 1, BOARD_1 }, { 4, KICK }, { 6, DATA }, { 7, BOARD_2 } } },
	{ "spacecom", FAST, OPEN, COMMAND, RBG, SAUCER | CIRCUIT, NO_DOG, CABINET, 0, 0, { { 0x41, READ_0 }, { 0x42, READ_1 }, { 0x44, READ_2 } },
		{ { 0x42, BOARD_1 }, { 0x44, BOARD_2 } } },
	{ "invadpt2", NORMAL, ROOT, FROM_PROM, RBG, SAUCER | RECORDED, BLANKS, CABINET, 0, 0, TAITO_IN,
		{ { 2, COUNT }, { 3, PT2_1 }, { 4, DATA }, { 5, PT2_2 }, { 6, KICK } } },
	{ "spacerng", NORMAL, ROOT, FROM_PROM, RBG, SAUCER | RECORDED, BLANKS, CABINET, 0, 0, TAITO_IN,
		{ { 2, COUNT }, { 3, PT2_1 }, { 4, DATA }, { 5, RANGER_2 }, { 6, KICK } } },
	{ "starw1", NORMAL, ROOT, FROM_PROM, RBG, SAUCER | RECORDED, BLANKS, CABINET, 0, 0, { { 1, READ_1 }, { 2, READ_2 } },
		{ { 4, PT2_1 }, { 5, PT2_2 }, { 6, KICK } } },
	{ "steelwkr", NORMAL, ROOT, FROM_PROM, RBG, SAUCER | RECORDED, NO_DOG, CABINET, 0, 0, { { 1, READ_1 }, { 2, READ_2 }, { 3, SHIFTED } },
		{ { 2, COUNT }, { 3, PT2_1 }, { 4, DATA }, { 5, PT2_2 }, { 6, STEEL_3 } } },
	{ "spcewars", NORMAL, ROOT, WHITE, RBG, SAUCER | RECORDED | SPEAKER, NO_DOG, CABINET, 0, 0, TAITO_IN,
		{ { 2, COUNT }, { 3, WARS_1 }, { 4, DATA }, { 5, PT2_2 } } },
	{ "spcewarla", NORMAL, ROOT, FROM_PROM, RBG, SAUCER | RECORDED | SPEAKER, BLANKS, CABINET, 0, 0, { { 0, READ_0 }, { 1, READ_1 }, { 2, READ_2 }, { 6, SHIFTED } },
		{ { 4, WARS_1 }, { 5, PT2_2 }, { 6, KICK }, { 8, COUNT }, { 0x0C, DATA } } },
	{ "cosmo", NORMAL, COSMIC, WITH_STARS, STAR_PENS, SAUCER | RECORDED, LATER, CABINET, 0, 0, { { 0, READ_0 }, { 1, READ_1 }, { 2, READ_2 } },
		{ { 3, PT2_1 }, { 5, COSMO_2 }, { 6, KICK } } },
	{ "invrvnge", NORMAL, ROOT, FROM_PROM, RBG, REVENGE, LATER, CABINET, 0, 0, TAITO_IN,
		{ { 2, COUNT }, { 3, REVENGE_3 }, { 4, DATA }, { 5, REVENGE_5 }, { 6, KICK } } },
	{ "lrescue", NORMAL, ROOT, FROM_PROM, RBG, RECORDED | SPEAKER, NO_DOG, CABINET, 0, 0, TAITO_IN,
		{ { 2, COUNT }, { 3, RESCUE_1 }, { 4, DATA }, { 5, RESCUE_2 } } },
	{ "lrescuem2", NORMAL, ROOT, FROM_PROM, RBG, RECORDED | SPEAKER, NO_DOG, CABINET, 0, 0, { { 0, READ_0 }, { 1, READ_1 }, { 2, READ_2 } },
		{ { 3, RESCUE_1 }, { 5, RESCUE_2 } } },
	{ "escmars", SLOW, ESCAPES, STAYS_WHITE, RBG, RECORDED | SPEAKER, NO_DOG, CABINET, 0, 0, TAITO_IN,
		{ { 2, COUNT }, { 3, RESCUE_1 }, { 4, DATA }, { 5, RESCUE_2 } } },
	{ "rollingc", NORMAL, ROLLS, TWO_RAMS, ROLLING, SAUCER | RECORDED, NO_DOG, CABINET, 0, 0, { { 0, READ_0 }, { 1, READ_1 }, { 2, READ_2 } },
		{ { 0, ROLLING_0 }, { 3, PT2_1 }, { 5, PT2_2 } } },
	{ "mraker", NORMAL, ROLLS, TWO_RAMS, ROLLING, SAUCER | RECORDED, NO_DOG, ALWAYS, 0, 0, { { 1, READ_0 }, { 2, READ_1 }, { 3, READ_2 } }, { { 0, MRAKER_0 } } },
	{ "schaser", NORMAL, CHASES, CHASE, RBG, CIRCUIT | HEARD, BLANKS, BIT_6, 0, 0, TAITO_IN,
		{ { 2, COUNT }, { 3, CHASE_1 }, { 4, DATA }, { 5, CHASE_2 }, { 6, KICK } } },
	{ "crashrd", NORMAL, CHASES, CHASE, RBG, CIRCUIT | HEARD, BLANKS, BIT_6, 0, 0, { { 1, READ_1 }, { 2, READ_2 }, { 3, SHIFTED } },
		{ { 2, COUNT }, { 3, CRASH_3 }, { 4, DATA }, { 5, CRASH_5 }, { 6, KICK } } },
	{ "schasercv", NORMAL, CHASES, CHASE_CV, RBG, SAUCER | RECORDED | SPEAKER, NO_DOG, CABINET, 0, 0, { { 0, READ_0 }, { 1, READ_1 }, { 2, CV_2 }, { 3, SHIFTED } },
		{ { 2, COUNT }, { 3, CV_SOUND_1 }, { 4, DATA }, { 5, CV_SOUND_2 } } },
	{ "sflush", IS_6800, FLUSHES, FROM_RAM, SEA_PENS, SILENT, NO_DOG, NEVER, 0, 0, { { 0, UNREAD } }, { { 0, UNWRITTEN } } },
	{ "lupin3", NORMAL, ROOT, FROM_PROM, RGB, SAUCER | RECORDED | CIRCUIT, LATER, BIT_2, 0, 0, TAITO_IN,
		{ { 0, INDIAN_MUSIC }, { 2, COUNT }, { 3, LUPIN_1 }, { 4, DATA }, { 5, LUPIN_2 }, { 6, KICK } } },
	{ "lupin3a", NORMAL, CHASES, FROM_RAM_LOW, RBG, SAUCER | RECORDED | CIRCUIT, LATER, BIT_2, 0, 0, TAITO_IN,
		{ { 0, INDIAN_MUSIC }, { 2, COUNT }, { 3, LUPIN_1 }, { 4, DATA }, { 5, LUPIN_2 }, { 6, KICK } } },
	{ "polaris", NORMAL, CHASES, CLOUDS, RBG, CIRCUIT, BLANKS, BIT_2, 0, 0, { { 0, CLOUDS_0 }, { 1, READ_1 }, { 2, READ_2 }, { 3, SHIFTED } },
		{ { 0, COUNT }, { 2, CLOUDS_1 }, { 3, DATA }, { 4, CLOUDS_2 }, { 5, KICK }, { 6, CLOUDS_3 } } },
	{ "ozmawars", NORMAL, ROOT, FROM_PROM, RBG, RECORDED, BLANKS, CABINET, 0, 0, { { 0, READ_0 }, { 1, READ_1 }, { 2, READ_2 } },
		{ { 3, OZMA_3 }, { 4, OZMA_4 }, { 5, OZMA_5 }, { 6, KICK } } },
	{ "ballbomb", NORMAL, ROOT, FROM_PROM_BLUE, RBG, SAUCER | RECORDED | CIRCUIT, NO_DOG, CABINET, 0, 0, TAITO_IN,
		{ { 1, BOMB_MUSIC }, { 2, COUNT }, { 3, BOMB_1 }, { 4, DATA }, { 5, BOMB_2 } } },
	{ "yosakdon", NORMAL, OPEN, WHITE, RBG, SAUCER | RECORDED, NO_DOG, CABINET, 0, 0, { { 1, READ_0 }, { 2, READ_1 } }, { { 3, YOSAKU_1 }, { 5, YOSAKU_2 } } },
	{ "indianbt", NORMAL, ROOT, FROM_PROM, RGB, SAUCER | RECORDED | CIRCUIT, LATER, CABINET, 0, 0, { { 0, INDIAN_0 }, { 1, INDIAN_1 }, { 2, READ_2 }, { 3, SHIFTED } },
		{ { 2, COUNT }, { 3, INDIANS_1 }, { 4, DATA }, { 5, INDIANS_2 }, { 6, KICK }, { 7, INDIAN_MUSIC } } },
	{ "indianbtbr", NORMAL, CHASES, FROM_PROM, RGB, SAUCER | RECORDED, LATER, CABINET, 0, 0, { { 0, READ_0 }, { 1, INDIAN_1 }, { 2, READ_2 }, { 3, SHIFTED } },
		{ { 2, COUNT }, { 3, BRAZIL_1 }, { 4, DATA }, { 5, BRAZIL_2 }, { 6, KICK } } },
	{ "shuttlei", FAST, SHUTTLES, SHUTTLE, RBG, SAUCER | RECORDED, NO_DOG, CABINET, 0, 0, { { 0xFE, READ_0 }, { 0xFF, SHUTTLE_1 } },
		{ { 0xFD, SHUTTLE_S1 }, { 0xFE, SHUTTLE_S2 }, { 0xFF, SHUTTLE_LAMPS } } },
	{ "darthvdr", NORMAL, DARK, WHITE, RBG, SAUCER | RECORDED, NO_DOG, CABINET, 0, 0, { { 0, READ_0 }, { 1, READ_1 } }, { { 0, DARK_0 }, { 8, DARK_8 } } },
	{ "attackfc", NORMAL, ROOT, STAYS_WHITE, RBG, SILENT, NO_DOG, NEVER, 0, 0, { { 0, READ_0 }, { 3, SHIFTED } }, { { 3, DATA }, { 7, COUNT } } },
	{ "attackfcu", NORMAL, ROOT, STAYS_WHITE, RBG, SILENT, NO_DOG, NEVER, 0, 0, { { 1, READ_0 }, { 3, SHIFTED } }, { { 3, DATA }, { 7, COUNT } } },
	{ "cane", NORMAL, OPEN, STAYS_WHITE, RBG, CIRCUIT | HEARD, BLANKS, NEVER, 0, 0, { { 1, READ_1 }, { 3, SHIFTED } },
		{ { 1, COUNT }, { 2, DATA }, { 3, CANE_1 }, { 4, KICK }, { 5, CANE_MUSIC } } },
	{ "orbite", NORMAL, CHASES, FROM_RAM, RGB, SILENT, BLANKS, NEVER, 0, 0, { { 0x08, SHIFTED }, { 0x66, READ_0 }, { 0x76, READ_1 }, { 0x7A, READ_2 } },
		{ { 6, KICK }, { 0x20, COUNT }, { 0x40, DATA } } },
};

#define CUE(channel, sound) (0x80 | (channel) << 4 | (sound))
enum { NEXT = 15 };                                   // the next of a number of sounds: the walk of something
struct Use {                                          // a port that makes sounds: what its lines start as they go high, and what else they do
	uint8_t cue[8];
	uint8_t port;                                     // whose last value counts
	uint8_t turned;                                   // lines that work the other way around
	uint8_t again, ends;                              // that start a sound at every write; that stop it as they go low
	uint8_t saucer, mute, red, flip, map, beep;       // (mute: silent while low)
};
#define FLEET CUE(4, 3), CUE(4, 4), CUE(4, 5), CUE(4, 6), CUE(3, 7)
static const struct Use uses[USES] = {
	[PT2_1] = { { 0, CUE(0, 0), CUE(1, 1), CUE(2, 2), CUE(5, 8) }, .port = 0, .saucer = 1, .mute = 0x20, .red = 4 },
	[PT2_2] = { { FLEET }, .port = 1, .flip = 0x20, .map = 0x20 },
	[COSMO_2] = { { FLEET }, .port = 1, .turned = 0x20, .flip = 0x20, .map = 0x20 },
	[RANGER_2] = { { FLEET }, .port = 1, .turned = 0x20, .flip = 0x20 },
	[WARS_1] = { { 0, CUE(0, 0), CUE(1, 1), CUE(2, 2) }, .port = 0, .saucer = 1, .beep = 0x10 },
	[RESCUE_1] = { { CUE(0, 3), CUE(1, 2), CUE(0, 1), CUE(1, 0), CUE(2, 5) }, .port = 0, .mute = 0x20, .red = 4 },
	[RESCUE_2] = { { CUE(1, 8), CUE(1, 7), CUE(1, 4), 0, CUE(3, 6) }, .port = 1, .ends = 0x10, .flip = 0x20, .beep = 8 },
	[BOMB_1] = { { CUE(1, 2), CUE(2, 0), CUE(2, 1), CUE(1, 7), CUE(3, 8) }, .port = 0, .mute = 0x20, .red = 4 },
	[BOMB_2] = { { CUE(0, 7), 0, CUE(0, 4), 0, CUE(2, 2) }, .port = 1, .again = 5, .flip = 0x20 },
	[INDIANS_1] = { { CUE(1, 7), CUE(0, 1), CUE(2, 3), CUE(3, 2) }, .port = 0, .mute = 0x20 },
	[INDIANS_2] = { { CUE(4, 0), CUE(4, 2), 0, CUE(5, 0), CUE(3, 7) }, .port = 1, .flip = 0x20 },
	[BRAZIL_1] = { { CUE(4, 7), 0, CUE(0, 1), CUE(3, 2) }, .port = 0, .mute = 0x20 },
	[BRAZIL_2] = { { 0, 0, 0, CUE(2, 3), CUE(3, 7) }, .port = 1, .flip = 0x20 },
	[ROLLING_0] = { { 0, CUE(4, 0), CUE(0, 1), 0, CUE(1, 8) }, .port = 2 },
	[CV_SOUND_1] = { { 0, CUE(1, 6), 0, 0, CUE(0, 1) }, .port = 0 },
	[CV_SOUND_2] = { { 0 }, .port = 1, .mute = 0x10, .flip = 0x20, .beep = 1 },
	[YOSAKU_1] = { { CUE(0, 3), CUE(2, 0), CUE(0, 1), CUE(1, 2), CUE(5, 8) }, .port = 0, .mute = 0x20 },
	[YOSAKU_2] = { { CUE(1, 6), 0, CUE(3, 7), 0, CUE(2, 7) }, .port = 1, .saucer = 8, .flip = 0x20 },
	[SHUTTLE_S1] = { { CUE(4, 4), CUE(5, 8) }, .port = 0, .saucer = 4 },
	[SHUTTLE_LAMPS] = { { 0 }, .port = 1, .flip = 4 },
	[DARK_0] = { { 0 }, .port = 1, .flip = 1 },
	[DARK_8] = { { 0, CUE(0, 0), CUE(3, 7), CUE(4, NEXT), CUE(5, 8), 0, CUE(1, 1), CUE(2, 2) }, .port = 0, .saucer = 0x20, .mute = 1 },
	[LUPIN_1] = { { CUE(0, NEXT), 0, CUE(1, 4), CUE(0, 0), CUE(2, 5) }, .port = 0, .saucer = 2 },
	[LUPIN_2] = { { CUE(0, 6), 0, 0, 0, CUE(3, 1) }, .port = 1, .flip = 0x20, .map = 0x40 },
	[MRAKER_0] = { { 0 }, .port = 2, .flip = 1 },
	[BOARD_1] = { { 0 }, .port = 0, .saucer = 1, .mute = 0x20 },
	[BOARD_2] = { { 0 }, .port = 1, .flip = 0x20 },
	[REVENGE_5] = { { 0 }, .port = 1, .red = 0x10, .flip = 0x20 },
};

static struct {
	struct Arc8080 cpu;
	struct Arc6801 other;                             // the 6800 that one board has instead, or the 6802 of a sound board
	struct ArcClock clock, otherClock, stepClock;
	struct Sn76477 saucer;
	struct ArcDac speaker;
	struct ArcSamples recorded;
	struct Psg psg;
	struct Eeprom eeprom;
	int64_t samples;                                  // how many of the frame's the recorded sounds have got to
	int64_t nmi;                                      // when the sound board's processor gets its next one
	int64_t bark;                                     // when the watchdog resets the board, in ticks from the frame's start
	int64_t turnAt, turnLeft;                         // when the 555 of two boards' effects turns, or the third's SN76477 gets a new voltage; what was left as it stopped
	int32_t volts;                                    // that voltage
	uint8_t ram[RAM], more[0x800], colors[2][COLORS]; // more: RAM that isn't seen
	uint32_t frames, starsFrame, starsFrom, starsAt;  // starsAt: where the program reads its random numbers
	int32_t gunLeft;                                  // ticks until a shot is forgotten
	uint16_t shift, gun;
	uint8_t shiftCount, last[3], step;
	uint8_t flip, red, map, muted;
	uint8_t turn, blanks, late, bank;
	uint8_t cloud, cloudSpeed, plain, twoSkies;       // plain: no colors behind the dots
	uint8_t starsHow, bright, pulled, message;        // message: to the sound board
	uint8_t effect, effectNext, effectLow, explodes;  // the 555's resistors as it last turned and now; its output; the noise of an explosion
	uint8_t spare[3];
} board;
static struct {
	const struct Machine* m;
	const uint8_t *rom, *prom, *clouds, *soundRom;
	uint32_t romSize, promSize;
	const uint32_t *in[4], *sticks[2], *cabinet, *gate, *switches[2], *gun[2];
	struct { uint8_t ask, mask; } answers[4][ANSWERS + 1];  // the lines of these ports that the board answers itself
	uint8_t reads[256], writes[256];
	uint32_t ticks, dots, line, lines, height, first; // ticks to a second (dots: as MAME has them) and a line; first: the line of the RAM that is seen first
	uint32_t frame, hidden;                           // both in ticks
	uint32_t interrupts[2];
	uint32_t pens[8 + 64];
	uint8_t* stars;
	uint8_t steps, firstStep;
	struct Sn76477Rates saucer[2];                    // the second: with an explosion's loudness
	uint32_t turns555[9];                             // how long the 555 stays high with each of its resistors, and low
	enum InvadersCircuit kind;
	struct ArcStream* circuit;
	unsigned wide;                                    // dots of the picture to one of the board's
	uint32_t films[16];                               // a film's color, for each dot of the picture one of these
	uint8_t film[WIDTH * BOTTOM];
	bool filmed;
	struct { uint32_t sample; bool muted; } turns[SWITCHES];  // when in this frame the sound was cut off or came back
	unsigned turned;
	bool mutedBefore;
} hw;
static struct Arc8080Bus bus;
static struct Arc6801Bus otherBus;
static struct ArcStream saucer, beeps, recordings, tones;

// --- Time ---

static uint64_t now(void) {                           // while the processor accesses something, in ticks
	return arcTicks(&board.clock, hw.m->cpu == IS_6800 ? board.other.clock : board.cpu.clock);
}

static unsigned lineNow(void) {
	return (unsigned) (now() / hw.line + hw.height) % hw.lines;
}

static int64_t turnAt(void) {                         // when the next of the two interrupts comes
	return blankCycles(&board.clock, hw.interrupts[board.turn], hw.dots);
}

static void eventSet(void) {
	int64_t const cycles = board.bark < (int64_t) hw.frame ? arcCycles(&board.clock, board.bark > 0 ? (uint64_t) board.bark : 0) : INT64_MAX;
	int64_t const next = board.turn < 2 ? turnAt() : INT64_MAX;
	board.cpu.event = next < cycles ? next : cycles;
}

// --- The sound ---

static const struct PsgWiring wiring;
static uint8_t message(unsigned port) {
	return port ? 0xFF : board.message >> 1;
}
static const struct PsgWiring wiring = { .steps = 1, .in = message };

static void effectPins(void) {                        // the SN76477 sounds while the 555 is low, or in an explosion, which is louder and all noise
	bool const sounds = board.effectLow || board.explodes;
	if (sounds && board.saucer.off) {
		board.saucer.oneShot = 0;
	}
	sn76477Off(&board.saucer, !sounds);
	board.saucer.mixer = board.explodes ? 2 : 0;
}

static void saucerTo(uint64_t ticks) {
	bool const cane = hw.kind == CIRCUIT_CANE;
	while (hw.m->voices & HEARD && board.turnAt <= (int64_t) ticks) {
		sn76477To(&board.saucer, &hw.saucer[board.explodes], arcCycles(&board.stepClock, board.turnAt > 0 ? (uint64_t) board.turnAt : 0), &saucer);
		if (cane) {                                   // through a capacitor that takes 47 seconds, which is looked at a thousand times a second
			board.volts += (int32_t) ((5 * (int64_t) VOLT - board.volts) * 23393613 >> 40);
			hw.saucer[0].vcoTop = board.volts + ABOVE;
			board.turnAt += hw.ticks / 1000;
		} else {
			unsigned const effect = arcMameLike ? board.effect : board.effectNext;
			board.effectLow ^= 1, board.turnLeft = 0;
			board.effect = (uint8_t) effect;
			board.turnAt = board.effectLow ? board.turnAt + hw.turns555[8] : effect ? board.turnAt + hw.turns555[effect] : FOREVER;
			effectPins();
		}
	}
	sn76477To(&board.saucer, &hw.saucer[board.explodes], arcCycles(&board.stepClock, ticks), &saucer);
}

static void soundTo(uint64_t ticks) {
	if (hw.m->voices & (SAUCER | HEARD)) {
		saucerTo(ticks);
	}
	if (hw.m->voices & SPEAKER) {
		arcDacTo(&board.speaker, STEPS, arcCycles(&board.stepClock, ticks), &beeps);
	}
	if (hw.m->voices & RECORDED) {
		int64_t const sample = (int64_t) (ticks * SOUNDS / hw.frame);
		if (sample > board.samples) {
			arcSamplesTo(&board.recorded, (unsigned) (sample - board.samples), SOUND_RATE, &recordings);
			board.samples = sample;
		}
	}
}

static void boardTo(uint64_t ticks) {                 // the sound board that has a processor of its own
	int64_t const until = arcCycles(&board.otherClock, ticks);
	while (board.other.clock < until) {
		if (board.nmi <= board.other.clock) {
			arc6801Nmi(&board.other);
			board.nmi += NMI;
		}
		arc6801Run(&board.other, &otherBus, until < board.nmi ? until : board.nmi);
	}
}

static uint8_t boardRead(uint16_t address) {
	return address == 0xA001 ? psgRead(&board.psg, &wiring) : 0;
}

static void boardWrite(uint16_t address, uint8_t data) {
	if (address == 0xA003) {
		psgAddress(&board.psg, data);
	} else if (address == 0xA002) {
		psgTo(&board.psg, &wiring, board.other.clock / PSG_CLOCKS, &tones);
		psgWrite(&board.psg, &wiring, data);
	}
}

static void mute(bool muted) {
	if (muted != board.muted) {
		board.muted = muted;
		if (hw.turned < SWITCHES) {
			hw.turns[hw.turned].sample = (uint32_t) (now() * SOUNDS / hw.frame), hw.turns[hw.turned++].muted = muted;
		}
	}
}

static void start(uint8_t cue) {
	unsigned sound = cue & 15;
	if (sound == NEXT) {
		sound = hw.firstStep + board.step;
		board.step = (uint8_t) ((board.step + 1) % hw.steps);
	}
	arcSampleStart(&board.recorded, cue >> 4 & 7, sound, false);
}

// What isn't recorded: the circuits of the first board and of some later ones
static void tell(int node, unsigned data) {
	arcDiscreteWrite(now(), node, data);
}

static void circuit(unsigned port, uint8_t data) {
	switch (hw.kind) {
	case CIRCUIT_INVADERS:
		if (port == 0) {
			tell(INVADERS_MISSILE, data & 2), tell(INVADERS_EXPLODES, data & 4), tell(INVADERS_HIT, data & 8), tell(INVADERS_BONUS, data & 0x10);
		} else {
			tell(INVADERS_FLEET, data & 0x0F), tell(INVADERS_SAUCER_HIT, data & 0x10);
		}
		break;
	case CIRCUIT_BALLBOMB:
		tell(BALLBOMB_MUSIC_DATA, data | 0x80);
		break;
	case CIRCUIT_INDIANBT:
		tell(INDIANBT_MUSIC_DATA, data);
		break;
	case CIRCUIT_POLARIS:
		if (port == 0) {
			tell(POLARIS_MUSIC_DATA, data);
		} else if (port == 1) {
			tell(POLARIS_SX0_EN, data & 1), tell(POLARIS_SX1_EN, data & 2), tell(POLARIS_SX2_EN, data & 4), tell(POLARIS_SX3_EN, data & 8);
			tell(POLARIS_SX5_EN, data & 0x20);
		} else {
			tell(POLARIS_SX6_EN, data & 1), tell(POLARIS_SX7_EN, data & 2), tell(POLARIS_SX9_EN, data & 8), tell(POLARIS_SX10_EN, data & 0x10);
		}
		break;
	case CIRCUIT_SCHASER:
		if (port == 1) {
			tell(SCHASER_MUSIC_BIT, data & 1);
		}
		break;
	case CIRCUIT_CANE:
		tell(CANE_MUSIC_DATA, data);
		break;
	default:
		break;
	}
}

static void chaseEffects(uint8_t data) {              // schaser's: a 555 lets the SN76477 sound at a speed that goes with three resistors
	unsigned const effect = data >> 2 & 7;
	int64_t const at = (int64_t) now();
	tell(SCHASER_DOT_EN, data & 1), tell(SCHASER_DOT_SEL, data & 2);
	soundTo((uint64_t) at);
	if (effect != board.effectNext) {
		if (!effect) {
			if (!board.effectLow) {
				board.turnLeft = board.turnAt - at, board.turnAt = FOREVER;
			}
		} else if (board.turnLeft || !board.effectLow) {
			board.turnAt = at + (board.turnLeft ? board.turnLeft : (int64_t) hw.turns555[effect]);
			board.effect = (uint8_t) effect;
		}
		board.effectNext = (uint8_t) effect;
	}
	board.explodes = data >> 5 & 1;
	effectPins();
}

static void crashEffects(uint8_t data) {
	tell(SCHASER_SND_EN, data & 0x20), tell(SCHASER_DOT_EN, data & 0x10), tell(SCHASER_DOT_SEL, data & 1);
	soundTo(now());
	board.explodes = data >> 2 & 1;
	effectPins();
}

static void caneEffects(uint8_t data) {
	tell(CANE_SND_EN, data & 1), tell(CANE_555_EN, data & 0x10);
	soundTo(now());
	sn76477Off(&board.saucer, true);
	board.saucer.mixer = (uint8_t) ((data >> 2 & 3) | (data << 1 & 4));
	board.volts = 0, hw.saucer[0].vcoTop = ABOVE;
	board.turnAt = (int64_t) now() + hw.ticks / 1000;
	sn76477Off(&board.saucer, false);
}

static bool seated(void) {
	switch (hw.m->seat) {
	case CABINET: return *hw.cabinet & 1;
	case BIT_2: return *hw.in[2] & 4;
	case BIT_6: return *hw.in[2] & 0x40;
	default: return hw.m->seat == ALWAYS;
	}
}

static void use(unsigned which, uint8_t data) {
	const struct Use* const u = &uses[which];
	data ^= u->turned;
	uint8_t const up = data & (uint8_t) ~board.last[u->port], down = (uint8_t) ~data & board.last[u->port];
	board.last[u->port] = data;
	soundTo(now());
	for (unsigned i = 0; i < 8; i++) {
		if (u->cue[i] && (up | (data & u->again)) >> i & 1) {
			start(u->cue[i]);
		} else if ((down & u->ends) >> i & 1) {
			arcSampleStop(&board.recorded, u->cue[i] >> 4 & 7);
		}
	}
	if (u->saucer) {
		sn76477Off(&board.saucer, !(data & u->saucer));
	}
	if (u->beep) {
		int16_t const level = data & u->beep ? 0x7FFF : 0;
		arcDacLevels(&board.speaker, level, level);
	}
	if (u->mute) {
		mute(!(data & u->mute));
	}
	if (which == BOARD_1 || which == BOARD_2) {
		circuit(u->port, data);
	}
	board.red = u->red ? (data & u->red) != 0 : board.red;
	board.map = u->map ? (data & u->map) != 0 : board.map;
	board.flip = u->flip ? data & u->flip && seated() : board.flip;
}

static void ozma(unsigned port, uint8_t data) {       // one that starts its sounds only while they are let through, and has some that go on
	enum { GOES_ON = 4 };
	static const uint8_t cues[2][5] = { { 11, CUE(0, 0), CUE(1, 1), CUE(2, 8), CUE(4, 6) }, { CUE(4, 2), CUE(4, 3), CUE(4, 4), CUE(4, 5), CUE(4, 7) } };
	uint8_t const up = data & (uint8_t) ~board.last[port];
	soundTo(now());
	board.last[port] = data;
	if (port == 0) {
		board.red = data >> 2 & 1, board.plain = !(data & 0x20);
	} else {
		board.map = data >> 5 & 1, board.flip = data & 0x20 && seated();
	}
	for (unsigned i = 0; i < 5 && !board.plain; i++) {
		if (up >> i & 1) {
			if (cues[port][i] & 0x80) {
				start(cues[port][i]);
			} else {
				arcSampleStart(&board.recorded, GOES_ON, cues[port][i], true);
			}
		}
	}
	if (port == 0 && board.plain) {
		arcSampleStop(&board.recorded, GOES_ON);
	}
}

static void ozmaMore(uint8_t data) {
	soundTo(now());
	if (data == 0) {
		arcSampleStop(&board.recorded, 4);
	} else if (!board.plain) {
		switch (data) {
		case 0x01: arcSampleStart(&board.recorded, 4, 13, true); break;
		case 0x15: arcSampleStart(&board.recorded, 4, 10, true); break;
		case 0x17: arcSampleStart(&board.recorded, 3, 9, false); break;
		case 0x1F: arcSampleStart(&board.recorded, 4, 14, true); break;
		default: break;
		}
	}
}

// --- The ports ---

static unsigned blank(void) {
	return now() < hw.hidden;
}

static unsigned answer(enum Ask ask) {
	unsigned const one = *hw.sticks[0], two = *hw.sticks[1], cabinet = *hw.cabinet;
	bool const cocktail = cabinet & 1;                // an upright cabinet has one set of controls for both players
	switch (ask) {
	case ASK_SW67: return cocktail ? 3 : *hw.switches[0];
	case ASK_BOTH: return cocktail ? 7 : one;
	case ASK_SW5: return cocktail ? 1 : *hw.switches[1];
	case ASK_FIRST: return one;
	case ASK_SECOND: return cocktail ? two : one;
	case ASK_SECOND_GATE: return (cocktail ? two : one) | *hw.gate;
	case ASK_COUPLED_1: return one | (two & ~cabinet);
	case ASK_COUPLED_2: return two | (one & ~cabinet);
	case ASK_CABINET: return cabinet;
	case ASK_GAME: return (one & 2) | (one >> 2 & 1);
	case ASK_LINE: return lineNow() >> 7;
	case ASK_GUN: return board.gun != 0;
	case ASK_BLANK: return blank();
	default: return 0;
	}
}

static uint8_t lines(unsigned slot) {
	unsigned value = *hw.in[slot];
	for (unsigned i = 0; hw.answers[slot][i].mask; i++) {
		unsigned const mask = hw.answers[slot][i].mask;
		value ^= answer(hw.answers[slot][i].ask) * (mask & (~mask + 1)) & mask;
	}
	return (uint8_t) value;
}

static uint8_t portIn(uint8_t port) {
	switch (hw.reads[port]) {
	case READ_0: case READ_1: case READ_2: case READ_3:
		return lines(hw.reads[port] - READ_0);
	case SHIFTED:
		return (uint8_t) (board.shift >> board.shiftCount);
	case CV_2: {
		uint8_t const two = lines(2), one = lines(1);
		return board.flip ? two : (uint8_t) ((two & 0x89) | (one & 0x70) | (one >> 2 & 2) | (one >> 5 & 4));
	}
	case CLOUDS_0:
		return board.flip ? lines(0) : (uint8_t) ((lines(0) & 7) | (lines(1) & 0xF8));
	case INDIAN_0:                                    // something that nobody has found out; its program wants to see this at two places
		return board.cpu.pc == 0x5FED ? 0x10 : 0;
	case INDIAN_1:
		return board.flip ? (uint8_t) ((lines(1) & 0x8F) | (lines(2) & 0x70)) : lines(1);
	case SHUTTLE_1:
		return board.flip ? (uint8_t) ((lines(1) & 0x3B) | lines(2)) : lines(1);
	case GUN_LOW:
		return (uint8_t) board.gun;
	case GUN_HIGH:
		return board.gun >> 8;
	default:
		return 0;
	}
}

static void fed(void) {
	board.blanks = 0;
	if (hw.m->dog >= TIME) {
		board.bark = (int64_t) now() + (hw.m->dog == TIME ? 255 * (int64_t) hw.frame : 3 * (int64_t) hw.ticks);
		eventSet();
	}
}

static void portOut(uint8_t port, uint8_t data) {
	unsigned const what = hw.writes[port];
	if (what < USES) {
		use(what, data);
		return;
	}
	switch (what) {
	case COUNT:
		board.shiftCount = ~data & 7;
		break;
	case DATA:
		board.shift = (uint16_t) (board.shift >> 8 | data << 7);
		break;
	case KICK:
		fed();
		break;
	case SHUTTLE_S2: {
		static const struct Wire effects[] = { { 0x23, CUE(2, 2) }, { 0x2B, CUE(0, 0) }, { 0xA3, CUE(3, 7) }, { 0xAB, CUE(1, 1) } };
		soundTo(now());
		for (unsigned i = 0; i < 4; i++) {
			if (data == effects[i].port) {
				start(effects[i].what);
			}
		}
		break;
	}
	case OZMA_3: ozma(0, data); break;
	case OZMA_4: ozmaMore(data); break;
	case OZMA_5: ozma(1, data); break;
	case CHASE_1:
		chaseEffects(data);
		break;
	case CRASH_3:
		crashEffects(data);
		mute(!(data & 0x20));
		break;
	case CHASE_2:
		circuit(1, data);
		tell(SCHASER_SND_EN, data & 2);
		mute(!(data & 2));
		arcCoinLocks(3, data & 4 ? 3 : 0);
		board.plain = data >> 3 & 1, board.twoSkies = data >> 4 & 1;
		board.flip = data & 0x20 && seated();
		break;
	case CLOUDS_3:
		arcCoinLocks(3, data & 4 ? 3 : 0);
		board.flip = data & 0x20 && seated();
		circuit(2, data);
		break;
	case STEEL_3:
		arcCoinLocks(3, (data & 3) == 3 ? 3 : 0);
		break;
	case REVENGE_3:
		boardTo(now());
		board.message = data;
		break;
	case CANE_1:
		caneEffects(data);
		break;
	case BOMB_MUSIC: case INDIAN_MUSIC: case CLOUDS_1:
		circuit(0, data);
		break;
	case CANE_MUSIC:
		soundTo(now());
		sn76477Off(&board.saucer, true);
		// fall through
	case CLOUDS_2: case CRASH_5:
		circuit(1, data);
		break;
	default:
		break;
	}
}

// --- The memory ---

static uint8_t* color(uint16_t address) {             // a color for 8 dots of four lines, or of eight on one board; or NULL
	unsigned const area = address >> 13;
	if (hw.m->map == ROLLS) {
		return area == 5 || area == 7 ? &board.colors[area == 7][(address & 0x1F) | (address & 0x1F00) >> 3] : NULL;
	}
	return (hw.m->map == CHASES && area == 6) || (hw.m->map == FLUSHES && area == 5) ? &board.colors[0][(address & 0x1F) | (address & 0x1F80) >> 2] : NULL;
}

static void bankSet(void) {
	const uint8_t* const from = hw.rom + board.bank * 0x4000u;
	for (unsigned mirror = 0; mirror < 0x10000; mirror += 0x8000) {
		arc8080Map(&bus, (uint16_t) mirror, (uint16_t) (mirror + 0x1FFF), from, NULL);
		arc8080Map(&bus, (uint16_t) (mirror + 0x4000), (uint16_t) (mirror + 0x5FFF), from + 0x2000, NULL);
	}
}

static uint8_t readOther(uint16_t address) {
	const uint8_t* const c = color(address);
	if (c) {
		return *c;
	}
	if (hw.m->map == COSMIC && address == 0x5800) {
		uint8_t const random = (uint8_t) ~hw.stars[board.starsAt];
		board.starsAt = (board.starsAt + (board.frames ? board.frames - 1 + (now() >= hw.hidden) : 0)) % STARS;
		return random & 0x3F;
	}
	if (hw.m->map == BANKED && address >> 13 == 3) {
		return eepromOut(&board.eeprom, (int64_t) (now() * 1000000 / hw.ticks));
	}
	return 0;
}

static void writeOther(uint16_t address, uint8_t data) {
	uint8_t* const c = color(address);
	if (c) {
		*c = data;
	} else if (hw.m->map == COSMIC && address == 0x5800) {
		board.starsHow = data & 15;
	} else if (hw.m->map == BANKED && address >> 13 == 3) {
		eepromSet(&board.eeprom, data & 0x40, data & 0x10, data & 1, (int64_t) (now() * 1000000 / hw.ticks));
	} else if (hw.m->map == BANKED && address >> 13 == 7) {
		board.bank = (uint8_t) ((data >> 4 & 4) | (data >> 3 & 2) | (data & 1));
		bankSet();
	}
}

static uint8_t seaRead(uint16_t address) {            // the board with a 6800
	const uint8_t* const c = color(address);
	if (address < 0x2000) {
		return address < sizeof(board.more) ? board.more[address] : board.colors[1][address & (COLORS - 1)];
	}
	if (address >= 0x4000 && address < 0x6000) {
		return board.ram[address & (RAM - 1)];
	}
	switch (address) {
	case 0x8008: return (uint8_t) *hw.in[3];
	case 0x8009: return (uint8_t) (board.shift >> board.shiftCount);
	case 0x800A: return lines(2);
	case 0x800B:
		arc6801Line(&board.other, false);
		return (uint8_t) *hw.in[0];
	default: return c ? *c : 0;
	}
}

static void seaWrite(uint16_t address, uint8_t data) {
	uint8_t* const c = color(address);
	if (address < 0x2000) {
		*(address < sizeof(board.more) ? &board.more[address] : &board.colors[1][address & (COLORS - 1)]) = data;
	} else if (address >= 0x4000 && address < 0x6000) {
		board.ram[address & (RAM - 1)] = data;
	} else if (address == 0x8018) {
		board.shift = (uint16_t) (board.shift >> 8 | data << 7);
	} else if (address == 0x8019) {
		board.shiftCount = ~data & 7;
	} else if (c) {
		*c = data;
	}
}

static void event(int64_t cycle);
static void acknowledge(void);

static void mapSet(void) {
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.event = event, bus.acknowledge = acknowledge;
	const uint8_t* const upper = hw.rom + 0x4000;
	unsigned const ramAt = hw.m->map == DARK ? 0x4000 : 0x2000;
	unsigned const romEnd = hw.m->map == DARK ? 0x17FF : 0x1FFF;
	for (unsigned mirror = 0; mirror < (hw.m->map == ROOT || hw.m->map == BANKED ? 0x10000 : 0x8000); mirror += 0x8000) {
		arc8080Map(&bus, (uint16_t) mirror, (uint16_t) (mirror + romEnd), hw.rom, NULL);
		arc8080Map(&bus, (uint16_t) (mirror + ramAt), (uint16_t) (mirror + ramAt + (hw.m->map == SHUTTLES ? 0x1800 : RAM) - 1), board.ram, board.ram);
		if (hw.m->map == ROOT) {
			arc8080Map(&bus, (uint16_t) (mirror + 0x6000), (uint16_t) (mirror + 0x7FFF), board.ram, board.ram);
		}
	}
	switch (hw.m->map) {
	case ROOT:
		arc8080Map(&bus, 0xC000, 0xDFFF, upper, NULL);
		// fall through
	case CHASES: case ROLLS:
		arc8080Map(&bus, 0x4000, 0x5FFF, upper, NULL);
		break;
	case COSMIC:
		arc8080Map(&bus, 0x5C00, 0x5FFF, board.colors[0], board.colors[0]);
		// fall through
	case ESCAPES:
		arc8080Map(&bus, 0x4000, 0x57FF, upper, NULL);
		break;
	case DARK:
		arc8080Map(&bus, 0x1800, 0x1FFF, board.more, board.more);
		break;
	case SHUTTLES:
		arc8080Map(&bus, 0x4000, 0x43FF, board.more, board.more);
		arc8080Map(&bus, 0x6000, 0x63FF, board.more, board.more);
		break;
	case BANKED:
		bankSet();
		break;
	default:
		break;
	}
}

// --- The picture ---

struct Film { uint16_t left, top, right, bottom; uint32_t color; };
struct Films { const char* name; uint16_t width, height; bool lies; struct Film film[14]; };  // lies: the screen does, otherwise it stands on its side
static const struct Films films[] = {
	{ "invaders", 224, 260, false, { { 0, 184, 224, 240, 0x20FF20 }, { 16, 240, 134, 260, 0x20FF20 }, { 0, 32, 224, 62, 0xFF2020 } } },
	{ "cosmicmo", 224, 260, false, { { 0, 0, 224, 260, 0xFF8CFF }, { 0, 184, 224, 260, 0xFFFF26 }, { 0, 0, 224, 63, 0x26FF26 } } },
	{ "spacecom", 224, 256, false, { { 0, 0, 224, 256, 0x1AFF33 }, { 0, 54, 224, 212, 0xFF1A1A }, { 0, 88, 224, 182, 0xFFFF1A }, { 0, 120, 224, 152, 0x1A33FF } } },
	{ "yosakdon", 224, 260, false, { { 0, 0, 80, 17, 0x20FFFF }, { 100, 0, 224, 17, 0xFF33FF }, { 75, 0, 146, 40, 0x40FF33 }, { 0, 33, 224, 60, 0x40FF33 },
		{ 0, 56, 224, 96, 0x4D66FF }, { 0, 96, 224, 130, 0x20FFFF }, { 0, 128, 224, 160, 0xFFFF1A }, { 0, 159, 224, 192, 0xFF33FF }, { 0, 191, 224, 216, 0xFF4040 },
		{ 0, 215, 224, 259, 0x20FFFF }, { 131, 238, 186, 259, 0xFFFF20 }, { 0, 232, 224, 239, 0xFF4040 } } },
	{ "shuttlei", 448, 512, false, { { 0, 0, 448, 365, 0x20FF20 }, { 0, 365, 448, 399, 0xFF8010 }, { 0, 399, 448, 512, 0xFF2020 } } },
	{ "escmars", 224, 260, false, { { 0, 0, 224, 40, 0x20FF20 }, { 0, 40, 224, 180, 0xFF8010 }, { 0, 180, 224, 240, 0xFF2020 }, { 0, 240, 224, 260, 0x20FF20 } } },
	{ "galactic", 224, 260, false, { { 0, 0, 224, 260, 0x00FF66 }, { 0, 47, 224, 70, 0xFF3326 }, { 0, 70, 224, 192, 0xFFFF33 }, { 0, 192, 224, 214, 0x3399FF } } },
	{ "attackfc", 400, 300, true, { { 0, 0, 400, 300, 0xFFE61A } } },
	{ "gunchamp", 400, 300, true, { { 0, 0, 400, 300, 0xFF2626 }, { 0, 36, 400, 300, 0xFF4A26 }, { 0, 38, 400, 300, 0xFF6E26 }, { 0, 40, 400, 300, 0xFF9126 },
		{ 0, 42, 400, 300, 0xFFB526 }, { 0, 44, 400, 300, 0xFFD926 }, { 0, 46, 400, 300, 0xFFFF26 }, { 0, 165, 400, 300, 0xD9D94A }, { 0, 167, 400, 300, 0xB5B56E },
		{ 0, 169, 400, 300, 0x919191 }, { 0, 171, 400, 300, 0x6E6EB5 }, { 0, 173, 400, 300, 0x4A4AD9 }, { 0, 175, 400, 300, 0x2626FF } } },
};

static void filmsLoad(void) {
	static const struct { const char *set, *film; } named[] = {
		{ "cosmicm2", "cosmicmo" }, { "yosakdona", "yosakdon" }, { "skylove", "shuttlei" }, { "resclunar", "escmars" }, { "spacmiss", "galactic" }, { "attackfcu", "attackfc" },
		// Black and white
		{ "sisv", "" }, { "sisv1", "" }, { "sisv2", "" }, { "sisv3", "" }, { "spcebttl", "" }, { "invaddlx", "" }, { "starw", "" }, { "ozmawarsmr", "" },
		{ "spaceph", "" }, { "solfight", "" }, { "tst_invd", "" }, { "invmulti", "" }, { "astropal", "" }, { "claybust", "" }, { "cane", "" }, { "darthvdr", "" },
	};
	const char* const set = arcGame.wiredAs->name;
	const char* name = set;
	const struct Films* f = NULL;
	for (unsigned i = 0; i < sizeof(named) / sizeof(named[0]); i++) {
		name = strcmp(set, named[i].set) ? name : named[i].film;
	}
	for (unsigned i = 0; i < sizeof(films) / sizeof(films[0]) && *name; i++) {
		f = strcmp(name, films[i].name) ? f : &films[i];
	}
	f = f || !*name || hw.m->look != WHITE || hw.m->map != ROOT ? f : &films[0];
	hw.filmed = f != NULL;
	hw.films[0] = 0xFFFFFF;
	for (unsigned i = 0; f && i < sizeof(f->film) / sizeof(f->film[0]); i++) {
		hw.films[i + 1] = f->film[i].color;
	}
	unsigned const width = (unsigned) arcOutput.width;
	for (unsigned y = 0; f && y < hw.height; y++) {
		for (unsigned x = 0; x < width; x++) {
			unsigned const across = f->lies ? (2 * x + 1) * f->width / (2 * width) : (2 * y + 1) * f->width / (2 * hw.height);
			unsigned const down = f->lies ? (2 * y + 1) * f->height / (2 * hw.height) : (2 * (width - 1 - x) + 1) * f->height / (2 * width);
			uint8_t film = 0;
			for (unsigned i = 0; i < sizeof(f->film) / sizeof(f->film[0]); i++) {
				const struct Film* const p = &f->film[i];
				film = across >= p->left && across < p->right && down >= p->top && down < p->bottom ? (uint8_t) (i + 1) : film;
			}
			hw.film[y * width + x] = film;
		}
	}
}

// The colors of eight dots, of those that are lit and those that aren't
static void colorsOf(unsigned y, unsigned column, unsigned* lit, unsigned* unlit) {
	unsigned const tile = (y >> 3) << 5 | column, fine = (y >> 2) << 5 | column;
	const uint8_t* const colors = board.colors[0];
	*unlit = 0;
	switch (hw.m->look) {
	case FROM_PROM: case FROM_PROM_BLUE:
		*lit = board.red ? 1 : hw.prom[((board.map ? 0x400 : 0) + tile) & (hw.promSize - 1)] & 7;
		*unlit = hw.m->look == FROM_PROM ? 0 : 2;
		break;
	case CHASE:
		*lit = colors[fine] & 7;
		*unlit = board.plain ? 0 : (hw.prom[tile & (hw.promSize - 1)] & 0x0C) == 0x0C && board.twoSkies ? 4 : 2;
		break;
	case CHASE_CV:
		*lit = colors[fine] & 7, *unlit = 2;
		break;
	case FROM_RAM:
		*lit = colors[fine] & 7;
		break;
	case FROM_RAM_LOW:
		*lit = ~colors[fine] & 7;
		break;
	case TWO_RAMS:
		*lit = colors[tile] & 15, *unlit = board.colors[1][tile] & 15;
		break;
	case CLOUDS:
		*lit = ~colors[fine] & 7, *unlit = hw.prom[tile & (hw.promSize - 1)] & 1 ? 6 : 2;
		break;
	default:
		*lit = colors[tile] & 7;
		break;
	}
}

static void lineOf(unsigned y, uint32_t* line) {      // from left to right as the picture stands, 260 dots
	const uint8_t* const from = &board.ram[y * COLUMNS];
	uint32_t const white = 0xFFFFFF;
	switch (hw.m->look) {
	case WHITE: case STAYS_WHITE:                     // the dots come out half a character late
		memset(line, 0, 4 * sizeof(line[0]));
		for (unsigned x = 0; x < 256; x++) {
			line[x + 4] = from[x >> 3] >> (x & 7) & 1 ? white : 0;
		}
		break;
	case TWISTED:                                     // the next character's first dot makes this one red or green, and its place adds blue
		memset(line, 0, 4 * sizeof(line[0]));
		for (unsigned x = 4; x < WIDTH; x++) {
			unsigned const column = (x - 4) >> 3, at = (y * COLUMNS + column + 1) & (RAM - 1);
			line[x] = from[column] >> ((x - 4) & 7) & 1 ? (board.ram[at] & 1 ? 0x00FF00 : 0xFF0000) | ((column * 8 + 4) & 0x20 ? 0xFF : 0) : 0;
		}
		break;
	case SHUTTLE:
		for (unsigned x = 0; x < 256; x++) {
			line[x] = from[x >> 3] << (x & 7) & 0x80 ? white : 0;
		}
		break;
	case COMMAND:
		for (unsigned x = 0; x < 256; x++) {
			line[x] = from[x >> 3] >> ((x & 7) ^ (board.flip ? 7 : 0)) & 1 ? white : 0;
		}
		break;
	default: {
		unsigned lit = 0, unlit = 0;
		uint8_t const cloud = (uint8_t) (y - board.cloud);
		for (unsigned column = 0; column < COLUMNS; column++, line += 8) {
			colorsOf(y, column, &lit, &unlit);
			bool const sky = hw.m->look == CLOUDS && cloud < 64 && !(hw.prom[((y >> 3) << 5 | column) & (hw.promSize - 1)] & 8);
			for (unsigned i = 0; i < 8; i++) {
				unsigned pen = from[column] >> i & 1 ? lit : unlit;
				if (sky && !(from[column] >> i & 1)) {
					unsigned const x = column * 8 + i;
					pen = hw.clouds[(x >> 2 & 3) | (~cloud & 0x3Fu) << 2] >> (~x & 3) & 1 ? 7 : pen;
				}
				line[i] = hw.pens[pen];
			}
		}
		unsigned const edge = hw.m->look == CLOUDS ? 6 : hw.m->look == FROM_PROM_BLUE || hw.m->look == CHASE_CV || (hw.m->look == CHASE && !board.plain) ? 2 : 0;
		for (unsigned i = 0; i < 4; i++) {
			line[i] = hw.pens[edge];
		}
	}
	}
}

static void starsShow(void) {                         // four dots to each of the others, and a random number for each of them
	int const speed = 2 - (board.starsHow & 7) + (board.starsHow & 8 ? 4096 : 0);
	if (board.frames != board.starsFrame) {
		int64_t const moved = (int64_t) speed * (int32_t) (board.frames - board.starsFrame) % STARS;
		board.starsFrom = (uint32_t) (((int64_t) board.starsFrom + moved + STARS) % STARS);
		board.starsFrame = board.frames;
	}
	for (unsigned y = 0; y < BOTTOM; y++) {
		uint32_t* const line = &arcPicture[y * WIDTH * hw.wide];
		uint32_t at = (board.starsFrom + y * 1024) % STARS;
		for (unsigned x = 0; x < 1024; x++) {
			board.bright = (x >> 4 & 1) == (y & 1) ? 0 : board.bright;
			uint8_t const star = hw.stars[at];
			at = at + 1 < STARS ? at + 1 : 0;
			if (!(star & 0x80)) {
				board.bright ^= 1;
			} else if (line[x * hw.wide / 4] == hw.pens[0]) {
				line[x * hw.wide / 4] = hw.pens[(star & (board.bright ? 0x3F : 0x0F)) + 8];
			}
		}
	}
}

static void show(void) {
	unsigned const width = hw.m->look == WITH_STARS ? WIDTH : (unsigned) arcOutput.width;
	bool const films = hw.filmed && !arcMameLike, flips = board.flip && hw.m->look != STAYS_WHITE && hw.m->look != COMMAND;
	for (unsigned y = 0; y < hw.height; y++) {
		uint32_t line[WIDTH];
		unsigned const to = flips ? hw.height - 1 - y : y;
		lineOf(y + hw.first, line);
		if (hw.m->look == WITH_STARS) {
			for (unsigned x = 0; x < WIDTH; x++) {
				for (unsigned i = 0; i < hw.wide; i++) {
					arcPicture[(to * WIDTH + x) * hw.wide + i] = x >= (flips ? 4 : 0) && x < (flips ? WIDTH : 256) ? line[flips ? WIDTH - 1 - x : x] : 0;
				}
			}
			continue;
		}
		uint32_t* const out = &arcPicture[to * width];
		for (unsigned x = 0; x < width; x++) {
			unsigned const at = flips ? width - 1 - x : x;
			out[at] = films && line[x] ? hw.films[hw.film[to * width + at]] : line[x];
		}
	}
	if (hw.m->look == WITH_STARS) {
		starsShow();
	}
}

// --- Loading ---

static void clocksSet(void) {
	static const uint32_t hertz[] = { [NORMAL] = 1996800, [TEN] = 2000000, [FAST] = 2000000, [SLOW] = 1800000, [IS_6800] = 1500000 };
	board.clock.hertz = (uint64_t) hertz[hw.m->cpu] * arcCpuPercent / 100;
	board.otherClock.hertz = PSG_HERTZ, board.stepClock.hertz = STEP_HERTZ;
	board.clock.base = board.otherClock.base = board.stepClock.base = hw.ticks;
}

static void voltsSet(void) {
	if (hw.kind == CIRCUIT_CANE) {
		hw.saucer[0].vcoTop = board.volts + ABOVE;
	}
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= hw.ticks, board.otherClock.rest %= hw.ticks, board.stepClock.rest %= hw.ticks;
	if (hw.m->cpu != IS_6800) {
		arc8080Loaded(&board.cpu);
	}
	if (hw.m->cpu == IS_6800 || hw.m->voices & REVENGE) {
		arc6801Loaded(&board.other);
	}
	if (hw.m->voices & (SAUCER | HEARD)) {
		sn76477Loaded(&board.saucer);
	}
	if (hw.m->voices & SPEAKER) {
		arcDacLoaded(&board.speaker, STEPS);
	}
	if (hw.m->voices & REVENGE) {
		psgLoaded(&board.psg);
	}
	board.turnAt = board.turnAt < 0 ? 0 : board.turnAt, board.effect &= 7, board.effectNext &= 7, board.effectLow &= 1, board.explodes &= 1;
	board.volts = board.volts < 0 || board.volts > 5 * (int64_t) VOLT ? 0 : board.volts;
	voltsSet();
	arcStreamLoaded(&saucer);
	arcStreamLoaded(&beeps);
	arcStreamLoaded(&recordings);
	arcStreamLoaded(&tones);
	board.starsFrom %= STARS, board.starsAt %= STARS, board.starsHow &= 15, board.bright &= 1;
	board.shiftCount &= 7, board.step = (uint8_t) (board.step % (hw.steps ? hw.steps : 1)), board.bank &= 7;
	board.flip &= 1, board.red &= 1, board.map &= 1, board.muted &= 1, board.late &= 1, board.plain &= 1, board.twoSkies &= 1;
	if (board.nmi < 0 || board.nmi > NMI) {
		board.nmi = 0;
	}
	mapSet();
}

static void pensSet(void) {
	for (unsigned i = 0; i < 8; i++) {
		bool const swapped = hw.m->pens != RGB && hw.m->pens != ROLLING;
		uint32_t const red = i & (hw.m->pens == ROLLING ? 4 : 1) ? 0xFF0000 : 0, blue = i & (swapped ? 2 : hw.m->pens == ROLLING ? 1 : 4) ? 0xFF : 0;
		uint32_t const full = red | (i & (swapped ? 4 : 2) ? 0xFF00 : 0) | blue;
		hw.pens[i] = hw.m->pens == ROLLING ? full >> 1 & 0x7F7F7F : full;
		hw.pens[i + 8] = full;
	}
	if (hw.m->pens == ROLLING) {
		hw.pens[5] = 0xFF0080, hw.pens[6] = 0xFF8000;
	} else if (hw.m->pens == SEA_PENS) {
		hw.pens[0] = 0x8080FF;
	} else if (hw.m->pens == STAR_PENS) {
		static const uint8_t levels[4] = { 0, 80, 80, 255 };
		for (unsigned i = 0; i < 64; i++) {
			hw.pens[i + 8] = (uint32_t) levels[(i >> 3 & 2) | (i >> 1 & 1)] << 16 | (uint32_t) levels[(i >> 4 & 2) | (i & 1)] << 8 | levels[(i >> 2 & 2) | (i >> 2 & 1)];
		}
	}
}

// Undoes what some boards did to their programs
static bool decrypt(struct ArcMemory* program) {
	const char* const init = arcGame.set->init;
	uint8_t* const rom = program->data;
	if (!strcmp(init, "spacecom")) {                  // (a byte that was read wrong)
		rom[0x10] = 0xF5;
	} else if (!strcmp(init, "invrvnge")) {
		struct ArcMemory* const sound = arcMemory("audiocpu");
		for (unsigned i = 0; sound && i < 0x800 && sound->size >= 0xE800; i++) {
			for (unsigned at = 0xC000 + i; at < 0x10000; at += 0x2000) {
				uint8_t const b = sound->data[at];
				sound->data[at] = (uint8_t) ((b & 0xE7) | (b >> 1 & 8) | (b << 1 & 0x10));
			}
		}
	} else if (!strcmp(init, "vortex") || !strcmp(init, "attackfc")) {
		uint8_t* const copy = malloc(program->size);
		if (!copy) {
			return false;
		}
		memcpy(copy, rom, program->size);
		for (uint32_t i = 0; i < program->size; i++) {
			rom[*init == 'v' ? i ^ (i < 0x6000 ? 0x209 : 0x208) : (i & ~0x300u) | (i >> 1 & 0x100) | (i << 1 & 0x200)] = copy[i];
		}
		free(copy);
	} else if (!strcmp(init, "invmulti")) {
		static const uint8_t lines[8] = { 7, 3, 4, 5, 0, 6, 1, 2 }, bits[8] = { 0, 6, 5, 7, 4, 3, 1, 2 };  // the highest first
		const struct ArcMemory* const user = arcMemory("user1");
		for (uint32_t i = 0; user && i < user->size && i < program->size; i++) {
			uint32_t from = i & 0x100FF;
			uint8_t data = 0;
			for (unsigned b = 0; b < 8; b++) {
				from |= (i >> (8 + lines[b]) & 1) << (15 - b);
			}
			for (unsigned b = 0; b < 8; b++) {
				data = (uint8_t) (data | (user->data[from] >> bits[b] & 1) << (7 - b));
			}
			rom[i] = data;
		}
	}
	return true;
}

static void portsFind(void) {
	static const char* const tags[4][3] = { { "IN0", "P1", "DSW" }, { "IN1", "INPUTS", "P2" }, { "IN2", "P2", NULL }, { "IN3", "PADDLE", NULL } };
	static const uint32_t none = 0;
	for (unsigned i = 0; i < 4; i++) {
		hw.in[i] = &none;
		for (unsigned k = 0; k < 3 && tags[i][k]; k++) {
			if (hw.in[i] != &none || !fieldsAsked(tags[i][k], NULL)) {
				continue;
			}
			struct ArcPortLine asked[ANSWERS];
			unsigned const count = arcPortLines(tags[i][k], asked, ANSWERS);
			hw.in[i] = arcPort(tags[i][k]);
			for (unsigned n = 0, filled = 0; n < count && n < ANSWERS; n++) {
				for (unsigned ask = 0; ask < ASKS; ask++) {
					if (!strcmp(asked[n].name, askNames[ask])) {
						hw.answers[i][filled].ask = (uint8_t) ask, hw.answers[i][filled++].mask = (uint8_t) asked[n].mask;
					}
				}
			}
		}
	}
	static const struct { const char* tag; const uint32_t** to; } others[] = {
		{ "CONTP1", &hw.sticks[0] }, { "CONTP2", &hw.sticks[1] }, { "CAB", &hw.cabinet }, { "P2GATE", &hw.gate }, { "SW6SW7", &hw.switches[0] },
		{ "SW5", &hw.switches[1] }, { "GUNX", &hw.gun[0] }, { "GUNY", &hw.gun[1] },
	};
	for (unsigned i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
		*others[i].to = fieldsAsked(others[i].tag, NULL) ? arcPort(others[i].tag) : &none;
	}
}

static enum InvadersCircuit circuitOf(void) {
	static const struct { const char* name; enum InvadersCircuit kind; } others[] = {
		{ "ballbomb", CIRCUIT_BALLBOMB }, { "indianbt", CIRCUIT_INDIANBT }, { "lupin3", CIRCUIT_INDIANBT }, { "lupin3a", CIRCUIT_INDIANBT },
		{ "polaris", CIRCUIT_POLARIS }, { "schaser", CIRCUIT_SCHASER }, { "crashrd", CIRCUIT_SCHASER }, { "cane", CIRCUIT_CANE },
	};
	for (unsigned i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
		if (!strcmp(hw.m->name, others[i].name)) {
			return others[i].kind;
		}
	}
	return hw.m->voices & CIRCUIT ? CIRCUIT_INVADERS : CIRCUIT_NONE;
}

static void soundLoad(char* problem, size_t size) {
	static const char* const usual[] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", NULL };
	static const char* const rescue[] = { "alienexplosion", "rescueshipexplosion", "beamgun", "thrust", "bonus2", "bonus3", "shootingstar", "stepl", "steph", NULL };
	static const char* const ozmas[] = { "ow0", "ow1", "ow2", "ow3", "ow4", "ow5", "ow6", "ow7", "ow8", "ow9", "ow10", "ow11", "ow12", "ow13", "ow14", NULL };
	static const char* const lupin[] = { "cap", "bark", "walk1", "walk2", "warp", "extend", "kick", NULL };
	const char* const name = hw.m->name;
	hw.steps = 1, hw.firstStep = 3;
	if (hw.m->voices & RECORDED) {
		if (!strncmp(name, "lrescue", 7) || !strcmp(name, "escmars")) {
			arcSamplesLoad("lrescue", rescue, problem, size);
		} else if (!strcmp(name, "ozmawars")) {
			arcSamplesLoad("ozmawars", ozmas, problem, size);
		} else if (!strncmp(name, "lupin3", 6)) {
			arcSamplesLoad("lupin3", lupin, problem, size);
			hw.steps = 2, hw.firstStep = 2;
		} else {
			arcSamplesLoad("invaders", usual, problem, size);
			hw.steps = 4;
		}
	}
	struct Sn76477Parts parts = { .attack = 100e3, .amplitude = 56e3, .feedback = 10e3, .vcoCap = 0.1e-6, .vco = 8200, .pitchVolts = 5, .slfCap = 1e-6, .slf = 120e3 };
	if (hw.kind == CIRCUIT_SCHASER) {
		parts = (struct Sn76477Parts) { .noise = 47e3, .filter = 330e3, .filterCap = 470e-12, .decay = 2.2e6, .envelopeCap = 1e-6, .attack = 4700, .amplitude = 200e3,
			.feedback = 33e3, .vcoCap = 0.1e-6, .vco = 39e3, .pitchVolts = 5, .slfCap = 1e-6, .slf = 120e3, .oneShotCap = 0.1e-6, .oneShot = 220e3 };
	} else if (hw.kind == CIRCUIT_CANE) {
		parts = (struct Sn76477Parts) { .noise = 39e3, .filter = 1e3, .filterCap = 1000e-12, .decay = 1e6, .envelopeCap = 1e-6, .attack = 47e3, .amplitude = 100 + 20e3,
			.feedback = 4700, .vcoCap = 3300e-12, .vco = 100e3, .pitchVolts = 5, .slfCap = 1e-6, .slf = 33e3, .oneShotCap = 10e-6, .oneShot = 100e3 };
	}
	sn76477Rates(&hw.saucer[0], &parts);
	parts.amplitude = hw.kind == CIRCUIT_SCHASER ? 1 / (1 / 200e3 + 1 / 68e3) : parts.amplitude;
	sn76477Rates(&hw.saucer[1], &parts);
	for (unsigned i = 1; i < 8; i++) {                // (MAME has the parts of 5 for 6 too)
		unsigned const in = i == 6 && arcMameLike ? 5 : i;
		double const through = 1 / ((in & 1 ? 1 / 15e3 : 0) + (in & 2 ? 1 / 39e3 : 0) + (in & 4 ? 1 / 82e3 : 0));
		hw.turns555[i] = (uint32_t) (0.8873 * (through + 20e3) * 1e-6 * hw.ticks + 0.5);
	}
	hw.turns555[8] = (uint32_t) (0.693 * 2 * 20e3 * 1e-6 / 2 * hw.ticks + 0.5);
	if (hw.m->voices & REVENGE) {
		memset(&otherBus, 0, sizeof(otherBus));
		otherBus.kind = ARC_6802, otherBus.read = boardRead, otherBus.write = boardWrite;
		for (unsigned page = 0xC0; page < 0x100; page++) {
			otherBus.pages[page] = hw.soundRom + (page << 8 & 0xE700);
		}
	}
}

static void unload(void) {
	free(hw.stars);
	hw.stars = NULL;
	arcSamplesFree();
}

static bool load(char* problem, size_t size) {
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const prom = arcMemory("proms"), *const clouds = arcMemory("user1"), *const sound = arcMemory("audiocpu");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.m = strcmp(machines[i].name, arcGame.set->machine) ? hw.m : &machines[i];
	}
	unsigned const look = hw.m ? hw.m->look : 0;
	bool const needsProm = look == FROM_PROM || look == FROM_PROM_BLUE || look == CHASE || look == CLOUDS;
	if (!hw.m || !program || program->size < 0x10000 || (hw.m->map == BANKED && program->size < 0x20000) || (needsProm && (!prom || prom->size < 0x400)) ||
	    (look == CLOUDS && (!clouds || clouds->size < 0x100)) || (hw.m->voices & REVENGE && (!sound || sound->size < 0x10000)) ||
	    (look == WITH_STARS && !(hw.stars = malloc(STARS))) || !decrypt(program)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.kind = circuitOf();
	hw.rom = program->data, hw.romSize = program->size;
	hw.prom = needsProm ? prom->data : NULL, hw.promSize = needsProm ? prom->size : 0;
	hw.clouds = look == CLOUDS ? clouds->data : NULL, hw.soundRom = sound ? sound->data : NULL;
	portsFind();
	for (unsigned port = 0; port < 256; port++) {
		unsigned const readMask = hw.m->readMask ? hw.m->readMask : 0xFF, writeMask = hw.m->writeMask ? hw.m->writeMask : 0xFF;
		hw.reads[port] = UNREAD, hw.writes[port] = UNWRITTEN;
		for (unsigned i = 0; i < 6 && hw.m->in[i].what; i++) {
			hw.reads[port] = (port & readMask) == hw.m->in[i].port ? hw.m->in[i].what : hw.reads[port];
		}
		for (unsigned i = 0; i < 8 && (hw.m->out[i].what || hw.m->out[i].port); i++) {
			hw.writes[port] = (port & writeMask) == hw.m->out[i].port ? hw.m->out[i].what : hw.writes[port];
		}
	}

	// The beam. Most boards have a crystal of 19.968 MHz, a tenth of it for the processor and a fourth for the dots; two have one of 18 MHz
	hw.height = BOTTOM, hw.first = 32;
	if (look == COMMAND) {
		hw.ticks = hw.dots = 6000000, hw.line = 384, hw.lines = 260;
	} else if (look == SHUTTLE) {
		hw.ticks = 60 * 256 * 125, hw.dots = 60, hw.line = 125, hw.lines = 256, hw.height = 192, hw.first = 0;
	} else {
		hw.ticks = 9984000, hw.dots = hw.ticks / 2, hw.line = 640, hw.lines = 262;
	}
	hw.frame = hw.line * hw.lines, hw.hidden = look == SHUTTLE ? hw.ticks / 400 : hw.line * (hw.lines - hw.height);
	hw.interrupts[0] = (BOTTOM - hw.height) * hw.line, hw.interrupts[1] = (hw.lines - hw.height + MIDDLE) * hw.line;
	pensSet();
	uint32_t shift = 0;
	for (unsigned i = 0; hw.stars && i < STARS; i++) {
		hw.stars[i] = (uint8_t) ((~shift & 0x1F8) >> 3 | ((shift & 0xFE00) == 0xFE00 ? 0x80 : 0));
		shift = shift >> 1 | ((shift >> 12 ^ ~shift) & 1) << 16;
	}
	soundLoad(problem, size);

	hw.wide = arcMameLike ? 4 : 1;                    // (cosmo's stars are a fourth of a dot wide)
	arcOutput.width = look == WITH_STARS ? (int) (WIDTH * hw.wide) : look == SHUTTLE || look == COMMAND ? 256 : WIDTH, arcOutput.height = (int) hw.height;
	arcOutput.frameRate = (double) hw.ticks / hw.frame, arcOutput.soundRate = SOUNDS * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	filmsLoad();
	unsigned const ramAt = hw.m->map == DARK || hw.m->map == FLUSHES ? 0x4000 : 0x2000;
	arcWork = (struct ArcWork) { board.ram, RAM, ramAt };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.colors[0], COLORS, 0xC000 };
	if (hw.m->map == BANKED) {
		memset(board.eeprom.data, 0xFF, sizeof(board.eeprom.data));
		arcKept.data = board.eeprom.data, arcKept.size = sizeof(board.eeprom.data);
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&saucer);
	arcStreamPart(&beeps);
	arcStreamPart(&recordings);
	arcStreamPart(&tones);
	if (hw.kind) {
		bool const heard = hw.m->voices & HEARD;
		if (!arcDiscreteLoad(invadersCircuit(hw.kind), hw.ticks, heard ? saucerTo : NULL, problem, size)) {
			unload();
			return false;
		}
		hw.circuit = arcDiscreteOutput(0, arcOutput.soundRate, hw.kind == CIRCUIT_INVADERS ? 0.5 : !strcmp(hw.m->name, "indianbt") ? 0.25 : 1.0);
		if (heard) {
			arcDiscreteStream(0, &saucer, SOUND_RATE, 1.0);
		}
	}
	return true;
}

// --- Running ---

static void reset(void) {                             // what the watchdog does as well
	if (hw.m->cpu == IS_6800) {
		arc6801Reset(&board.other, &otherBus);
	} else {
		arc8080Reset(&board.cpu);
		if (hw.m->voices & REVENGE) {
			arc6801Reset(&board.other, &otherBus);
		}
	}
	board.blanks = 0;
	if (hw.kind == CIRCUIT_SCHASER) {
		board.effectLow = board.effect = board.effectNext = board.explodes = 0;
		board.turnAt = FOREVER, board.turnLeft = 0;
	}
	board.bark = hw.m->dog == TIME ? 255 * (int64_t) hw.frame : FOREVER;
}

static void acknowledge(void) {
	// (Taken in the very cycle in which it came, it is on the line that asked, though the cycle may have begun a hair before.)
	unsigned const turn = board.turn ? board.turn - 1u : 0;
	bool const isAtOnce = board.cpu.clock <= blankCycles(&board.clock, hw.interrupts[turn], hw.dots);
	unsigned const line = isAtOnce ? (hw.interrupts[turn] / hw.line + hw.height) % hw.lines : lineNow();
	unsigned const count = line < BOTTOM ? line + 32 : line - BOTTOM + 0xDA;  // the vertical counter, which starts anew at the blank
	board.cpu.irq = 0;
	board.cpu.vector = hw.m->map == DARK ? 0xFF : count & 0x40 ? 0xD7 : 0xCF;
}

static void event(int64_t cycle) {
	if (board.bark < (int64_t) hw.frame && cycle >= arcCycles(&board.clock, board.bark > 0 ? (uint64_t) board.bark : 0)) {
		int64_t const at = board.bark;
		reset();
		board.bark += hw.m->dog == TIME ? at : 0;
	}
	while (board.turn < 2 && cycle >= turnAt()) {
		if (hw.m->cpu == IS_6800) {
			arc6801Line(&board.other, true);
		} else if (hw.m->map != DARK) {
			// (MAME takes the 8080 to let interrupts through until its program first says so: one from before that waits for it)
			board.cpu.irq = board.cpu.enabled || (arcMameLike && !board.cpu.everEnabled);
		} else if (board.turn == 0) {
			board.cpu.irq = 1;
		}
		board.turn++;
	}
	eventSet();
}

static void power(void) {
	uint8_t kept[sizeof(board.eeprom.data)];
	memcpy(kept, board.eeprom.data, sizeof(kept));
	memset(&board, 0, sizeof(board));
	clocksSet();
	mapSet();
	if (hw.m->cpu == IS_6800) {
		memset(&otherBus, 0, sizeof(otherBus));
		otherBus.kind = ARC_6802, otherBus.read = seaRead, otherBus.write = seaWrite;
		for (unsigned page = 0xD8; page < 0x100; page++) {
			otherBus.pages[page] = hw.rom + (page << 8);
		}
	}
	arc8080Power(&board.cpu);
	if (hw.m->cpu == IS_6800 || hw.m->voices & REVENGE) {
		arc6801Power(&board.other, &otherBus);
	}
	board.nmi = NMI / 2;                              // (half a turn of its counter: by then the program has its stack)
	sn76477Power(&board.saucer);
	board.saucer.vcoBySlf = hw.kind != CIRCUIT_CANE, board.saucer.shape = 1;
	sn76477Off(&board.saucer, true);
	board.turnAt = FOREVER;
	voltsSet();
	if (hw.kind == CIRCUIT_CANE) {
		sn76477Off(&board.saucer, false);
	}
	arcDacPower(&board.speaker);
	board.speaker.slow = 8;
	arcSamplesPower(&board.recorded);
	psgPower(&board.psg);
	eepromPower(&board.eeprom, false);
	if (hw.m->map == BANKED) {
		memcpy(board.eeprom.data, kept, sizeof(kept));
	}
	double const louder = !strncmp(hw.m->name, "lrescue", 7) || !strcmp(hw.m->name, "escmars") ? 0.75 : 1.0;
	arcStreamSet(&saucer, SOUND_RATE, arcOutput.soundRate, 0.5);
	arcStreamSet(&beeps, SOUND_RATE, arcOutput.soundRate, 0.25 * 0.546);  // (MAME divides its loudspeaker's filter by the sum of its steps' sizes)
	arcStreamSet(&recordings, SOUND_RATE, arcOutput.soundRate, louder);
	arcStreamSet(&tones, PSG_HERTZ / PSG_CLOCKS, arcOutput.soundRate, 0.375);
	if (hw.circuit) {
		arcDiscretePower();
	}
	board.starsHow = 3;
	board.bark = hw.m->dog == TIME ? 255 * (int64_t) hw.frame : FOREVER;
	board.late = arcMameLike;                         // (MAME's screens start at a blank that nobody is told of)
}

static void blankStarts(void) {
	if (hw.m->dog == BLANKS && ++board.blanks == 255) {
		reset();
	}
	if (hw.m->look == CLOUDS && ++board.cloudSpeed >= 4) {
		board.cloudSpeed = 0, board.cloud++;
	}
}

static void shotTake(void) {                          // where the gun points as its trigger is pulled, for a quarter of a second
	bool const pulled = *hw.in[1] & 2;
	if (pulled && !board.pulled) {
		board.gun = (uint16_t) (((*hw.gun[0] & 0xFF) >> 3 | (*hw.gun[1] & 0xFF) << 5) + 2);
		board.gunLeft = (int32_t) (hw.ticks / 4);
	}
	board.pulled = pulled;
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	hw.turned = 0, hw.mutedBefore = board.muted;
	board.turn = board.late;
	if (!board.late) {
		blankStarts();
	}
	board.late = 0;
	if (hw.gun[0] != hw.gun[1]) {
		shotTake();
	}
	eventSet();
	int64_t const cycles = arcCycles(&board.clock, hw.frame), until = blankCycles(&board.clock, hw.frame, hw.dots);
	if (hw.m->cpu == IS_6800) {
		for (;;) {
			bool const waits = board.cpu.event < until;
			arc6801Run(&board.other, &otherBus, waits ? board.cpu.event : until);
			if (!waits) {
				break;
			}
			event(board.cpu.event);
		}
	} else {
		arc8080Run(&board.cpu, &bus, until);
	}
	soundTo(hw.frame);
	int64_t const others = arcCycles(&board.otherClock, hw.frame);
	if (hw.m->voices & REVENGE) {
		boardTo(hw.frame);
		psgTo(&board.psg, &wiring, others / PSG_CLOCKS, &tones);
	}
	show();
	board.frames++;                                   // (counted where the blank ends, and MAME's first one has no end)
	if (board.gunLeft > 0 && (board.gunLeft -= (int32_t) hw.frame) <= 0) {
		board.gun = 0;
	}

	static int32_t sums[2 * SOUNDS];
	memset(sums, 0, sizeof(sums));
	if (hw.m->voices & SAUCER) {
		arcStreamMix(&saucer, sums, SOUNDS);
	}
	if (hw.m->voices & SPEAKER) {
		arcStreamMix(&beeps, sums, SOUNDS);
	}
	if (hw.m->voices & RECORDED) {
		arcStreamMix(&recordings, sums, SOUNDS);
	}
	if (hw.m->voices & REVENGE) {
		arcStreamMix(&tones, sums, SOUNDS);
	}
	if (hw.circuit) {
		arcDiscreteFrame(hw.frame);
		arcStreamMix(hw.circuit, sums, SOUNDS);
	}
	bool muted = hw.mutedBefore;
	for (unsigned i = 0, from = 0; i <= hw.turned; i++) {
		unsigned const to = i < hw.turned ? hw.turns[i].sample : SOUNDS;
		if (muted && to > from) {
			memset(&sums[2 * from], 0, 2 * (to - from) * sizeof(sums[0]));
		}
		from = to, muted = i < hw.turned ? hw.turns[i].muted : muted;
	}
	arcSoundFinish(sums, SOUNDS);

	arcClockFrame(&board.clock, hw.frame);
	if (hw.m->cpu == IS_6800) {
		arc6801Frame(&board.other, cycles);
	} else {
		arc8080Frame(&board.cpu, cycles);
	}
	if (hw.m->voices & REVENGE) {
		arc6801Frame(&board.other, others);
		psgFrame(&board.psg, others / PSG_CLOCKS);
		board.nmi -= others;
	}
	arcClockFrame(&board.otherClock, hw.frame);
	int64_t const steps = arcClockFrame(&board.stepClock, hw.frame);
	if (hw.m->voices & (SAUCER | HEARD)) {
		sn76477Frame(&board.saucer, steps);
	}
	if (hw.m->voices & SPEAKER) {
		arcDacFrame(&board.speaker, steps);
	}
	board.samples = 0;
	board.bark -= board.bark < FOREVER ? (int64_t) hw.frame : 0;
	board.turnAt -= board.turnAt < FOREVER ? (int64_t) hw.frame : 0;
	if (hw.m->map == BANKED) {
		eepromFrame(&board.eeprom, (int64_t) hw.frame * 1000000 / hw.ticks);
	}
}

static void mode(void) {
}

const struct ArcBoard invadersBoard = { "Midway's and Taito's board of 1978 with an Intel 8080", load, unload, power, frame, mode };
