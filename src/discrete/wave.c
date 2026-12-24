/* Copyright (c) K.Wilkins, Couriersud, Derrick Renaud, Frank Palazzolo
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause */

// Nodes that make waves: counters, shift registers' noise, oscillators of op amps, gates and inverters. From MAME's discrete sound
// library (src/devices/sound/disc_*.hxx), with its names; what each input is stands at the node's macro in discrete.h.

#include "node.h"

#define DIODE_DROP 0.7
#include <math.h>

enum { DSS_INV_TAB_SIZE = 500 };

static const int disc7492Count[6] = {0x00, 0x01, 0x02, 0x04, 0x05, 0x06};
struct DssCounter {
	double tLeft;
	int lastClock;
	uint32_t lastCount;
};
struct DssCounterSet {
	int clockType, outType, is7492;
	uint32_t min, max;
	int64_t diff;
};

static void dssCounterStep(struct ArcNode* n) {
	struct DssCounter* const c = n->state;
	const struct DssCounterSet* const k = n->set;
	double cycles;
	double dsClock;
	int clock = 0, inc = 0;
	uint32_t lastCount = c->lastCount;  // it is different then output in 7492
	double xTime = 0;
	uint32_t count = lastCount;
	dsClock = IN(2);
	if (k->clockType == DISC_CLK_IS_FREQ) {
		// We need to keep clocking the internal clock even if disabled.
		cycles = (c->tLeft + sampleTime) * dsClock;
		inc = (int) cycles;
		c->tLeft = (cycles - inc) / dsClock;
		if (inc) {
			xTime = c->tLeft / sampleTime;
		}
	} else {
		clock = (int) dsClock;
		// x_time from input clock
		xTime = dsClock - clock;
	}
	// If reset enabled then set output to the reset value. No x_time in reset.
	if (IN(1)) {
		c->lastCount = (int) IN(6);
		SET(0, (int) IN(6));
		return;
	}
	// Only count if module is enabled. This has the effect of holding the output at it's current value.
	if (IN(0)) {
		double vOut;
		switch (k->clockType) {
		case DISC_CLK_ON_F_EDGE:
		case DISC_CLK_ON_R_EDGE:
			// See if the clock has toggled to the proper edge
			clock = (clock != 0);
			if (c->lastClock != clock) {
				c->lastClock = clock;
				if (k->clockType == clock) {
					// Toggled
					inc = 1;
				}
			}
			break;
		case DISC_CLK_BY_COUNT:
			// Clock number of times specified.
			inc = clock;
			break;
		}
		// (the first count isn't always the least or the most)
		if (IN(5)) {
			int64_t const up = (int64_t) count + inc;
			count = (uint32_t) (up > k->max ? k->min + (up - k->min) % k->diff : up);
		} else {
			int64_t const down = (int64_t) count - inc;
			count = (uint32_t) (down < k->min ? k->max - (k->max - down) % k->diff : down);
		}
		c->lastCount = count;
		vOut = k->is7492 ? (uint32_t) disc7492Count[count % 6] : count;
		if (count != lastCount) {
			// the x_time is only output if the output changed.
			switch (k->outType) {
			case DISC_OUT_HAS_XTIME:
				vOut += xTime;
				break;
			case DISC_OUT_IS_ENERGY:
				if (xTime == 0) {
					xTime = 1.0;
				}
				vOut = lastCount;
				if (count > lastCount) {
					vOut += (count - lastCount) * xTime;
				} else {
					vOut -= (lastCount - count) * xTime;
				}
				break;
			}
		}
		SET(0, vOut);
	}
}

static void dssCounterReset(struct ArcNode* n) {
	struct DssCounter* const c = n->state;
	struct DssCounterSet* const k = n->set;
	if ((int) IN(7) & DISC_COUNTER_IS_7492) {
		k->is7492 = 1;
		k->clockType = IN(3);
		k->max = 5;
		k->min = 0;
		k->diff = 6;
	} else {
		k->is7492 = 0;
		k->clockType = IN(7);
		k->max = IN(4);
		k->min = IN(3);
		k->diff = (int64_t) k->max - k->min + 1;
		k->diff = k->diff < 1 ? 1 : k->diff;
	}
	k->outType = k->clockType & DISC_OUT_MASK;
	k->clockType &= DISC_CLK_MASK;
	c->tLeft = 0;
	c->lastCount = 0;
	c->lastClock = 0;
	SET(0, IN(6));  // count starts at reset value
}

static int dssLfsrFunction(int myfunc, int in0, int in1, int bitmask) {
	int retval;
	in0 &= bitmask;
	in1 &= bitmask;
	switch (myfunc) {
	case DISC_LFSR_XOR:
		retval = in0 ^ in1;
		break;
	case DISC_LFSR_OR:
		retval = in0 | in1;
		break;
	case DISC_LFSR_AND:
		retval = in0 & in1;
		break;
	case DISC_LFSR_XNOR:
		retval = in0 ^ in1;
		retval = retval ^ bitmask;  // Invert output
		break;
	case DISC_LFSR_NOR:
		retval = in0 | in1;
		retval = retval ^ bitmask;  // Invert output
		break;
	case DISC_LFSR_NAND:
		retval = in0 & in1;
		retval = retval ^ bitmask;  // Invert output
		break;
	case DISC_LFSR_IN0:
		retval = in0;
		break;
	case DISC_LFSR_IN1:
		retval = in1;
		break;
	case DISC_LFSR_NOT_IN0:
		retval = in0 ^ bitmask;
		break;
	case DISC_LFSR_NOT_IN1:
		retval = in1 ^ bitmask;
		break;
	case DISC_LFSR_REPLACE:
		retval = in0 & ~in1;
		retval = retval | in1;
		break;
	case DISC_LFSR_XOR_INV_IN0:
		retval = in0 ^ bitmask;  // invert in0
		retval = retval ^ in1;  // xor in1
		break;
	case DISC_LFSR_XOR_INV_IN1:
		retval = in1 ^ bitmask;  // invert in1
		retval = retval ^ in0;  // xor in0
		break;
	default:
		retval = 0;
		break;
	}
	return retval;
}

struct DssLfsrNoise {
	double tClock, tLeft;
	unsigned int lfsrReg;
	int last;
	uint8_t resetOnHigh, invertOutput, outIsF0, outLfsrReg;
};

