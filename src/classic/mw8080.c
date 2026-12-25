/* Copyright (c) Nicola Salmoria, Tormod Tjaberg, Mirko Buffoni, Lee Taylor, Valerio Verrando, Zsolt Vasvari, Derrick Renaud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's midw8080/mw8080bw.cpp, mw8080bw_a.cpp and mw8080bw_v.cpp (BSD-3-Clause). The colored films are those of its layouts (CC0-1.0). */

// Midway's board with an 8080 as it was before and beside the one of 1978 (invaders.c), from 1975 to 1980: the same processor, RAM, picture and shifter, and
// for each game other ports and a sound board of its own. Those are circuits of single parts, which are simulated (mw8080circuits.c), or nobody has worked out,
// and are played from recordings. Those of gunfight, 280zzzap and lagunar are in mw8080netlists.c.

#include "blank.h"
#include "fields.h"
#include "mw8080.h"
#include "mw8080circuits.h"
#include "mw8080netlists.h"
#include "../cpu8080.h"
#include "../samples.h"
#include "../sn76477.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 260, COLUMNS = 32, HEIGHT = 224, FIRST = 32, MIDDLE = 96, LINES = 262,  // MIDDLE: the line at whose start the program is interrupted, as at the blank's
	RAM = 0x2000, STEP_HERTZ = SN76477_HERTZ, SOUND_RATE = STEP_HERTZ / SN76477_STEPS, SOUNDS = 806, SWITCHES = 32, ANSWERS = 4,
	TICKS = 9984000, LINE = 640, FRAME = LINE * LINES, HIDDEN = LINE * (LINES - HEIGHT), DOTS = TICKS / 2,
	TONE_TURN = 1169544,                              // of the maze's 555: 33K, 68K and 1 uF
	CLOUD_FIRST = 0xE0B, CLOUD_LAST = 0x1000,         // of the counter that the clouds are read with
};
enum Read { UNREAD, READ_0, READ_1, READ_2, READ_3, SHIFTED, REVERSED, INVERTED, EITHER };  // the shifter's output, and that with its bits the other way around
enum Write { UNWRITTEN, COUNT, DATA, KICK, TONE_LOW, TONE_HIGH, SOUND_A, SOUND_B, SOUND_C, SOUND_D };
enum Decoder { DECODED, GATES_3, GATES_2, TRENCHES };  // GATES: each of the address's lines is a port by itself
enum Look { WHITE, TRENCH, SKY };
enum Voice { RECORDED = 1, SAUCER = 2, SAUCERS = 4, STEREO = 8, GUNS = 16, RACE = 32 };  // SAUCER: an SN76477, SAUCERS: two, one a side

