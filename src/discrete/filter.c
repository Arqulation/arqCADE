/* Copyright (c) K.Wilkins, Couriersud, Derrick Renaud, Frank Palazzolo
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause */

// Nodes that filter: resistors with capacitors, and op amps around them. From MAME's discrete sound
// library (src/devices/sound/disc_*.hxx), with its names; what each input is stands at the node's macro in discrete.h.

#include "node.h"
#include <math.h>

#define CD4066_R_ON 270
#define CD4066_ON_RES (40)
#define IES 7e-15
#define ALPHAT 0.99
#define KT 0.026
static double emitterCurrent(double v) {
	return ALPHAT * IES * arcExp(v / KT - 1.0);
}
struct Filter {
	double x1, x2, y1, y2;      // the last inputs and outputs
	double a1, a2, b0, b1, b2;  // coefficients
};

struct DstCrfilter {
	double vCap, rc, exponent;
};
struct DstCrfilterSet {
	uint8_t hasRcNodes;
};

static void dstCrfilterStep(struct ArcNode* n) {
	struct DstCrfilter* const c = n->state;
	const struct DstCrfilterSet* const k = n->set;
	if (k->hasRcNodes) {
		double rc = IN(1) * IN(2);
		if (rc != c->rc) {
			c->rc = rc;
			c->exponent = rcCharge(rc);
		}
	}
	double vOut = IN(0) - c->vCap;
	double vDiff = vOut - IN(3);
	SET(0, vOut);
	c->vCap += vDiff * c->exponent;
}

static void dstCrfilterReset(struct ArcNode* n) {
	struct DstCrfilter* const c = n->state;
	struct DstCrfilterSet* const k = n->set;
	k->hasRcNodes = n->nodes & 0x6;
	c->rc = IN(1) * IN(2);
	c->exponent = rcCharge(c->rc);
	c->vCap = 0;
	SET(0, IN(0));
}
// The coefficients of a digital filter, by the bilinear transform with its frequency prewarped
static void filter1Set(struct Filter* f, double fc, double type) {
	// calculate digital filter coefficents
	// wc = 2.0*PI*fc; no pre-warping
	double wc = sampleRate * 2.0 * arcTan(PI * fc / sampleRate);  // pre-warping
	double twoOverT = 2.0*sampleRate;
	double den = wc + twoOverT;
	f->a1 = (wc - twoOverT) / den;
	if (type == DISC_FILTER_LOWPASS) {
		f->b0 = f->b1 = wc / den;
	} else if (type == DISC_FILTER_HIGHPASS) {
		f->b0 = twoOverT / den;
		f->b1 = -(f->b0);
	} else {
		// FIXME: reenable
	}
}

struct DstFilter1 {
	struct Filter fc;
};

static void dstFilter1Step(struct ArcNode* n) {
	struct DstFilter1* const c = n->state;
	double gain = 1.0;
	double vOut;
	if (IN(0) == 0.0) {
		gain = 0.0;
	}
	vOut = -c->fc.a1*c->fc.y1 + c->fc.b0*gain*IN(1) + c->fc.b1*c->fc.x1;
	c->fc.x1 = gain*IN(1);
	c->fc.y1 = vOut;
	SET(0, vOut);
}

static void dstFilter1Reset(struct ArcNode* n) {
	struct DstFilter1* const c = n->state;
	filter1Set(&c->fc, IN(2), IN(3));
	SET(0, 0);
}

static void filter2Set(struct Filter* f, double fc, double d, double type) {
	double wc;  // cutoff freq, in radians/sec
	double wcSquared;
	double den;  // temp variable
	double twoOverT = 2 * sampleRate;
	double twoOverTSquared = twoOverT * twoOverT;
	// calculate digital filter coefficents
	// wc = 2.0*PI*fc; no pre-warping
	wc = sampleRate * 2.0 * arcTan(PI * fc / sampleRate);  // pre-warping
	wcSquared = wc * wc;
	den = twoOverTSquared + d*wc*twoOverT + wcSquared;
	f->a1 = 2.0 * (-twoOverTSquared + wcSquared) / den;
	f->a2 = (twoOverTSquared - d * wc * twoOverT + wcSquared) / den;
	if (type == DISC_FILTER_LOWPASS) {
		f->b0 = f->b2 = wcSquared / den;
		f->b1 = 2.0 * (f->b0);
	} else if (type == DISC_FILTER_BANDPASS) {
		f->b0 = d * wc * twoOverT / den;
		f->b1 = 0.0;
		f->b2 = -(f->b0);
	} else if (type == DISC_FILTER_HIGHPASS) {
		f->b0 = f->b2 = twoOverTSquared / den;
		f->b1 = -2.0 * (f->b0);
	} else {
		// FIXME: reenable
	}
}

struct DstFilter2 {
	struct Filter fc;
};

