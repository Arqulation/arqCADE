/* Copyright (c) K.Wilkins, Couriersud, Derrick Renaud, Frank Palazzolo
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause */

// Nodes that work a value out of others: sums, logic, switches, mixers, ladders of resistors, op amps. From MAME's discrete sound
// library (src/devices/sound/disc_*.hxx), with its names; what each input is stands at the node's macro in discrete.h.

#include "node.h"
#include <float.h>
#include <math.h>

enum { STACK = 16 };
enum { TOK_END, TOK_MULT, TOK_DIV, TOK_ADD, TOK_MINUS, TOK_0, TOK_1, TOK_2, TOK_3, TOK_4, TOK_DUP, TOK_ABS, TOK_NEG, TOK_NOT, TOK_EQUAL,
	TOK_GREATER, TOK_LESS, TOK_AND, TOK_OR, TOK_XOR };
#define CROSSED(in0, in1, x0, x1) ((in0) << 3 | (in1) << 2 | (x0) << 1 | (x1))  // the inputs, and whether each changed within the sample

static void dstAdderStep(struct ArcNode* n) {
	if (IN(0)) {
		SET(0, IN(1) + IN(2) + IN(3) + IN(4));
	} else {
		SET(0, 0);
	}
}

static void dstCompAdderStep(struct ArcNode* n) {
	SET(0, n->table[(int) IN(0) & 0xFF]);
}

static void dstCompAdderReset(struct ArcNode* n) {
	const discrete_comp_adder_table* const info = n->custom;
	int i, bit;
	int bitLength = info->length;
	// pre-calculate all possible values to speed up step routine
	for (i = 0; i < 256; i++) {
		switch (info->type) {
		case DISC_COMP_P_CAPACITOR:
			n->table[i] = info->cDefault;
			for (bit = 0; bit < bitLength; bit++) {
				if (i & (1 << bit)) {
					n->table[i] += info->c[bit];
				}
			}
			break;
		case DISC_COMP_P_RESISTOR:
			n->table[i] = (info->cDefault != 0) ? 1.0 / info->cDefault : 0;
			for (bit = 0; bit < bitLength; bit++) {
				if ((i & (1 << bit)) && (info->c[bit] != 0)) {
					n->table[i] += 1.0 / info->c[bit];
				}
			}
			if (n->table[i] != 0) {
				n->table[i] = 1.0 / n->table[i];
			}
			break;
		}
	}
	SET(0, n->table[0]);
}

static void dstClampStep(struct ArcNode* n) {
	if (IN(0) < IN(1)) {
		SET(0, IN(1));
	} else if (IN(0) > IN(2)) {
		SET(0, IN(2));
	} else {
		SET(0, IN(0));
	}
}

struct DstDacR1 {
	double vOut, lastV;
};
struct DstDacR1Set {
	double exponent;
	int hasCFilter;
};

static void dstDacR1Step(struct ArcNode* n) {
	struct DstDacR1* const c = n->state;
	const struct DstDacR1Set* const k = n->set;
	int data = (int) IN(0);
	double v = n->table[data & 0xFF];
	double xTime = IN(0) - data;
	double lastV = c->lastV;
	c->lastV = v;
	if (xTime > 0) {
		v = xTime * (v - lastV) + lastV;
	}
	// Filter if needed, else just output voltage
	if (k->hasCFilter) {
		double vDiff = v - c->vOut;
		// optimization - if charged close enough to voltage
		if (fabs(vDiff) < 0.000001) {
			c->vOut = v;
		} else {
			c->vOut += vDiff * k->exponent;
		}
	} else {
		c->vOut = v;
	}
	SET(0, c->vOut);
}

static void dstDacR1Reset(struct ArcNode* n) {
	struct DstDacR1* const c = n->state;
	struct DstDacR1Set* const k = n->set;
	const discrete_dac_r1_ladder* const info = n->custom;
	int bit;
	int ladderLength = info->ladderLength;
	int totalSteps = 1 << ladderLength;
	double rTotal = 0;
	double iBias;
	double vOn = IN(1);
	c->lastV = 0;
	// Calculate the Millman current of the bias circuit
	if (info->rBias > 0) {
		iBias = info->vBias / info->rBias;
	} else {
		iBias = 0;
	}
	// We will do a small amount of error checking. But if you are an idiot and pass a bad ladder table then you deserve a
	// crash.
	if (ladderLength < 2 && info->rBias == 0 && info->rGnd == 0) {
		// You need at least 2 resistors for a ladder
	}
	// Calculate the total of all resistors in parallel. This is the combined resistance of the voltage sources. This is used
	// for the charging curve.
	for (bit = 0; bit < ladderLength; bit++) {
		if (info->r[bit] > 0) {
			rTotal += 1.0 / info->r[bit];
		}
	}
	if (info->rBias > 0) {
		rTotal += 1.0 / info->rBias;
	}
	if (info->rGnd > 0) {
		rTotal += 1.0 / info->rGnd;
	}
	rTotal = 1.0 / rTotal;
	c->vOut = 0;
	if (info->cFilter > 0) {
		k->hasCFilter = 1;
		// Setup filter constant
		k->exponent = rcCharge(rTotal * info->cFilter);
	} else {
		k->hasCFilter = 0;
	}
	// pre-calculate all possible values to speed up step routine
	for (int i = 0; i < totalSteps; i++) {
		double iTotal = iBias;
		for (bit = 0; bit < ladderLength; bit++) {
			// Add up currents of ON circuits per Millman.
			// ignore if no resistor present
			if (info->r[bit] > 0) {
				double iBit;
				int bitVal = (i >> bit) & 0x01;
				if (bitVal != 0) {
					iBit = vOn / info->r[bit];
				} else {
					iBit = 0;
				}
				iTotal += iBit;
			}
		}
		n->table[i] = iTotal * rTotal;
	}
}

struct DstDiodeMixSet {
	double vJunction[8];
	int size;
};

static void dstDiodeMixStep(struct ArcNode* n) {
	const struct DstDiodeMixSet* const k = n->set;
	double val, max = 0;
	int addr;
	for (addr = 0; addr < k->size; addr++) {
		val = IN(addr) - k->vJunction[addr];
		if (val > max) {
			max = val;
		}
	}
	if (max < 0) {
		max = 0;
	}
	SET(0, max);
}

static void dstDiodeMixReset(struct ArcNode* n) {
	struct DstDiodeMixSet* const k = n->set;
	const double* info = n->custom;
	int addr;
	k->size = n->entry->inputs;
	for (addr = 0; addr < k->size; addr++) {
		if (info == NULL) {
			// setup default junction voltage
			k->vJunction[addr] = 0.5;
		} else {
			// use supplied junction voltage
			k->vJunction[addr] = *info++;
		}
	}
	dstDiodeMixStep(n);
}

static void dstDivideStep(struct ArcNode* n) {
	if (IN(0)) {
		if (IN(2) == 0) {
			SET(0, DBL_MAX);  // Max out but don't break
		} else {
			SET(0, IN(1) / IN(2));
		}
	} else {
		SET(0, 0);
	}
}

static void dstGainStep(struct ArcNode* n) {
	SET(0, IN(0) * IN(1) + IN(2));
}

struct DstIntegrate {
	double vOut;
};
struct DstIntegrateSet {
	double change, vMaxIn, vMaxInD, vMaxOut;
};