struct Wire { uint8_t port, what; };
struct Line { uint8_t port, shift, mask, node; };     // lines of a sound port that a circuit's input is on; mask 0 ends the list
struct Cue { uint8_t line, channel, sound, side; };   // line: 8 for each port, and 0x80 so that none is 0; a rising edge starts the sound
struct Machine {
	const char* name;
	uint8_t circuit, voices, look, decoder;
	uint8_t readMask, writeMask;                      // which lines of a port's address count
	uint8_t loud, silent, select;                     // the sound port and its lines that let the sound through, if any does; the line that chooses a control, as a cue's
	uint32_t bark;                                    // milliseconds until the watchdog resets the board, 1 for 255 frames, 0 for none
	double gain, recorded;
	struct Wire in[7], out[10];
	struct Line lines[12];
	struct Cue cues[8];
};
#define A(bit) (0x80 | (bit))
#define B(bit) (0x88 | (bit))
#define USUAL_IN { { 0, READ_0 }, { 1, READ_1 }, { 2, READ_2 }, { 3, SHIFTED } }
#define LATER_IN { { 0, REVERSED }, { 1, READ_0 }, { 2, READ_1 }, { 3, SHIFTED } }
#define EITHER_IN { { 0, READ_0 }, { 1, READ_1 }, { 2, READ_2 }, { 3, EITHER } }
#define FAR_IN(shifted) { { 1, shifted }, { 2, READ_0 }, { 3, REVERSED }, { 4, READ_1 }, { 5, READ_2 }, { 6, READ_3 } }
#define USUAL_OUT { 1, COUNT }, { 2, DATA }, { 4, KICK }
#define TONES { 5, TONE_LOW }, { 6, TONE_HIGH }
#define NODE_AT(node, board) ((node) + ((board) - 1) * 100)
#define AT(node) (((node) - NODE(0)) / (NODE(1) - NODE(0)))
static const struct Machine machines[] = {
	{ "seawolf", NO_CIRCUIT, RECORDED, WHITE, DECODED, 3, 7, 0, 0, 0, 0, 0, 0.6,
		{ { 0, REVERSED }, { 1, READ_0 }, { 2, READ_1 }, { 3, SHIFTED } }, { { 3, DATA }, { 4, COUNT }, { 5, SOUND_A } }, { { 0 } },
		{ { A(0), 0, 0, 0 }, { A(1), 1, 1, 0 }, { A(2), 2, 2, 0 }, { A(3), 3, 3, 0 }, { A(4), 4, 4, 0 } } },
	{ "gunfight", NO_CIRCUIT, GUNS, WHITE, GATES_3, 3, 7, 0, 0, 0, 0, 0, 0, USUAL_IN, { { 0 } }, { { 0 } }, { { 0 } } },
	{ "tornbase", CIRCUIT_TORNBASE, 0, WHITE, GATES_3, 3, 7, 0, 0, 0, 0, 1, 0, USUAL_IN, { { 0 } },
		{ { 0, 0, 1, AT(TORNBASE_TONE_240_EN) }, { 0, 1, 1, AT(TORNBASE_TONE_960_EN) }, { 0, 2, 1, AT(TORNBASE_TONE_120_EN) } }, { { 0 } } },
	{ "zzzap", NO_CIRCUIT, RACE, WHITE, DECODED, 3, 7, 0, 0, 0, 1100, 0, 0, USUAL_IN,
		{ { 2, SOUND_A }, { 3, DATA }, { 4, COUNT }, { 5, SOUND_B }, { 7, KICK } }, { { 0 } }, { { 0 } } },
	{ "lagunar", NO_CIRCUIT, RACE, WHITE, DECODED, 3, 7, 0, 0, 0, 1100, 0, 0, USUAL_IN,
		{ { 2, SOUND_A }, { 3, DATA }, { 4, COUNT }, { 5, SOUND_B }, { 7, KICK } }, { { 0 } }, { { 0 } } },
	{ "maze", CIRCUIT_MAZE, 0, WHITE, GATES_2, 3, 3, 0, 0, 0, 2970, 1, 0, { { 0, READ_0 }, { 1, READ_1 } }, { { 0 } }, { { 0 } }, { { 0 } } },
	{ "boothill", CIRCUIT_BOOTHILL, STEREO, WHITE, DECODED, 3, 7, 0, 0, 0, 2970, 1, 0, EITHER_IN, { USUAL_OUT, { 3, SOUND_A }, TONES },
		{ { 0, 3, 1, AT(BOOTHILL_GAME_ON_EN) }, { 0, 4, 1, AT(BOOTHILL_LEFT_SHOT_EN) }, { 0, 5, 1, AT(BOOTHILL_RIGHT_SHOT_EN) },
			{ 0, 6, 1, AT(BOOTHILL_LEFT_HIT_EN) }, { 0, 7, 1, AT(BOOTHILL_RIGHT_HIT_EN) } }, { { 0 } } },
	{ "checkmat", CIRCUIT_CHECKMAT, 0, WHITE, GATES_2, 3, 3, 0, 8, 0, 2970, 0.4, 0, { { 0, READ_0 }, { 1, READ_1 }, { 2, READ_2 }, { 3, READ_3 } }, { { 0 } },
		{ { 0, 0, 1, AT(CHECKMAT_TONE_EN) }, { 0, 1, 1, AT(CHECKMAT_BOOM_EN) }, { 0, 4, 3, AT(CHECKMAT_TONE_DATA_45) }, { 0, 6, 3, AT(CHECKMAT_TONE_DATA_67) } },
		{ { 0 } } },
	{ "desertgu", CIRCUIT_DESERTGU, 0, WHITE, DECODED, 3, 7, 0, 0, B(3), 1, 0.8, 0, LATER_IN, { USUAL_OUT, { 3, SOUND_A }, TONES, { 7, SOUND_B } },
		{ { 0, 3, 1, AT(DESERTGU_GAME_ON_EN) }, { 0, 4, 1, AT(DESERTGU_RIFLE_SHOT_EN) }, { 0, 5, 1, AT(DESERTGU_BOTTLE_HIT_EN) },
			{ 0, 6, 1, AT(DESERTGU_ROAD_RUNNER_HIT_EN) }, { 0, 7, 1, AT(DESERTGU_CREATURE_HIT_EN) }, { 1, 0, 1, AT(DESERTGU_ROADRUNNER_BEEP_BEEP_EN) },
			{ 1, 1, 1, AT(DESERTGU_TRIGGER_CLICK_EN) } }, { { 0 } } },
	{ "dplay", CIRCUIT_DPLAY, 0, WHITE, DECODED, 3, 7, 0, 0, 0, 1, 0.8, 0, USUAL_IN, { USUAL_OUT, { 3, SOUND_A }, TONES },
		{ { 0, 0, 1, AT(DPLAY_TONE_ON_EN) }, { 0, 1, 1, AT(DPLAY_CHEER_EN) }, { 0, 2, 1, AT(DPLAY_SIREN_EN) }, { 0, 3, 1, AT(DPLAY_WHISTLE_EN) },
			{ 0, 4, 1, AT(DPLAY_GAME_ON_EN) } }, { { 0 } } },
	{ "gmissile", NO_CIRCUIT, RECORDED, WHITE, DECODED, 3, 7, 0, 8, 0, 1, 0, 1, EITHER_IN, { USUAL_OUT, { 3, SOUND_A } }, { { 0 } },
		{ { A(4), 1, 0, 2 }, { A(5), 0, 1, 1 }, { A(6), 0, 0, 1 }, { A(7), 1, 1, 2 } } },
	{ "m4", NO_CIRCUIT, RECORDED, WHITE, DECODED, 3, 7, 0, 8, 0, 1, 0, 1, EITHER_IN, { USUAL_OUT, { 3, SOUND_A }, { 5, SOUND_B } }, { { 0 } },
		{ { A(4), 0, 0, 1 }, { A(5), 2, 0, 2 }, { A(6), 1, 1, 1 }, { A(7), 3, 1, 2 }, { B(0), 1, 1, 1 }, { B(1), 3, 1, 2 } } },
	{ "clowns", CIRCUIT_CLOWNS, RECORDED, WHITE, DECODED, 3, 7, 1, 8, A(1), 1, 0.25, 0.7, USUAL_IN, { USUAL_OUT, { 3, SOUND_A }, TONES, { 7, SOUND_B } },
		{ { 1, 0, 1, AT(CLOWNS_POP_BOTTOM_EN) }, { 1, 1, 1, AT(CLOWNS_POP_MIDDLE_EN) }, { 1, 2, 1, AT(CLOWNS_POP_TOP_EN) }, { 1, 4, 1, AT(CLOWNS_SPRINGBOARD_HIT_EN) } },
		{ { B(5), 0, 0, 0 } } },
	{ "spacwalk", CIRCUIT_SPACWALK, 0, WHITE, DECODED, 7, 7, 0, 4, A(1), 1, 1, 0, USUAL_IN, { USUAL_OUT, { 3, SOUND_A }, TONES, { 7, SOUND_B } },
		{ { 0, 3, 1, AT(SPACWALK_SPACE_SHIP_EN) }, { 1, 0, 1, AT(SPACWALK_TARGET_HIT_BOTTOM_EN) }, { 1, 1, 1, AT(SPACWALK_TARGET_HIT_MIDDLE_EN) },
			{ 1, 2, 1, AT(SPACWALK_TARGET_HIT_TOP_EN) }, { 1, 3, 1, AT(SPACWALK_SPRINGBOARD_HIT1_EN) }, { 1, 4, 1, AT(SPACWALK_SPRINGBOARD_HIT2_EN) },
			{ 1, 5, 1, AT(SPACWALK_SPRINGBOARD_MISS_EN) } }, { { 0 } } },
	{ "shuffle", CIRCUIT_SHUFFLE, 0, WHITE, DECODED, 0xF, 7, 0, 4, 0, 1, 1, 0, FAR_IN(SHIFTED), { USUAL_OUT, { 5, SOUND_A }, { 6, SOUND_B } },
		{ { 0, 0, 1, AT(SHUFFLE_CLICK_EN) }, { 0, 1, 1, AT(SHUFFLE_ROLLOVER_EN) }, { 0, 3, 7, AT(NODE_29) }, { 0, 3, 1, AT(SHUFFLE_ROLLING_3_EN) },
			{ 0, 4, 1, AT(SHUFFLE_ROLLING_2_EN) }, { 0, 5, 1, AT(SHUFFLE_ROLLING_1_EN) }, { 1, 0, 1, AT(SHUFFLE_FOUL_EN) } }, { { 0 } } },
	{ "dogpatch", CIRCUIT_DOGPATCH, STEREO, WHITE, DECODED, 3, 7, 0, 8, 0, 1, 1, 0, USUAL_IN, { USUAL_OUT, { 3, SOUND_A }, TONES },
		{ { 0, 3, 1, AT(DOGPATCH_GAME_ON_EN) }, { 0, 4, 1, AT(DOGPATCH_LEFT_SHOT_EN) }, { 0, 5, 1, AT(DOGPATCH_RIGHT_SHOT_EN) }, { 0, 6, 1, AT(DOGPATCH_HIT_EN) } },
		{ { 0 } } },
	{ "spcenctr", CIRCUIT_SPCENCTR, SAUCER, TRENCH, TRENCHES, 3, 0xFF, 0, 1, 0, 1, 0.45, 0, { { 0, READ_0 }, { 1, READ_1 }, { 2, READ_2 } }, { { 0 } },
		{ { 0, 2, 1, AT(SPCENCTR_CRASH_EN) }, { 1, 4, 1, AT(SPCENCTR_EXPLOSION_EN) }, { 1, 5, 1, AT(SPCENCTR_PLAYER_SHOT_EN) },
			{ 2, 1, 1, AT(SPCENCTR_ENEMY_SHIP_SHOT_EN) }, { 2, 4, 1, AT(SPCENCTR_BONUS_EN) } }, { { 0 } } },
	{ "phantom2", NO_CIRCUIT, RECORDED, SKY, DECODED, 3, 7, 0, 0x24, 0, 1, 0, 1, LATER_IN, { USUAL_OUT, { 5, SOUND_A }, { 6, SOUND_B } }, { { 0 } },
		{ { A(0), 0, 0, 0 }, { B(3), 1, 1, 0 } } },
	{ "bowler", CIRCUIT_BOWLER, 0, WHITE, DECODED, 0xF, 0xF, 0, 4, 0, 1, 1, 0, FAR_IN(INVERTED), { USUAL_OUT, { 5, SOUND_A } },
		{ { 0, 3, 1, AT(BOWLER_FOWL_EN) } }, { { 0 } } },
	{ "blueshrk", CIRCUIT_BLUESHRK, 0, WHITE, DECODED, 3, 7, 0, 0, 0, 1, 0.25, 0, LATER_IN, { USUAL_OUT, { 3, SOUND_A } },
		{ { 0, 0, 1, AT(BLUESHRK_GAME_ON_EN) }, { 0, 1, 1, AT(BLUESHRK_SHOT_EN) }, { 0, 2, 1, AT(BLUESHRK_HIT_EN) }, { 0, 3, 1, AT(BLUESHRK_SHARK_EN) },
			{ 0, 5, 1, AT(BLUESHRK_OCTOPUS_EN) } }, { { 0 } } },
	{ "invad2ct", CIRCUIT_INVAD2CT, SAUCERS | STEREO, WHITE, DECODED, 3, 7, 0, 0x20, 0, 1, 0.5, 0, USUAL_IN,
		{ { 1, SOUND_C }, { 2, COUNT }, { 3, SOUND_A }, { 4, DATA }, { 5, SOUND_B }, { 6, KICK }, { 7, SOUND_D } },
		{ { 0, 1, 1, NODE_AT(INVADERS_MISSILE_EN, 1) }, { 0, 2, 1, NODE_AT(INVADERS_EXPLOSION_EN, 1) }, { 0, 3, 1, NODE_AT(INVADERS_INVADER_HIT_EN, 1) },
			{ 0, 4, 1, NODE_AT(INVADERS_BONUS_MISSLE_BASE_EN, 1) }, { 1, 0, 15, NODE_AT(INVADERS_FLEET_DATA, 1) }, { 1, 4, 1, NODE_AT(INVADERS_SAUCER_HIT_EN, 1) },
			{ 2, 1, 1, NODE_AT(INVADERS_MISSILE_EN, 2) }, { 2, 2, 1, NODE_AT(INVADERS_EXPLOSION_EN, 2) }, { 2, 3, 1, NODE_AT(INVADERS_INVADER_HIT_EN, 2) },
			{ 2, 4, 1, NODE_AT(INVADERS_BONUS_MISSLE_BASE_EN, 2) }, { 3, 0, 15, NODE_AT(INVADERS_FLEET_DATA, 2) }, { 3, 4, 1, NODE_AT(INVADERS_SAUCER_HIT_EN, 2) } },
		{ { 0 } } },
};