static void dstFilter2Step(struct ArcNode* n) {
	struct DstFilter2* const c = n->state;
	double gain = 1.0;
	double vOut;
	if (IN(0) == 0.0) {
		gain = 0.0;
	}
	vOut = -c->fc.a1 * c->fc.y1 - c->fc.a2 * c->fc.y2 + c->fc.b0 * gain * IN(1) + c->fc.b1 * c->fc.x1 + c->fc.b2 * c->fc.x2;
	c->fc.x2 = c->fc.x1;
	c->fc.x1 = gain * IN(1);
	c->fc.y2 = c->fc.y1;
	c->fc.y1 = vOut;
	SET(0, vOut);
}

static void dstFilter2Reset(struct ArcNode* n) {
	struct DstFilter2* const c = n->state;
	filter2Set(&c->fc, IN(2), IN(3), IN(4));
	SET(0, 0);
}

struct DstOpAmpFilt {
	struct Filter fc;
	double vC1, vC2, vC3;
};
struct DstOpAmpFiltSet {
	double vRef, vP, vN, rTotal, iFixed, exponentC1, exponentC2, exponentC3, rRatio, vC1b, gain;
	int type, isNorton;
};

static void dstOpAmpFiltStep(struct ArcNode* n) {
	struct DstOpAmpFilt* const c = n->state;
	const struct DstOpAmpFiltSet* const k = n->set;
	const discrete_op_amp_filt_info* const info = n->custom;
	double vOut = 0;
	double i, v = 0;
	if (IN(0)) {
		if (k->isNorton) {
			v = IN(1) - OP_AMP_NORTON_VBE;
			if (v < 0) {
				v = 0;
			}
		} else {
			// Millman the input voltages.
			i = k->iFixed;
			switch (k->type) {
			case DISC_OP_AMP_FILTER_IS_LOW_PASS_1_A:
				i += (IN(1) - IN(2)) / info->r1;
				if (info->r2 != 0) {
					i += (k->vP - IN(2)) / info->r2;
				}
				if (info->r3 != 0) {
					i += (k->vN - IN(2)) / info->r3;
				}
				break;
			default:
				i += (IN(1) - k->vRef) / info->r1;
				if (info->r2 != 0) {
					i += (IN(2) - k->vRef) / info->r2;
				}
				break;
			}
			v = i * k->rTotal;
		}
		switch (k->type) {
		case DISC_OP_AMP_FILTER_IS_LOW_PASS_1:
			c->vC1 += (v - c->vC1) * k->exponentC1;
			vOut = c->vC1 * k->gain + info->vRef;
			break;
		case DISC_OP_AMP_FILTER_IS_LOW_PASS_1_A:
			c->vC1 += (v - c->vC1) * k->exponentC1;
			vOut = c->vC1 * k->gain + IN(2);
			break;
		case DISC_OP_AMP_FILTER_IS_HIGH_PASS_1:
			vOut = (v - c->vC1) * k->gain + info->vRef;
			c->vC1 += (v - c->vC1) * k->exponentC1;
			break;
		case DISC_OP_AMP_FILTER_IS_BAND_PASS_1:
			vOut = (v - c->vC2);
			c->vC2 += (v - c->vC2) * k->exponentC2;
			c->vC1 += (vOut - c->vC1) * k->exponentC1;
			vOut = c->vC1 * k->gain + info->vRef;
			break;
		case DISC_OP_AMP_FILTER_IS_BAND_PASS_0 | DISC_OP_AMP_IS_NORTON:
			c->vC1 += (v - c->vC1) * k->exponentC1;
			c->vC2 += (c->vC1 - c->vC2) * k->exponentC2;
			v = c->vC2;
			vOut = v - c->vC3;
			c->vC3 += (v - c->vC3) * k->exponentC3;
			i = vOut / k->rTotal;
			vOut = (k->iFixed - i) * info->rF;
			break;
		case DISC_OP_AMP_FILTER_IS_HIGH_PASS_0 | DISC_OP_AMP_IS_NORTON:
			vOut = v - c->vC1;
			c->vC1 += (v - c->vC1) * k->exponentC1;
			i = vOut / k->rTotal;
			vOut = (k->iFixed - i) * info->rF;
			break;
		case DISC_OP_AMP_FILTER_IS_BAND_PASS_1M:
		case DISC_OP_AMP_FILTER_IS_BAND_PASS_1M | DISC_OP_AMP_IS_NORTON:
			vOut = -c->fc.a1 * c->fc.y1 - c->fc.a2 * c->fc.y2 + c->fc.b0 * v + c->fc.b1 * c->fc.x1 + c->fc.b2 * c->fc.x2 + k->vRef;
			c->fc.x2 = c->fc.x1;
			c->fc.x1 = v;
			c->fc.y2 = c->fc.y1;
			break;
		}
		// Clip the output to the voltage rails. This way we get the original distortion in all it's glory.
		if (vOut > k->vP) {
			vOut = k->vP;
		}
		if (vOut < k->vN) {
			vOut = k->vN;
		}
		c->fc.y1 = vOut - k->vRef;
		SET(0, vOut);
	} else {
		SET(0, 0);
	}
}