static void dstIntegrateStep(struct ArcNode* n) {
	struct DstIntegrate* const c = n->state;
	const struct DstIntegrateSet* const k = n->set;
	const discrete_integrate_info* const info = n->custom;
	int trig0, trig1;
	double iNeg = 0;  // current into - input
	double iPos = 0;  // current into + input
	switch (info->type) {
	case DISC_INTEGRATE_OP_AMP_1:
		if (IN(0) != 0) {
			// This forces the cap to completely charge, and the output to go to it's max value.
			c->vOut = k->vMaxOut;
			SET(0, c->vOut);
			return;
		}
		c->vOut -= k->change;
		break;
	case DISC_INTEGRATE_OP_AMP_1 | DISC_OP_AMP_IS_NORTON:
		iNeg = k->vMaxIn / info->r1;
		iPos = (IN(0) - OP_AMP_NORTON_VBE) / info->r2;
		if (iPos < 0) {
			iPos = 0;
		}
		c->vOut += (iPos - iNeg) / sampleRate / info->c;
		break;
	case DISC_INTEGRATE_OP_AMP_2 | DISC_OP_AMP_IS_NORTON:
		trig0 = (int) IN(0);
		trig1 = (int) IN(1);
		iNeg = arcNodeTrigger(trig0, trig1, 0, info->f0) ? k->vMaxInD / info->r1 : 0;
		iPos = arcNodeTrigger(trig0, trig1, 0, info->f1) ? k->vMaxIn / info->r2 : 0;
		iPos += arcNodeTrigger(trig0, trig1, 0, info->f2) ? k->vMaxInD / info->r3 : 0;
		c->vOut += (iPos - iNeg) / sampleRate / info->c;
		break;
	}
	// Clip the output.
	if (c->vOut < 0) {
		c->vOut = 0;
	}
	if (c->vOut > k->vMaxOut) {
		c->vOut = k->vMaxOut;
	}
	SET(0, c->vOut);
}

static void dstIntegrateReset(struct ArcNode* n) {
	struct DstIntegrate* const c = n->state;
	struct DstIntegrateSet* const k = n->set;
	const discrete_integrate_info* const info = n->custom;
	double i, v;
	if (info->type & DISC_OP_AMP_IS_NORTON) {
		k->vMaxOut = info->vP - OP_AMP_NORTON_VBE;
		k->vMaxIn = info->v1 - OP_AMP_NORTON_VBE;
		k->vMaxInD = k->vMaxIn - OP_AMP_NORTON_VBE;
	} else {
		k->vMaxOut = info->vP - OP_AMP_VP_RAIL_OFFSET;
		v = info->v1 * info->r3 / (info->r2 + info->r3);  // vRef
		v = info->v1 - v;  // actual charging voltage
		i = v / info->r1;
		k->change = i / sampleRate / info->c;
	}
	c->vOut = 0;
	SET(0, c->vOut);
}

static void dstLogicInvStep(struct ArcNode* n) {
	SET(0, IN(0) ? 0.0 : 1.0);
}

struct DstBitsDecode {
	int lastVal, lastHadXTime;
};
struct DstBitsDecodeSet {
	int count, decodeXTime, from;
};

static void dstBitsDecodeStep(struct ArcNode* n) {
	struct DstBitsDecode* const c = n->state;
	const struct DstBitsDecodeSet* const k = n->set;
	int newVal = IN(0);
	int lastVal = c->lastVal;
	int lastHadXTime = c->lastHadXTime;
	if (lastVal != newVal || lastHadXTime) {
		int i, newBit, lastBit, lastBitHadXTime, bitChanged;
		double xTime = IN(0) - newVal;
		int from = k->from;
		int count = k->count;
		int decodeXTime = k->decodeXTime;
		int hasXTime = xTime > 0 ? 1 : 0;
		double out = 0;
		double vOut = IN(3);
		for (i = 0; i < count; i++) {
			newBit = (newVal >> (i + from)) & 1;
			lastBit = (lastVal >> (i + from)) & 1;
			lastBitHadXTime = (lastHadXTime >> (i + from)) & 1;
			bitChanged = lastBit != newBit ? 1 : 0;
			if (!bitChanged && !lastBitHadXTime) {
				continue;
			}
			if (decodeXTime) {
				out = newBit;
				if (bitChanged) {
					out += xTime;
				}
			} else {
				out = vOut;
				if (hasXTime && bitChanged) {
					if (newBit) {
						out *= xTime;
					} else {
						out *= (1.0 - xTime);
					}
				} else {
					out *= newBit;
				}
			}
			SET(i, out);
			if (hasXTime && bitChanged) {
				// set
				c->lastHadXTime |= 1 << (i + from);
			} else {  // clear
				c->lastHadXTime &= ~(1 << (i + from));
			}
		}
		c->lastVal = newVal;
	}
}

static void dstBitsDecodeReset(struct ArcNode* n) {
	struct DstBitsDecode* const c = n->state;
	struct DstBitsDecodeSet* const k = n->set;
	k->from = IN(1);
	k->count = IN(2) - k->from + 1;
	if (IN(3) == 0) {
		k->decodeXTime = 1;
	} else {
		k->decodeXTime = 0;
	}
	c->lastHadXTime = 0;
	dstBitsDecodeStep(n);
}

static void dstLogicAndStep(struct ArcNode* n) {
	SET(0, (IN(0) && IN(1) && IN(2) && IN(3))? 1.0 : 0.0);
}

static void dstLogicNandStep(struct ArcNode* n) {
	SET(0, (IN(0) && IN(1) && IN(2) && IN(3))? 0.0 : 1.0);
}

static void dstLogicOrStep(struct ArcNode* n) {
	SET(0, (IN(0) || IN(1) || IN(2) || IN(3)) ? 1.0 : 0.0);
}

static void dstLogicNorStep(struct ArcNode* n) {
	SET(0, (IN(0) || IN(1) || IN(2) || IN(3)) ? 0.0 : 1.0);
}

static void dstLogicXorStep(struct ArcNode* n) {
	SET(0, ((IN(0) && !IN(1)) || (!IN(0) && IN(1))) ? 1.0 : 0.0);
}

static void dstLogicNxorStep(struct ArcNode* n) {
	SET(0, ((IN(0) && !IN(1)) || (!IN(0) && IN(1))) ? 0.0 : 1.0);
}

struct DstLogicDff {
	int lastClk;
};

static void dstLogicDffStep(struct ArcNode* n) {
	struct DstLogicDff* const c = n->state;
	int clk = (int) IN(2);
	if (!IN(0)) {
		SET(0, 0);
	} else if (!IN(1)) {
		SET(0, 1);
	} else if (!c->lastClk && clk) {  // low to high
		SET(0, IN(3));
	}
	c->lastClk = clk;
}

static void dstLogicDffReset(struct ArcNode* n) {
	struct DstLogicDff* const c = n->state;
	c->lastClk = 0;
	SET(0, 0);
}

struct DstLogicJkff {
	double vOut;
	int lastClk;
};

static void dstLogicJkffStep(struct ArcNode* n) {
	struct DstLogicJkff* const c = n->state;
	int clk = (int) IN(2);
	int j = (int) IN(3);
	int k = (int) IN(4);
	if (!IN(0)) {
		c->vOut = 0;
	} else if (!IN(1)) {
		c->vOut = 1;
	} else if (c->lastClk && !clk) {  // high to low
		if (!j) {
			// J=0, K=0 - Hold
			if (k) {
				// J=0, K=1 - Reset
				c->vOut = 0;
			}
		} else {
			if (!k) {
				// J=1, K=0 - Set
				c->vOut = 1;
			} else {  // J=1, K=1 - Toggle
				c->vOut = !(int) c->vOut;
			}
		}
	}
	c->lastClk = clk;
	SET(0, c->vOut);
}

static void dstLogicJkffReset(struct ArcNode* n) {
	struct DstLogicJkff* const c = n->state;
	c->lastClk = 0;
	c->vOut = 0;
	SET(0, c->vOut);
}

struct DstLogicShift {
	double tLeft;
	uint32_t shiftData;
	uint8_t last;
};
struct DstLogicShiftSet {
	uint32_t bitMask;
	uint8_t clockType, resetOnHigh, shiftR;
};