static void dssLfsrNoiseReset(struct ArcNode* n);
static void dssLfsrNoiseStep(struct ArcNode* n) {
	struct DssLfsrNoise* const c = n->state;
	const discrete_lfsr_desc* const info = n->custom;
	double cycles;
	int clock, inc = 0;
	int fb0, fb1, fbresult = 0, noiseFeed;
	if (info->clockType == DISC_CLK_IS_FREQ) {
		// We need to keep clocking the internal clock even if disabled.
		cycles = (c->tLeft + sampleTime) / c->tClock;
		inc = (int) cycles;
		c->tLeft = (cycles - inc) * c->tClock;
	}
	// Reset everything if necessary
	if (((IN(1) == 0) ? 0 : 1) == c->resetOnHigh) {
		dssLfsrNoiseReset(n);
		return;
	}
	switch (info->clockType) {
	case DISC_CLK_ON_F_EDGE:
	case DISC_CLK_ON_R_EDGE:
		// See if the clock has toggled to the proper edge
		clock = (IN(2) != 0);
		if (c->last != clock) {
			c->last = clock;
			if (info->clockType == clock) {
				// Toggled
				inc = 1;
			}
		}
		break;
	case DISC_CLK_BY_COUNT:
		// Clock number of times specified.
		inc = (int) IN(2);
		break;
	}
	if (inc > 0) {
		double vOut;
		noiseFeed = (IN(4) ? 0x01 : 0x00);
		for (clock = 0; clock < inc; clock++) {
			// Fetch the last feedback result
			fbresult = (c->lfsrReg >> info->bitlength) & 0x01;
			// Stage 2 feedback combine fbresultNew with infeed bit
			fbresult = dssLfsrFunction(info->feedbackFunction1, fbresult, noiseFeed, 0x01);
			// Stage 3 first we setup where the bit is going to be shifted into
			fbresult = fbresult * info->feedbackFunction2Mask;
			// Then we left shift the register,
			c->lfsrReg = c->lfsrReg << 1;
			// Now move the fbresult into the shift register and mask it to the bitlength
			c->lfsrReg = dssLfsrFunction(info->feedbackFunction2, fbresult, c->lfsrReg, (1 << info->bitlength) - 1);
			// Now get and store the new feedback result
			// Fetch the feedback bits
			fb0 = (c->lfsrReg >> info->feedbackBitsel0) & 0x01;
			fb1 = (c->lfsrReg >> info->feedbackBitsel1) & 0x01;
			// Now do the combo on them
			fbresult = dssLfsrFunction(info->feedbackFunction0, fb0, fb1, 0x01);
			c->lfsrReg = dssLfsrFunction(DISC_LFSR_REPLACE, c->lfsrReg, fbresult << info->bitlength, (2 << info->bitlength) - 1);
		}
		// Now select the output bit
		if (c->outIsF0) {
			vOut = fbresult & 0x01;
		} else {
			vOut = (c->lfsrReg >> info->outputBit) & 0x01;
		}
		// Final inversion if required
		if (c->invertOutput) {
			vOut = vOut ? 0 : 1;
		}
		// Gain stage
		vOut = vOut ? IN(3) / 2 : -IN(3) / 2;
		// Bias input as required
		vOut = vOut + IN(5);
		SET(0, vOut);
		// output the lfsr reg ?
		if (c->outLfsrReg) {
			SET(1, (double) c->lfsrReg);
		}
	}
	if (!IN(0)) {
		SET(0, 0);
	}
}

static void dssLfsrNoiseReset(struct ArcNode* n) {
	struct DssLfsrNoise* const c = n->state;
	const discrete_lfsr_desc* const info = n->custom;
	int fb0, fb1, fbresult;
	double vOut;
	c->resetOnHigh = (info->flags & DISC_LFSR_FLAG_RESET_TYPE_H) ? 1 : 0;
	c->invertOutput = info->flags & DISC_LFSR_FLAG_OUT_INVERT;
	c->outIsF0 = (info->flags & DISC_LFSR_FLAG_OUTPUT_F0) ? 1 : 0;
	c->outLfsrReg = (info->flags & DISC_LFSR_FLAG_OUTPUT_SR_SN1) ? 1 : 0;
	c->last = (IN(2) != 0);
	if (info->clockType == DISC_CLK_IS_FREQ) {
		c->tClock = 1.0 / IN(2);
	}
	c->tLeft = 0;
	c->lfsrReg = info->resetValue;
	// Now get and store the new feedback result
	// Fetch the feedback bits
	fb0 = (c->lfsrReg >> info->feedbackBitsel0) & 0x01;
	fb1 = (c->lfsrReg >> info->feedbackBitsel1) & 0x01;
	// Now do the combo on them
	fbresult = dssLfsrFunction(info->feedbackFunction0, fb0, fb1, 0x01);
	c->lfsrReg = dssLfsrFunction(DISC_LFSR_REPLACE, c->lfsrReg, fbresult << info->bitlength, (2<< info->bitlength) - 1);
	// Now select and setup the output bit
	vOut = (c->lfsrReg >> info->outputBit) & 0x01;
	// Final inversion if required
	if (info->flags & DISC_LFSR_FLAG_OUT_INVERT) {
		vOut = vOut ? 0 : 1;
	}
	// Gain stage
	vOut = vOut ? IN(3) / 2 : -IN(3) / 2;
	// Bias input as required
	vOut += IN(5);
	SET(0, vOut);
	SET(1, 0);
}

struct DssNoise {
	double phase;
};

static void dssNoiseStep(struct ArcNode* n) {
	struct DssNoise* const c = n->state;
	if (IN(0)) {
		// Only sample noise on rollover to next cycle
		if (c->phase > (2.0 * PI)) {
			// GCC's rand returns a RAND_MAX value of 0x7fff
			int newval = (arcNodeRandom() & 0x7fff) - 16384;
			// make sure the peak to peak values are the amplitude
			double vOut = IN(2) / 2;
			if (newval > 0) {
				vOut *= ((double) newval / 16383);
			} else {
				vOut *= ((double) newval / 16384);
			}
			// Add DC Bias component
			vOut += IN(3);
			SET(0, vOut);
		}
	} else {
		SET(0, 0);
	}
	// Keep the new phasor in the 2Pi range.
	c->phase = fmod(c->phase, 2.0 * PI);
	// The enable input only curtails output, phase rotation still occurs.
	// We allow the phase to exceed 2Pi here, so we can tell when to sample the noise.
	c->phase += ((2.0 * PI * IN(1)) / sampleRate);
}

static void dssNoiseReset(struct ArcNode* n) {
	struct DssNoise* const c = n->state;
	c->phase = 0;
	dssNoiseStep(n);
}

struct DssNote {
	double tLeft;
	int last, count1, count2;
};
struct DssNoteSet {
	double tClock;
	int clockType, outType, max1, max2;
};

static void dssNoteStep(struct ArcNode* n) {
	struct DssNote* const c = n->state;
	const struct DssNoteSet* const k = n->set;
	double cycles;
	int clock = 0, lastCount2, inc = 0;
	double xTime = 0;
	double vOut;
	if (k->clockType == DISC_CLK_IS_FREQ) {
		// We need to keep clocking the internal clock even if disabled.
		cycles = (c->tLeft + sampleTime) / k->tClock;
		inc = (int) cycles;
		c->tLeft = (cycles - inc) * k->tClock;
		if (inc) {
			xTime = c->tLeft / sampleTime;
		}
	} else {
		// separate clock info from x_time info.
		clock = (int) IN(1);
		xTime = IN(1) - clock;
	}
	if (IN(0)) {
		lastCount2 = c->count2;
		switch (k->clockType) {
		case DISC_CLK_ON_F_EDGE:
		case DISC_CLK_ON_R_EDGE:
			// See if the clock has toggled to the proper edge
			clock = (clock != 0);
			if (c->last != clock) {
				c->last = clock;
				if (k->clockType == clock) {
					// Toggled
					inc = 1;
				}
			}
			break;
		case DISC_CLK_BY_COUNT:
			// Clock number of times specified.
			inc = clock;
			break;
		}
		// Count output as long as the data loaded is not already equal to max 1 count.
		if (IN(2) != IN(3)) {
			for (clock = 0; clock < inc; clock++) {
				c->count1++;
				if (c->count1 > k->max1) {
					// Max 1 count reached. Load Data into counter.
					c->count1 = (int) IN(2);
					c->count2 += 1;
					if (c->count2 > k->max2) {
						c->count2 = 0;
					}
				}
			}
		}
		vOut = c->count2;
		if (c->count2 != lastCount2) {
			// the x_time is only output if the output changed.
			switch (k->outType) {
			case DISC_OUT_IS_ENERGY:
				if (xTime == 0) {
					xTime = 1.0;
				}
				vOut = lastCount2;
				if (c->count2 > lastCount2) {
					vOut += (c->count2 - lastCount2) * xTime;
				} else {
					vOut -= (lastCount2 - c->count2) * xTime;
				}
				break;
			case DISC_OUT_HAS_XTIME:
				vOut += xTime;
				break;
			}
		}
		SET(0, vOut);
	} else {
		SET(0, 0);
	}
}