static void dstOpAmpFiltReset(struct ArcNode* n) {
	struct DstOpAmpFilt* const c = n->state;
	struct DstOpAmpFiltSet* const k = n->set;
	const discrete_op_amp_filt_info* const info = n->custom;
	// Convert the passed filter type into an int for easy use.
	k->type = (int) IN(3) & DISC_OP_AMP_FILTER_TYPE_MASK;
	k->isNorton = (int) IN(3) & DISC_OP_AMP_IS_NORTON;
	if (k->isNorton) {
		k->vRef = 0;
		k->rTotal = info->r1;
		if (k->type == (DISC_OP_AMP_FILTER_IS_BAND_PASS_0 | DISC_OP_AMP_IS_NORTON)) {
			k->rTotal += info->r2 + info->r3;
		}
		// Setup the current to the + input.
		k->iFixed = (info->vP - OP_AMP_NORTON_VBE) / info->r4;
		// Set the output max.
		k->vP = info->vP - OP_AMP_NORTON_VBE;
		k->vN = info->vN;
	} else {
		k->vRef = info->vRef;
		// Set the output max.
		k->vP = info->vP - OP_AMP_VP_RAIL_OFFSET;
		k->vN = info->vN;
		// Work out the input resistance. It is all input and bias resistors in parallel.
		k->rTotal = 1.0 / info->r1;  // There has to be an R1. Otherwise the table is wrong.
		if (info->r2 != 0) {
			k->rTotal += 1.0 / info->r2;
		}
		if (info->r3 != 0) {
			k->rTotal += 1.0 / info->r3;
		}
		k->rTotal = 1.0 / k->rTotal;
		k->iFixed = 0;
		k->rRatio = info->rF / (k->rTotal + info->rF);
		k->gain = -info->rF / k->rTotal;
	}
	switch (k->type) {
	case DISC_OP_AMP_FILTER_IS_LOW_PASS_1:
	case DISC_OP_AMP_FILTER_IS_LOW_PASS_1_A:
		k->exponentC1 = rcCharge(info->rF * info->c1);
		k->exponentC2 = 0;
		break;
	case DISC_OP_AMP_FILTER_IS_HIGH_PASS_1:
		k->exponentC1 = rcCharge(k->rTotal * info->c1);
		k->exponentC2 = 0;
		break;
	case DISC_OP_AMP_FILTER_IS_BAND_PASS_1:
		k->exponentC1 = rcCharge(info->rF * info->c1);
		k->exponentC2 = rcCharge(k->rTotal * info->c2);
		break;
	case DISC_OP_AMP_FILTER_IS_BAND_PASS_1M | DISC_OP_AMP_IS_NORTON:
		if (info->r2 == 0) {
			k->rTotal = info->r1;
		} else {
			k->rTotal = RES_2_PARALLEL(info->r1, info->r2);
		}
		// fallthrough
	case DISC_OP_AMP_FILTER_IS_BAND_PASS_1M:
		{
			double fc = 1.0 / (2 * PI * sqrt(k->rTotal * info->rF * info->c1 * info->c2));
			double d = (info->c1 + info->c2) / sqrt(info->rF / k->rTotal * info->c1 * info->c2);
			double gain = -info->rF / k->rTotal * info->c2 / (info->c1 + info->c2);
			filter2Set(&c->fc, fc, d, DISC_FILTER_BANDPASS);
			c->fc.b0 *= gain;
			c->fc.b1 *= gain;
			c->fc.b2 *= gain;
			if (k->isNorton) {
				k->vRef = (info->vP - OP_AMP_NORTON_VBE) / info->r3 * info->rF;
			} else {
				k->vRef = info->vRef;
			}
			break;
		}
	case DISC_OP_AMP_FILTER_IS_BAND_PASS_0 | DISC_OP_AMP_IS_NORTON:
		k->exponentC1 = rcCharge(RES_2_PARALLEL(info->r1, info->r2 + info->r3 + info->r4) * info->c1);
		k->exponentC2 = rcCharge(RES_2_PARALLEL(info->r1 + info->r2, info->r3 + info->r4) * info->c2);
		k->exponentC3 = rcCharge((info->r1 + info->r2 + info->r3 + info->r4) * info->c3);
		break;
	case DISC_OP_AMP_FILTER_IS_HIGH_PASS_0 | DISC_OP_AMP_IS_NORTON:
		k->exponentC1 = rcCharge(info->r1 * info->c1);
		break;
	}
	// At startup there is no charge on the caps and output is 0V in relation to vRef.
	c->vC1 = 0;
	k->vC1b = 0;
	c->vC2 = 0;
	c->vC3 = 0;
	SET(0, info->vRef);
}

struct DstRcCircuit1 {
	double vCap;
};
struct DstRcCircuit1Set {
	double vCharge12, vDrop, exp1, exp12, exp2;
};