static void dstLogicShiftStep(struct ArcNode* n) {
	struct DstLogicShift* const c = n->state;
	const struct DstLogicShiftSet* const k = n->set;
	double cycles;
	double dsClock;
	int clock = 0, inc = 0;
	int inputBit = (IN(0) != 0) ? 1 : 0;
	dsClock = IN(2);
	if (k->clockType == DISC_CLK_IS_FREQ) {
		// We need to keep clocking the internal clock even if in reset.
		cycles = (c->tLeft + sampleTime) * dsClock;
		inc = (int) cycles;
		c->tLeft = (cycles - inc) / dsClock;
	} else {
		clock = (int) dsClock;
	}
	// If reset enabled then set output to the reset value. No x_time in reset.
	if (((IN(1) == 0) ? 0 : 1) == k->resetOnHigh) {
		c->shiftData = 0;
		SET(0, 0);
		return;
	}
	// increment clock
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
	if (inc > 0) {
		if (k->shiftR) {
			c->shiftData >>= 1;
			c->shiftData |= inputBit << ((int) IN(3) - 1);
			inc--;
			c->shiftData >>= inc;
		} else {
			c->shiftData <<= 1;
			c->shiftData |= inputBit;
			inc--;
			c->shiftData <<= inc;
		}
		c->shiftData &= k->bitMask;
	}
	SET(0, c->shiftData);
}

static void dstLogicShiftReset(struct ArcNode* n) {
	struct DstLogicShift* const c = n->state;
	struct DstLogicShiftSet* const k = n->set;
	k->bitMask = (1 << (int) IN(3)) - 1;
	k->clockType = (int) IN(4) & DISC_CLK_MASK;
	k->resetOnHigh = ((int) IN(4) & DISC_LOGIC_SHIFT__RESET_H) ? 1 : 0;
	k->shiftR = ((int) IN(4) & DISC_LOGIC_SHIFT__RIGHT) ? 1 : 0;
	c->tLeft = 0;
	c->last = 0;
	c->shiftData = 0;
	SET(0, 0);
}

static void dstLookupTableStep(struct ArcNode* n) {
	const double* const info = n->custom;
	int addr = IN(0);
	if (addr < 0 || addr >= IN(1)) {
		SET(0, 0);
	} else {
		SET(0, info[addr]);
	}
}

struct DstMixer {
	double rLast[DISC_MIXER_MAX_INPS], exponentRc[DISC_MIXER_MAX_INPS], vCap[DISC_MIXER_MAX_INPS], exponentCF,
		vCapF, vCapAmp;
};
struct DstMixerSet {
	double rTotal, exponentCAmp, gain;
	int type, size, rNodeBitFlag, cBitFlag;
};

static void dstMixerStep(struct ArcNode* n) {
	struct DstMixer* const c = n->state;
	const struct DstMixerSet* const k = n->set;
	const discrete_mixer_desc* const info = n->custom;
	double v, vTemp, rTotal, rTemp, rTemp2 = 0;
	double i = 0;  // total current of inputs
	int bit, connected;
	// put commonly used stuff in local variables for speed
	int rNodeBitFlag = k->rNodeBitFlag;
	int cBitFlag = k->cBitFlag;
	int bitMask = 1;
	int hasRF = (info->rF != 0);
	int type = k->type;
	double vRef = info->vRef;
	double rI = info->rI;
	if (IN(0)) {
		rTotal = k->rTotal;
		if (k->rNodeBitFlag != 0) {
			// loop and do any high pass filtering for connected caps
			// but first see if there is an r_node for the current path
			// if so, then the exponents need to be re-calculated
			for (bit = 0; bit < k->size; bit++) {
				rTemp = info->r[bit];
				connected = 1;
				vTemp = IN(bit + 1);
				// is there a resistor?
				if (rNodeBitFlag & bitMask) {
					// a node has the possibility of being disconnected from the circuit.
					if (*n->extra[bit] == 0) {
						connected = 0;
					} else {
						// value currently holds resistance
						rTemp += *n->extra[bit];
						rTotal += 1.0 / rTemp;
						// is there a capacitor?
						if (cBitFlag & bitMask) {
							switch (type) {
							case DISC_MIXER_IS_RESISTOR:
								// is there an rF?
								if (hasRF) {
									rTemp2 = RES_2_PARALLEL(rTemp, info->rF);
									break;
								}
								// else, fall through and just use the resistor value
								// fallthrough
							case DISC_MIXER_IS_OP_AMP:
								rTemp2 = rTemp;
								break;
							case DISC_MIXER_IS_OP_AMP_WITH_RI:
								rTemp2 = rTemp + rI;
								break;
							}
							// Re-calculate exponent if resistor is a node and has changed value
							if (*n->extra[bit] != c->rLast[bit]) {
								c->exponentRc[bit] = rcCharge(rTemp2 * info->c[bit]);
								c->rLast[bit] = *n->extra[bit];
							}
						}
					}
				}
				if (connected) {
					// is there a capacitor?
					if (cBitFlag & bitMask) {
						// do input high pass filtering if needed.
						c->vCap[bit] += (vTemp - vRef - c->vCap[bit]) * c->exponentRc[bit];
						vTemp -= c->vCap[bit];
					}
					i += ((type == DISC_MIXER_IS_OP_AMP) ? vRef - vTemp : vTemp) / rTemp;
				}
				bitMask = bitMask << 1;
			}
		} else if (cBitFlag != 0) {
			// no r_nodes, so just do high pass filtering
			for (bit = 0; bit < k->size; bit++) {
				vTemp = IN(bit + 1);
				if (cBitFlag & (1 << bit)) {
					// do input high pass filtering if needed.
					c->vCap[bit] += (vTemp - vRef - c->vCap[bit]) * c->exponentRc[bit];
					vTemp -= c->vCap[bit];
				}
				i += ((type == DISC_MIXER_IS_OP_AMP) ? vRef - vTemp : vTemp) / info->r[bit];
			}
		} else {
			// no r_nodes or c_nodes, mixing only
			if (type == DISC_MIXER_IS_OP_AMP) {
				for (bit = 0; bit < k->size; bit++) {
					i += (vRef - IN(bit + 1)) / info->r[bit];
				}
			} else {
				for (bit = 0; bit < k->size; bit++) {
					i += IN(bit + 1) / info->r[bit];
				}
			}
		}
		if (type == DISC_MIXER_IS_OP_AMP_WITH_RI) {
			i += vRef / rI;
		}
		rTotal = 1.0 / rTotal;
		// If resistor network or has rI then Millman is used. If op-amp then summing formula is used.
		v = i * ((type == DISC_MIXER_IS_OP_AMP) ? info->rF : rTotal);
		if (type == DISC_MIXER_IS_OP_AMP_WITH_RI) {
			v = vRef + (k->gain * (vRef - v));
		}
		// Do the low pass filtering for cF
		if (info->cF != 0) {
			if (rNodeBitFlag != 0) {
				// Re-calculate exponent if resistor nodes are used
				c->exponentCF = rcCharge(rTotal * info->cF);
			}
			c->vCapF += (v - vRef - c->vCapF) * c->exponentCF;
			v = c->vCapF;
		}
		// Do the high pass filtering for cAmp
		if (info->cAmp != 0) {
			c->vCapAmp += (v - c->vCapAmp) * k->exponentCAmp;
			v -= c->vCapAmp;
		}
		SET(0, v * info->gain);
	} else {
		SET(0, 0);
	}
}

