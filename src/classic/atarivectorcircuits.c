/* Copyright (c) Couriersud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/bwidow_a.cpp and bzone_a.cpp (BSD-3-Clause). */

// The amplifiers behind the POKEYs of Atari's color vector boards; and the tanks' board, whose shots, explosions and engine are a circuit

#include "atarivectorcircuits.h"
#include "../board.h"
#include "../discrete/node.h"

// --- An amplifier behind a capacitor that a noise empties: a switch puts a resistor aside, which makes it louder ---

#define AMPLIFIER_ON 270                    // ohms of a closed switch
struct Amplifier { double level; };
struct AmplifierSet { double gain[2], most, part; };

static void amplifierReset(struct ArcNode* n) {
	struct AmplifierSet* const s = n->set;
	double const r1 = IN(2), r2 = IN(3), r3 = IN(4), r4 = IN(5), r5 = IN(6), c = IN(7), through = r4 / (r3 + r4);
	s->gain[0] = through * (r5 / (r1 + r2) + 1);
	s->gain[1] = through * (r5 / (RES_2_PARALLEL(AMPLIFIER_ON, r1) + r2) + 1);
	s->most = IN(8) - 1.5;                  // (it comes no nearer to its supply)
	s->part = rcCharge(r5 * c);
	((struct Amplifier*) n->state)->level = 0;
	SET(0, 0);
}

static void amplifierStep(struct ArcNode* n) {
	const struct AmplifierSet* const s = n->set;
	struct Amplifier* const a = n->state;
	double const v = greater(0, lesser(IN(1) * s->gain[IN(0) != 0], s->most));
	a->level += (v - a->level) * s->part;
	SET(0, a->level);
}

static const struct ArcNodeKind arcNode_amplifier = { .step = amplifierStep, .reset = amplifierReset, .outputs = 1, .state = sizeof(struct Amplifier),
	.set = sizeof(struct AmplifierSet) };

// The shots' loudness has a bit of its own (Al Kossow's notes on the board say so); MAME's circuit takes the explosions' for both

static void loudnessStep(struct ArcNode* n) {
	SET(0, arcMameLike ? IN(0) : IN(1));
}
static const struct ArcNodeKind arcNode_loudness = { .step = loudnessStep, .reset = loudnessStep, .outputs = 1 };

// --- The circuits ---

#define BW_R43 RES_M(1)
#define BW_R44 RES_M(1)
#define BW_R45 RES_K(100)
#define BW_R46 RES_K(22)
#define BW_R47 RES_K(1)
#define BW_R48 RES_M(1)
#define BW_R49 RES_K(3.9)
#define BW_R51 RES_K(1)
#define BW_R52 RES_K(3.9)
#define BW_C27 CAP_P(100)
#define BW_C28 CAP_P(1)
#define BW_C30 CAP_U(0.22)
#define BW_C31 CAP_U(0.015)
#define BW_C32 CAP_U(0.015)
#define BW_C33 CAP_U(0.22)
static const discrete_op_amp_filt_info stage1_bwidow_info = { BW_R45, 0, 0, 0, BW_R43, BW_C27, BW_C30, 0, 0.0, 15.0, -15.0 };
static const discrete_op_amp_filt_info stage2_bwidow_info = { BW_R48, 0, 0, 0, BW_R44, BW_C28, 0, 0, 0.0, 15.0, -15.0 };
static const discrete_mixer_desc bwidow_mixer = { DISC_MIXER_IS_OP_AMP, { BW_R49, BW_R46 }, { 0 }, { BW_C33, 0 }, 0, BW_R52, 0, 0, 0, 1.0 };
DISCRETE_SOUND_START(bwidow)
	DISCRETE_INPUTX_STREAM(NODE_100, 0, 5.0 / 32768, 5.0)
	DISCRETE_INPUTX_STREAM(NODE_110, 1, 5.0 / 32768, 5.0)
	DISCRETE_OP_AMP_FILTER(NODE_120, 1, NODE_110, 0, DISC_OP_AMP_FILTER_IS_BAND_PASS_1, &stage1_bwidow_info)
	DISCRETE_OP_AMP_FILTER(NODE_130, 1, NODE_120, 0, DISC_OP_AMP_FILTER_IS_LOW_PASS_1, &stage2_bwidow_info)
	DISCRETE_MIXER2(NODE_290, 1, NODE_100, NODE_130, &bwidow_mixer)
	DISCRETE_OUTPUT(NODE_290, 4096)
DISCRETE_SOUND_END