static void dstRcCircuit1Step(struct ArcNode* n) {
	struct DstRcCircuit1* const c = n->state;
	const struct DstRcCircuit1Set* const k = n->set;
	if (IN(0) == 0) {
		if (IN(1) == 0) {
			// cap is floating and does not change charge
			// output is pulled to ground
			SET(0, 0);
		} else {
			// cap is discharged
			c->vCap -= c->vCap * k->exp2;
			SET(0, c->vCap * k->vDrop);
		}
	} else if (IN(1) == 0) {
		// cap is charged
		c->vCap += (5.0 - c->vCap) * k->exp1;
		// output is pulled to ground
		SET(0, 0);
	} else {
		// cap is charged slightly less
		c->vCap += (k->vCharge12 - c->vCap) * k->exp12;
		SET(0, c->vCap * k->vDrop);
	}
}

static void dstRcCircuit1Reset(struct ArcNode* n) {
	struct DstRcCircuit1* const c = n->state;
	struct DstRcCircuit1Set* const k = n->set;
	// the charging voltage across the cap based on in2
	k->vDrop = RES_VOLTAGE_DIVIDER(CD4066_R_ON, CD4066_R_ON + IN(2));
	k->vCharge12 = 5.0 * k->vDrop;
	c->vCap = 0;
	// precalculate charging exponents
	// discharge cap - in1 = 0, in2 = 1
	k->exp2 = rcCharge((CD4066_R_ON + IN(2)) * IN(3));
	// charge cap - in1 = 1, in2 = 0
	k->exp1 = rcCharge(CD4066_R_ON * IN(3));
	// charge cap - in1 = 1, in2 = 1
	k->exp12 = rcCharge(RES_2_PARALLEL(CD4066_R_ON, CD4066_R_ON + IN(2)) * IN(3));
	// starts at 0 until cap starts charging
	SET(0, 0);
}

struct DstRcdisc {
	double t;
	int state;
};
struct DstRcdiscSet {
	double exponent0;
};

static void dstRcdiscStep(struct ArcNode* n) {
	struct DstRcdisc* const c = n->state;
	const struct DstRcdiscSet* const k = n->set;
	switch (c->state) {
	case 0:  // waiting for trigger
		if (IN(0)) {
			c->state = 1;
			c->t = 0;
		}
		SET(0, 0);
		break;
	case 1:
		if (IN(0)) {
			SET(0, IN(1) * arcExp(c->t / k->exponent0));
			c->t += sampleTime;
		} else {
			c->state = 0;
		}
	}
}

static void dstRcdiscReset(struct ArcNode* n) {
	struct DstRcdisc* const c = n->state;
	struct DstRcdiscSet* const k = n->set;
	SET(0, 0);
	c->state = 0;
	c->t = 0;
	k->exponent0 = -1.0 * IN(2) * IN(3);
}

struct DstRcdisc2 {
	double vOut;
};
struct DstRcdisc2Set {
	double t, exponent0, exponent1;
	int state;
};

static void dstRcdisc2Step(struct ArcNode* n) {
	struct DstRcdisc2* const c = n->state;
	const struct DstRcdisc2Set* const k = n->set;
	double diff;
	// Works differently to other as we are always on, no enable
	// exponential based in difference between input/output
	diff = ((IN(0) == 0) ? IN(1) : IN(3)) - c->vOut;
	diff = diff - (diff * ((IN(0) == 0) ? k->exponent0 : k->exponent1));
	c->vOut += diff;
	SET(0, c->vOut);
}

static void dstRcdisc2Reset(struct ArcNode* n) {
	struct DstRcdisc2* const c = n->state;
	struct DstRcdisc2Set* const k = n->set;
	c->vOut = 0;
	k->state = 0;
	k->t = 0;
	k->exponent0 = rcLeft(IN(2) * IN(5));
	k->exponent1 = rcLeft(IN(4) * IN(5));
}

struct DstRcdisc3 {
	double vOut;
};
struct DstRcdisc3Set {
	double t, exponent0, exponent1, vDiode;
	int state;
};

static void dstRcdisc3Step(struct ArcNode* n) {
	struct DstRcdisc3* const c = n->state;
	const struct DstRcdisc3Set* const k = n->set;
	double diff;
	// Exponential based in difference between input/output
	if (IN(0)) {
		diff = IN(1) - c->vOut;
		if (k->vDiode > 0) {
			if (diff > 0) {
				diff = diff * k->exponent0;
			} else if (diff < -k->vDiode) {
				diff = diff * k->exponent1;
			} else {
				diff = diff * k->exponent0;
			}
		} else {
			if (diff < 0) {
				diff = diff * k->exponent0;
			} else if (diff > -k->vDiode) {
				diff = diff * k->exponent1;
			} else {
				diff = diff * k->exponent0;
			}
		}
		c->vOut += diff;
		SET(0, c->vOut);
	} else {
		SET(0, 0);
	}
}

static void dstRcdisc3Reset(struct ArcNode* n) {
	struct DstRcdisc3* const c = n->state;
	struct DstRcdisc3Set* const k = n->set;
	c->vOut = 0;
	k->state = 0;
	k->t = 0;
	k->vDiode = IN(5);
	k->exponent0 = rcCharge(IN(2) * IN(4));
	k->exponent1 = rcCharge(RES_2_PARALLEL(IN(2), IN(3)) * IN(4));
}