enum Ask {                                            // what some lines of the input ports are on
	ASK_ERASE, ASK_HIT_LEFT, ASK_HIT_RIGHT, ASK_PITCH_LEFT, ASK_PITCH_RIGHT, ASK_SCORE, ASK_DOUBLE_LEFT, ASK_DOUBLE_RIGHT, ASK_GUN, ASK_GUN_SWITCHES,
	ASK_CONTROL, ASK_COIN, ASKS
};
static const char* const askNames[ASKS] = {
	"erase_input_r", "tornbase_hit_left_input_r", "tornbase_hit_right_input_r", "tornbase_pitch_left_input_r", "tornbase_pitch_right_input_r", "tornbase_score_input_r",
	"dplay_pitch_left_input_r", "dplay_pitch_right_input_r", "gun_input_r", "dip_sw_0_1_r", "controller_r", "blueshrk_coin_input_r",
};
enum Other {                                          // ports that only those are answered from
	ERASE, ERASE_SWITCH, SCORE, CAB, HIT_LEFT, HIT_RIGHT, PITCH_LEFT, PITCH_RIGHT, GUN_X, GUN_Y, SWITCHES_1, SWITCHES_2, CONTROL_1, CONTROL_2, COIN, OTHERS
};
static const char* const otherTags[OTHERS] = {
	"ERASESW", "ERASEDIP", "SCORESW", "CAB", "LHIT", "RHIT", "LPITCH", "RPITCH", "GUNX", "GUNY", "DIPSW01SET1", "DIPSW01SET2", "CONTP1", "CONTP2", "COIN",
};