static void dssNoteReset(struct ArcNode* n) {
	struct DssNote* const c = n->state;
	struct DssNoteSet* const k = n->set;
	k->clockType = (int) IN(5) & DISC_CLK_MASK;
	k->outType = (int) IN(5) & DISC_OUT_MASK;
	c->last = (IN(1) != 0);
	c->tLeft = 0;
	k->tClock = 1.0 / IN(1);
	c->count1 = (int) IN(2);
	c->count2 = 0;
	k->max1 = (int) IN(3);
	k->max2 = (int) IN(4);
	SET(0, 0);
}

struct DssOpAmpOsc {
	double thresholdLow, thresholdHigh, vCap;
	uint8_t flipFlop;
};
struct DssOpAmpOscSet {
	double vOutHigh, rTotal, iFixed, iEnable, temp1, temp2, temp3, isLinearCharge, chargeRc[2], chargeExp[2],
		chargeV[2];
	int type;
	uint8_t flipFlopXor, outputType, hasEnable;
};

static void dssOpAmpOscStep(struct ArcNode* n) {
	struct DssOpAmpOsc* const c = n->state;
	const struct DssOpAmpOscSet* const k = n->set;
	const discrete_op_amp_osc_info* const info = n->custom;
	double i = 0;  // Charging current created by vIn
	double v = 0;  // all input voltages mixed
	double dt;  // change in time
	double vCap;  // Current voltage on capacitor, before dt
	double vCapNext = 0;  // Voltage on capacitor, after dt
	double charge[2] = {0};
	double xTime = 0;  // time since change happened
	double exponent;
	uint8_t forceCharge = 0;
	uint8_t enable = IN(0);
	uint8_t updateExponent = 0;
	uint8_t flipFlop = c->flipFlop & 1;
	int countF = 0;
	int countR = 0;
	double vOut = 0;
	dt = sampleTime;  // Change in time
	vCap = c->vCap;  // Set to voltage before change
	// work out the charge currents/voltages.
	switch (k->type) {
	case DISC_OP_AMP_OSCILLATOR_VCO_1:
		// Work out the charge rates.
		// i is not a current. It is being used as a temp variable.
		i = IN(1) * k->temp1;
		charge[0] = (IN(1) - i) / info->r1;
		charge[1] = (i - (IN(1) * k->temp2)) / k->temp3;
		break;
	case DISC_OP_AMP_OSCILLATOR_1 | DISC_OP_AMP_IS_NORTON:
		{
			// resistors can be nodes, so everything needs updating
			double i1, i2;
			// add in enable current if using real enable
			if (k->hasEnable) {
				if (enable) {
					i = k->iEnable;
				}
				enable = 1;
			}
			// Work out the charge rates.
			charge[0] = k->vOutHigh / *n->extra[0] - i;
			charge[1] = (k->vOutHigh - OP_AMP_NORTON_VBE) / *n->extra[1] - charge[0];
			// Work out the Inverting Schmitt thresholds.
			i1 = k->vOutHigh / *n->extra[4];
			i2 = (0.0 - OP_AMP_NORTON_VBE) / *n->extra[3];
			c->thresholdLow = (i1 + i2) * *n->extra[2] + OP_AMP_NORTON_VBE;
			i2 = (k->vOutHigh - OP_AMP_NORTON_VBE) / *n->extra[3];
			c->thresholdHigh = (i1 + i2) * *n->extra[2] + OP_AMP_NORTON_VBE;
			break;
		}
	case DISC_OP_AMP_OSCILLATOR_VCO_1 | DISC_OP_AMP_IS_NORTON:
		// Millman the input voltages.
		if (info->r7 == 0) {
			// No r7 means that the modulation circuit is fed directly into the circuit.
			v = IN(1);
		} else {
			// we need to mix any bias and all modulation voltages together.
			i = k->iFixed;
			i += IN(1) / info->r7;
			if (info->r8 != 0) {
				i += IN(2) / info->r8;
			}
			v = i * k->rTotal;
		}
		// Work out the charge rates.
		v -= OP_AMP_NORTON_VBE;
		charge[0] = v / info->r1;
		charge[1] = v / info->r2 - charge[0];
		// use the real enable circuit
		forceCharge = !enable;
		enable = 1;
		break;
	case DISC_OP_AMP_OSCILLATOR_VCO_2 | DISC_OP_AMP_IS_NORTON:
		// Work out the charge rates.
		i = IN(1) / info->r1;
		charge[0] = i - k->temp1;
		charge[1] = k->temp2 - i;
		// if the negative pin current is less then the positive pin current,
		// then the osc is disabled and the cap keeps charging
		if (charge[0] < 0) {
			forceCharge = 1;
			charge[0] *= -1;
		}
		break;
	case DISC_OP_AMP_OSCILLATOR_VCO_3 | DISC_OP_AMP_IS_NORTON:
		// start with fixed bias
		charge[0] = k->iFixed;
		// add in enable current if using real enable
		if (k->hasEnable) {
			if (enable) {
				charge[0] -= k->iEnable;
			}
			enable = 1;
		}
		// we need to mix any bias and all modulation voltages together.
		v = IN(1) - OP_AMP_NORTON_VBE;
		if (v < 0) {
			v = 0;
		}
		charge[0] += v / info->r1;
		if (info->r6 != 0) {
			v = IN(2) - OP_AMP_NORTON_VBE;
			charge[0] += v / info->r6;
		}
		charge[1] = k->temp1 - charge[0];
		break;
	}
	if (!enable) {
		// we will just output 0 for oscillators that have no real enable.
		SET(0, 0);
		return;
	}
	// Keep looping until all toggling in time sample is used up.
	int turns = 0;
	do {
		if (k->isLinearCharge) {
			if ((flipFlop ^ k->flipFlopXor) || forceCharge) {
				// Charging
				// iC=C*dv/dt works out to dv=iC*dt/C
				vCapNext = vCap + (charge[1] * dt / info->c);
				dt = 0;
				// has it charged past upper limit?
				if (vCapNext > c->thresholdHigh) {
					flipFlop = k->flipFlopXor;
					if (flipFlop) {
						countR++;
					} else {
						countF++;
					}
					if (forceCharge) {
						// we need to keep charging the cap to the max thereby disabling the circuit
						if (vCapNext > k->vOutHigh) {
							vCapNext = k->vOutHigh;
						}
					} else {
						// calculate the overshoot time
						dt = info->c * (vCapNext - c->thresholdHigh) / charge[1];
						xTime = dt;
						vCapNext = c->thresholdHigh;
					}
				}
			} else {
				// Discharging
				vCapNext = vCap - (charge[0] * dt / info->c);
				dt = 0;
				// has it discharged past lower limit?
				if (vCapNext < c->thresholdLow) {
					flipFlop = !k->flipFlopXor;
					if (flipFlop) {
						countR++;
					} else {
						countF++;
					}
					// calculate the overshoot time
					dt = info->c * (c->thresholdLow - vCapNext) / charge[0];
					xTime = dt;
					vCapNext = c->thresholdLow;
				}
			}
		} else {  // non-linear charge
			if (updateExponent) {
				exponent = rcChargeIn(k->chargeRc[flipFlop], dt);
			} else {
				exponent = k->chargeExp[flipFlop];
			}
			vCapNext = vCap + ((k->chargeV[flipFlop] - vCap) * exponent);
			dt = 0;
			if (flipFlop) {
				// Has it charged past upper limit?
				if (vCapNext > c->thresholdHigh) {
					dt = k->chargeRc[1] * arcLog(1.0 / (1.0 - ((vCapNext - c->thresholdHigh) / (k->vOutHigh - vCap))));
					xTime = dt;
					vCapNext = c->thresholdHigh;
					flipFlop = 0;
					countF++;
					updateExponent = 1;
				}
			} else {
				// has it discharged past lower limit?
				if (vCapNext < c->thresholdLow) {
					dt = k->chargeRc[0] * arcLog(1.0 / (1.0 - ((c->thresholdLow - vCapNext) / vCap)));
					xTime = dt;
					vCapNext = c->thresholdLow;
					flipFlop = 1;
					countR++;
					updateExponent = 1;
				}
			}
		}
		vCap = vCapNext;
	} while (dt && ++turns < TURNS);
	if (vCap > k->vOutHigh) {
		vCap = k->vOutHigh;
	}
	if (vCap < 0) {
		vCap = 0;
	}
	c->vCap = vCap;
	xTime = dt / sampleTime;
	switch (k->outputType) {
	case DISC_OP_AMP_OSCILLATOR_OUT_CAP:
		vOut = vCap;
		break;
	case DISC_OP_AMP_OSCILLATOR_OUT_ENERGY:
		if (xTime == 0) {
			xTime = 1.0;
		}
		vOut = k->vOutHigh * (flipFlop ? xTime : (1.0 - xTime));
		break;
	case DISC_OP_AMP_OSCILLATOR_OUT_SQW:
		if (countF + countR >= 2) {
			// force at least 1 toggle
			vOut = c->flipFlop ? 0 : k->vOutHigh;
		} else {
			vOut = flipFlop * k->vOutHigh;
		}
		break;
	case DISC_OP_AMP_OSCILLATOR_OUT_COUNT_F_X:
		vOut = countF ? countF + xTime : countF;
		break;
	case DISC_OP_AMP_OSCILLATOR_OUT_COUNT_R_X:
		vOut = countR ? countR + xTime : countR;
		break;
	case DISC_OP_AMP_OSCILLATOR_OUT_LOGIC_X:
		vOut = c->flipFlop + xTime;
		break;
	}
	SET(0, vOut);
	c->flipFlop = flipFlop;
}