struct DstRcdisc4 {
	double vC1;
};
struct DstRcdisc4Set {
	double maxOut, v[2], exp[2];
	int type;
};

static void dstRcdisc4Step(struct ArcNode* n) {
	struct DstRcdisc4* const c = n->state;
	const struct DstRcdisc4Set* const k = n->set;
	int inp1 = (IN(1) == 0) ? 0 : 1;
	double vOut = 0;
	if (IN(0) == 0) {
		SET(0, 0);
		return;
	}
	switch (k->type) {
	case 1:
	case 3:
		c->vC1 += ((k->v[inp1] - c->vC1) * k->exp[inp1]);
		vOut = c->vC1;
		break;
	}
	// clip output
	if (vOut > k->maxOut) {
		vOut = k->maxOut;
	}
	if (vOut < 0) {
		vOut = 0;
	}
	SET(0, vOut);
}

static void dstRcdisc4Reset(struct ArcNode* n) {
	struct DstRcdisc4* const c = n->state;
	struct DstRcdisc4Set* const k = n->set;
	double v, i, r, rT;
	k->type = 0;
	// some error checking.
	if (IN(2) <= 0 || IN(3) <= 0 || IN(5) <= 0 || (IN(4) <= 0 && k->type == 1)) {
		return;
	}
	if (IN(6) < 3) {
		return;
	}
	if (IN(7) < 1 || IN(7) > 3) {
		return;
	}
	c->vC1 = 0;
	// store type as integer
	k->type = (int) IN(7);
	// setup the maximum op-amp output.
	k->maxOut = IN(6) - OP_AMP_VP_RAIL_OFFSET;
	switch (k->type) {
	case 1:
		// We will simulate this as a voltage divider with 2 states depending on the input. But we have to take the diodes
		// into account.
		v = IN(6) - .5;  // diode drop
		// When the input is 1, both R1 & R3 are basically in parallel.
		r = RES_2_PARALLEL(IN(2), IN(4));
		rT = IN(3) + r;
		i = v / rT;
		k->v[1] = i * r + .5;
		rT = RES_2_PARALLEL(IN(3), r);
		k->exp[1] = rcCharge(rT * IN(5));
		// When the input is 0, R1 is out of circuit.
		rT = IN(3) + IN(4);
		i = v / rT;
		k->v[0] = i * IN(4) + .5;
		rT = RES_2_PARALLEL(IN(3), IN(4));
		k->exp[0] = rcCharge(rT * IN(5));
		break;
	case 3:
		// We will simulate this as a voltage divider with 2 states depending on the input. The 1k pullup is in parallel with
		// the internal TTL resistance, so we will just use .5k in series with R1.
		r = 500.0 + IN(2);
		k->v[1] = RES_VOLTAGE_DIVIDER(r, IN(3)) * (5.0 - 0.5);
		rT = RES_2_PARALLEL(r, IN(3));
		k->exp[1] = rcCharge(rT * IN(5));
		// When the input is 0, R1 is out of circuit.
		k->v[0] = 0;
		k->exp[0] = rcCharge(IN(3) * IN(5));
		break;
	}
}

struct DstRcdisc5 {
	double vCap;
};
struct DstRcdisc5Set {
	double t, exponent0;
	int state;
};

static void dstRcdisc5Step(struct ArcNode* n) {
	struct DstRcdisc5* const c = n->state;
	const struct DstRcdisc5Set* const k = n->set;
	double diff, u;
	// Exponential based in difference between input/output
	u = IN(1) - 0.7;  // Diode drop
	if (u < 0) {
		u = 0;
	}
	diff = u - c->vCap;
	if (IN(0)) {
		if (diff < 0) {
			diff = diff * k->exponent0;
		}
		c->vCap += diff;
		SET(0, c->vCap);
	} else {
		if (diff > 0) {
			c->vCap = u;
		}
		SET(0, 0);
	}
}

static void dstRcdisc5Reset(struct ArcNode* n) {
	struct DstRcdisc5* const c = n->state;
	struct DstRcdisc5Set* const k = n->set;
	SET(0, 0);
	k->state = 0;
	k->t = 0;
	c->vCap = 0;
	k->exponent0 = rcCharge(IN(2) * IN(3));
}

struct DstRcdiscMod {
	double vCap;
};
struct DstRcdiscModSet {
	double expLow[2], expHigh[4], gain[2], vdGain[4];
};

static void dstRcdiscModStep(struct ArcNode* n) {
	struct DstRcdiscMod* const c = n->state;
	const struct DstRcdiscModSet* const k = n->set;
	double diff, vCap, u, vD;
	int modState, mod1State, mod2State;
	// Exponential based in difference between input/output
	vCap = c->vCap;
	mod1State = IN(0) > 0.5;
	mod2State = IN(1) > 0.6;
	modState = (mod2State << 1) + mod1State;
	u = mod1State ? 0 : IN(7);
	// Clamp
	diff = u - vCap;
	vD = diff * k->vdGain[modState];
	if (vD < -0.6) {
		diff = u + 0.6 - vCap;
		diff -= diff * k->expLow[mod1State];
		vCap += diff;
		SET(0, mod2State ? 0 : -0.6);
	} else {
		diff -= diff * k->expHigh[modState];
		vCap += diff;
		// neglecting current through R3 drawn by next8 node
		SET(0, mod2State ? 0: (u - vCap) * k->gain[mod1State]);
	}
	c->vCap = vCap;
}