#define GRAV_R46 RES_K(10)
#define GRAV_C27 CAP_N(1)
static const discrete_op_amp_filt_info stage1_gravitar_info = { BW_R45, 0, 0, 0, BW_R43, GRAV_C27, BW_C30, 0, 0.0, 15.0, -15.0 };
static const discrete_op_amp_filt_info stage2_gravitar_info = { BW_R48, 0, 0, 0, BW_R44, BW_C28, 0, 0, 0.0, 15.0, -15.0 };
static const discrete_mixer_desc gravitar_mixer = { DISC_MIXER_IS_OP_AMP, { BW_R49, GRAV_R46 }, { 0 }, { BW_C33, 0 }, 0, BW_R52, 0, 0, 0, 1.0 };
DISCRETE_SOUND_START(gravitar)
	DISCRETE_INPUTX_STREAM(NODE_100, 0, 5.0 / 32768, 5.0)
	DISCRETE_INPUTX_STREAM(NODE_110, 1, 5.0 / 32768, 5.0)
	DISCRETE_OP_AMP_FILTER(NODE_120, 1, NODE_110, 0, DISC_OP_AMP_FILTER_IS_BAND_PASS_1, &stage1_gravitar_info)
	DISCRETE_OP_AMP_FILTER(NODE_130, 1, NODE_120, 0, DISC_OP_AMP_FILTER_IS_LOW_PASS_1, &stage2_gravitar_info)
	DISCRETE_MIXER2(NODE_290, 1, NODE_100, NODE_130, &gravitar_mixer)
	DISCRETE_OUTPUT(NODE_290, 4096)
DISCRETE_SOUND_END