// Handles that stand in one of a number of places, whose code only one line's change tells from the next one's
static const struct Handle { const char* machine; uint8_t ports, shift, places, inverted, codes[35]; } handles[] = {
	{ "seawolf", 1, 0, 30, 0x1F, { 0x1E, 0x1C, 0x1D, 0x19, 0x18, 0x1A, 0x1B, 0x13, 0x12, 0x10, 0x11, 0x15, 0x14, 0x16, 0x17, 0x07, 0x06, 0x04, 0x05, 0x01, 0x00, 0x02,
		0x03, 0x0B, 0x0A, 0x08, 0x09, 0x0D, 0x0C, 0x0E } },
	{ "gunfight", 3, 4, 7, 7, { 6, 2, 0, 4, 5, 1, 3 } },
	{ "boothill", 3, 4, 7, 0, { 0, 4, 6, 7, 3, 1, 5 } },
	{ "dogpatch", 3, 4, 7, 0, { 7, 6, 4, 5, 1, 0, 2 } },
	{ "spcenctr", 1, 0, 35, 0, { 0x35, 0x34, 0x36, 0x37, 0x27, 0x26, 0x24, 0x25, 0x21, 0x20, 0x22, 0x23, 0x2B, 0x2A, 0x28, 0x29, 0x2D, 0x2C, 0x2E, 0x2F, 0x0F, 0x0E,
		0x0C, 0x0D, 0x09, 0x08, 0x0A, 0x0B, 0x03, 0x02, 0x00, 0x01, 0x05, 0x04, 0x06 } },
	{ "spcenctr", 2, 0, 20, 0, { 0x22, 0x23, 0x2B, 0x2A, 0x28, 0x29, 0x2D, 0x2C, 0x2E, 0x2F, 0x0F, 0x0E, 0x0C, 0x0D, 0x09, 0x08, 0x0A, 0x0B, 0x03, 0x02 } },
};

static struct {
	struct Arc8080 cpu;
	struct ArcClock clock, stepClock;
	struct Sn76477 saucers[2];
	struct ArcSamples recorded;
	union { struct GunSound guns; struct RaceSound race; };  // of the board that it is
	int64_t samples;                                  // how many of the frame's the recorded sounds have got to, or those two
	int64_t bark;                                     // when the watchdog resets the board, in ticks from the frame's start
	int64_t toneAt;                                   // when the 555 of the maze's tones turns, likewise
	uint8_t ram[RAM];
	uint16_t shift, cloud;
	uint8_t shiftCount, reversed, last[4], selected, muted, turn, late, tone;
	uint8_t trenchWidth, trenchCenter, slopes[16], bright, brightness;
	uint8_t spare[2];
} board;
static struct {
	const struct Machine* m;
	const uint8_t *rom, *clouds;
	const uint32_t *in[4], *others[OTHERS];
	struct { uint8_t ask, mask; } answers[4][ANSWERS + 1];  // the lines of these ports that the board answers itself
	const struct Handle* handles[4];                  // on these ports
	uint8_t reads[256], writes[256];
	uint32_t interrupts[2], barks;                    // all in ticks
	struct Sn76477Rates saucers[2];
	struct ArcStream* circuits[2];
	uint32_t films[12];                               // a film's color, for each dot of the picture one of these
	uint8_t film[WIDTH * HEIGHT];
	bool filmed;
	struct { uint32_t sample; bool muted; } turns[SWITCHES];  // when in this frame the sound was cut off or came back
	unsigned turned;
	bool mutedBefore;
} hw;
static struct Arc8080Bus bus;
static struct ArcStream saucers[2], recordings;
static int32_t parts[2 * SOUNDS];                     // what the guns or the race have made of this frame

// --- Time ---

static uint64_t now(void) {                           // while the processor accesses something, in ticks
	return arcTicks(&board.clock, board.cpu.clock);
}

static unsigned lineNow(void) {
	return (unsigned) (now() / LINE + HEIGHT) % LINES;
}

static int64_t turnAt(void) {                         // when the next of the two interrupts comes
	return blankCycles(&board.clock, hw.interrupts[board.turn], DOTS);
}

static void eventSet(void) {
	int64_t const cycles = hw.barks && board.bark < FRAME ? arcCycles(&board.clock, board.bark > 0 ? (uint64_t) board.bark : 0) : INT64_MAX;
	int64_t const next = board.turn < 2 ? turnAt() : INT64_MAX;
	board.cpu.event = next < cycles ? next : cycles;
}

// --- The sound ---

static unsigned saucersHere(void) {
	return hw.m->voices & SAUCERS ? 2 : hw.m->voices & SAUCER ? 1 : 0;
}

static void soundTo(uint64_t ticks) {
	for (unsigned i = 0; i < saucersHere(); i++) {
		sn76477To(&board.saucers[i], &hw.saucers[i], arcCycles(&board.stepClock, ticks), &saucers[i]);
	}
	int64_t const sample = (int64_t) (ticks * SOUNDS / FRAME);
	if (sample > board.samples) {
		unsigned const more = (unsigned) (sample - board.samples);
		if (hw.m->voices & RECORDED) {
			arcSamplesTo(&board.recorded, more, SOUND_RATE, &recordings);
		} else if (hw.m->voices & GUNS) {
			gunSoundRun(&board.guns, more, &parts[2 * board.samples]);
		} else if (hw.m->voices & RACE) {
			raceSoundRun(&board.race, more, &parts[2 * board.samples]);
		}
		board.samples = sample;
	}
}

static void tell(int node, unsigned data) {
	if (hw.m->circuit) {
		arcDiscreteWrite(now(), node, data);
	}
}

static void mute(bool muted) {
	if (muted != board.muted) {
		board.muted = muted;
		if (hw.turned < SWITCHES) {
			hw.turns[hw.turned].sample = (uint32_t) (now() * SOUNDS / FRAME), hw.turns[hw.turned++].muted = muted;
		}
	}
}

static void sound(unsigned port, uint8_t data) {
	uint8_t const up = data & (uint8_t) ~board.last[port];
	board.last[port] = data;
	soundTo(now());
	for (unsigned i = 0; i < sizeof(hw.m->lines) / sizeof(hw.m->lines[0]) && hw.m->lines[i].mask; i++) {
		const struct Line* const l = &hw.m->lines[i];
		if (l->port == port) {
			tell(NODE(l->node), data >> l->shift & l->mask);
		}
	}
	for (unsigned i = 0; i < sizeof(hw.m->cues) / sizeof(hw.m->cues[0]) && hw.m->cues[i].line; i++) {
		const struct Cue* const c = &hw.m->cues[i];
		if ((c->line >> 3 & 3) == port && up >> (c->line & 7) & 1) {
			arcSampleStart(&board.recorded, c->channel, c->sound, false);
			board.recorded.channel[c->channel].side = c->side;
		}
	}
	if (hw.m->voices & GUNS) {                        // a sound's number switches it on, and any other all of them off
		unsigned const which = ~data >> 4 & 15;
		board.guns.switches = which >= 1 && which <= GUN_SOUNDS ? (uint8_t) (board.guns.switches | 1 << (which - 1)) : 0;
	} else if (hw.m->voices & RACE) {
		*(port ? &board.race.lines : &board.race.drive) = data;
	}
	if (hw.m->silent && hw.m->loud == port) {
		mute(!(data & hw.m->silent));
	}
	if (hw.m->select && (hw.m->select >> 3 & 3) == port) {
		board.selected = data >> (hw.m->select & 7) & 1;
	}
	if (hw.m->voices & SAUCER && port == 2) {
		sn76477Off(&board.saucers[0], data & 0x20);
	} else if (hw.m->voices & SAUCERS && !(port & 1)) {
		sn76477Off(&board.saucers[port >> 1], !(data & 1));
	}
}