static void dstRcdiscModReset(struct ArcNode* n) {
	struct DstRcdiscMod* const c = n->state;
	struct DstRcdiscModSet* const k = n->set;
	double rc[2], rc2[2];
	// pre-calculate fixed values
	// IN(0) <= 0.5
	rc[0] = IN(2) + IN(3);
	if (rc[0] < 1) {
		rc[0] = 1;
	}
	k->expLow[0] = rcLeft(IN(6) * rc[0]);
	k->gain[0] = RES_VOLTAGE_DIVIDER(rc[0], IN(5));
	// IN(0) > 0.5
	rc[1] = IN(3);
	if (rc[1] < 1) {
		rc[1] = 1;
	}
	k->expLow[1] = rcLeft(IN(6) * rc[1]);
	k->gain[1] = RES_VOLTAGE_DIVIDER(rc[1], IN(5));
	// IN(1) <= 0.6
	rc2[0] = IN(5);
	// IN(1) > 0.6
	rc2[1] = RES_2_PARALLEL(IN(4), IN(5));
	// IN(0) <= 0.5 && IN(1) <= 0.6
	k->expHigh[0] = rcLeft(IN(6) * (rc[0] + rc2[0]));
	k->vdGain[0] = RES_VOLTAGE_DIVIDER(rc[0], rc2[0]);
	// IN(0) > 0.5 && IN(1) <= 0.6
	k->expHigh[1] = rcLeft(IN(6) * (rc[1] + rc2[0]));
	k->vdGain[1] = RES_VOLTAGE_DIVIDER(rc[1], rc2[0]);
	// IN(0) <= 0.5 && IN(1) > 0.6
	k->expHigh[2] = rcLeft(IN(6) * (rc[0] + rc2[1]));
	k->vdGain[2] = RES_VOLTAGE_DIVIDER(rc[0], rc2[1]);
	// IN(0) > 0.5 && IN(1) > 0.6
	k->expHigh[3] = rcLeft(IN(6) * (rc[1] + rc2[1]));
	k->vdGain[3] = RES_VOLTAGE_DIVIDER(rc[1], rc2[1]);
	c->vCap = 0;
	SET(0, 0);
}

struct DstRcfilter {
	double vOut, vCap, rc, exponent;
};
struct DstRcfilterSet {
	uint8_t hasRcNodes, isFast;
};

static void dstRcfilterStep(struct ArcNode* n) {
	struct DstRcfilter* const c = n->state;
	const struct DstRcfilterSet* const k = n->set;
	if (k->isFast) {
		c->vOut += ((IN(0) - c->vOut) * c->exponent);
	} else {
		if (k->hasRcNodes) {
			double rc = IN(1) * IN(2);
			if (rc != c->rc) {
				c->rc = rc;
				c->exponent = rcCharge(rc);
			}
		}
		// Next Value = PREV + (INPUT_VALUE - PREV)*(1-(EXP(-TIMEDELTA/RC)))
		c->vCap += ((IN(0) - c->vOut) * c->exponent);
		c->vOut = c->vCap + IN(3);
	}
	SET(0, c->vOut);
}

static void dstRcfilterReset(struct ArcNode* n) {
	struct DstRcfilter* const c = n->state;
	struct DstRcfilterSet* const k = n->set;
	k->hasRcNodes = n->nodes & 0x6;
	c->rc = IN(1) * IN(2);
	c->exponent = rcCharge(c->rc);
	c->vCap = 0;
	c->vOut = 0;
	// FIXME --> we really need another class here
	if (!k->hasRcNodes && IN(3) == 0) {
		k->isFast = 1;
	} else {
		k->isFast = 0;
	}
}

struct DstRcfilterSw {
	double vCap[4];
};
struct DstRcfilterSwSet {
	double exp[4], exp0, exp1, factor, f1[16], f2[16];
};

static void dstRcfilterSwStep(struct ArcNode* n) {
	struct DstRcfilterSw* const c = n->state;
	const struct DstRcfilterSwSet* const k = n->set;
	int i;
	int bits = (int) IN(2) & 15;
	double us = 0;
	double vIn = IN(1);
	double vOut;
	if (IN(0)) {
		switch (bits) {
		case 0:
			vOut = vIn;
			break;
		case 1:
			c->vCap[0] += (vIn - c->vCap[0]) * k->exp0;
			vOut = c->vCap[0] + (vIn - c->vCap[0]) * k->factor;
			break;
		case 2:
			c->vCap[1] += (vIn - c->vCap[1]) * k->exp1;
			vOut = c->vCap[1] + (vIn - c->vCap[1]) * k->factor;
			break;
		default:
			for (i = 0; i < 4; i++) {
				if ((bits & (1 << i)) != 0) {
					us += c->vCap[i];
				}
			}
			vOut = k->f1[bits] * vIn + k->f2[bits] * us;
			for (i = 0; i < 4; i++) {
				if ((bits & (1 << i)) != 0) {
					c->vCap[i] += (vOut - c->vCap[i]) * k->exp[i];
				}
			}
		}
		SET(0, vOut);
	} else {
		SET(0, 0);
	}
}

