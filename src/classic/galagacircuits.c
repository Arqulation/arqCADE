/* Copyright (c) Derrick Renaud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/galaga_a.cpp (BSD-3-Clause). */

// Each of the 54XX's three numbers of four bits goes through resistors and a filter that lets one band pass, and an amplifier adds them up. Where
// there is a 52XX, its speech is added after two filters.

#include "galagacircuits.h"

#define DAC_54XX (1.0 / (1.0 / RES_K(47) + 1.0 / RES_K(22) + 1.0 / RES_K(10) + 1.0 / RES_K(4.7)))
#define VREF (5.0 * (RES_K(2.2) / (RES_K(3.3) + RES_K(2.2))))

static const discrete_dac_r1_ladder dac54 = { 4, { RES_K(47), RES_K(22), RES_K(10), RES_K(4.7) }, 0, 0, 0, 0 };
static const discrete_dac_r1_ladder dac52 = { 4, { RES_K(100), RES_K(47), RES_K(22), RES_K(10) }, 0, 0, 0, 0 };
static const discrete_op_amp_filt_info filter1 = { DAC_54XX + RES_K(100), 0, RES_K(22), 0, RES_K(220), CAP_U(0.001), CAP_U(0.001), 0, VREF, 5, 0 };
static const discrete_op_amp_filt_info filter2 = { DAC_54XX + RES_K(47), 0, RES_K(10), 0, RES_K(150), CAP_U(0.01), CAP_U(0.01), 0, VREF, 5, 0 };
static const discrete_op_amp_filt_info filter3 = { DAC_54XX + RES_K(150), 0, RES_K(22), 0, RES_K(470), CAP_U(0.01), CAP_U(0.01), 0, VREF, 5, 0 };
static const discrete_mixer_desc galagaMixer = {
	DISC_MIXER_IS_OP_AMP, { RES_K(33), RES_K(33), RES_K(10) }, { 0 }, { 0 }, 0, RES_K(3.3), 0, CAP_U(0.1), VREF, 40800,
};
static const discrete_mixer_desc filterMixer = {
	DISC_MIXER_IS_OP_AMP, { RES_K(33), RES_K(33), RES_K(10) }, { 0 }, { 0 }, 0, RES_K(3.3), 0, 0, VREF, 1,
};
static const discrete_mixer_desc boscoMixer = {
	DISC_MIXER_IS_RESISTOR, { RES_K(10), RES_K(10) }, { 0 }, { 0 }, 0, RES_K(1), 0, CAP_U(0.1), 0, 462000,
};

#define THE_54XX \
	DISCRETE_INPUT_DATA(NODE_01) \
	DISCRETE_INPUT_DATA(NODE_02) \
	DISCRETE_INPUT_DATA(NODE_03) \
	DISCRETE_DAC_R1(NODE_20, NODE_03, 4, &dac54) \
	DISCRETE_OP_AMP_FILTER(NODE_11, 1, NODE_20, 0, DISC_OP_AMP_FILTER_IS_BAND_PASS_1M, &filter1) \
	DISCRETE_DAC_R1(NODE_30, NODE_02, 4, &dac54) \
	DISCRETE_OP_AMP_FILTER(NODE_12, 1, NODE_30, 0, DISC_OP_AMP_FILTER_IS_BAND_PASS_1M, &filter2) \
	DISCRETE_DAC_R1(NODE_40, NODE_01, 4, &dac54) \
	DISCRETE_OP_AMP_FILTER(NODE_13, 1, NODE_40, 0, DISC_OP_AMP_FILTER_IS_BAND_PASS_1M, &filter3)

DISCRETE_SOUND_START(galagaNodes)
	THE_54XX
	DISCRETE_MIXER3(NODE_90, 1, NODE_11, NODE_12, NODE_13, &galagaMixer)
	DISCRETE_OUTPUT(NODE_90, 1)
DISCRETE_SOUND_END

DISCRETE_SOUND_START(boscoNodes)
	THE_54XX
	DISCRETE_INPUT_DATA(NODE_04)
	DISCRETE_DAC_R1(NODE_50, NODE_04, 4, &dac52)
	DISCRETE_FILTER2(NODE_51, 1, NODE_50, 80, 1.0 / 0.3, DISC_FILTER_HIGHPASS)
	DISCRETE_FILTER2(NODE_52, 1, NODE_51, 2400, 1.0 / 0.9, DISC_FILTER_LOWPASS)
	DISCRETE_GAIN(NODE_14, NODE_52, 0.25)
	DISCRETE_MIXER3(NODE_90, 1, NODE_11, NODE_12, NODE_13, &filterMixer)
	DISCRETE_MIXER2(NODE_91, 1, NODE_90, NODE_14, &boscoMixer)
	DISCRETE_OUTPUT(NODE_91, 1)
DISCRETE_SOUND_END

const struct ArcNodeEntry* galagaCircuit(bool speech) {
	return speech ? boscoNodes : galagaNodes;
}