static void dstMixerReset(struct ArcNode* n) {
	struct DstMixer* const c = n->state;
	struct DstMixerSet* const k = n->set;
	const discrete_mixer_desc* const info = n->custom;
	int bit;
	double rTemp = 0;
	// link to r_node outputs
	k->rNodeBitFlag = 0;
	for (bit = 0; bit < 8; bit++) {
		n->extra[bit] = arcNodeOutput(info->rNode[bit]);
		if (n->extra[bit] != NULL) {
			k->rNodeBitFlag |= 1 << bit;
		}
		// flag any caps
		if (info->c[bit] != 0) {
			k->cBitFlag |= 1 << bit;
		}
	}
	k->size = n->entry->inputs - 1;
	// THERE IS NO ERROR CHECKING!!!!!!!!! If you pass a bad ladder table then you deserve a crash.
	k->type = info->type;
	if ((info->type == DISC_MIXER_IS_OP_AMP) && (info->rI != 0)) {
		k->type = DISC_MIXER_IS_OP_AMP_WITH_RI;
	}
	// Calculate the total of all resistors in parallel. This is the combined resistance of the voltage sources. Also
	// calculate the exponents while we are here.
	k->rTotal = 0;
	for (bit = 0; bit < k->size; bit++) {
		if ((info->r[bit] != 0) && !info->rNode[bit]) {
			k->rTotal += 1.0 / info->r[bit];
		}
		c->vCap[bit] = 0;
		c->exponentRc[bit] = 0;
		if ((info->c[bit] != 0) && !info->rNode[bit]) {
			switch (k->type) {
			case DISC_MIXER_IS_RESISTOR:
				// is there an rF?
				if (info->rF != 0) {
					rTemp = 1.0 / ((1.0 / info->r[bit]) + (1.0 / info->rF));
					break;
				}
				// else, fall through and just use the resistor value
				// fallthrough
			case DISC_MIXER_IS_OP_AMP:
				rTemp = info->r[bit];
				break;
			case DISC_MIXER_IS_OP_AMP_WITH_RI:
				rTemp = info->r[bit] + info->rI;
				break;
			}
			// Setup filter constants
			c->exponentRc[bit] = rcCharge(rTemp * info->c[bit]);
		}
	}
	if (info->rF != 0) {
		if (k->type == DISC_MIXER_IS_RESISTOR) {
			k->rTotal += 1.0 / info->rF;
		}
	}
	if (k->type == DISC_MIXER_IS_OP_AMP_WITH_RI) {
		k->rTotal += 1.0 / info->rI;
	}
	c->vCapF = 0;
	c->exponentCF = 0;
	if (info->cF != 0) {
		// Setup filter constants
		c->exponentCF = rcCharge(((info->type == DISC_MIXER_IS_OP_AMP) ? info->rF : (1.0 / k->rTotal)) * info->cF);
	}
	c->vCapAmp = 0;
	k->exponentCAmp = 0;
	if (info->cAmp != 0) {
		// Setup filter constants
		// We will use 100k ohms as an average final stage impedance.
		// Your amp/speaker system will have more effect on incorrect filtering then any value used here.
		k->exponentCAmp = rcCharge(RES_K(100) * info->cAmp);
	}
	if (k->type == DISC_MIXER_IS_OP_AMP_WITH_RI) {
		k->gain = info->rF / info->rI;
	}
	SET(0, 0);
}

struct DstMultiplexSet {
	int size;
};

static void dstMultiplexStep(struct ArcNode* n) {
	const struct DstMultiplexSet* const k = n->set;
	int addr;
	addr = IN(0);  // FP to INT
	if ((addr >= 0) && (addr < k->size)) {
		SET(0, IN(1 + addr));
	} else {
		// Bad address. We will leave the output alone.
	}
}

static void dstMultiplexReset(struct ArcNode* n) {
	struct DstMultiplexSet* const k = n->set;
	k->size = n->entry->inputs - 1;
	dstMultiplexStep(n);
}

struct DstOneshot {
	double countdown;
	int state, lastTrig;
};
struct DstOneshotSet {
	int type;
};

static void dstOneshotStep(struct ArcNode* n) {
	struct DstOneshot* const c = n->state;
	const struct DstOneshotSet* const k = n->set;
	int trigger = (IN(1) != 0);
	// If the state is triggered we will need to countdown later
	int doCount = c->state;
	if (IN(0)) {
		// Hold in Reset
		SET(0, 0);
		c->state = 0;
	} else {
		// are we at an edge?
		if (trigger != c->lastTrig) {
			// There has been a trigger edge
			c->lastTrig = trigger;
			// Is it the proper edge trigger
			if ((k->type & DISC_ONESHOT_REDGE) ? trigger : !trigger) {
				if (!c->state) {
					// We have first trigger
					c->state = 1;
					SET(0, (k->type & DISC_OUT_ACTIVE_LOW) ? 0 : IN(2));
					c->countdown = IN(3);
				} else {
					// See if we retrigger
					if (k->type & DISC_ONESHOT_RETRIG) {
						// Retrigger
						c->countdown = IN(3);
						doCount = 0;
					}
				}
			}
		}
		if (doCount) {
			c->countdown -= sampleTime;
			if (c->countdown <= 0.0) {
				SET(0, (k->type & DISC_OUT_ACTIVE_LOW) ? IN(2) : 0);
				c->countdown = 0;
				c->state = 0;
			}
		}
	}
}

static void dstOneshotReset(struct ArcNode* n) {
	struct DstOneshot* const c = n->state;
	struct DstOneshotSet* const k = n->set;
	c->countdown = 0;
	c->state = 0;
	c->lastTrig = 0;
	k->type = (int) IN(4);
	SET(0, (k->type & DISC_OUT_ACTIVE_LOW) ? IN(2) : 0);
}

struct DstRamp {
	double vOut;
	int lastEn;
};
struct DstRampSet {
	double step;
	int dir;
};

static void dstRampStep(struct ArcNode* n) {
	struct DstRamp* const c = n->state;
	const struct DstRampSet* const k = n->set;
	if (IN(0)) {
		if (!c->lastEn) {
			c->lastEn = 1;
			c->vOut = IN(3);
		}
		if (k->dir ? IN(1) : !IN(1)) {
			c->vOut += k->step;
		} else {
			c->vOut -= k->step;
		}
		// Clamp to min/max
		if (k->dir ? (c->vOut < IN(3)) : (c->vOut > IN(3))) {
			c->vOut = IN(3);
		}
		if (k->dir ? (c->vOut > IN(4)) : (c->vOut < IN(4))) {
			c->vOut = IN(4);
		}
	} else {
		c->lastEn = 0;
		// Disabled so clamp to output
		c->vOut = IN(5);
	}
	SET(0, c->vOut);
}

static void dstRampReset(struct ArcNode* n) {
	struct DstRamp* const c = n->state;
	struct DstRampSet* const k = n->set;
	c->vOut = IN(5);
	k->step = IN(2) / sampleRate;
	k->dir = ((IN(4) - IN(3)) == fabs(IN(4) - IN(3)));
	c->lastEn = 0;
}

struct DstSamphold {
	double lastInput;
};
struct DstSampholdSet {
	int clocktype;
};

static void dstSampholdStep(struct ArcNode* n) {
	struct DstSamphold* const c = n->state;
	const struct DstSampholdSet* const k = n->set;
	switch (k->clocktype) {
	case DISC_SAMPHOLD_REDGE:
		// Clock the whole time the input is rising
		if (IN(1) > c->lastInput) {
			SET(0, IN(0));
		}
		break;
	case DISC_SAMPHOLD_FEDGE:
		// Clock the whole time the input is falling
		if (IN(1) < c->lastInput) {
			SET(0, IN(0));
		}
		break;
	case DISC_SAMPHOLD_HLATCH:
		// Output follows input if clock != 0
		if (IN(1)) {
			SET(0, IN(0));
		}
		break;
	case DISC_SAMPHOLD_LLATCH:
		// Output follows input if clock == 0
		if (IN(1) == 0) {
			SET(0, IN(0));
		}
		break;
	default:
		break;
	}
	// Save the last value
	c->lastInput = IN(1);
}