static void dstRcfilterSwReset(struct ArcNode* n) {
	struct DstRcfilterSw* const c = n->state;
	struct DstRcfilterSwSet* const k = n->set;
	int i, bits;
	for (i = 0; i < 4; i++) {
		c->vCap[i] = 0;
		k->exp[i] = rcCharge(CD4066_ON_RES * IN(4+i));
	}
	for (bits = 0; bits < 15; bits++) {
		double rs = 0;
		for (i = 0; i < 4; i++) {
			if ((bits & (1 << i)) != 0) {
				rs += IN(3);
			}
		}
		k->f1[bits] = RES_VOLTAGE_DIVIDER(rs, CD4066_ON_RES);
		k->f2[bits] = IN(3) / (CD4066_ON_RES + rs);
	}
	// fast cases
	k->exp0 = rcCharge((CD4066_ON_RES + IN(3)) * IN(4+0));
	k->exp1 = rcCharge((CD4066_ON_RES + IN(3)) * IN(4+1));
	k->factor = RES_VOLTAGE_DIVIDER(IN(3), CD4066_ON_RES);
	SET(0, 0);
}

struct DstRcintegrate {
	double vCap, vCE;
};
struct DstRcintegrateSet {
	double gainR1R2, f, exponent0, exponent1, expExponent0, expExponent1, cExp0, cExp1, current07;
	int type;
};

static void dstRcintegrateStep(struct ArcNode* n) {
	struct DstRcintegrate* const c = n->state;
	const struct DstRcintegrateSet* const k = n->set;
	double diff, u, iQ, iQc, iC, RG, vE;
	double vP;
	u = IN(0);
	vP = IN(5);
	if (u - 0.7 < c->vCap * k->gainR1R2) {
		// discharge ....
		diff = 0.0 - c->vCap;
		iC = k->cExp1 * diff;  // iC
		diff -= diff * k->expExponent1;
		c->vCap += diff;
		iQ = 0;
		vE = c->vCap * k->gainR1R2;
		RG = vE / iC;
	} else {
		// charging
		diff = (vP - c->vCE) * k->f - c->vCap;
		iC = 0.0 - k->cExp0 * diff;  // iC
		diff -= diff * k->expExponent0;
		c->vCap += diff;
		iQ = iC + (iC * IN(1) + c->vCap) / IN(2);
		RG = (vP - c->vCE) / iQ;
		vE = (RG - IN(3)) / RG * (vP - c->vCE);
	}
	u = IN(0);
	if (u > 0.7 + vE) {
		vE = u - 0.7;
		iQc = k->current07;
	} else {
		iQc = emitterCurrent(u - vE);
	}
	c->vCE = lesser(vP - 0.1, vP - RG * iQc);
	// Avoid oscillations The method tends to largely overshoot - no wonder without iterative solution approximation
	c->vCE = greater(c->vCE, 0.1);
	c->vCE = 0.1 * c->vCE + 0.9 * (vP - vE - iQ * IN(3));
	switch (k->type) {
	case DISC_RC_INTEGRATE_TYPE1:
		SET(0, c->vCap);
		break;
	case DISC_RC_INTEGRATE_TYPE2:
		SET(0, vE);
		break;
	case DISC_RC_INTEGRATE_TYPE3:
		SET(0, greater(0.0, vP - iQ * IN(3)));
		break;
	}
}

static void dstRcintegrateReset(struct ArcNode* n) {
	struct DstRcintegrate* const c = n->state;
	struct DstRcintegrateSet* const k = n->set;
	double r;
	double dt = sampleTime;
	k->type = IN(6);
	c->vCap = 0;
	c->vCE = 0;
	// pre-calculate fixed values
	k->gainR1R2 = RES_VOLTAGE_DIVIDER(IN(1), IN(2));
	r = IN(1) / IN(2) * IN(3) + IN(1) + IN(3);
	k->f = RES_VOLTAGE_DIVIDER(IN(3), IN(2));
	k->exponent0 = -1.0 * r * k->f * IN(4);
	k->exponent1 = -1.0 * (IN(1) + IN(2)) * IN(4);
	k->expExponent0 = arcExp(dt / k->exponent0);
	k->expExponent1 = arcExp(dt / k->exponent1);
	k->cExp0 = IN(4) / k->exponent0 * k->expExponent0;
	k->cExp1 = IN(4) / k->exponent1 * k->expExponent1;
	k->current07 = emitterCurrent(0.7);
	SET(0, 0);
}

struct DstSallenKey {
	struct Filter fc;
};