static void dssOpAmpOscReset(struct ArcNode* n) {
	struct DssOpAmpOsc* const c = n->state;
	struct DssOpAmpOscSet* const k = n->set;
	const discrete_op_amp_osc_info* const info = n->custom;
	const double* rInfoPtr;
	int loop;
	double i1 = 0;  // inverting input current
	double i2 = 0;  // non-inverting input current
	// link to resistor static or node values
	rInfoPtr = &info->r1;
	for (loop = 0; loop < 8; loop ++) {
		n->extra[loop] = arcNodeOutput(*rInfoPtr);
		if (n->extra[loop] == NULL) {
			n->extra[loop] = rInfoPtr;
		}
		rInfoPtr++;
	}
	k->isLinearCharge = 1;
	k->outputType = info->type & DISC_OP_AMP_OSCILLATOR_OUT_MASK;
	k->type = info->type & DISC_OP_AMP_OSCILLATOR_TYPE_MASK;
	k->chargeRc[0] = 0;
	k->chargeRc[1] = 0;
	k->chargeV[0] = 0;
	k->chargeV[1] = 0;
	k->iFixed = 0;
	k->hasEnable = 0;
	switch (k->type) {
	case DISC_OP_AMP_OSCILLATOR_VCO_1:
		// The charge rates vary depending on vMod so they are not precalculated.
		// Charges while FlipFlop High
		k->flipFlopXor = 0;
		// Work out the Non-inverting Schmitt thresholds.
		k->temp1 = (info->vP / 2) / info->r4;
		k->temp2 = (info->vP - OP_AMP_VP_RAIL_OFFSET) / info->r3;
		k->temp3 = 1.0 / (1.0 / info->r3 + 1.0 / info->r4);
		c->thresholdLow = k->temp1 * k->temp3;
		c->thresholdHigh = (k->temp1 + k->temp2) * k->temp3;
		// There is no charge on the cap so the schmitt goes high at init.
		c->flipFlop = 1;
		// Setup some commonly used stuff
		k->temp1 = info->r5 / (info->r2 + info->r5);  // voltage ratio across r5
		k->temp2 = info->r6 / (info->r1 + info->r6);  // voltage ratio across r6
		k->temp3 = 1.0 / (1.0 / info->r1 + 1.0 / info->r6);  // input resistance when r6 switched in
		break;
	case DISC_OP_AMP_OSCILLATOR_1 | DISC_OP_AMP_IS_NORTON:
		// Charges while FlipFlop High
		k->flipFlopXor = 0;
		// There is no charge on the cap so the schmitt inverter goes high at init.
		c->flipFlop = 1;
		// setup current if using real enable
		if (info->r6 > 0) {
			k->hasEnable = 1;
			k->iEnable = (info->vP - OP_AMP_NORTON_VBE) / (info->r6 + RES_K(1));
		}
		break;
	case DISC_OP_AMP_OSCILLATOR_2 | DISC_OP_AMP_IS_NORTON:
		k->isLinearCharge = 0;
		// First calculate the parallel charge resistors and volatges.
		// We can cheat and just calcuate the charges in the working area.
		// The thresholds are well past the effect of the voltage drop
		// and the component tolerances far exceed the .5V charge difference
		if (info->r1 != 0) {
			k->chargeRc[0] = 1.0 / info->r1;
			k->chargeRc[1] = 1.0 / info->r1;
			k->chargeV[1] = (info->vP - OP_AMP_NORTON_VBE) / info->r1;
		}
		if (info->r5 != 0) {
			k->chargeRc[0] += 1.0 / info->r5;
			k->chargeV[0] = DIODE_DROP / info->r5;
		}
		if (info->r6 != 0) {
			k->chargeRc[1] += 1.0 / info->r6;
			k->chargeV[1] += (info->vP - OP_AMP_NORTON_VBE - DIODE_DROP) / info->r6;
		}
		k->chargeRc[0] += 1.0 / info->r2;
		k->chargeRc[0] = 1.0 / k->chargeRc[0];
		k->chargeV[0] += OP_AMP_NORTON_VBE / info->r2;
		k->chargeV[0] *= k->chargeRc[0];
		k->chargeRc[1] += 1.0 / info->r2;
		k->chargeRc[1] = 1.0 / k->chargeRc[1];
		k->chargeV[1] += OP_AMP_NORTON_VBE / info->r2;
		k->chargeV[1] *= k->chargeRc[1];
		k->chargeRc[0] *= info->c;
		k->chargeRc[1] *= info->c;
		k->chargeExp[0] = rcCharge(k->chargeRc[0]);
		k->chargeExp[1] = rcCharge(k->chargeRc[1]);
		c->thresholdLow = (info->vP - OP_AMP_NORTON_VBE) / info->r4;
		c->thresholdHigh = c->thresholdLow + (info->vP - 2 * OP_AMP_NORTON_VBE) / info->r3;
		c->thresholdLow = c->thresholdLow * info->r2 + OP_AMP_NORTON_VBE;
		c->thresholdHigh = c->thresholdHigh * info->r2 + OP_AMP_NORTON_VBE;
		// There is no charge on the cap so the schmitt inverter goes high at init.
		c->flipFlop = 1;
		break;
	case DISC_OP_AMP_OSCILLATOR_VCO_1 | DISC_OP_AMP_IS_NORTON:
		// Charges while FlipFlop Low
		k->flipFlopXor = 1;
		// There is no charge on the cap so the schmitt goes low at init.
		c->flipFlop = 0;
		// The charge rates vary depending on vMod so they are not precalculated.
		// But we can precalculate the fixed currents.
		if (info->r6 != 0) {
			k->iFixed += info->vP / info->r6;
		}
		k->iFixed += OP_AMP_NORTON_VBE / info->r1;
		k->iFixed += OP_AMP_NORTON_VBE / info->r2;
		// Work out the input resistance to be used later to calculate the Millman voltage.
		k->rTotal = 1.0 / info->r1 + 1.0 / info->r2 + 1.0 / info->r7;
		if (info->r6) {
			k->rTotal += 1.0 / info->r6;
		}
		if (info->r8) {
			k->rTotal += 1.0 / info->r8;
		}
		k->rTotal = 1.0 / k->rTotal;
		// Work out the Non-inverting Schmitt thresholds.
		i1 = (info->vP - OP_AMP_NORTON_VBE) / info->r5;
		i2 = (info->vP - OP_AMP_NORTON_VBE - OP_AMP_NORTON_VBE) / info->r4;
		c->thresholdLow = (i1 - i2) * info->r3 + OP_AMP_NORTON_VBE;
		i2 = (0.0 - OP_AMP_NORTON_VBE) / info->r4;
		c->thresholdHigh = (i1 - i2) * info->r3 + OP_AMP_NORTON_VBE;
		break;
	case DISC_OP_AMP_OSCILLATOR_VCO_2 | DISC_OP_AMP_IS_NORTON:
		// Charges while FlipFlop High
		k->flipFlopXor = 0;
		// There is no charge on the cap so the schmitt inverter goes high at init.
		c->flipFlop = 1;
		// Work out the charge rates.
		k->temp1 = (info->vP - OP_AMP_NORTON_VBE) / info->r2;
		k->temp2 = (info->vP - OP_AMP_NORTON_VBE) * (1.0 / info->r2 + 1.0 / info->r6);
		// Work out the Inverting Schmitt thresholds.
		i1 = (info->vP - OP_AMP_NORTON_VBE) / info->r5;
		i2 = (0.0 - OP_AMP_NORTON_VBE) / info->r4;
		c->thresholdLow = (i1 + i2) * info->r3 + OP_AMP_NORTON_VBE;
		i2 = (info->vP - OP_AMP_NORTON_VBE - OP_AMP_NORTON_VBE) / info->r4;
		c->thresholdHigh = (i1 + i2) * info->r3 + OP_AMP_NORTON_VBE;
		break;
	case DISC_OP_AMP_OSCILLATOR_VCO_3 | DISC_OP_AMP_IS_NORTON:
		// Charges while FlipFlop High
		k->flipFlopXor = 0;
		// There is no charge on the cap so the schmitt inverter goes high at init.
		c->flipFlop = 1;
		// setup current if using real enable
		if (info->r8 > 0) {
			k->hasEnable = 1;
			k->iEnable = (info->vP - OP_AMP_NORTON_VBE) / (info->r8 + RES_K(1));
		}
		// Work out the charge rates.
		// The charge rates vary depending on vMod so they are not precalculated.
		// But we can precalculate the fixed currents.
		if (info->r7 != 0) {
			k->iFixed = (info->vP - OP_AMP_NORTON_VBE) / info->r7;
		}
		k->temp1 = (info->vP - OP_AMP_NORTON_VBE - OP_AMP_NORTON_VBE) / info->r2;
		// Work out the Inverting Schmitt thresholds.
		i1 = (info->vP - OP_AMP_NORTON_VBE) / info->r5;
		i2 = (0.0 - OP_AMP_NORTON_VBE) / info->r4;
		c->thresholdLow = (i1 + i2) * info->r3 + OP_AMP_NORTON_VBE;
		i2 = (info->vP - OP_AMP_NORTON_VBE - OP_AMP_NORTON_VBE) / info->r4;
		c->thresholdHigh = (i1 + i2) * info->r3 + OP_AMP_NORTON_VBE;
		break;
	}
	k->vOutHigh = info->vP - ((k->type & DISC_OP_AMP_IS_NORTON) ? OP_AMP_NORTON_VBE : OP_AMP_VP_RAIL_OFFSET);
	c->vCap = 0;
	dssOpAmpOscStep(n);
}