static void dstSampholdReset(struct ArcNode* n) {
	struct DstSamphold* const c = n->state;
	struct DstSampholdSet* const k = n->set;
	SET(0, 0);
	c->lastInput = -1;
	// Only stored in here to speed up and save casting in the step function
	k->clocktype = (int) IN(2);
	dstSampholdStep(n);
}

static void dstSwitchStep(struct ArcNode* n) {
	if (IN(0)) {
		SET(0, IN(1) ? IN(3) : IN(2));
	} else {
		SET(0, 0);
	}
}

static void dstAswitchStep(struct ArcNode* n) {
	SET(0, IN(0) > IN(2) ? IN(1) : 0);
}

struct DstTransformSet {
	uint8_t precomp[32];
};

static void dstTransformStep(struct ArcNode* n) {
	const struct DstTransformSet* const k = n->set;
	double stack[STACK] = {0};
	unsigned at = 0;
	double top;
	const uint8_t* fPTR = k->precomp;
	top = HUGE_VAL;
	while (*fPTR != TOK_END) {
		switch (*fPTR++) {
		case TOK_MULT:
			top = stack[--at % STACK] * top;
			break;
		case TOK_DIV:
			top = stack[--at % STACK] / top;
			break;
		case TOK_ADD:
			top = stack[--at % STACK] + top;
			break;
		case TOK_MINUS:
			top = stack[--at % STACK] - top;
			break;
		case TOK_0:
			stack[at++ % STACK] = top;
			top = IN(0);
			break;
		case TOK_1:
			stack[at++ % STACK] = top;
			top = IN(1);
			break;
		case TOK_2:
			stack[at++ % STACK] = top;
			top = IN(2);
			break;
		case TOK_3:
			stack[at++ % STACK] = top;
			top = IN(3);
			break;
		case TOK_4:
			stack[at++ % STACK] = top;
			top = IN(4);
			break;
		case TOK_DUP:
			stack[at++ % STACK] = top;
			break;
		case TOK_ABS:
			top = fabs(top);
			break;  // absolute value
		case TOK_NEG:
			top = -top;
			break;  // -1
		case TOK_NOT:
			top = !top;
			break;  // Logical NOT of Last Value
		case TOK_EQUAL:
			top = (int) stack[--at % STACK] == (int) top;
			break;  // Logical =
		case TOK_GREATER:
			top = (stack[--at % STACK] > top);
			break;  // Logical >
		case TOK_LESS:
			top = (stack[--at % STACK] < top);
			break;  // Logical <
		case TOK_AND:
			top = (int) stack[--at % STACK] & (int) top;
			break;  // Bitwise AND
		case TOK_OR:
			top = (int) stack[--at % STACK] | (int) top;
			break;  // Bitwise OR
		case TOK_XOR:
			top = (int) stack[--at % STACK] ^ (int) top;
			break;  // Bitwise XOR
		case TOK_END:
			break;  // please compiler
		}
	}
	SET(0, top);
}

static void dstTransformReset(struct ArcNode* n) {
	struct DstTransformSet* const k = n->set;
	const char* fPTR = n->custom;
	uint8_t* p = k->precomp;
	while (*fPTR != 0 && p < k->precomp + 31) {
		switch (*fPTR++) {
		case '*':
			*p = TOK_MULT;
			break;
		case '/':
			*p = TOK_DIV;
			break;
		case '+':
			*p = TOK_ADD;
			break;
		case '-':
			*p = TOK_MINUS;
			break;
		case '0':
			*p = TOK_0;
			break;
		case '1':
			*p = TOK_1;
			break;
		case '2':
			*p = TOK_2;
			break;
		case '3':
			*p = TOK_3;
			break;
		case '4':
			*p = TOK_4;
			break;
		case 'P':
			*p = TOK_DUP;
			break;
		case 'a':
			*p = TOK_ABS;
			break;  // absolute value
		case 'i':
			*p = TOK_NEG;
			break;  // -1
		case '!':
			*p = TOK_NOT;
			break;  // Logical NOT of Last Value
		case '=':
			*p = TOK_EQUAL;
			break;  // Logical =
		case '>':
			*p = TOK_GREATER;
			break;  // Logical >
		case '<':
			*p = TOK_LESS;
			break;  // Logical <
		case '&':
			*p = TOK_AND;
			break;  // Bitwise AND
		case '|':
			*p = TOK_OR;
			break;  // Bitwise OR
		case '^':
			*p = TOK_XOR;
			break;  // Bitwise XOR
		default:
			// that is enough to fatalerror
			break;
		}
		p++;
	}
	*p = TOK_END;
}

struct DstOpAmp {
	double vCap;
};
struct DstOpAmpSet {
	double vMax, iFixed, exponent;
	uint8_t hasCap, hasR1, hasR4;
};

static void dstOpAmpStep(struct ArcNode* n) {
	struct DstOpAmp* const c = n->state;
	const struct DstOpAmpSet* const k = n->set;
	const discrete_op_amp_info* const info = n->custom;
	double iPos = 0;
	double iNeg = 0;
	double i = 0;
	double vOut;
	if (IN(0)) {
		switch (info->type) {
		case DISC_OP_AMP_IS_NORTON:
			// work out neg pin current
			if (k->hasR1) {
				iNeg = (IN(1) - OP_AMP_NORTON_VBE) / info->r1;
				if (iNeg < 0) {
					iNeg = 0;
				}
			}
			iNeg += k->iFixed;
			// work out neg pin current
			iPos = (IN(2) - OP_AMP_NORTON_VBE) / info->r2;
			if (iPos < 0) {
				iPos = 0;
			}
			// work out current across r4
			i = iPos - iNeg;
			if (k->hasCap) {
				if (k->hasR4) {
					// voltage across r4 charging cap
					i *= info->r4;
					// exponential charge
					c->vCap += (i - c->vCap) * k->exponent;
				} else {  // linear charge
					c->vCap += i / k->exponent;
				}
				vOut = c->vCap;
			} else if (k->hasR4) {
				vOut = i * info->r4;
			} else {  // output just swings to rail when there is no r4
				if (i > 0) {
					vOut = k->vMax;
				} else {
					vOut = 0;
				}
			}
			// clamp output
			if (vOut > k->vMax) {
				vOut = k->vMax;
			} else if (vOut < info->vN) {
				vOut = info->vN;
			}
			c->vCap = vOut;
			SET(0, vOut);
			break;
		default:
			SET(0, 0);
		}
	} else {
		SET(0, 0);
	}
}

static void dstOpAmpReset(struct ArcNode* n) {
	struct DstOpAmp* const c = n->state;
	struct DstOpAmpSet* const k = n->set;
	const discrete_op_amp_info* const info = n->custom;
	k->hasR1 = info->r1 > 0;
	k->hasR4 = info->r4 > 0;
	k->vMax = info->vP - OP_AMP_NORTON_VBE;
	c->vCap = 0;
	if (info->c > 0) {
		k->hasCap = 1;
		// Setup filter constants
		if (k->hasR4) {
			// exponential charge
			k->exponent = rcCharge(info->r4 * info->c);
		} else {  // linear charge
			k->exponent = sampleRate * info->c;
		}
	}
	if (info->r3 > 0) {
		k->iFixed = (info->vP - OP_AMP_NORTON_VBE) / info->r3;
	} else {
		k->iFixed = 0;
	}
}

struct DstOpAmp1sht {
	double vOut, vCap1, vCap2;
};
struct DstOpAmp1shtSet {
	double iFixed, vMax, r34ratio, exponent1c, exponent1d, exponent2;
};