static void toneTo(void) {                            // the maze's circuit looks at the players' controls itself, whenever a 555 turns
	for (; hw.m->circuit == CIRCUIT_MAZE && board.toneAt < FRAME; board.toneAt += TONE_TURN) {
		unsigned const controls = ~*hw.in[0] & 0xFF;
		uint64_t const at = board.toneAt > 0 ? (uint64_t) board.toneAt : 0;
		board.tone ^= 1;
		arcDiscreteWrite(at, MAZE_TONE_TIMING, board.tone);
		arcDiscreteWrite(at, MAZE_P1_DATA, controls & 15);
		arcDiscreteWrite(at, MAZE_P2_DATA, controls >> 4);
		arcDiscreteWrite(at, MAZE_JOYSTICK_IN_USE, controls != 0xFF);
		arcDiscreteWrite(at, MAZE_COIN, ~*hw.in[1] >> 3 & 1);
	}
}

// --- The ports ---

static unsigned answer(enum Ask ask) {
	unsigned const cabinet = *hw.others[CAB];
	switch (ask) {
	case ASK_ERASE: return *hw.others[ERASE] & *hw.others[ERASE_SWITCH];
	case ASK_SCORE: return *hw.others[SCORE] & *hw.others[ERASE_SWITCH];
	case ASK_HIT_LEFT: return *hw.others[HIT_LEFT];   // the first upright cabinet has one set of controls, the second two to hit with, and the table two of all
	case ASK_HIT_RIGHT: return *hw.others[cabinet ? HIT_RIGHT : HIT_LEFT];
	case ASK_PITCH_LEFT: return *hw.others[cabinet > 1 ? PITCH_RIGHT : PITCH_LEFT];
	case ASK_PITCH_RIGHT: case ASK_DOUBLE_RIGHT: return *hw.others[PITCH_LEFT];
	case ASK_DOUBLE_LEFT: return *hw.others[cabinet && !arcMameLike ? PITCH_RIGHT : PITCH_LEFT];  // (MAME's table has the left player's lever for both)
	case ASK_GUN: return *hw.others[board.selected ? GUN_X : GUN_Y];
	case ASK_GUN_SWITCHES: return *hw.others[board.selected ? SWITCHES_2 : SWITCHES_1];
	case ASK_CONTROL: return *hw.others[board.selected ? CONTROL_2 : CONTROL_1];
	case ASK_COIN: return *hw.others[COIN];
	default: return 0;
	}
}

static uint8_t lines(unsigned slot) {
	unsigned value = *hw.in[slot];
	for (unsigned i = 0; hw.answers[slot][i].mask; i++) {
		unsigned const mask = hw.answers[slot][i].mask;
		value ^= answer(hw.answers[slot][i].ask) * (mask & (~mask + 1)) & mask;
	}
	const struct Handle* const h = hw.handles[slot];
	if (h) {
		unsigned const mask = h->places > 7 ? h->inverted ? 0x1F : 0x3F : 7, place = value >> h->shift & mask;
		value = (value & ~(mask << h->shift)) | (h->codes[place < h->places ? place : h->places - 1u] ^ h->inverted) << h->shift;
	}
	return (uint8_t) value;
}

static uint8_t turnedAround(uint8_t b) {
	b = (uint8_t) (b >> 4 | b << 4);
	b = (uint8_t) ((b >> 2 & 0x33) | (b & 0x33) << 2);
	return (uint8_t) ((b >> 1 & 0x55) | (b & 0x55) << 1);
}

static uint8_t portIn(uint8_t port) {
	unsigned const what = hw.reads[port];
	uint8_t const shifted = (uint8_t) (board.shift >> board.shiftCount);
	switch (what) {
	case READ_0: case READ_1: case READ_2: case READ_3: return lines(what - READ_0);
	case SHIFTED: return shifted;
	case REVERSED: return turnedAround(shifted);
	case INVERTED: return (uint8_t) ~shifted;
	case EITHER: return board.reversed ? turnedAround(shifted) : shifted;
	default: return 0;
	}
}

static void write(unsigned what, uint8_t data) {
	switch (what) {
	case COUNT:
		board.shiftCount = ~data & 7, board.reversed = data >> 3 & 1;
		break;
	case DATA:
		board.shift = (uint16_t) (board.shift >> 8 | data << 7);
		break;
	case KICK:
		board.bark = (int64_t) now() + hw.barks;
		eventSet();
		break;
	case TONE_LOW:
		tell(MIDWAY_TONE_EN, data & 1), tell(MIDWAY_TONE_DATA_L, data >> 1 & 0x1F);
		break;
	case TONE_HIGH:
		tell(MIDWAY_TONE_DATA_H, data & 0x3F);
		break;
	case SOUND_A: case SOUND_B: case SOUND_C: case SOUND_D:
		sound(what - SOUND_A, data);
		break;
	default:
		break;
	}
}

static void portOut(uint8_t port, uint8_t data) {
	switch (hw.m->decoder) {
	case DECODED:
		write(hw.writes[port], data);
		break;
	case GATES_3:
		write(port & 1 ? SOUND_A : UNWRITTEN, data), write(port & 2 ? COUNT : UNWRITTEN, data), write(port & 4 ? DATA : UNWRITTEN, data);
		break;
	case GATES_2:
		write(port & 1 ? SOUND_A : UNWRITTEN, data), write(port & 2 ? KICK : UNWRITTEN, data);
		break;
	default:                                          // the space flight's: some lines of the address are data
		if ((port & 7) == 0) {
			board.bright = ~data >> 3 & 1;
		} else if ((port & 0x5F) == 0x01 || (port & 0x5F) == 0x09 || (port & 0x5F) == 0x11) {
			write(SOUND_A + (port >> 3 & 3), data);
		} else if ((port & 7) == 2) {
			write(KICK, data);
		} else if ((port & 7) == 3) {
			board.slopes[(port >> 4 & 12) | (port >> 3 & 3)] = data;
		} else if ((port & 7) == 4) {
			board.trenchCenter = data;
		} else if ((port & 7) == 7) {
			board.trenchWidth = data;
		}
	}
}