static void dstSallenKeyStep(struct ArcNode* n) {
	struct DstSallenKey* const c = n->state;
	double gain = 1.0;
	double vOut;
	if (IN(0) == 0.0) {
		gain = 0.0;
	}
	vOut = -c->fc.a1 * c->fc.y1 - c->fc.a2 * c->fc.y2 + c->fc.b0 * gain * IN(1) + c->fc.b1 * c->fc.x1 + c->fc.b2 * c->fc.x2;
	c->fc.x2 = c->fc.x1;
	c->fc.x1 = gain * IN(1);
	c->fc.y2 = c->fc.y1;
	c->fc.y1 = vOut;
	SET(0, vOut);
}

static void dstSallenKeyReset(struct ArcNode* n) {
	struct DstSallenKey* const c = n->state;
	const discrete_op_amp_filt_info* const info = n->custom;
	double freq = 0, q = 1;
	switch ((int) IN(2)) {
	case DISC_SALLEN_KEY_LOW_PASS:
		freq = 1.0 / (2.0 * PI * sqrt(info->c1 * info->c2 * info->r1 * info->r2));
		q = sqrt(info->c1 * info->c2 * info->r1 * info->r2) / (info->c2 * (info->r1 + info->r2));
		break;
	}
	filter2Set(&c->fc, freq, 1.0 / q, DISC_FILTER_LOWPASS);
	SET(0, 0);
}

const struct ArcNodeKind arcNode_dst_filter1 = {.step = dstFilter1Step, .reset = dstFilter1Reset, .outputs = 1, .state = sizeof(struct DstFilter1)};
const struct ArcNodeKind arcNode_dst_filter2 = {.step = dstFilter2Step, .reset = dstFilter2Reset, .outputs = 1, .state = sizeof(struct DstFilter2)};
const struct ArcNodeKind arcNode_dst_sallen_key = {.step = dstSallenKeyStep, .reset = dstSallenKeyReset, .outputs = 1, .state = sizeof(struct DstSallenKey)};
const struct ArcNodeKind arcNode_dst_crfilter = {.step = dstCrfilterStep, .reset = dstCrfilterReset, .outputs = 1, .state = sizeof(struct DstCrfilter), .set = sizeof(struct DstCrfilterSet)};
const struct ArcNodeKind arcNode_dst_op_amp_filt = {.step = dstOpAmpFiltStep, .reset = dstOpAmpFiltReset, .outputs = 1, .state = sizeof(struct DstOpAmpFilt), .set = sizeof(struct DstOpAmpFiltSet)};
const struct ArcNodeKind arcNode_dst_rc_circuit_1 = {.step = dstRcCircuit1Step, .reset = dstRcCircuit1Reset, .outputs = 1, .state = sizeof(struct DstRcCircuit1), .set = sizeof(struct DstRcCircuit1Set)};
const struct ArcNodeKind arcNode_dst_rcdisc = {.step = dstRcdiscStep, .reset = dstRcdiscReset, .outputs = 1, .state = sizeof(struct DstRcdisc), .set = sizeof(struct DstRcdiscSet)};
const struct ArcNodeKind arcNode_dst_rcdisc2 = {.step = dstRcdisc2Step, .reset = dstRcdisc2Reset, .outputs = 1, .state = sizeof(struct DstRcdisc2), .set = sizeof(struct DstRcdisc2Set)};
const struct ArcNodeKind arcNode_dst_rcdisc3 = {.step = dstRcdisc3Step, .reset = dstRcdisc3Reset, .outputs = 1, .state = sizeof(struct DstRcdisc3), .set = sizeof(struct DstRcdisc3Set)};
const struct ArcNodeKind arcNode_dst_rcdisc4 = {.step = dstRcdisc4Step, .reset = dstRcdisc4Reset, .outputs = 1, .state = sizeof(struct DstRcdisc4), .set = sizeof(struct DstRcdisc4Set)};
const struct ArcNodeKind arcNode_dst_rcdisc5 = {.step = dstRcdisc5Step, .reset = dstRcdisc5Reset, .outputs = 1, .state = sizeof(struct DstRcdisc5), .set = sizeof(struct DstRcdisc5Set)};
const struct ArcNodeKind arcNode_dst_rcintegrate = {.step = dstRcintegrateStep, .reset = dstRcintegrateReset, .outputs = 1, .state = sizeof(struct DstRcintegrate), .set = sizeof(struct DstRcintegrateSet)};
const struct ArcNodeKind arcNode_dst_rcdisc_mod = {.step = dstRcdiscModStep, .reset = dstRcdiscModReset, .outputs = 1, .state = sizeof(struct DstRcdiscMod), .set = sizeof(struct DstRcdiscModSet)};
const struct ArcNodeKind arcNode_dst_rcfilter = {.step = dstRcfilterStep, .reset = dstRcfilterReset, .outputs = 1, .state = sizeof(struct DstRcfilter), .set = sizeof(struct DstRcfilterSet)};
const struct ArcNodeKind arcNode_dst_rcfilter_sw = {.step = dstRcfilterSwStep, .reset = dstRcfilterSwReset, .outputs = 1, .state = sizeof(struct DstRcfilterSw), .set = sizeof(struct DstRcfilterSwSet)};