static void dstOpAmp1shtStep(struct ArcNode* n) {
	struct DstOpAmp1sht* const c = n->state;
	const struct DstOpAmp1shtSet* const k = n->set;
	const discrete_op_amp_1sht_info* const info = n->custom;
	double iPos;
	double iNeg;
	double v;
	// update trigger circuit
	iPos = (IN(0) - c->vCap2) / info->r2;
	iPos += c->vOut / info->r5;
	c->vCap2 += (IN(0) - c->vCap2) * k->exponent2;
	// calculate currents and output
	iNeg = (c->vCap1 - OP_AMP_NORTON_VBE) / info->r3;
	if (iNeg < 0) {
		iNeg = 0;
	}
	iNeg += k->iFixed;
	if (iPos > iNeg) {
		c->vOut = k->vMax;
	} else {
		c->vOut = info->vN;
	}
	// update c1
	// rough value of voltage at anode of diode if discharging
	v = c->vOut + 0.6;
	if (c->vCap1 > c->vOut) {
		// discharge
		if (c->vCap1 > v) {
			// immediate discharge through diode
			c->vCap1 = v;
		} else {  // discharge through r4
			c->vCap1 += (c->vOut - c->vCap1) * k->exponent1d;
		}
	} else {  // charge
		c->vCap1 += ((c->vOut - OP_AMP_NORTON_VBE) * k->r34ratio + OP_AMP_NORTON_VBE - c->vCap1) * k->exponent1c;
	}
	SET(0, c->vOut);
}

static void dstOpAmp1shtReset(struct ArcNode* n) {
	struct DstOpAmp1sht* const c = n->state;
	struct DstOpAmp1shtSet* const k = n->set;
	const discrete_op_amp_1sht_info* const info = n->custom;
	k->exponent1c = rcCharge(RES_2_PARALLEL(info->r3, info->r4) * info->c1);
	k->exponent1d = rcCharge(info->r4 * info->c1);
	k->exponent2 = rcCharge(info->r2 * info->c2);
	k->iFixed = (info->vP - OP_AMP_NORTON_VBE) / info->r1;
	c->vCap1 = c->vCap2 = 0;
	k->vMax = info->vP - OP_AMP_NORTON_VBE;
	k->r34ratio = info->r3 / (info->r3 + info->r4);
}

struct DstTvcaOpAmp {
	double vCap1, vCap2, vCap3, vCap4;
};
struct DstTvcaOpAmpSet {
	double vOutMax, vTrig[2], vTrig2, vTrig3, iFixed, exponentC[2], exponentD[2], exponent2[2], exponent3[2],
		exponent4, r67;
	uint8_t hasC4, hasR4;
};

static void dstTvcaOpAmpStep(struct ArcNode* n) {
	struct DstTvcaOpAmp* const c = n->state;
	const struct DstTvcaOpAmpSet* const k = n->set;
	const discrete_op_amp_tvca_info* const info = n->custom;
	int trig0, trig1, trig2, f3;
	double i2 = 0;  // current through r2
	double i3 = 0;  // current through r3
	double iNeg = 0;  // current into - input
	double iPos = 0;  // current into + input
	double iOut = 0;  // current at output
	double vOut;
	trig0 = (int) IN(0);
	trig1 = (int) IN(1);
	trig2 = (int) IN(2);
	f3 = arcNodeTrigger(trig0, trig1, trig2, info->f3);
	if ((info->r2 != 0) && arcNodeTrigger(trig0, trig1, trig2, info->f0)) {
		// r2 is present, so we assume Input 0 is connected and valid.
		i2 = (IN(3) - OP_AMP_NORTON_VBE) / info->r2;
		if (i2 < 0) {
			i2 = 0;
		}
	}
	if ((info->r3 != 0) && arcNodeTrigger(trig0, trig1, trig2, info->f1)) {
		// r2 is present, so we assume Input 1 is connected and valid.
		// Function F1 is not grounding the circuit.
		i3 = (IN(4) - OP_AMP_NORTON_VBE) / info->r3;
		if (i3 < 0) {
			i3 = 0;
		}
	}
	// Calculate current going in to - input.
	iNeg = k->iFixed + i2 + i3;
	// Update the c1 cap voltage.
	if (arcNodeTrigger(trig0, trig1, trig2, info->f2)) {
		// F2 is not grounding the circuit so we charge the cap.
		c->vCap1 += (k->vTrig[f3] - c->vCap1) * k->exponentC[f3];
	} else {
		// F2 is at ground. The diode blocks this so F2 and r5 are out of circuit. So now the discharge rate is dependent upon
		// F3. If F3 is at ground then we discharge to 0V through r6. If F3 is out of circuit then we discharge to
		// OP_AMP_NORTON_VBE through r6+r7.
		c->vCap1 += ((f3 ? OP_AMP_NORTON_VBE : 0.0) - c->vCap1) * k->exponentD[f3];
	}
	// Calculate c1 current going in to + input.
	iPos = (c->vCap1 - OP_AMP_NORTON_VBE) / k->r67;
	if ((iPos < 0) || !f3) {
		iPos = 0;
	}
	// Update the c2 cap voltage and current.
	if (info->r9 != 0) {
		f3 = arcNodeTrigger(trig0, trig1, trig2, info->f4);
		c->vCap2 += ((f3 ? k->vTrig2 : 0) - c->vCap2) * k->exponent2[f3];
		iPos += c->vCap2 / info->r9;
	}
	// Update the c3 cap voltage and current.
	if (info->r11 != 0) {
		f3 = arcNodeTrigger(trig0, trig1, trig2, info->f5);
		c->vCap3 += ((f3 ? k->vTrig3 : 0) - c->vCap3) * k->exponent3[f3];
		iPos += c->vCap3 / info->r11;
	}
	// Calculate output current.
	iOut = iPos - iNeg;
	if (iOut < 0) {
		iOut = 0;
	}
	// Convert to voltage for final output.
	if (k->hasC4) {
		if (k->hasR4) {
			// voltage across r4 charging cap
			iOut *= info->r4;
			// exponential charge
			c->vCap4 += (iOut - c->vCap4) * k->exponent4;
		} else {  // linear charge
			c->vCap4 += iOut / k->exponent4;
		}
		if (c->vCap4 < 0) {
			c->vCap4 = 0;
		}
		vOut = c->vCap4;
	} else {
		vOut = iOut * info->r4;
	}
	// Clip the output if needed.
	if (vOut > k->vOutMax) {
		vOut = k->vOutMax;
	}
	SET(0, vOut);
}

static void dstTvcaOpAmpReset(struct ArcNode* n) {
	struct DstTvcaOpAmp* const c = n->state;
	struct DstTvcaOpAmpSet* const k = n->set;
	const discrete_op_amp_tvca_info* const info = n->custom;
	k->r67 = info->r6 + info->r7;
	k->vOutMax = info->vP - OP_AMP_NORTON_VBE;
	// This is probably overkill because R5 is usually much lower then r6 or r7, but it is better to play it safe.
	k->vTrig[0] = (info->v1 - 0.6) * RES_VOLTAGE_DIVIDER(info->r5, info->r6);
	k->vTrig[1] = (info->v1 - 0.6 - OP_AMP_NORTON_VBE) * RES_VOLTAGE_DIVIDER(info->r5, k->r67) + OP_AMP_NORTON_VBE;
	k->iFixed = k->vOutMax / info->r1;
	c->vCap1 = 0;
	// Charge rate through r5
	// There can be a different charge rates depending on function F3.
	k->exponentC[0] = rcCharge(RES_2_PARALLEL(info->r5, info->r6) * info->c1);
	k->exponentC[1] = rcCharge(RES_2_PARALLEL(info->r5, k->r67) * info->c1);
	// Discharge rate through r6 + r7
	k->exponentD[1] = rcCharge(k->r67 * info->c1);
	// Discharge rate through r6
	if (info->r6 != 0) {
		k->exponentD[0] = rcCharge(info->r6 * info->c1);
	}
	c->vCap2 = 0;
	k->vTrig2 = (info->v2 - 0.6 - OP_AMP_NORTON_VBE) * RES_VOLTAGE_DIVIDER(info->r8, info->r9);
	k->exponent2[0] = rcCharge(info->r9 * info->c2);
	k->exponent2[1] = rcCharge(RES_2_PARALLEL(info->r8, info->r9) * info->c2);
	c->vCap3 = 0;
	k->vTrig3 = (info->v3 - 0.6 - OP_AMP_NORTON_VBE) * RES_VOLTAGE_DIVIDER(info->r10, info->r11);
	k->exponent3[0] = rcCharge(info->r11 * info->c3);
	k->exponent3[1] = rcCharge(RES_2_PARALLEL(info->r10, info->r11) * info->c3);
	c->vCap4 = 0;
	if (info->r4 != 0) {
		k->hasR4 = 1;
	}
	if (info->c4 != 0) {
		k->hasC4 = 1;
	}
	if (k->hasR4 && k->hasC4) {
		k->exponent4 = rcCharge(info->r4 * info->c4);
	}
	dstTvcaOpAmpStep(n);
}