struct DssSawtoothwave {
	double phase;
};
struct DssSawtoothwaveSet {
	int type;
};

static void dssSawtoothwaveStep(struct ArcNode* n) {
	struct DssSawtoothwave* const c = n->state;
	const struct DssSawtoothwaveSet* const k = n->set;
	double vOut;
	if (IN(0)) {
		vOut = (k->type == 0) ? c->phase * (IN(2) / (2.0 * PI)) : IN(2) - (c->phase * (IN(2) / (2.0 * PI)));
		vOut -= IN(2) / 2.0;
		// Add DC Bias component
		vOut = vOut + IN(3);
	} else {
		vOut = 0;
	}
	SET(0, vOut);
	// Work out the phase step based on phase/freq & sample rate
	// The enable input only curtails output, phase rotation
	// still occurs
	// phase step = 2Pi/(output period/sample period)
	// boils out to
	// phase step = (2Pi*output freq)/sample freq)
	// Also keep the new phasor in the 2Pi range.
	c->phase = fmod((c->phase + ((2.0 * PI * IN(1)) / sampleRate)), 2.0 * PI);
}

static void dssSawtoothwaveReset(struct ArcNode* n) {
	struct DssSawtoothwave* const c = n->state;
	struct DssSawtoothwaveSet* const k = n->set;
	// Establish starting phase, convert from degrees to radians
	double start = (IN(5) / 360.0) * (2.0 * PI);
	// Make sure its always mod 2Pi
	c->phase = fmod(start, 2.0 * PI);
	// Rising by default, or falling
	k->type = (IN(4)) ? 1 : 0;
	// Step the node to set the output
	dssSawtoothwaveStep(n);
}