static uint8_t readOther(uint16_t address) {
	(void) address;
	return 0;
}

static void writeOther(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

static void event(int64_t cycle);
static void acknowledge(void);

static void mapSet(void) {
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.event = event, bus.acknowledge = acknowledge;
	for (unsigned mirror = 0; mirror < 0x10000; mirror += 0x8000) {
		arc8080Map(&bus, (uint16_t) mirror, (uint16_t) (mirror + 0x1FFF), hw.rom, NULL);
		arc8080Map(&bus, (uint16_t) (mirror + 0x2000), (uint16_t) (mirror + 0x3FFF), board.ram, board.ram);
		arc8080Map(&bus, (uint16_t) (mirror + 0x4000), (uint16_t) (mirror + 0x5FFF), hw.rom + 0x4000, NULL);
		arc8080Map(&bus, (uint16_t) (mirror + 0x6000), (uint16_t) (mirror + 0x7FFF), board.ram, board.ram);
	}
}

// --- The picture ---

struct Film { uint16_t left, top, right, bottom; uint32_t color; };  // in half dots, as the screen stands
static const struct Films { const char* machine; struct Film film[11]; } films[] = {
	{ "seawolf", { { 0, 0, 520, 448, 0x4080FF } } },
	{ "gunfight", { { 0, 0, 520, 448, 0xFFFF20 } } },
	{ "zzzap", { { 0, 362, 520, 448, 0x3366FF } } },
	{ "maze", { { 0, 0, 520, 448, 0x33FF80 } } },
	{ "clowns", { { 0, 58, 520, 96, 0x36A5E9 }, { 0, 96, 520, 134, 0x52FF52 }, { 0, 134, 520, 172, 0xFFFF52 } } },
	{ "spacwalk", { { 0, 316, 262, 362, 0x3380FF }, { 262, 316, 520, 362, 0x00E680 }, { 0, 362, 262, 414, 0x00E680 }, { 262, 362, 520, 414, 0x3380FF },
		{ 0, 414, 94, 448, 0x3380FF }, { 94, 414, 244, 448, 0xFFFF40 }, { 244, 414, 282, 448, 0xFF3326 }, { 282, 414, 436, 448, 0xFFFF40 },
		{ 436, 414, 520, 448, 0x00E680 } } },
	{ "phantom2", { { 0, 0, 520, 448, 0x9F9FFF } } },
	{ "invad2ct", { { 0, 0, 55, 448, 0xFFFF20 }, { 55, 0, 104, 448, 0x80FF00 }, { 104, 0, 150, 448, 0x00FF80 }, { 150, 0, 242, 448, 0x20FFFF },
		{ 242, 0, 288, 448, 0x00FF80 }, { 288, 0, 334, 448, 0x20FF20 }, { 334, 0, 380, 448, 0x80FF00 }, { 380, 0, 426, 448, 0xFFFF20 },
		{ 426, 0, 472, 448, 0xFF8000 }, { 472, 0, 520, 448, 0xFF2020 } } },
};

static void filmsLoad(void) {
	const struct Films* f = NULL;
	for (unsigned i = 0; i < sizeof(films) / sizeof(films[0]); i++) {
		f = strcmp(hw.m->name, films[i].machine) ? f : &films[i];
	}
	hw.filmed = f != NULL;
	hw.films[0] = 0xFFFFFF;
	for (unsigned i = 0; f && i < sizeof(f->film) / sizeof(f->film[0]); i++) {
		const struct Film* const p = &f->film[i];
		hw.films[i + 1] = p->color;
		for (unsigned y = p->top / 2; y < p->bottom / 2; y++) {
			memset(&hw.film[y * WIDTH + (p->left + 1) / 2], (int) (i + 1), (p->right + 1) / 2 - (p->left + 1) / 2);
		}
	}
}

static uint32_t through(uint32_t color, uint32_t film) {
	uint32_t seen = 0;
	for (unsigned shift = 0; shift < 24; shift += 8) {
		seen |= ((color >> shift & 0xFF) * (film >> shift & 0xFF) + 127) / 255 << shift;
	}
	return seen;
}

static void lineOf(unsigned y, uint32_t* line) {      // the dots come out half a character late
	const uint8_t* const from = &board.ram[y * COLUMNS];
	memset(line, 0, 4 * sizeof(line[0]));
	for (unsigned x = 0; x < 256; x++) {
		line[x + 4] = from[x >> 3] >> (x & 7) & 1 ? 0xFFFFFF : 0;
	}
}

static void skyShow(void) {                           // clouds behind the dots, two dots to each of theirs
	unsigned counter = board.cloud, before = counter;
	for (unsigned y = 0; y < HEIGHT; y++) {
		uint32_t* const line = &arcPicture[y * WIDTH];
		lineOf(y + FIRST, line);
		for (unsigned x = 0; x < 256; x++) {          // (they come 16 dots late, so that a line begins with the end of the one before)
			unsigned const at = x < 16 ? (before & 0xFE) << 3 | 15 : (counter & 0xFE) << 3 | (x - 16) >> 4;
			bool const isCloud = (x >= 16 || y) && hw.clouds[at] >> (x >> 1 & 7) & 1;
			line[x] = line[x] ? line[x] : isCloud ? 0xC0C0C0 : 0;
		}
		before = counter;
		counter = counter + 1 == CLOUD_LAST ? CLOUD_FIRST : counter + 1;
	}
	board.cloud = (uint16_t) (board.cloud + LINES);
	if (board.cloud >= CLOUD_LAST) {
		board.cloud = (uint16_t) (board.cloud - CLOUD_LAST + CLOUD_FIRST);
	}
}

static uint32_t grey(unsigned level) {
	return level * 0x10101;
}

static void trenchShow(void) {                        // a trench behind the dots, with a top, two sides and a floor
	uint8_t walls[256] = { 0 };                       // a light or a dark line, as it goes on down the sides
	bool light = false, hasTrench = false, hasFloor = false;
	uint8_t width = board.trenchWidth, floor = board.trenchWidth, center = board.trenchCenter;
	board.brightness = board.bright ? 255 : board.brightness > 10 ? (uint8_t) (board.brightness - 10) : 0;
	for (unsigned y = 0; y < HEIGHT; y++) {
		uint32_t* const line = &arcPicture[y * WIDTH];
		lineOf(y + FIRST, line);
		for (unsigned x = 0; x < 256; x++) {
			unsigned level = 0;
			if (!(width & 0x80) && hasTrench) {
				walls[x] = light;
				level = light ? 0xE6 : 0x4D;
			} else if (!(floor & 0x80) && (hasTrench || hasFloor)) {
				level = walls[x] ? 0x80 : 0x1A;
			} else if (hasFloor) {
				walls[x] = walls[(x - 1) & 0xFF];
				level = walls[x] ? 0x66 : 0x0D;
			}
			level = line[x] ? 0xFF : level;
			line[x] = grey(level > board.brightness ? level : board.brightness);
			center++;
			int const by = center & 0x80 ? -1 : 1;
			width = (uint8_t) (width + by), floor = (uint8_t) (floor + by);
		}
		for (unsigned x = 256; x < WIDTH; x++) {
			line[x] = line[x] ? line[x] : grey(board.brightness);
		}
		unsigned const control = board.ram[(y + FIRST) * COLUMNS + COLUMNS - 1], slope = board.slopes[y & 15];
		hasTrench = control & 0x20 ? false : control & 0x40 ? true : hasTrench;
		hasFloor = control & 0x08 ? false : control & 0x10 ? true : hasFloor;
		light = control >> 7;
		width = (uint8_t) (width + (hasTrench ? slope & 3 : 0));
		floor = (uint8_t) (floor + (hasFloor ? slope >> 2 & 3 : 0));
	}
}

static void show(void) {
	if (hw.m->look == SKY) {
		skyShow();
	} else if (hw.m->look == TRENCH) {
		trenchShow();
	} else {
		for (unsigned y = 0; y < HEIGHT; y++) {
			lineOf(y + FIRST, &arcPicture[y * WIDTH]);
		}
	}
	for (unsigned i = 0; hw.filmed && !arcMameLike && i < WIDTH * HEIGHT; i++) {
		arcPicture[i] = arcPicture[i] ? through(arcPicture[i], hw.films[hw.film[i]]) : 0;
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) 1996800 * arcCpuPercent / 100, board.stepClock.hertz = STEP_HERTZ;
	board.clock.base = board.stepClock.base = TICKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= TICKS, board.stepClock.rest %= TICKS;
	arc8080Loaded(&board.cpu);
	for (unsigned i = 0; i < saucersHere(); i++) {
		sn76477Loaded(&board.saucers[i]);
		arcStreamLoaded(&saucers[i]);
	}
	arcStreamLoaded(&recordings);
	if (hw.m->voices & GUNS) {
		gunSoundLoaded(&board.guns);
	} else if (hw.m->voices & RACE) {
		raceSoundLoaded(&board.race);
	}
	board.samples = 0;
	board.shiftCount &= 7, board.reversed &= 1, board.selected &= 1, board.muted &= 1, board.late &= 1, board.tone &= 1, board.bright &= 1;
	board.cloud %= CLOUD_LAST;
	mapSet();
}

static void portsFind(void) {
	static const char* const tags[4] = { "IN0", "IN1", "IN2", "IN3" };
	static const uint32_t none = 0;
	for (unsigned i = 0; i < 4; i++) {
		hw.in[i] = &none;
		if (!fieldsAsked(tags[i], NULL)) {
			continue;
		}
		struct ArcPortLine asked[ANSWERS];
		unsigned const count = arcPortLines(tags[i], asked, ANSWERS);
		hw.in[i] = arcPort(tags[i]);
		for (unsigned n = 0, filled = 0; n < count && n < ANSWERS; n++) {
			for (unsigned ask = 0; ask < ASKS; ask++) {
				if (!strcmp(asked[n].name, askNames[ask])) {
					hw.answers[i][filled].ask = (uint8_t) ask, hw.answers[i][filled++].mask = (uint8_t) asked[n].mask;
				}
			}
		}
	}
	for (unsigned i = 0; i < 4 * sizeof(handles) / sizeof(handles[0]); i++) {
		const struct Handle* const h = &handles[i / 4];
		hw.handles[i % 4] = !strcmp(h->machine, hw.m->name) && h->ports >> i % 4 & 1 ? h : hw.handles[i % 4];
	}
	for (unsigned i = 0; i < OTHERS; i++) {
		hw.others[i] = fieldsAsked(otherTags[i], NULL) ? arcPort(otherTags[i]) : &none;
	}
}

static void recordingsLoad(char* problem, size_t size) {
	static const char* const sea[] = { "shiphit", "torpedo", "dive", "sonar", "minehit", NULL };
	static const char* const two[] = { "1", "2", NULL };
	static const char* const miss[] = { "miss", NULL };
	if (hw.m->voices & RECORDED) {
		arcSamplesLoad(hw.m->name, !strcmp(hw.m->name, "seawolf") ? sea : !strcmp(hw.m->name, "clowns") ? miss : two, problem, size);
	}
}

static void unload(void) {
	arcSamplesFree();
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const program = arcMemory("maincpu"), *const clouds = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.m = strcmp(machines[i].name, arcGame.set->machine) ? hw.m : &machines[i];
	}
	if (!hw.m || !program || program->size < 0x6000 || (hw.m->look == SKY && (!clouds || clouds->size < 0x800))) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.rom = program->data, hw.clouds = clouds ? clouds->data : NULL;
	portsFind();
	for (unsigned port = 0; port < 256; port++) {
		for (unsigned i = 0; i < sizeof(hw.m->in) / sizeof(hw.m->in[0]) && hw.m->in[i].what; i++) {
			hw.reads[port] = (port & hw.m->readMask) == hw.m->in[i].port ? hw.m->in[i].what : hw.reads[port];
		}
		for (unsigned i = 0; i < sizeof(hw.m->out) / sizeof(hw.m->out[0]) && hw.m->out[i].what; i++) {
			hw.writes[port] = (port & hw.m->writeMask) == hw.m->out[i].port ? hw.m->out[i].what : hw.writes[port];
		}
	}
	hw.interrupts[0] = 0, hw.interrupts[1] = (LINES - HEIGHT + MIDDLE) * LINE;
	hw.barks = hw.m->bark == 1 ? 255 * FRAME : hw.m->bark * (TICKS / 1000);
	recordingsLoad(problem, size);

	// The saucer of the space flight, and those of the two sides of the table
	struct Sn76477Parts parts = { .attack = 100e3, .amplitude = 56e3, .feedback = 10e3, .vcoCap = 0.1e-6, .vco = 8200, .pitchVolts = 5, .slfCap = 1e-6, .slf = 120e3 };
	if (hw.m->voices & SAUCER) {
		parts.vcoCap = 0.047e-6, parts.vco = 56e3, parts.slf = 150e3;
	}
	sn76477Rates(&hw.saucers[0], &parts);
	parts.vcoCap = 0.047e-6, parts.vco = 39e3;
	sn76477Rates(&hw.saucers[1], &parts);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) TICKS / FRAME, arcOutput.soundRate = SOUNDS * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	bool const made = hw.m->voices & GUNS ? gunSoundMake(arcOutput.soundRate)
		: hw.m->voices & RACE ? raceSoundMake(arcOutput.soundRate, !strcmp(hw.m->name, "lagunar")) : true;
	if (!made) {
		snprintf(problem, size, "a sound circuit is too large");
		unload();
		return false;
	}
	filmsLoad();
	arcWork = (struct ArcWork) { board.ram, RAM, 0x2000 };
	arcWatched[0] = arcWork;
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&saucers[0]);
	arcStreamPart(&saucers[1]);
	arcStreamPart(&recordings);
	if (hw.m->circuit) {
		if (!arcDiscreteLoad(mw8080Circuit(hw.m->circuit), TICKS, NULL, problem, size)) {
			unload();
			return false;
		}
		for (unsigned i = 0; i < (hw.m->voices & STEREO ? 2 : 1); i++) {
			hw.circuits[i] = arcDiscreteOutput(i, arcOutput.soundRate, hw.m->gain);
		}
	}
	return true;
}