static void dstXtimeBufferStep(struct ArcNode* n) {
	int in0 = (int) IN(0);
	int out = in0;
	int outIsEnergy = 1;
	double xTime = IN(0) - in0;
	double outLow = IN(1);
	double outHigh = IN(2);
	if (outLow == 0 && outHigh == 0) {
		outIsEnergy = 0;
	}
	if (IN(3) != 0) {
		out ^= 1;
	}
	if (outIsEnergy) {
		if (xTime > 0) {
			double diff = outHigh - outLow;
			diff = out ? diff * xTime : diff * (1.0 - xTime);
			SET(0, outLow + diff);
		} else {
			SET(0, out ? outHigh : outLow);
		}
	} else {
		SET(0, out + xTime);
	}
}

static void dstXtimeAndStep(struct ArcNode* n) {
	int in0 = (int) IN(0);
	int in1 = (int) IN(1);
	int out = 0;
	int outIsEnergy = 1;
	double xTime = 0;
	double xTime0 = IN(0) - in0;
	double xTime1 = IN(1) - in1;
	int in0HasXtime = xTime0 > 0 ? 1 : 0;
	int in1HasXtime = xTime1 > 0 ? 1 : 0;
	double outLow = IN(2);
	double outHigh = IN(3);
	if (outLow == 0 && outHigh == 0) {
		outIsEnergy = 0;
	}
	switch ((in0 << 3) | (in1 << 2) | (in0HasXtime < 1) | in1HasXtime) {
	// these are all 0
	case CROSSED(1, 1, 0, 0):
		out = 1;
		break;
	case CROSSED(0, 1, 1, 0):
		xTime = xTime0;
		break;
	case CROSSED(1, 0, 0, 1):
		xTime = xTime1;
		break;
	case CROSSED(0, 0, 1, 1):
		// use x_time of input that went to 0 first/longer
		if (xTime0 >= xTime1) {
			xTime = xTime0;
		} else {
			xTime = xTime1;
		}
		break;
	case CROSSED(0, 1, 1, 1):
		// may have went high for a bit in this cycle
		break;
	case CROSSED(1, 0, 1, 1):
		// may have went high for a bit in this cycle
		break;
	case CROSSED(1, 1, 0, 1):
		out = 1;
		xTime = xTime1;
		break;
	case CROSSED(1, 1, 1, 0):
		out = 1;
		xTime = xTime0;
		break;
	case CROSSED(1, 1, 1, 1):
		out = 1;
		if (xTime0 < xTime1) {
			xTime = xTime0;
		} else {
			xTime = xTime1;
		}
		break;
	}
	if (IN(4) != 0) {
		out ^= 1;
	}
	if (outIsEnergy) {
		if (xTime > 0) {
			double diff = outHigh - outLow;
			diff = out ? diff * xTime : diff * (1.0 - xTime);
			SET(0, outLow + diff);
		} else {
			SET(0, out ? outHigh : outLow);
		}
	} else {
		SET(0, out + xTime);
	}
}

static void dstXtimeOrStep(struct ArcNode* n) {
	int in0 = (int) IN(0);
	int in1 = (int) IN(1);
	int out = 1;
	int outIsEnergy = 1;
	double xTime = 0;
	double xTime0 = IN(0) - in0;
	double xTime1 = IN(1) - in1;
	int in0HasXtime = xTime0 > 0 ? 1 : 0;
	int in1HasXtime = xTime1 > 0 ? 1 : 0;
	double outLow = IN(2);
	double outHigh = IN(3);
	if (outLow == 0 && outHigh == 0) {
		outIsEnergy = 0;
	}
	switch ((in0 << 3) | (in1 << 2) | (in0HasXtime < 1) | in1HasXtime) {
	// these are all 1
	case CROSSED(0, 0, 0, 0):
		out = 0;
		break;
	case CROSSED(0, 0, 0, 1):
		out = 0;
		xTime = xTime1;
		break;
	case CROSSED(0, 0, 1, 0):
		out = 0;
		xTime = xTime0;
		break;
	case CROSSED(0, 0, 1, 1):
		out = 0;
		// use x_time of input that was 1 last/longer
		// this means at 0 for less x_time
		if (xTime0 > xTime1) {
			xTime = xTime1;
		} else {
			xTime = xTime0;
		}
		break;
	case CROSSED(0, 1, 0, 1):
		xTime = xTime1;
		break;
	case CROSSED(1, 0, 1, 0):
		xTime = xTime0;
		break;
	case CROSSED(0, 1, 1, 1):
		// Not sure if it is better to use 1 or the total energy which would smear the switch points together. Let's try just
		// using 1
		break;
	case CROSSED(1, 0, 1, 1):
		// Not sure if it is better to use 1 or the total energy which would smear the switch points together. Let's try just
		// using 1
		break;
	case CROSSED(1, 1, 1, 1):
		if (xTime0 > xTime1) {
			xTime = xTime0;
		} else {
			xTime = xTime1;
		}
		break;
	}
	if (IN(4) != 0) {
		out ^= 1;
	}
	if (outIsEnergy) {
		if (xTime > 0) {
			double diff = outHigh - outLow;
			diff = out ? diff * xTime : diff * (1.0 - xTime);
			SET(0, outLow + diff);
		} else {
			SET(0, out ? outHigh : outLow);
		}
	} else {
		SET(0, out + xTime);
	}
}

static void dstXtimeXorStep(struct ArcNode* n) {
	int in0 = (int) IN(0);
	int in1 = (int) IN(1);
	int out = 1;
	int outIsEnergy = 1;
	double xTime = 0;
	double xTime0 = IN(0) - in0;
	double xTime1 = IN(1) - in1;
	int in0HasXtime = xTime0 > 0 ? 1 : 0;
	int in1HasXtime = xTime1 > 0 ? 1 : 0;
	double outLow = IN(2);
	double outHigh = IN(3);
	if (outLow == 0 && outHigh == 0) {
		outIsEnergy = 0;
	}
	switch ((in0 << 3) | (in1 << 2) | (in0HasXtime < 1) | in1HasXtime) {
	// these are all 1
	case CROSSED(1, 1, 0, 0):
	case CROSSED(0, 0, 0, 0):
		out = 0;
		break;
	case CROSSED(1, 0, 1, 0):
	case CROSSED(0, 1, 1, 0):
		xTime = xTime0;
		break;
	case CROSSED(0, 1, 0, 1):
	case CROSSED(1, 0, 0, 1):
		xTime = xTime1;
		break;
	case CROSSED(0, 0, 1, 0):
	case CROSSED(1, 1, 1, 0):
		out = 0;
		xTime = xTime0;
		break;
	case CROSSED(0, 0, 0, 1):
	case CROSSED(1, 1, 0, 1):
		out = 0;
		xTime = xTime1;
		break;
	case CROSSED(0, 0, 1, 1):
	case CROSSED(1, 1, 1, 1):
		out = 0;
		// Not sure if it is better to use 0 or the total energy which would smear the switch points together. Let's try just
		// using 0
		break;
	case CROSSED(0, 1, 1, 1):
	case CROSSED(1, 0, 1, 1):
		// Not sure if it is better to use 1 or the total energy which would smear the switch points together. Let's try just
		// using 1
		break;
	}
	if (IN(4) != 0) {
		out ^= 1;
	}
	if (outIsEnergy) {
		if (xTime > 0) {
			double diff = outHigh - outLow;
			diff = out ? diff * xTime : diff * (1.0 - xTime);
			SET(0, outLow + diff);
		} else {
			SET(0, out ? outHigh : outLow);
		}
	} else {
		SET(0, out + xTime);
	}
}