struct DssSchmittOsc {
	double vCap;
	int state;
};
struct DssSchmittOscSet {
	double rationIn, ratioFeedback, rc, exponent;
	int enableType;
	uint8_t inputIsVoltage;
};

static void dssSchmittOscStep(struct ArcNode* n) {
	struct DssSchmittOsc* const c = n->state;
	const struct DssSchmittOscSet* const k = n->set;
	const discrete_schmitt_osc_desc* const info = n->custom;
	double supply, vCap, newVCap, t, exponent;
	double vOut = 0;
	// We will always oscillate. The enable just affects the output.
	vCap = c->vCap;
	exponent = k->exponent;
	// Keep looping until all toggling in time sample is used up.
	int turns = 0;
	do {
		t = 0;
		// The charging voltage to the cap is the sum of the input voltage and the gate output voltage in the ratios
		// determined by their resistors in a divider network. The input voltage is selectable as straight voltage in or logic
		// level that will use vGate as its voltage. Note that ration_in is just the ratio of the total voltage and needs to
		// be multipled by the input voltage. ratio_feedback has already been multiplied by vGate to save time because that
		// voltage never changes.
		supply = k->inputIsVoltage ? k->rationIn * IN(1) : (IN(1) ? k->rationIn * info->vGate : 0);
		supply += (c->state ? k->ratioFeedback : 0);
		newVCap = vCap + ((supply - vCap) * exponent);
		if (c->state) {
			// Charging
			// has it charged past upper limit?
			if (newVCap > info->trshRise) {
				// calculate the overshoot time
				t = k->rc * arcLog(1.0 / (1.0 - ((newVCap - info->trshRise) / (info->vGate - vCap))));
				// calculate new exponent because of reduced time
				exponent = rcChargeIn(k->rc, t);
				vCap = newVCap = info->trshRise;
				c->state = 0;
			}
		} else {
			// Discharging
			// has it discharged past lower limit?
			if (newVCap < info->trshFall) {
				// calculate the overshoot time
				t = k->rc * arcLog(1.0 / (1.0 - ((info->trshFall - newVCap) / vCap)));
				// calculate new exponent because of reduced time
				exponent = rcChargeIn(k->rc, t);
				vCap = newVCap = info->trshFall;
				c->state = 1;
			}
		}
	} while (t && ++turns < TURNS);
	c->vCap = newVCap;
	switch (k->enableType) {
	case DISC_SCHMITT_OSC_ENAB_IS_AND:
		vOut = (int) IN(0) && c->state;
		break;
	case DISC_SCHMITT_OSC_ENAB_IS_NAND:
		vOut = !((int) IN(0) && c->state);
		break;
	case DISC_SCHMITT_OSC_ENAB_IS_OR:
		vOut = (int) IN(0) || c->state;
		break;
	case DISC_SCHMITT_OSC_ENAB_IS_NOR:
		vOut = !((int) IN(0) || c->state);
		break;
	}
	vOut *= IN(2);
	SET(0, vOut);
}

static void dssSchmittOscReset(struct ArcNode* n) {
	struct DssSchmittOsc* const c = n->state;
	struct DssSchmittOscSet* const k = n->set;
	const discrete_schmitt_osc_desc* const info = n->custom;
	double rSource;
	k->enableType = info->options & DISC_SCHMITT_OSC_ENAB_MASK;
	k->inputIsVoltage = (info->options & DISC_SCHMITT_OSC_IN_IS_VOLTAGE) ? 1 : 0;
	// The 2 resistors make a voltage divider, so their ratios add together to make the charging voltage.
	k->rationIn = info->rFeedback / (info->rIn + info->rFeedback);
	k->ratioFeedback = info->rIn / (info->rIn + info->rFeedback) * info->vGate;
	// The voltage source resistance works out to the 2 resistors in parallel. So use this for the RC charge constant.
	rSource = 1.0 / ((1.0 / info->rIn) + (1.0 / info->rFeedback));
	k->rc = rSource * info->c;
	k->exponent = rcCharge(k->rc);
	// Cap is at 0V on power up. Causing output to be high.
	c->vCap = 0;
	c->state = 1;
	SET(0, info->options ? 0 : IN(2));
}

struct DssSinewave {
	double phase;
};

static void dssSinewaveStep(struct ArcNode* n) {
	struct DssSinewave* const c = n->state;
	// Set the output
	if (IN(0)) {
		SET(0, (IN(2) / 2.0) * arcSin(c->phase) + IN(3));
		// Add DC Bias component
	} else {
		SET(0, 0);
	}
	// Work out the phase step based on phase/freq & sample rate
	// The enable input only curtails output, phase rotation
	// still occurs
	// phase step = 2Pi/(output period/sample period)
	// boils out to
	// phase step = (2Pi*output freq)/sample freq)
	// Also keep the new phasor in the 2Pi range.
	c->phase = fmod((c->phase + ((2.0 * PI * IN(1)) / sampleRate)), 2.0 * PI);
}

static void dssSinewaveReset(struct ArcNode* n) {
	struct DssSinewave* const c = n->state;
	// Establish starting phase, convert from degrees to radians
	double start = (IN(4) / 360.0) * (2.0 * PI);
	// Make sure its always mod 2Pi
	c->phase = fmod(start, 2.0 * PI);
	// Step the output to make it correct
	dssSinewaveStep(n);
}

struct DssSquarewave {
	double phase, trigger;
};

static void dssSquarewaveStep(struct ArcNode* n) {
	struct DssSquarewave* const c = n->state;
	// Establish trigger phase from duty
	c->trigger = ((100-IN(3)) / 100)*(2.0*PI);
	// Set the output
	if (IN(0)) {
		if (c->phase>c->trigger) {
			SET(0, IN(2) / 2.0 + IN(4));
		} else {
			SET(0, - IN(2) / 2.0 + IN(4));
		}
		// Add DC Bias component
	} else {
		SET(0, 0);
	}
	// Work out the phase step based on phase/freq & sample rate
	// The enable input only curtails output, phase rotation
	// still occurs
	// phase step = 2Pi/(output period/sample period)
	// boils out to
	// phase step = (2Pi*output freq)/sample freq)
	// Also keep the new phasor in the 2Pi range.
	c->phase = fmod(c->phase + ((2.0 * PI * IN(1)) / sampleRate), 2.0 * PI);
}

static void dssSquarewaveReset(struct ArcNode* n) {
	struct DssSquarewave* const c = n->state;
	// Establish starting phase, convert from degrees to radians
	double start = (IN(5) / 360.0) * (2.0 * PI);
	// Make sure its always mod 2Pi
	c->phase = fmod(start, 2.0 * PI);
	// Step the output
	dssSquarewaveStep(n);
}

struct DssSquarewfix {
	double tLeft, tOff, tOn;
	int flipFlop;
};
struct DssSquarewfixSet {
	double sampleStep;
};

static void dssSquarewfixStep(struct ArcNode* n) {
	struct DssSquarewfix* const c = n->state;
	const struct DssSquarewfixSet* const k = n->set;
	c->tLeft -= k->sampleStep;
	// The enable input only curtails output, phase rotation still occurs
	for (int turns = 0; c->tLeft <= 0 && turns < TURNS; turns++) {
		c->flipFlop = c->flipFlop ? 0 : 1;
		c->tLeft += c->flipFlop ? c->tOn : c->tOff;
	}
	if (IN(0)) {
		// Add gain and DC Bias component
		c->tOff = 1.0 / IN(1);  // cycle time
		c->tOn = c->tOff * (IN(3) / 100.0);
		c->tOff -= c->tOn;
		SET(0, (c->flipFlop ? IN(2) / 2.0 : -(IN(2) / 2.0)) + IN(4));
	} else {
		SET(0, 0);
	}
}