#define BZ_NOISE_CLOCK 12000
#define TTL_OUT 3.4
#define BZ_INP_EXPLO NODE_10_00
#define BZ_INP_EXPLOLS NODE_10_01
#define BZ_INP_SHELL NODE_10_02
#define BZ_INP_SHELLLS NODE_10_03
#define BZ_INP_ENGREV NODE_10_04
#define BZ_INP_SOUNDEN NODE_10_05
#define BZ_INP_MOTEN NODE_10_07
#define BZ_R11_POT NODE_11
#define BZ_NOISE NODE_20
#define BZ_SHELL_SND NODE_21
#define BZ_EXPLOSION_SND NODE_22
#define BZ_ENGINE_SND NODE_23
#define BZ_POKEY_SND NODE_24
#define BZ_R5 RES_K(1)
#define BZ_R6 RES_K(4.7)
#define BZ_R7 RES_K(1)
#define BZ_R8 RES_K(100)
#define BZ_R9 RES_K(22)
#define BZ_R10 RES_K(100)
#define BZ_R11 RES_K(250)
#define BZ_R12 RES_K(33)
#define BZ_R13 RES_K(10)
#define BZ_R14 RES_K(22)
#define BZ_R15 RES_K(1)
#define BZ_R16 RES_K(1)
#define BZ_R17 RES_K(22)
#define BZ_R18 RES_K(10)
#define BZ_R19 RES_K(33)
#define BZ_R20 RES_K(33)
#define BZ_R21 RES_K(33)
#define BZ_R25 RES_K(100)
#define BZ_R26 RES_K(33)
#define BZ_R27 RES_K(330)
#define BZ_R28 RES_K(100)
#define BZ_R29 RES_K(22)
#define BZ_R30 RES_K(10)
#define BZ_R31 RES_K(100)
#define BZ_R32 RES_K(330)
#define BZ_R33 RES_K(330)
#define BZ_R34 RES_K(33)
#define BZ_R35 RES_K(33)
#define BZ_C9 CAP_U(4.7)
#define BZ_C11 CAP_U(0.015)
#define BZ_C13 CAP_U(10)
#define BZ_C14 CAP_U(10)
#define BZ_C20 CAP_U(0.1)
#define BZ_C21 CAP_U(0.0047)
#define BZ_C22 CAP_U(0.0047)
#define BZ_C29 CAP_U(0.47)
static const discrete_lfsr_desc bzone_lfsr = { DISC_CLK_IS_FREQ, 16, 0, 3, 14, DISC_LFSR_XOR, DISC_LFSR_NOT_IN0, DISC_LFSR_REPLACE, 0x000001, DISC_LFSR_FLAG_OUTPUT_SR_SN1, 15 };
static const discrete_555_desc bzone_vco_desc = { DISC_555_OUT_DC, 5.0, DEFAULT_555_CHARGE, 1.0 };
static const discrete_mixer_desc bzone_eng_mixer_desc = { DISC_MIXER_IS_RESISTOR, { BZ_R20, BZ_R21, BZ_R34, BZ_R35 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, 0, 0, BZ_C29, 0, 0, TTL_OUT };
static const discrete_mixer_desc bzone_final_mixer_desc = { DISC_MIXER_IS_RESISTOR, { BZ_R25, BZ_R28, BZ_R26 + BZ_R20 / 4, BZ_R27 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, 0, BZ_R29, 0, BZ_C20, 0, 1 };
DISCRETE_SOUND_START(bzone)
	DISCRETE_INPUT_DATA(BZ_INPUT)
	DISCRETE_BITS_DECODE(NODE_10, BZ_INPUT, 0, 7, 1)
	DISCRETE_ADJUSTMENT(BZ_R11_POT, RES_K(75), RES_K(10), DISC_LINADJ, 40)
	DISCRETE_LFSR_NOISE(BZ_NOISE, 1, 1, BZ_NOISE_CLOCK / 2, 1.0, 0, 0.5, &bzone_lfsr)
	DISCRETE_COUNTER(NODE_31, 1, 0, BZ_NOISE, 0, 1, DISC_COUNT_UP, 0, DISC_CLK_ON_R_EDGE)
	DISCRETE_BITS_DECODE(NODE_32, NODE_SUB(BZ_NOISE, 1), 11, 14, 1)
	DISCRETE_LOGIC_NAND4(NODE_33, NODE_32_00, NODE_32_01, NODE_32_02, NODE_32_03)
	DISCRETE_COUNTER(NODE_34, 1, 0, NODE_33, 0, 1, DISC_COUNT_UP, 0, DISC_CLK_ON_R_EDGE)
	DISCRETE_RC_CIRCUIT_1(NODE_40, BZ_INP_SHELL, NODE_31, BZ_R14 + BZ_R15, BZ_C9)
	DISCRETE_CUSTOM2(NODE_41, loudness, BZ_INP_EXPLOLS, BZ_INP_SHELLLS, NULL)
	DISCRETE_CUSTOM9(BZ_SHELL_SND, amplifier, NODE_41, NODE_40, BZ_R12, BZ_R13, BZ_R14, BZ_R15, BZ_R32, BZ_C21, 22, NULL)
	DISCRETE_RC_CIRCUIT_1(NODE_50, BZ_INP_EXPLO, NODE_34, BZ_R17 + BZ_R16, BZ_C14)
	DISCRETE_CUSTOM9(BZ_EXPLOSION_SND, amplifier, BZ_INP_EXPLOLS, NODE_50, BZ_R19, BZ_R18, BZ_R17, BZ_R16, BZ_R33, BZ_C22, 22, NULL)
	DISCRETE_SWITCH(NODE_61, 1, BZ_INP_ENGREV, 5.0 * RES_VOLTAGE_DIVIDER(BZ_R7, BZ_R6), 5.0 * RES_VOLTAGE_DIVIDER(BZ_R7, RES_2_PARALLEL(AMPLIFIER_ON + BZ_R5, BZ_R6)))
	DISCRETE_RCDISC3(NODE_62, 1, NODE_61, BZ_R8, BZ_R9, BZ_C13, -0.5)
	DISCRETE_555_ASTABLE_CV(NODE_63, 1, BZ_R10, BZ_R11_POT, BZ_C11, NODE_62, &bzone_vco_desc)
	DISCRETE_LOGIC_INVERT(NODE_64, BZ_INP_MOTEN)
	DISCRETE_COUNTER(NODE_65, 1, NODE_64, NODE_63, 4, 15, DISC_COUNT_UP, 0, DISC_CLK_ON_R_EDGE)
	DISCRETE_TRANSFORM2(NODE_66, NODE_65, 7, "01>")
	DISCRETE_TRANSFORM2(NODE_67, NODE_65, 15, "01=")
	DISCRETE_COUNTER(NODE_68, 1, NODE_64, NODE_63, 6, 15, DISC_COUNT_UP, 0, DISC_CLK_ON_R_EDGE)
	DISCRETE_TRANSFORM2(NODE_69, NODE_68, 7, "01>")
	DISCRETE_TRANSFORM2(NODE_70, NODE_68, 15, "01=")
	DISCRETE_MIXER4(BZ_ENGINE_SND, 1, NODE_66, NODE_67, NODE_69, NODE_70, &bzone_eng_mixer_desc)
	DISCRETE_INPUTX_STREAM(BZ_POKEY_SND, 0, 5.0 / 32768, 0)
	DISCRETE_MIXER4(NODE_280, BZ_INP_SOUNDEN, BZ_SHELL_SND, BZ_EXPLOSION_SND, BZ_ENGINE_SND, BZ_POKEY_SND, &bzone_final_mixer_desc)
	DISCRETE_OUTPUT(NODE_280, 48000)
DISCRETE_SOUND_END

const struct ArcNodeEntry* atariVectorCircuit(enum AtariVectorCircuit which) {
	return which == CIRCUIT_TANKS ? bzone : which == CIRCUIT_GRAVITAR ? gravitar : bwidow;
}