// --- Running ---

static void reset(void) {                             // what the watchdog does as well
	arc8080Reset(&board.cpu);
	board.bark = hw.barks;
}

static void acknowledge(void) {
	// (Taken in the very cycle in which it came, it is on the line that asked, though the cycle may have begun a hair before.)
	unsigned const turn = board.turn ? board.turn - 1u : 0;
	bool const isAtOnce = board.cpu.clock <= blankCycles(&board.clock, hw.interrupts[turn], DOTS);
	unsigned const line = isAtOnce ? (hw.interrupts[turn] / LINE + HEIGHT) % LINES : lineNow();
	unsigned const count = line < HEIGHT ? line + 32 : line - HEIGHT + 0xDA;  // the vertical counter, which starts anew at the blank
	board.cpu.irq = 0;
	board.cpu.vector = count & 0x40 ? 0xD7 : 0xCF;
}

static void event(int64_t cycle) {
	if (hw.barks && board.bark < FRAME && cycle >= arcCycles(&board.clock, board.bark > 0 ? (uint64_t) board.bark : 0)) {
		int64_t const at = board.bark;
		reset();
		board.bark += at;
	}
	while (board.turn < 2 && cycle >= turnAt()) {
		// (MAME takes the 8080 to let interrupts through until its program first says so: one from before that waits for it)
		board.cpu.irq = board.cpu.enabled || (arcMameLike && !board.cpu.everEnabled);
		board.turn++;
	}
	eventSet();
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	mapSet();
	arc8080Power(&board.cpu);
	for (unsigned i = 0; i < 2; i++) {
		sn76477Power(&board.saucers[i]);
		board.saucers[i].vcoBySlf = 1, board.saucers[i].shape = 1;
		sn76477Off(&board.saucers[i], true);
		arcStreamSet(&saucers[i], SOUND_RATE, arcOutput.soundRate, hw.m->voices & SAUCER ? 0.2 : 0.3);
	}
	arcSamplesPower(&board.recorded);
	if (hw.m->voices & GUNS) {
		gunSoundPower(&board.guns);
	} else if (hw.m->voices & RACE) {
		raceSoundPower(&board.race);
	}
	memset(parts, 0, sizeof(parts));
	arcStreamSet(&recordings, SOUND_RATE, arcOutput.soundRate, hw.m->recorded);
	if (hw.m->circuit) {
		arcDiscretePower();
	}
	board.bark = hw.barks, board.toneAt = TONE_TURN;
	board.late = arcMameLike;                         // (MAME's screens start at a blank that nobody is told of)
}