const struct ArcNodeKind arcNode_dst_adder = {.step = dstAdderStep, .reset = dstAdderStep, .outputs = 1};
const struct ArcNodeKind arcNode_dst_clamp = {.step = dstClampStep, .reset = dstClampStep, .outputs = 1};
const struct ArcNodeKind arcNode_dst_divide = {.step = dstDivideStep, .reset = dstDivideStep, .outputs = 1};
const struct ArcNodeKind arcNode_dst_gain = {.step = dstGainStep, .reset = dstGainStep, .outputs = 1};
const struct ArcNodeKind arcNode_dst_logic_inv = {.step = dstLogicInvStep, .reset = dstLogicInvStep, .outputs = 1};
const struct ArcNodeKind arcNode_dst_bits_decode = {.step = dstBitsDecodeStep, .reset = dstBitsDecodeReset, .outputs = 8, .state = sizeof(struct DstBitsDecode), .set = sizeof(struct DstBitsDecodeSet)};
const struct ArcNodeKind arcNode_dst_logic_and = {.step = dstLogicAndStep, .reset = dstLogicAndStep, .outputs = 1};
const struct ArcNodeKind arcNode_dst_logic_nand = {.step = dstLogicNandStep, .reset = dstLogicNandStep, .outputs = 1};
const struct ArcNodeKind arcNode_dst_logic_or = {.step = dstLogicOrStep, .reset = dstLogicOrStep, .outputs = 1};
const struct ArcNodeKind arcNode_dst_logic_nor = {.step = dstLogicNorStep, .reset = dstLogicNorStep, .outputs = 1};
const struct ArcNodeKind arcNode_dst_logic_xor = {.step = dstLogicXorStep, .reset = dstLogicXorStep, .outputs = 1};
const struct ArcNodeKind arcNode_dst_logic_nxor = {.step = dstLogicNxorStep, .reset = dstLogicNxorStep, .outputs = 1};
const struct ArcNodeKind arcNode_dst_logic_dff = {.step = dstLogicDffStep, .reset = dstLogicDffReset, .outputs = 1, .state = sizeof(struct DstLogicDff)};
const struct ArcNodeKind arcNode_dst_logic_jkff = {.step = dstLogicJkffStep, .reset = dstLogicJkffReset, .outputs = 1, .state = sizeof(struct DstLogicJkff)};
const struct ArcNodeKind arcNode_dst_logic_shift = {.step = dstLogicShiftStep, .reset = dstLogicShiftReset, .outputs = 1, .state = sizeof(struct DstLogicShift), .set = sizeof(struct DstLogicShiftSet)};
const struct ArcNodeKind arcNode_dst_lookup_table = {.step = dstLookupTableStep, .reset = dstLookupTableStep, .outputs = 1};
const struct ArcNodeKind arcNode_dst_multiplex = {.step = dstMultiplexStep, .reset = dstMultiplexReset, .outputs = 1, .set = sizeof(struct DstMultiplexSet)};
const struct ArcNodeKind arcNode_dst_oneshot = {.step = dstOneshotStep, .reset = dstOneshotReset, .outputs = 1, .state = sizeof(struct DstOneshot), .set = sizeof(struct DstOneshotSet)};
const struct ArcNodeKind arcNode_dst_ramp = {.step = dstRampStep, .reset = dstRampReset, .outputs = 1, .state = sizeof(struct DstRamp), .set = sizeof(struct DstRampSet)};
const struct ArcNodeKind arcNode_dst_samphold = {.step = dstSampholdStep, .reset = dstSampholdReset, .outputs = 1, .state = sizeof(struct DstSamphold), .set = sizeof(struct DstSampholdSet)};
const struct ArcNodeKind arcNode_dst_switch = {.step = dstSwitchStep, .reset = dstSwitchStep, .outputs = 1};
const struct ArcNodeKind arcNode_dst_aswitch = {.step = dstAswitchStep, .reset = dstAswitchStep, .outputs = 1};
const struct ArcNodeKind arcNode_dst_comp_adder = {.step = dstCompAdderStep, .reset = dstCompAdderReset, .outputs = 1, .table = 256};
const struct ArcNodeKind arcNode_dst_dac_r1 = {.step = dstDacR1Step, .reset = dstDacR1Reset, .outputs = 1, .state = sizeof(struct DstDacR1), .set = sizeof(struct DstDacR1Set), .table = 256};
const struct ArcNodeKind arcNode_dst_diode_mix = {.step = dstDiodeMixStep, .reset = dstDiodeMixReset, .outputs = 1, .set = sizeof(struct DstDiodeMixSet)};
const struct ArcNodeKind arcNode_dst_integrate = {.step = dstIntegrateStep, .reset = dstIntegrateReset, .outputs = 1, .state = sizeof(struct DstIntegrate), .set = sizeof(struct DstIntegrateSet)};
const struct ArcNodeKind arcNode_dst_mixer = {.step = dstMixerStep, .reset = dstMixerReset, .outputs = 1, .state = sizeof(struct DstMixer), .set = sizeof(struct DstMixerSet)};
const struct ArcNodeKind arcNode_dst_op_amp = {.step = dstOpAmpStep, .reset = dstOpAmpReset, .outputs = 1, .state = sizeof(struct DstOpAmp), .set = sizeof(struct DstOpAmpSet)};
const struct ArcNodeKind arcNode_dst_op_amp_1sht = {.step = dstOpAmp1shtStep, .reset = dstOpAmp1shtReset, .outputs = 1, .state = sizeof(struct DstOpAmp1sht), .set = sizeof(struct DstOpAmp1shtSet)};
const struct ArcNodeKind arcNode_dst_tvca_op_amp = {.step = dstTvcaOpAmpStep, .reset = dstTvcaOpAmpReset, .outputs = 1, .state = sizeof(struct DstTvcaOpAmp), .set = sizeof(struct DstTvcaOpAmpSet)};
const struct ArcNodeKind arcNode_dst_xtime_buffer = {.step = dstXtimeBufferStep, .reset = dstXtimeBufferStep, .outputs = 1};
const struct ArcNodeKind arcNode_dst_xtime_and = {.step = dstXtimeAndStep, .reset = dstXtimeAndStep, .outputs = 1};
const struct ArcNodeKind arcNode_dst_xtime_or = {.step = dstXtimeOrStep, .reset = dstXtimeOrStep, .outputs = 1};
const struct ArcNodeKind arcNode_dst_xtime_xor = {.step = dstXtimeXorStep, .reset = dstXtimeXorStep, .outputs = 1};
const struct ArcNodeKind arcNode_dst_transform = {.step = dstTransformStep, .reset = dstTransformReset, .outputs = 1, .set = sizeof(struct DstTransformSet)};