static void dssSquarewfixReset(struct ArcNode* n) {
	struct DssSquarewfix* const c = n->state;
	struct DssSquarewfixSet* const k = n->set;
	k->sampleStep = 1.0 / sampleRate;
	c->flipFlop = 1;
	// Do the intial time shift and convert freq to off/on times
	c->tOff = 1.0 / IN(1);  // cycle time
	c->tLeft = IN(5) / 360.0;  // convert start phase to %
	c->tLeft = c->tLeft - (int) c->tLeft;  // keep % between 0 & 1
	c->tLeft = (c->tLeft < 0) ? 1.0 + c->tLeft : c->tLeft;  // if - then flip to + phase
	c->tLeft *= c->tOff;
	c->tOn = c->tOff * (IN(3) / 100.0);
	c->tOff -= c->tOn;
	c->tLeft = -c->tLeft;
	// toggle output and work out intial time shift
	for (int turns = 0; c->tLeft <= 0 && turns < TURNS; turns++) {
		c->flipFlop = c->flipFlop ? 0 : 1;
		c->tLeft += c->flipFlop ? c->tOn : c->tOff;
	}
	// Step the output
	dssSquarewfixStep(n);
}

struct DssSquarewave2 {
	double phase, trigger;
};

static void dssSquarewave2Step(struct ArcNode* n) {
	struct DssSquarewave2* const c = n->state;
	if (IN(0)) {
		// Establish trigger phase from time periods
		c->trigger = (IN(2) / (IN(2) + IN(3))) * (2.0 * PI);
		// Work out the phase step based on phase/freq & sample rate
		// The enable input only curtails output, phase rotation
		// still occurs
		// phase step = 2Pi/(output period/sample period)
		// boils out to
		// phase step = 2Pi/(output period*sample freq)
		double newphase = c->phase + ((2.0 * PI) / ((IN(2) + IN(3)) * sampleRate));
		// Keep the new phasor in the 2Pi range.
		c->phase = fmod(newphase, 2.0 * PI);
		// Add DC Bias component
		if (c->phase>c->trigger) {
			SET(0, IN(1) / 2.0 + IN(4));
		} else {
			SET(0, -IN(1) / 2.0 + IN(4));
		}
	} else {
		SET(0, 0);
	}
}

static void dssSquarewave2Reset(struct ArcNode* n) {
	struct DssSquarewave2* const c = n->state;
	double start;
	// Establish starting phase, convert from degrees to radians
	// Only valid if we have set the on/off time
	if ((IN(2) + IN(3)) != 0.0) {
		start = (IN(5) / (IN(2) + IN(3))) * (2.0 * PI);
	} else {
		start = 0.0;
	}
	// Make sure its always mod 2Pi
	c->phase = fmod(start, 2.0 * PI);
	// Step the output
	dssSquarewave2Step(n);
}

struct DssInverterOsc {
	double vCap, vG2Old;
};
struct DssInverterOscSet {
	double w, wc, rp, r1, r2, c, tfA, tfB;
};

static inline double dssInverterOscTftab(struct ArcNode* n, double x) {
	const struct DssInverterOscSet* const k = n->set;
	const discrete_inverter_osc_desc* const info = n->custom;
	x = x / info->vB;
	if (x > 0) {
		return info->vB * arcExp(-k->tfA * arcPow(x, k->tfB));
	} else {
		return info->vB;
	}
}

static inline double dssInverterOscTf(struct ArcNode* n, double x) {
	const discrete_inverter_osc_desc* const info = n->custom;
	if (x < 0.0) {
		return info->vB;
	} else if (x <= info->vB) {
		return n->table[(int) ((double) (DSS_INV_TAB_SIZE - 1) * x / info->vB)];
	} else {
		return n->table[DSS_INV_TAB_SIZE - 1];
	}
}

static void dssInverterOscStep(struct ArcNode* n) {
	struct DssInverterOsc* const c = n->state;
	const struct DssInverterOscSet* const k = n->set;
	const discrete_inverter_osc_desc* const info = n->custom;
	double diff = 0, vG1 = 0, vG2 = 0, vG3 = 0, vI;
	double vMix, rMix;
	int clamped;
	double vOut;
	// Get new state
	vI = c->vCap + c->vG2Old;
	switch (info->options & DISC_INVERTER_TYPE_MASK) {
	case DISC_INVERTER_IS_TYPE1:
	case DISC_INVERTER_IS_TYPE3:
		vG1 = dssInverterOscTf(n, vI);
		vG2 = dssInverterOscTf(n, vG1);
		vG3 = dssInverterOscTf(n, vG2);
		break;
	case DISC_INVERTER_IS_TYPE2:
		vG1 = 0;
		vG3 = dssInverterOscTf(n, vI);
		vG2 = dssInverterOscTf(n, vG3);
		break;
	case DISC_INVERTER_IS_TYPE4:
		vI = lesser(IN(0), vI + 0.7);
		vG1 = 0;
		vG3 = dssInverterOscTf(n, vI);
		vG2 = dssInverterOscTf(n, vG3);
		break;
	case DISC_INVERTER_IS_TYPE5:
		vI = greater(IN(0), vI - 0.7);
		vG1 = 0;
		vG3 = dssInverterOscTf(n, vI);
		vG2 = dssInverterOscTf(n, vG3);
		break;
	}
	clamped = 0;
	if (info->clamp >= 0.0) {
		if (vI < -info->clamp) {
			vI = -info->clamp;
			clamped = 1;
		} else if (vI > info->vB+info->clamp) {
			vI = info->vB + info->clamp;
			clamped = 1;
		}
	}
	switch (info->options & DISC_INVERTER_TYPE_MASK) {
	case DISC_INVERTER_IS_TYPE1:
	case DISC_INVERTER_IS_TYPE2:
	case DISC_INVERTER_IS_TYPE3:
		if (clamped) {
			double ratio = k->rp / (k->rp + k->r1);
			diff = vG3 * (ratio) - (c->vCap + vG2) + vI * (1.0 - ratio);
			diff = diff - diff * k->wc;
		} else {
			diff = vG3 - (c->vCap + vG2);
			diff = diff - diff * k->w;
		}
		break;
	case DISC_INVERTER_IS_TYPE4:
		// FIXME handle r2 = 0
		rMix = (k->r1 * k->r2) / (k->r1 + k->r2);
		vMix = rMix * ((vG3 - vG2) / k->r1 + (IN(1) -vG2) / k->r2);
		if (vMix < (vI-vG2-0.7)) {
			rMix = 1.0 / rMix + 1.0 / k->rp;
			rMix = 1.0 / rMix;
			vMix = rMix * ((vG3-vG2) / k->r1 + (IN(1) - vG2) / k->r2 + (vI - 0.7 - vG2) / k->rp);
		}
		diff = vMix - c->vCap;
		diff = diff - diff * arcExp(-sampleTime / (k->c * rMix));
		break;
	case DISC_INVERTER_IS_TYPE5:
		// FIXME handle r2 = 0
		rMix = (k->r1 * k->r2) / (k->r1 + k->r2);
		vMix = rMix * ((vG3 - vG2) / k->r1 + (IN(1) - vG2) / k->r2);
		if (vMix > (vI -vG2 + 0.7)) {
			rMix = 1.0 / rMix + 1.0 / k->rp;
			rMix = 1.0 / rMix;
			vMix = rMix * ((vG3 - vG2) / k->r1 + (IN(1) - vG2) / k->r2 + (vI + 0.7 - vG2) / k->rp);
		}
		diff = vMix - c->vCap;
		diff = diff - diff * arcExp(-sampleTime / (k->c * rMix));
		break;
	}
	c->vCap += diff;
	c->vG2Old = vG2;
	if ((info->options & DISC_INVERTER_TYPE_MASK) == DISC_INVERTER_IS_TYPE3) {
		vOut = vG1;
	} else {
		vOut = vG3;
	}
	if (info->options & DISC_INVERTER_OUT_IS_LOGIC) {
		vOut = (vOut > info->vInFall);
	}
	SET(0, vOut);
}