static void oneSide(struct ArcStream* s, int32_t* sums, unsigned side) {
	static int32_t both[2 * SOUNDS];
	memset(both, 0, sizeof(both));
	arcStreamMix(s, both, SOUNDS);
	for (unsigned i = side; i < 2 * SOUNDS; i += 2) {
		sums[i] += both[i];
	}
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	hw.turned = 0, hw.mutedBefore = board.muted;
	board.turn = board.late, board.late = 0;
	eventSet();
	int64_t const cycles = arcCycles(&board.clock, FRAME);
	arc8080Run(&board.cpu, &bus, blankCycles(&board.clock, FRAME, DOTS));
	soundTo(FRAME);
	toneTo();
	show();

	static int32_t sums[2 * SOUNDS];
	memset(sums, 0, sizeof(sums));
	if (hw.m->voices & SAUCER) {
		arcStreamMix(&saucers[0], sums, SOUNDS);
	} else if (hw.m->voices & SAUCERS) {
		oneSide(&saucers[0], sums, 0), oneSide(&saucers[1], sums, 1);
	}
	if (hw.m->voices & RECORDED) {
		arcStreamMix(&recordings, sums, SOUNDS);
	}
	for (unsigned i = 0; hw.m->voices & (GUNS | RACE) && i < 2 * SOUNDS; i++) {
		sums[i] += parts[i], parts[i] = 0;
	}
	if (hw.m->circuit) {
		arcDiscreteFrame(FRAME);
		if (hw.m->voices & STEREO) {
			oneSide(hw.circuits[0], sums, 0), oneSide(hw.circuits[1], sums, 1);
		} else {
			arcStreamMix(hw.circuits[0], sums, SOUNDS);
		}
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

	arcClockFrame(&board.clock, FRAME);
	arc8080Frame(&board.cpu, cycles);
	int64_t const steps = arcClockFrame(&board.stepClock, FRAME);
	for (unsigned i = 0; i < saucersHere(); i++) {
		sn76477Frame(&board.saucers[i], steps);
	}
	board.samples = 0;
	board.bark -= hw.barks ? FRAME : 0;
	board.toneAt -= hw.m->circuit == CIRCUIT_MAZE ? FRAME : 0;
}

static void mode(void) {
}

const struct ArcBoard mw8080Board = { "Midway's boards of 1975 to 1980 with an Intel 8080", load, unload, power, frame, mode };