static void dssInverterOscReset(struct ArcNode* n) {
	struct DssInverterOsc* const c = n->state;
	struct DssInverterOscSet* const k = n->set;
	const discrete_inverter_osc_desc* const info = n->custom;
	int i;
	// exponent
	k->w = arcExp(-sampleTime / (IN(2) * IN(4)));
	k->wc = arcExp(-sampleTime / ((IN(2) * IN(3)) / (IN(3) + IN(2)) * IN(4)));
	SET(0, 0);
	c->vCap = 0;
	c->vG2Old = 0;
	k->rp = IN(3);
	k->r1 = IN(2);
	k->r2 = IN(5);
	k->c = IN(4);
	k->tfB = (arcLog(0.0 - arcLog(info->vOutLow / info->vB)) - arcLog(0.0 - arcLog((info->vOutHigh / info->vB)))) / arcLog(info->vInRise / info->vInFall);
	k->tfA = arcLog(0.0 - arcLog(info->vOutLow / info->vB)) - k->tfB * arcLog(info->vInRise / info->vB);
	k->tfA = arcExp(k->tfA);
	for (i = 0; i < DSS_INV_TAB_SIZE; i++) {
		n->table[i] = dssInverterOscTftab(n, (double) i / (double) (DSS_INV_TAB_SIZE - 1) * info->vB);
	}
}

struct DssTrianglewave {
	double phase;
};

static void dssTrianglewaveStep(struct ArcNode* n) {
	struct DssTrianglewave* const c = n->state;
	if (IN(0)) {
		double vOut = c->phase < PI ? (IN(2) * (c->phase / (PI / 2.0) - 1.0)) / 2.0 : (IN(2) * (3.0 - c->phase / (PI / 2.0))) / 2.0;
		// Add DC Bias component
		vOut += IN(3);
		SET(0, vOut);
	} else {
		SET(0, 0);
	}
	// Work out the phase step based on phase/freq & sample rate
	// The enable input only curtails output, phase rotation
	// still occurs
	// phase step = 2Pi/(output period/sample period)
	// boils out to
	// phase step = (2Pi*output freq)/sample freq)
	// Also keep the new phasor in the 2Pi range.
	c->phase = fmod((c->phase + ((2.0 * PI * IN(1)) / sampleRate)), 2.0 * PI);
}

static void dssTrianglewaveReset(struct ArcNode* n) {
	struct DssTrianglewave* const c = n->state;
	// Establish starting phase, convert from degrees to radians
	double start = (IN(4) / 360.0) * (2.0 * PI);
	// Make sure its always mod 2Pi
	c->phase = fmod(start, 2.0 * PI);
	// Step to set the output
	dssTrianglewaveStep(n);
}

static void dssAdsrenvStep(struct ArcNode* n) {
	if (IN(0)) {
		SET(0, 0);
	} else {
		SET(0, 0);
	}
}

static void dssAdsrenvReset(struct ArcNode* n) {
	dssAdsrenvStep(n);
}

const struct ArcNodeKind arcNode_dss_counter = {.step = dssCounterStep, .reset = dssCounterReset, .outputs = 1, .state = sizeof(struct DssCounter), .set = sizeof(struct DssCounterSet)};
const struct ArcNodeKind arcNode_dss_lfsr_noise = {.step = dssLfsrNoiseStep, .reset = dssLfsrNoiseReset, .outputs = 2, .state = sizeof(struct DssLfsrNoise)};
const struct ArcNodeKind arcNode_dss_noise = {.step = dssNoiseStep, .reset = dssNoiseReset, .outputs = 2, .state = sizeof(struct DssNoise)};
const struct ArcNodeKind arcNode_dss_note = {.step = dssNoteStep, .reset = dssNoteReset, .outputs = 1, .state = sizeof(struct DssNote), .set = sizeof(struct DssNoteSet)};
const struct ArcNodeKind arcNode_dss_sawtoothwave = {.step = dssSawtoothwaveStep, .reset = dssSawtoothwaveReset, .outputs = 1, .state = sizeof(struct DssSawtoothwave), .set = sizeof(struct DssSawtoothwaveSet)};
const struct ArcNodeKind arcNode_dss_sinewave = {.step = dssSinewaveStep, .reset = dssSinewaveReset, .outputs = 1, .state = sizeof(struct DssSinewave)};
const struct ArcNodeKind arcNode_dss_squarewave = {.step = dssSquarewaveStep, .reset = dssSquarewaveReset, .outputs = 1, .state = sizeof(struct DssSquarewave)};
const struct ArcNodeKind arcNode_dss_squarewfix = {.step = dssSquarewfixStep, .reset = dssSquarewfixReset, .outputs = 1, .state = sizeof(struct DssSquarewfix), .set = sizeof(struct DssSquarewfixSet)};
const struct ArcNodeKind arcNode_dss_squarewave2 = {.step = dssSquarewave2Step, .reset = dssSquarewave2Reset, .outputs = 1, .state = sizeof(struct DssSquarewave2)};
const struct ArcNodeKind arcNode_dss_trianglewave = {.step = dssTrianglewaveStep, .reset = dssTrianglewaveReset, .outputs = 1, .state = sizeof(struct DssTrianglewave)};
const struct ArcNodeKind arcNode_dss_op_amp_osc = {.step = dssOpAmpOscStep, .reset = dssOpAmpOscReset, .outputs = 1, .state = sizeof(struct DssOpAmpOsc), .set = sizeof(struct DssOpAmpOscSet)};
const struct ArcNodeKind arcNode_dss_schmitt_osc = {.step = dssSchmittOscStep, .reset = dssSchmittOscReset, .outputs = 1, .state = sizeof(struct DssSchmittOsc), .set = sizeof(struct DssSchmittOscSet)};
const struct ArcNodeKind arcNode_dss_adsrenv = {.step = dssAdsrenvStep, .reset = dssAdsrenvReset, .outputs = 1};
const struct ArcNodeKind arcNode_dss_inverter_osc = {.step = dssInverterOscStep, .reset = dssInverterOscReset, .outputs = 1, .state = sizeof(struct DssInverterOsc), .set = sizeof(struct DssInverterOscSet), .table = 500};
