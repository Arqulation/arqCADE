/* Copyright (c) K.Wilkins, Couriersud, Derrick Renaud, Frank Palazzolo
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause */

// Nodes that are timer chips: the 555, the 566 and the 74LS624. From MAME's discrete sound
// library (src/devices/sound/disc_*.hxx), with its names; what each input is stands at the node's macro in discrete.h.

#include "node.h"

#define DEFAULT_555_BLEED_R RES_M(10)
#define DSD_555_ASTBL_RC_MASK 0x0e
#define DSD_555_MSTBL_RC_MASK 0x0c
#define DSD_555_CC_RC_MASK 0x78
#define LS624_R_EXT 600.0  // as specified in data sheet
#define LS624_OUT_HIGH 4.5  // measured
#define LS624_IN_R RES_K(90)  // measured & 70K + 20k per data sheet
struct Dsd555Astbl {
	double capVoltage, expBleed, expCharge, expDischarge, tRcBleed, tRcCharge, tRcDischarge, lastR1, lastR2,
		lastC;
	int flipFlop;
};
struct Dsd555AstblSet {
	double acShift, threshold, trigger, vOutHigh, vCharge;
	int useCtrlv, outputType, outputIsAc, hasRcNodes;
};

static void dsd555AstblStep(struct ArcNode* n) {
	struct Dsd555Astbl* const c = n->state;
	const struct Dsd555AstblSet* const k = n->set;
	const discrete_555_desc* const info = n->custom;
	int countF = 0;
	int countR = 0;
	double dt;  // change in time
	double xTime = 0;  // time since change happened
	double vCap = c->capVoltage;  // Current voltage on capacitor, before dt
	double vCapNext = 0;  // Voltage on capacitor, after dt
	double vCharge, exponent = 0;
	uint8_t flipFlop = c->flipFlop != 0;
	uint8_t updateExponent = 0;
	double vOut = 0.0;
	// put commonly used stuff in local variables for speed
	double threshold = k->threshold;
	double trigger = k->trigger;
	if (!IN(0)) {
		// We are in RESET
		SET(0, 0);
		c->flipFlop = 1;
		c->capVoltage = 0;
		return;
	}
	// Check: if the Control Voltage node is connected.
	if (k->useCtrlv) {
		// If CV is less then .25V, the circuit will oscillate way out of range. So we will just ignore it when it happens.
		if (IN(4) < .25) {
			return;
		}
		// If it is a node then calculate thresholds based on Control Voltage
		threshold = IN(4);
		trigger = IN(4) / 2.0;
		// Since the thresholds may have changed we need to update the FF
		if (vCap >= threshold) {
			flipFlop = 0;
			countF++;
		} else if (vCap <= trigger) {
			flipFlop = 1;
			countR++;
		}
	}
	// get the v_charge and update each step if it is a node
	if (n->extra[0] != NULL) {
		vCharge = *n->extra[0];
		if (info->options & DISC_555_ASTABLE_HAS_FAST_CHARGE_DIODE) {
			vCharge -= 0.5;
		}
	} else {
		vCharge = k->vCharge;
	}
	// Calculate future capacitor voltage. ref@ http://www.physics.rutgers.edu/ugrad/205/capacitance.html The formulas from
	// the ref pages have been modified to reflect that we are stepping the change. dt = time of sample (1/sample frequency)
	// VC = Voltage across capacitor VC' = Future voltage across capacitor Vc = Voltage change Vr = is the voltage across the
	// resistor. For charging it is Vcc - VC. Discharging it is VC - 0. R = R1+R2 (for charging) R = R2 for discharging. Vc =
	// Vr*(1-exp(-dt/(R*C))) VC' = VC + Vc (for charging) VC' = VC - Vc for discharging. We will also need to calculate the
	// amount of time we overshoot the thresholds dt = amount of time we overshot Vc = voltage change overshoot dt =
	// R*C(log(1/(1-(Vc/Vr))))
	dt = sampleTime;
	// Sometimes a switching network is used to setup the capacitance. These may select no capacitor, causing oscillation to
	// stop.
	if (IN(3) == 0) {
		flipFlop = 1;
		// The voltage goes high because the cap circuit is open.
		vCapNext = vCharge;
		vCap = vCharge;
		c->capVoltage = 0;
	} else {
		// Update charge contstants and exponents if nodes changed
		if (k->hasRcNodes && (IN(1) != c->lastR1 || IN(3) != c->lastC || IN(2) != c->lastR2)) {
			c->tRcBleed = (DEFAULT_555_BLEED_R * IN(3));
			c->tRcCharge = ((IN(1) + ((info->options & DISC_555_ASTABLE_HAS_FAST_CHARGE_DIODE) ? 0 : IN(2))) * IN(3));
			c->tRcDischarge = (IN(2) * IN(3));
			c->expBleed = rcCharge(c->tRcBleed);
			c->expCharge = rcCharge(c->tRcCharge);
			c->expDischarge = rcCharge(c->tRcDischarge);
			c->lastR1 = IN(1);
			c->lastR2 = IN(2);
			c->lastC = IN(3);
		}
		// Keep looping until all toggling in time sample is used up.
		int turns = 0;
		do {
			if (flipFlop) {
				if (IN(1) == 0) {
					// Oscillation disabled because there is no longer any charge resistor.
					// Bleed the cap due to circuit losses.
					if (updateExponent) {
						exponent = rcChargeIn(c->tRcBleed, dt);
					} else {
						exponent = c->expBleed;
					}
					vCapNext = vCap - (vCap * exponent);
					dt = 0;
				} else {
					// Charging
					if (updateExponent) {
						exponent = rcChargeIn(c->tRcCharge, dt);
					} else {
						exponent = c->expCharge;
					}
					vCapNext = vCap + ((vCharge - vCap) * exponent);
					dt = 0;
					// has it charged past upper limit?
					if (vCapNext >= threshold) {
						// calculate the overshoot time
						dt = c->tRcCharge * arcLog(1.0 / (1.0 - ((vCapNext - threshold) / (vCharge - vCap))));
						xTime = dt;
						vCapNext = threshold;
						flipFlop = 0;
						countF++;
						updateExponent = 1;
					}
				}
			} else {
				// Discharging
				if (IN(2) != 0) {
					if (updateExponent) {
						exponent = rcChargeIn(c->tRcDischarge, dt);
					} else {
						exponent = c->expDischarge;
					}
					vCapNext = vCap - (vCap * exponent);
					dt = 0;
				} else {
					// no discharge resistor so we immediately discharge
					vCapNext = trigger;
				}
				// has it discharged past lower limit?
				if (vCapNext <= trigger) {
					// calculate the overshoot time
					if (vCapNext < trigger) {
						dt = c->tRcDischarge * arcLog(1.0 / (1.0 - ((trigger - vCapNext) / vCap)));
					}
					xTime = dt;
					vCapNext = trigger;
					flipFlop = 1;
					countR++;
					updateExponent = 1;
				}
			}
			vCap = vCapNext;
		} while (dt && ++turns < TURNS);
		c->capVoltage = vCap;
	}
	// Convert last switch time to a ratio
	xTime = xTime / sampleTime;
	switch (k->outputType) {
	case DISC_555_OUT_SQW:
		if (countF + countR >= 2) {
			// force at least 1 toggle
			vOut = c->flipFlop ? 0 : k->vOutHigh;
		} else {
			vOut = flipFlop * k->vOutHigh;
		}
		vOut += k->acShift;
		break;
	case DISC_555_OUT_CAP:
		vOut = vCap;
		// Fake it to AC if needed
		if (k->outputIsAc) {
			vOut -= threshold * 3.0 /4.0;
		}
		break;
	case DISC_555_OUT_ENERGY:
		if (xTime == 0) {
			xTime = 1.0;
		}
		vOut = k->vOutHigh * (flipFlop ? xTime : (1.0 - xTime));
		vOut += k->acShift;
		break;
	case DISC_555_OUT_LOGIC_X:
		vOut = flipFlop + xTime;
		break;
	case DISC_555_OUT_COUNT_F_X:
		vOut = countF ? countF + xTime : countF;
		break;
	case DISC_555_OUT_COUNT_R_X:
		vOut = countR ? countR + xTime : countR;
		break;
	case DISC_555_OUT_COUNT_F:
		vOut = countF;
		break;
	case DISC_555_OUT_COUNT_R:
		vOut = countR;
		break;
	}
	SET(0, vOut);
	c->flipFlop = flipFlop;
}

static void dsd555AstblReset(struct ArcNode* n) {
	struct Dsd555Astbl* const c = n->state;
	struct Dsd555AstblSet* const k = n->set;
	const discrete_555_desc* const info = n->custom;
	k->useCtrlv = (n->nodes >> 4) & 1;
	k->outputType = info->options & DISC_555_OUT_MASK;
	// Use the defaults or supplied values.
	k->vOutHigh = (info->vOutHigh == DEFAULT_555_HIGH) ? info->vPos - 1.2 : info->vOutHigh;
	// setup v_charge or node
	n->extra[0] = arcNodeOutput(info->vCharge);
	if (n->extra[0] == NULL) {
		k->vCharge = (info->vCharge == DEFAULT_555_CHARGE) ? info->vPos : info->vCharge;
		if (info->options & DISC_555_ASTABLE_HAS_FAST_CHARGE_DIODE) {
			k->vCharge -= 0.5;
		}
	}
	if ((IN(4) != -1) && !k->useCtrlv) {
		// Setup based on supplied Control Voltage static value
		k->threshold = IN(4);
		k->trigger = IN(4) / 2.0;
	} else {
		// Setup based on v_pos power source
		k->threshold = info->vPos * 2.0 / 3.0;
		k->trigger = info->vPos / 3.0;
	}
	// optimization if none of the values are nodes
	k->hasRcNodes = 0;
	if (n->nodes & DSD_555_ASTBL_RC_MASK) {
		k->hasRcNodes = 1;
	} else {
		c->tRcBleed = (DEFAULT_555_BLEED_R * IN(3));
		c->expBleed = rcCharge(c->tRcBleed);
		c->tRcCharge = ((IN(1) + ((info->options & DISC_555_ASTABLE_HAS_FAST_CHARGE_DIODE) ? 0 : IN(2))) * IN(3));
		c->expCharge = rcCharge(c->tRcCharge);
		c->tRcDischarge = (IN(2) * IN(3));
		c->expDischarge = rcCharge(c->tRcDischarge);
	}
	k->outputIsAc = info->options & DISC_555_OUT_AC;
	// Calculate DC shift needed to make squarewave waveform AC
	k->acShift = k->outputIsAc ? -k->vOutHigh / 2.0 : 0;
	c->flipFlop = 1;
	c->capVoltage = 0;
	// Step to set the output
	dsd555AstblStep(n);
}

struct Dsd555Mstbl {
	double capVoltage;
	int flipFlop;
};
struct Dsd555MstblSet {
	double acShift, expCharge, threshold, trigger, vOutHigh, vCharge;
	int trigIsLogic, trigDischargesCap, outputType, hasRcNodes;
};

static void dsd555MstblStep(struct ArcNode* n) {
	struct Dsd555Mstbl* const c = n->state;
	const struct Dsd555MstblSet* const k = n->set;
	const discrete_555_desc* const info = n->custom;
	double vCap;  // Current voltage on capacitor, before dt
	double xTime = 0;  // time since change happened
	double dt, exponent;
	double out = 0;
	int trigger = 0;
	int triggerType;
	int updateExponent = k->hasRcNodes;
	int flipFlop;
	if ((!IN(0))) {
		// We are in RESET
		SET(0, 0);
		c->flipFlop = 0;
		c->capVoltage = 0;
		return;
	}
	dt = sampleTime;
	flipFlop = c->flipFlop != 0;
	triggerType = info->options;
	vCap = c->capVoltage;
	switch (triggerType & DSD_555_TRIGGER_TYPE_MASK) {
	case DISC_555_TRIGGER_IS_LOGIC:
		trigger = ((int) IN(1)) ? 0 : 1;
		if (trigger) {
			xTime = 1.0 - IN(1);
		}
		break;
	case DISC_555_TRIGGER_IS_VOLTAGE:
		trigger = (int) (IN(1) < k->trigger);
		break;
	case DISC_555_TRIGGER_IS_COUNT:
		trigger = (int) IN(1);
		if (trigger) {
			xTime = IN(1) - trigger;
		}
		break;
	}
	if (trigger && !flipFlop && xTime != 0) {
		// adjust sample to after trigger
		updateExponent = 1;
		dt *= xTime;
	}
	xTime = 0;
	if (k->trigDischargesCap && trigger) {
		c->capVoltage = 0;
		vCap = 0;
	}
	// Wait for trigger
	if (!flipFlop && trigger) {
		flipFlop = 1;
		c->flipFlop = 1;
	}
	if (flipFlop) {
		// Sometimes a switching network is used to setup the capacitance. These may select 'no' capacitor, causing
		// oscillation to stop.
		if (IN(3) == 0) {
			// The trigger voltage goes high because the cap circuit is open. and the cap discharges
			vCap = info->vPos;  // needed for cap output type
			c->capVoltage = 0;
			if (!trigger) {
				flipFlop = 0;
				c->flipFlop = 0;
			}
		} else {
			// Charging
			double vDiff = k->vCharge - vCap;
			if (updateExponent) {
				exponent = rcChargeIn(IN(2) * IN(3), dt);
			} else {
				exponent = k->expCharge;
			}
			vCap += vDiff * exponent;
			// Has it charged past upper limit?
			// If trigger is still enabled, then we keep charging, regardless of threshold.
			if ((vCap >= k->threshold) && !trigger) {
				dt = IN(2) * IN(3) * arcLog(1.0 / (1.0 - ((vCap - k->threshold) / vDiff)));
				xTime = 1.0 - dt / sampleTime;
				vCap = 0;
				flipFlop = 0;
				c->flipFlop = 0;
			}
			c->capVoltage = vCap;
		}
	}
	switch (k->outputType) {
	case DISC_555_OUT_SQW:
		out = flipFlop * k->vOutHigh - k->acShift;
		break;
	case DISC_555_OUT_CAP:
		if (xTime > 0) {
			out = vCap * xTime;
		} else {
			out = vCap;
		}
		out -= k->acShift;
		break;
	case DISC_555_OUT_ENERGY:
		if (xTime > 0) {
			out = k->vOutHigh * xTime;
		} else if (flipFlop) {
			out = k->vOutHigh;
		} else {
			out = 0;
		}
		out -= k->acShift;
		break;
	}
	SET(0, out);
}

static void dsd555MstblReset(struct ArcNode* n) {
	struct Dsd555Mstbl* const c = n->state;
	struct Dsd555MstblSet* const k = n->set;
	const discrete_555_desc* const info = n->custom;
	k->outputType = info->options & DISC_555_OUT_MASK;
	if ((k->outputType == DISC_555_OUT_COUNT_F) || (k->outputType == DISC_555_OUT_COUNT_R)) {
		k->outputType = DISC_555_OUT_SQW;
	}
	// Use the defaults or supplied values.
	k->vOutHigh = (info->vOutHigh == DEFAULT_555_HIGH) ? info->vPos - 1.2 : info->vOutHigh;
	k->vCharge = (info->vCharge == DEFAULT_555_CHARGE) ? info->vPos : info->vCharge;
	// Setup based on v_pos power source
	k->threshold = info->vPos * 2.0 / 3.0;
	k->trigger = info->vPos / 3.0;
	// Calculate DC shift needed to make waveform AC
	if (info->options & DISC_555_OUT_AC) {
		if (k->outputType == DISC_555_OUT_CAP) {
			k->acShift = k->threshold * 3.0 /4.0;
		} else {
			k->acShift = k->vOutHigh / 2.0;
		}
	} else {
		k->acShift = 0;
	}
	k->trigIsLogic = (info->options & DISC_555_TRIGGER_IS_VOLTAGE) ? 0: 1;
	k->trigDischargesCap = (info->options & DISC_555_TRIGGER_DISCHARGES_CAP) ? 1: 0;
	c->flipFlop = 0;
	c->capVoltage = 0;
	// optimization if none of the values are nodes
	k->hasRcNodes = 0;
	if (n->nodes & DSD_555_MSTBL_RC_MASK) {
		k->hasRcNodes = 1;
	} else {
		k->expCharge = rcCharge(IN(2) * IN(3));
	}
	SET(0, 0);
}

struct Dsd555Cc {
	double capVoltage;
	int flipFlop;
};
struct Dsd555CcSet {
	double acShift, threshold, trigger, vOutHigh, vCcSource, expBleed, expCharge, expDischarge, expDischarge01,
		expDischargeNoI, tRcCharge, tRcDischarge, tRcDischarge01, tRcDischargeNoI;
	unsigned int type;
	int outputType, outputIsAc, hasRcNodes;
};

static void dsd555CcStep(struct ArcNode* n) {
	struct Dsd555Cc* const c = n->state;
	const struct Dsd555CcSet* const k = n->set;
	const discrete_555_cc_desc* const info = n->custom;
	int countF = 0;
	int countR = 0;
	double i;  // Charging current created by vIn
	double rCharge = 0;  // Equivalent charging resistor
	double rDischarge = 0;  // Equivalent discharging resistor
	double vi = 0;  // Equivalent voltage from current source
	double vBias = 0;  // Equivalent voltage from bias voltage
	double v = 0;  // Equivalent voltage total from current source and bias circuit if used
	double dt;  // change in time
	double xTime = 0;  // time since change happened
	double tRc;  // RC time constant
	double vCap;  // Current voltage on capacitor, before dt
	double vCapNext = 0;  // Voltage on capacitor, after dt
	double vVchargeLimit;  // vIn and the junction voltage limit the max charging voltage from i
	double rTemp;  // play thing
	double exponent;
	uint8_t updateExponent, updateTRc;
	uint8_t flipFlop = c->flipFlop != 0;
	double vOut = 0;
	if ((!IN(0))) {
		// We are in RESET
		SET(0, 0);
		c->flipFlop = 1;
		c->capVoltage = 0;
		return;
	}
	dt = sampleTime;  // Change in time
	vCap = c->capVoltage;  // Set to voltage before change
	vVchargeLimit = IN(1) + info->vCcJunction;  // the max v_cap can be and still be charged by i
	// Calculate charging current
	i = (k->vCcSource - vVchargeLimit) / IN(2);
	if (i < 0) {
		i = 0;
	}
	if (info->options & DISCRETE_555_CC_TO_CAP) {
		vi = i * IN(6);
	} else {
		switch (k->type) {  // see dsd_555_cc_reset for descriptions
		case 1:
			rDischarge = IN(6);
			// fallthrough
		case 0:
			break;
		case 3:
			rDischarge = RES_2_PARALLEL(IN(6), IN(5));
			// fallthrough
		case 2:
			rCharge = IN(5);
			vi = i * rCharge;
			break;
		case 4:
			rCharge = IN(4);
			vi = i * rCharge;
			vBias = info->vPos;
			break;
		case 5:
			rCharge = IN(4) + IN(6);
			vi = i * IN(4);
			vBias = info->vPos;
			rDischarge = IN(6);
			break;
		case 6:
			rCharge = RES_2_PARALLEL(IN(4), IN(5));
			vi = i * rCharge;
			vBias = info->vPos * RES_VOLTAGE_DIVIDER(IN(5), IN(4));
			break;
		case 7:
			rTemp = IN(4) + IN(6);
			rCharge = RES_2_PARALLEL(rTemp, IN(5));
			rTemp += IN(5);
			rTemp = IN(5) / rTemp;  // now has voltage divider ratio, not resistance
			vi = i * IN(4) * rTemp;
			vBias = info->vPos * rTemp;
			rDischarge = RES_2_PARALLEL(IN(5), IN(6));
			break;
		}
	}
	// Keep looping until all toggling in time sample is used up.
	updateTRc = k->hasRcNodes;
	updateExponent = updateTRc;
	int turns = 0;
	do {
		if (k->type <= 1) {
			// Standard constant current charge
			if (flipFlop) {
				if (i == 0) {
					// No charging current, so we have to discharge the cap due to cap and circuit losses.
					if (updateExponent) {
						tRc = (DEFAULT_555_BLEED_R * IN(3));
						exponent = rcChargeIn(tRc, dt);
					} else {
						exponent = k->expBleed;
					}
					vCapNext = vCap - (vCap * exponent);
					dt = 0;
				} else {
					// Charging
					// iC=C*dv/dt works out to dv=iC*dt/C
					vCapNext = vCap + (i * dt / IN(3));
					// Yes, if the cap voltage has reached the max voltage it can, and the 555 threshold has not been reached,
					// then oscillation stops. This is the way the actual electronics works. This is why you never play with
					// the pots after being factory adjusted to work in the proper range.
					if (vCapNext > vVchargeLimit) {
						vCapNext = vVchargeLimit;
					}
					dt = 0;
					// has it charged past upper limit?
					if (vCapNext >= k->threshold) {
						// calculate the overshoot time
						dt = IN(3) * (vCapNext - k->threshold) / i;
						xTime = dt;
						vCapNext = k->threshold;
						flipFlop = 0;
						countF++;
						updateExponent = 1;
					}
				}
			} else if (IN(6) != 0) {
				// Discharging
				if (updateTRc) {
					tRc = (IN(6) * IN(3));
				} else {
					tRc = k->tRcDischarge01;
				}
				if (updateExponent) {
					exponent = rcChargeIn(tRc, dt);
				} else {
					exponent = k->expDischarge01;
				}
				if (info->options & DISCRETE_555_CC_TO_CAP) {
					// A special case, for one vector game of 1979
					// Charging in discharge mode
					// If the cap voltage is past the current source charging limit then only the bias voltage will charge the
					// cap.
					v = (vCap < vVchargeLimit) ? vi : vVchargeLimit;
					vCapNext = vCap + ((v - vCap) * exponent);
				} else {
					vCapNext = vCap - (vCap * exponent);
				}
				dt = 0;
				// has it discharged past lower limit?
				if (vCapNext <= k->trigger) {
					dt = tRc * arcLog(1.0 / (1.0 - ((k->trigger - vCapNext) / vCap)));
					xTime = dt;
					vCapNext = k->trigger;
					flipFlop = 1;
					countR++;
					updateExponent = 1;
				}
			} else {  // Immediate discharge. No change in dt.
				xTime = dt;
				vCapNext = k->trigger;
				flipFlop = 1;
				countR++;
			}
		} else {
			// The constant current gets changed to a voltage due to a load resistor.
			if (flipFlop) {
				if ((i == 0) && (IN(4) == 0)) {
					// No charging current, so we have to discharge the cap due to rGnd.
					if (updateTRc) {
						tRc = (IN(5) * IN(3));
					} else {
						tRc = k->tRcDischargeNoI;
					}
					if (updateExponent) {
						exponent = rcChargeIn(tRc, dt);
					} else {
						exponent = k->expDischargeNoI;
					}
					vCapNext = vCap - (vCap * exponent);
					dt = 0;
				} else {
					// Charging
					// If the cap voltage is past the current source charging limit then only the bias voltage will charge the
					// cap.
					v = vBias;
					if (vCap < vVchargeLimit) {
						v += vi;
					} else if (k->type <= 3) {
						v = vVchargeLimit;
					}
					if (updateTRc) {
						tRc = (rCharge * IN(3));
					} else {
						tRc = k->tRcCharge;
					}
					if (updateExponent) {
						exponent = rcChargeIn(tRc, dt);
					} else {
						exponent = k->expCharge;
					}
					vCapNext = vCap + ((v - vCap) * exponent);
					dt = 0;
					// has it charged past upper limit?
					if (vCapNext >= k->threshold) {
						// calculate the overshoot time
						dt = tRc * arcLog(1.0 / (1.0 - ((vCapNext - k->threshold) / (v - vCap))));
						xTime = dt;
						vCapNext = k->threshold;
						flipFlop = 0;
						countF++;
						updateExponent = 1;
					}
				}
			} else {  // Discharging
				if (rDischarge) {
					if (updateTRc) {
						tRc = (rDischarge * IN(3));
					} else {
						tRc = k->tRcDischarge;
					}
					if (updateExponent) {
						exponent = rcChargeIn(tRc, dt);
					} else {
						exponent = k->expDischarge;
					}
					vCapNext = vCap - (vCap * exponent);
					dt = 0;
					// has it discharged past lower limit?
					if (vCapNext <= k->trigger) {
						// calculate the overshoot time
						dt = tRc * arcLog(1.0 / (1.0 - ((k->trigger - vCapNext) / vCap)));
						xTime = dt;
						vCapNext = k->trigger;
						flipFlop = 1;
						countR++;
						updateExponent = 1;
					}
				} else {  // Immediate discharge. No change in dt.
					xTime = dt;
					vCapNext = k->trigger;
					flipFlop = 1;
					countR++;
				}
			}
		}
		vCap = vCapNext;
	} while (dt && ++turns < TURNS);
	c->capVoltage = vCap;
	// Convert last switch time to a ratio
	xTime = xTime / sampleTime;
	switch (k->outputType) {
	case DISC_555_OUT_SQW:
		if (countF + countR >= 2) {
			// force at least 1 toggle
			vOut = c->flipFlop ? 0 : k->vOutHigh;
		} else {
			vOut = flipFlop * k->vOutHigh;
		}
		// Fake it to AC if needed
		vOut += k->acShift;
		break;
	case DISC_555_OUT_CAP:
		vOut = vCap + k->acShift;
		break;
	case DISC_555_OUT_ENERGY:
		if (xTime == 0) {
			xTime = 1.0;
		}
		vOut = k->vOutHigh * (flipFlop ? xTime : (1.0 - xTime));
		vOut += k->acShift;
		break;
	case DISC_555_OUT_LOGIC_X:
		vOut = flipFlop + xTime;
		break;
	case DISC_555_OUT_COUNT_F_X:
		vOut = countF ? countF + xTime : countF;
		break;
	case DISC_555_OUT_COUNT_R_X:
		vOut = countR ? countR + xTime : countR;
		break;
	case DISC_555_OUT_COUNT_F:
		vOut = countF;
		break;
	case DISC_555_OUT_COUNT_R:
		vOut = countR;
		break;
	}
	SET(0, vOut);
	c->flipFlop = flipFlop;
}

static void dsd555CcReset(struct ArcNode* n) {
	struct Dsd555Cc* const c = n->state;
	struct Dsd555CcSet* const k = n->set;
	const discrete_555_cc_desc* const info = n->custom;
	double rTemp, rDischarge = 0, rCharge = 0;
	c->flipFlop = 1;
	c->capVoltage = 0;
	k->outputType = info->options & DISC_555_OUT_MASK;
	// Use the defaults or supplied values.
	k->vOutHigh = (info->vOutHigh == DEFAULT_555_HIGH) ? info->vPos - 1.2 : info->vOutHigh;
	k->vCcSource = (info->vCcSource == DEFAULT_555_CC_SOURCE) ? info->vPos : info->vCcSource;
	// Setup based on v_pos power source
	k->threshold = info->vPos * 2.0 / 3.0;
	k->trigger = info->vPos / 3.0;
	k->outputIsAc = info->options & DISC_555_OUT_AC;
	// Calculate DC shift needed to make squarewave waveform AC
	k->acShift = k->outputIsAc ? -k->vOutHigh / 2.0 : 0;
	// There are 8 different types of basic oscillators depending on the resistors used. We will determine the type of circuit
	// at reset, because the ciruit type is constant. See Below.
	k->type = (IN(6) > 0) | ((IN(5) > 0) << 1) | ((IN(4) > 0) << 2);
	// optimization if none of the values are nodes
	k->hasRcNodes = 0;
	if (n->nodes & DSD_555_CC_RC_MASK) {
		k->hasRcNodes = 1;
	} else {
		switch (k->type) {  // see dsd_555_cc_reset for descriptions
		case 1:
			rDischarge = IN(6);
			// fallthrough
		case 0:
			break;
		case 3:
			rDischarge = RES_2_PARALLEL(IN(6), IN(5));
			// fallthrough
		case 2:
			rCharge = IN(5);
			break;
		case 4:
			rCharge = IN(4);
			break;
		case 5:
			rCharge = IN(4) + IN(6);
			rDischarge = IN(6);
			break;
		case 6:
			rCharge = RES_2_PARALLEL(IN(4), IN(5));
			break;
		case 7:
			rTemp = IN(4) + IN(6);
			rCharge = RES_2_PARALLEL(rTemp, IN(5));
			rDischarge = RES_2_PARALLEL(IN(5), IN(6));
			break;
		}
		k->expBleed = rcCharge((DEFAULT_555_BLEED_R * IN(3)));
		k->tRcDischarge01 = (IN(6) * IN(3));
		k->expDischarge01 = rcCharge(k->tRcDischarge01);
		k->tRcDischargeNoI = (IN(5) * IN(3));
		k->expDischargeNoI = rcCharge(k->tRcDischargeNoI);
		k->tRcCharge = (rCharge * IN(3));
		k->expCharge = rcCharge(k->tRcCharge);
		k->tRcDischarge = (rDischarge * IN(3));
		k->expDischarge = rcCharge(k->tRcDischarge);
	}
	// Step to set the output
	dsd555CcStep(n);
}

struct Dsd555Vco1 {
	double threshold, trigger, capVoltage;
	int flipFlop;
};
struct Dsd555Vco1Set {
	double acShift, vOutHigh, iCharge, iDischarge;
	int ctrlvIsNode, outputType, outputIsAc;
};

static void dsd555Vco1Step(struct ArcNode* n) {
	struct Dsd555Vco1* const c = n->state;
	const struct Dsd555Vco1Set* const k = n->set;
	const discrete_555_vco1_desc* const info = n->custom;
	int countF = 0;
	int countR = 0;
	double dt;  // change in time
	double xTime = 0;  // time since change happened
	double vCap;  // Current voltage on capacitor, before dt
	double vCapNext = 0;  // Voltage on capacitor, after dt
	double vOut = 0;
	dt = sampleTime;  // Change in time
	vCap = c->capVoltage;
	// Check: if the Control Voltage node is connected.
	if (k->ctrlvIsNode && IN(0)) {  // reset active low
		// If CV is less then .25V, the circuit will oscillate way out of range. So we will just ignore it when it happens.
		if (IN(2) < .25) {
			return;
		}
		// If it is a node then calculate thresholds based on Control Voltage
		c->threshold = IN(2);
		c->trigger = IN(2) / 2.0;
		// Since the thresholds may have changed we need to update the FF
		if (vCap >= c->threshold) {
			xTime = dt;
			c->flipFlop = 0;
			countF++;
		} else if (vCap <= c->trigger) {
			xTime = dt;
			c->flipFlop = 1;
			countR++;
		}
	}
	// Keep looping until all toggling in time sample is used up.
	int turns = 0;
	do {
		if (c->flipFlop) {
			// if we are in reset then toggle f/f and discharge
			if (!IN(0)) {  // reset active low
				c->flipFlop = 0;
				countF++;
			} else {
				// Charging
				// iC=C*dv/dt works out to dv=iC*dt/C
				vCapNext = vCap + (k->iCharge * dt / info->c);
				dt = 0;
				// has it charged past upper limit?
				if (vCapNext >= c->threshold) {
					// calculate the overshoot time
					dt = info->c * (vCapNext - c->threshold) / k->iCharge;
					vCap = c->threshold;
					xTime = dt;
					c->flipFlop = 0;
					countF++;
				}
			}
		} else {
			// Discharging
			// iC=C*dv/dt works out to dv=iC*dt/C
			vCapNext = vCap - (k->iDischarge * dt / info->c);
			// if we are in reset, then the cap can discharge to 0
			if (!IN(0)) {  // reset active low
				if (vCapNext < 0) {
					vCapNext = 0;
				}
				dt = 0;
			} else {
				// if we are out of reset and the cap voltage is less then the lower threshold, toggle f/f and start charging
				if (vCap <= c->trigger) {
					if (c->flipFlop == 0) {
						// don't need to track x_time here
						c->flipFlop = 1;
						countR++;
					}
				} else {
					dt = 0;
					// has it discharged past lower limit?
					if (vCapNext <= c->trigger) {
						// calculate the overshoot time
						dt = info->c * (vCapNext - c->trigger) / k->iDischarge;
						vCap = c->trigger;
						xTime = dt;
						c->flipFlop = 1;
						countR++;
					}
				}
			}
		}
	} while (dt && ++turns < TURNS);
	c->capVoltage = vCapNext;
	// Convert last switch time to a ratio. No x_time in reset.
	xTime = xTime / sampleTime;
	if (!IN(0)) {
		xTime = 0;
	}
	switch (k->outputType) {
	case DISC_555_OUT_SQW:
		vOut = c->flipFlop * k->vOutHigh + k->acShift;
		break;
	case DISC_555_OUT_CAP:
		vOut = vCapNext;
		// Fake it to AC if needed
		if (k->outputIsAc) {
			vOut -= c->threshold * 3.0 /4.0;
		}
		break;
	case DISC_555_OUT_ENERGY:
		if (xTime == 0) {
			xTime = 1.0;
		}
		vOut = k->vOutHigh * (c->flipFlop ? xTime : (1.0 - xTime));
		vOut += k->acShift;
		break;
	case DISC_555_OUT_LOGIC_X:
		vOut = c->flipFlop + xTime;
		break;
	case DISC_555_OUT_COUNT_F_X:
		vOut = countF ? countF + xTime : countF;
		break;
	case DISC_555_OUT_COUNT_R_X:
		vOut = countR ? countR + xTime : countR;
		break;
	case DISC_555_OUT_COUNT_F:
		vOut = countF;
		break;
	case DISC_555_OUT_COUNT_R:
		vOut = countR;
		break;
	}
	SET(0, vOut);
}

static void dsd555Vco1Reset(struct ArcNode* n) {
	struct Dsd555Vco1* const c = n->state;
	struct Dsd555Vco1Set* const k = n->set;
	const discrete_555_vco1_desc* const info = n->custom;
	double vRatioR3, vRatioR41, rIn1;
	k->outputType = info->options & DISC_555_OUT_MASK;
	k->outputIsAc = info->options & DISC_555_OUT_AC;
	// Setup op-amp parameters
	// The voltage at op-amp +in is always a fixed ratio of the modulation voltage.
	vRatioR3 = info->r3 / (info->r2 + info->r3);  // +in voltage
	// The voltage at op-amp -in is 1 of 2 fixed ratios of the modulation voltage, based on the 555 Flip-Flop state.
	// If the FF is 0, then only R1 is connected allowing the full modulation volatge to pass.
	// v_ratio_r4_0 = 1
	// If the FF is 1, then R1 & R4 make a voltage divider similar to R2 & R3
	vRatioR41 = info->r4 / (info->r1 + info->r4);  // -in voltage
	// the input resistance to the op amp depends on the FF state
	// r_in_0 = info->r1 when FF = 0
	rIn1 = 1.0 / (1.0 / info->r1 + 1.0 / info->r4);  // input resistance when r4 switched in
	// Now that we know the voltages entering the op amp and the resistance for the FF states, we can predetermine the ratios
	// for the charge/discharge currents.
	k->iDischarge = (1 - vRatioR3) / info->r1;
	k->iCharge = (vRatioR3 - vRatioR41) / rIn1;
	// the cap starts off discharged
	c->capVoltage = 0;
	// Setup 555 parameters
	// There is no charge on the cap so the 555 goes high at init.
	c->flipFlop = 1;
	k->ctrlvIsNode = (n->nodes >> 2) & 1;
	k->vOutHigh = (info->vOutHigh == DEFAULT_555_HIGH) ? info->vPos - 1.2 : info->vOutHigh;
	// Calculate 555 thresholds. If the Control Voltage is a node, then the thresholds will be calculated each step. If the
	// Control Voltage is a fixed voltage, then the thresholds will be calculated from that. Otherwise we will use thresholds
	// based on v_pos.
	if (!k->ctrlvIsNode && (IN(2) != -1)) {
		// Setup based on supplied Control Voltage static value
		c->threshold = IN(2);
		c->trigger = IN(2) / 2.0;
	} else {
		// Setup based on v_pos power source
		c->threshold = info->vPos * 2.0 / 3.0;
		c->trigger = info->vPos / 3.0;
	}
	// Calculate DC shift needed to make squarewave waveform AC
	k->acShift = k->outputIsAc ? -k->vOutHigh / 2.0 : 0;
}

static const struct { double cHigh[8], cLow[8], sqrLow[8], oscStable[8], oscStop[8]; } ne566 = {  // by the supply, from 10 volts on
	{3.364, 4.259, 4.888, 5.384, 5.896, 6.416},
	{1.940, 2.276, 2.580, 2.880, 3.180, 3.488},
	{4.352, 4.080, 4.500, 4.960, 5.456, 5.940},
	{4.885, 5.772, 6.335, 6.912, 7.492, 7.945},
	{4.495, 5.343, 5.997, 6.507, 7.016, 7.518}
};

struct Dsd566 {
	double capVoltage;
	int flipFlop;
};
struct Dsd566Set {
	double vSqrLow, vSqrHigh, vSqrDiff, thresholdLow, thresholdHigh, acShift, vOscStable, vOscStop;
	int fakeAc, outType;
};

static void dsd566Step(struct ArcNode* n) {
	struct Dsd566* const c = n->state;
	const struct Dsd566Set* const k = n->set;
	double i = 0;  // Charging current created by vIn
	double iRise;  // non-linear rise charge current
	double dt;  // change in time
	double xTime = 0;
	double vCap;  // Current voltage on capacitor, before dt
	int countF = 0, countR = 0;
	double vOut = 0.0;
	dt = sampleTime;  // Change in time
	vCap = c->capVoltage;  // Set to voltage before change
	// Calculate charging current if it is in range
	if (IN(0) > k->vOscStop) {
		double vCharge = IN(5) - IN(0) - 0.1;
		if (vCharge > 0) {
			i = (vCharge * .95) / IN(1);
			if (IN(0) < k->vOscStable) {
				// no where near correct calculation of non linear range
				iRise = ((IN(5) - k->vOscStable - 0.1) * .95) / IN(1);
				iRise *= 1.0 - (k->vOscStable - IN(0)) / (k->vOscStable - k->vOscStop);
			} else {
				iRise = i;
			}
		} else {
			return;
		}
	} else {
		return;
	}
	// Keep looping until all toggling in this time sample is used up.
	int turns = 0;
	do {
		if (c->flipFlop) {
			// Discharging
			vCap -= i * dt / IN(2);
			dt = 0;
			// has it discharged past lower limit?
			if (vCap < k->thresholdLow) {
				// calculate the overshoot time
				dt = IN(2) * (k->thresholdLow - vCap) / i;
				vCap = k->thresholdLow;
				c->flipFlop = 0;
				countF++;
				xTime = dt;
			}
		} else {
			// Charging
			// iC=C*dv/dt works out to dv=iC*dt/C
			vCap += iRise * dt / IN(2);
			dt = 0;
			// Yes, if the cap voltage has reached the max voltage it can, and the 566 threshold has not been reached, then
			// oscillation stops. This is the way the actual electronics works. This is why you never play with the pots after
			// being factory adjusted to work in the proper range.
			if (vCap > IN(0)) {
				vCap = IN(0);
			}
			// has it charged past upper limit?
			if (vCap > k->thresholdHigh) {
				// calculate the overshoot time
				dt = IN(2) * (vCap - k->thresholdHigh) / i;
				vCap = k->thresholdHigh;
				c->flipFlop = 1;
				countR++;
				xTime = dt;
			}
		}
	} while (dt && ++turns < TURNS);
	c->capVoltage = vCap;
	// Convert last switch time to a ratio
	xTime /= sampleTime;
	switch (k->outType) {
	case DISC_566_OUT_SQUARE:
		vOut = c->flipFlop ? k->vSqrHigh : k->vSqrLow;
		if (k->fakeAc) {
			vOut += k->acShift;
		}
		break;
	case DISC_566_OUT_ENERGY:
		if (xTime == 0) {
			xTime = 1.0;
		}
		vOut = k->vSqrLow + k->vSqrDiff * (c->flipFlop ? xTime : (1.0 - xTime));
		if (k->fakeAc) {
			vOut += k->acShift;
		}
		break;
	case DISC_566_OUT_LOGIC:
		vOut = c->flipFlop;
		break;
	case DISC_566_OUT_TRIANGLE:
		vOut = vCap;
		if (k->fakeAc) {
			vOut += k->acShift;
		}
		break;
	case DISC_566_OUT_COUNT_F_X:
		vOut = countF ? countF + xTime : countF;
		break;
	case DISC_566_OUT_COUNT_R_X:
		vOut = countR ? countR + xTime : countR;
		break;
	case DISC_566_OUT_COUNT_F:
		vOut = countF;
		break;
	case DISC_566_OUT_COUNT_R:
		vOut = countR;
		break;
	}
	SET(0, vOut);
}

static void dsd566Reset(struct ArcNode* n) {
	struct Dsd566* const c = n->state;
	struct Dsd566Set* const k = n->set;
	int vInt;
	double vFloat;
	k->outType = (int) IN(6) & DISC_566_OUT_MASK;
	k->fakeAc = (int) IN(6) & DISC_566_OUT_AC;
	vFloat = IN(3) - IN(4);
	vInt = (int) vFloat;
	if (vFloat != vInt) {
		// fatal for now.
	}
	c->flipFlop = 0;
	c->capVoltage = 0;
	vInt = vInt < 10 ? 0 : vInt > 15 ? 5 : vInt - 10;
	k->thresholdHigh = ne566.cHigh[vInt] + IN(4);
	k->thresholdLow = ne566.cLow[vInt] + IN(4);
	k->vSqrHigh = IN(3) - 1;
	k->vSqrLow = ne566.sqrLow[vInt] + IN(4);
	k->vSqrDiff = k->vSqrHigh - k->vSqrLow;
	k->vOscStable = ne566.oscStable[vInt] + IN(4);
	k->vOscStop = ne566.oscStop[vInt] + IN(4);
	k->acShift = 0;
	if (k->fakeAc) {
		if (k->outType == DISC_566_OUT_TRIANGLE) {
			k->acShift = (k->thresholdHigh - k->thresholdLow) / 2 - k->thresholdHigh;
		} else {
			k->acShift = k->vSqrDiff / 2 - k->vSqrHigh;
		}
	}
	// Step the output
	dsd566Step(n);
}

struct DsdLs624 {
	double tUsed, vCapFreqIn;
	int flipFlop;
};
struct DsdLs624Set {
	double exponent, vFreqScale, vRngScale;
	int hasFreqInCap, outType;
};

static void dsdLs624Step(struct ArcNode* n) {
	struct DsdLs624* const c = n->state;
	const struct DsdLs624Set* const k = n->set;
	double xTime = 0;
	double freq, t1;
	double vFreq2, vFreq3, vFreq4;
	double tUsed = c->tUsed;
	double dt = sampleTime;
	double vFreq = IN(1);
	double vRng = IN(2);
	int countF = 0, countR = 0;
	// coefficients
	const double k1 = 1.9904769024796283E+03;
	const double k2 = 1.2070059213983407E+03;
	const double k3 = 1.3266985579561108E+03;
	const double k4 = -1.5500979825922698E+02;
	const double k5 = 2.8184536266938172E+00;
	const double k6 = -2.3503421582744556E+02;
	const double k7 = -3.3836786704527788E+02;
	const double k8 = -1.3569136703258670E+02;
	const double k9 = 2.9914575453819188E+00;
	const double k10 = 1.6855569086173170E+00;
	if (IN(0) == 0) {
		return;
	}
	// scale due to input resistance
	vFreq *= k->vFreqScale;
	vRng *= k->vRngScale;
	// apply cap if needed
	if (k->hasFreqInCap) {
		c->vCapFreqIn += (vFreq - c->vCapFreqIn) * k->exponent;
		vFreq = c->vCapFreqIn;
	}
	// Polyfunctional3D_model created by zunzun.com using sum of squared absolute error
	vFreq2 = vFreq * vFreq;
	vFreq3 = vFreq2 * vFreq;
	vFreq4 = vFreq3 * vFreq;
	freq = k1;
	freq += k2 * vFreq;
	freq += k3 * vFreq2;
	freq += k4 * vFreq3;
	freq += k5 * vFreq4;
	freq += k6 * vRng;
	freq += k7 * vRng * vFreq;
	freq += k8 * vRng * vFreq2;
	freq += k9 * vRng * vFreq3;
	freq += k10 * vRng * vFreq4;
	freq *= CAP_U(0.1) / IN(3);
	t1 = 0.5 / freq;
	tUsed += sampleTime;
	int turns = 0;
	do {
		dt = 0;
		if (tUsed > t1) {
			// calculate the overshoot time
			tUsed -= t1;
			c->flipFlop ^= 1;
			if (c->flipFlop) {
				countR++;
			} else {
				countF++;
			}
			// fix up any frequency increase change errors
			for (int i = 0; tUsed > sampleTime && i < TURNS; i++) {
				tUsed -= sampleTime;
			}
			xTime = tUsed;
			dt = tUsed;
		}
	} while (dt && ++turns < TURNS);
	c->tUsed = tUsed;
	// Convert last switch time to a ratio
	xTime = xTime / sampleTime;
	switch (k->outType) {
	case DISC_LS624_OUT_LOGIC_X:
		SET(0, c->flipFlop + xTime);
		break;
	case DISC_LS624_OUT_COUNT_F_X:
		SET(0, countF ? countF + xTime : countF);
		break;
	case DISC_LS624_OUT_COUNT_R_X:
		SET(0, countR ? countR + xTime : countR);
		break;
	case DISC_LS624_OUT_COUNT_F:
		SET(0, countF);
		break;
	case DISC_LS624_OUT_COUNT_R:
		SET(0, countR);
		break;
	case DISC_LS624_OUT_ENERGY:
		if (xTime == 0) {
			xTime = 1.0;
		}
		SET(0, LS624_OUT_HIGH * (c->flipFlop ? xTime : (1.0 - xTime)));
		break;
	case DISC_LS624_OUT_LOGIC:
		SET(0, c->flipFlop);
		break;
	case DISC_LS624_OUT_SQUARE:
		SET(0, c->flipFlop ? LS624_OUT_HIGH : 0);
		break;
	}
}

static void dsdLs624Reset(struct ArcNode* n) {
	struct DsdLs624* const c = n->state;
	struct DsdLs624Set* const k = n->set;
	k->outType = (int) IN(7);
	c->flipFlop = 0;
	c->tUsed = 0;
	k->vFreqScale = LS624_IN_R / (IN(4) + LS624_IN_R);
	k->vRngScale = LS624_IN_R / (IN(6) + LS624_IN_R);
	if (IN(5) > 0) {
		k->hasFreqInCap = 1;
		k->exponent = rcCharge(RES_2_PARALLEL(IN(4), LS624_IN_R) * IN(5));
		c->vCapFreqIn = 0;
	} else {
		k->hasFreqInCap = 0;
	}
	SET(0, 0);
}

const struct ArcNodeKind arcNode_dsd_555_astbl = {.step = dsd555AstblStep, .reset = dsd555AstblReset, .outputs = 1, .state = sizeof(struct Dsd555Astbl), .set = sizeof(struct Dsd555AstblSet)};
const struct ArcNodeKind arcNode_dsd_555_mstbl = {.step = dsd555MstblStep, .reset = dsd555MstblReset, .outputs = 1, .state = sizeof(struct Dsd555Mstbl), .set = sizeof(struct Dsd555MstblSet)};
const struct ArcNodeKind arcNode_dsd_555_cc = {.step = dsd555CcStep, .reset = dsd555CcReset, .outputs = 1, .state = sizeof(struct Dsd555Cc), .set = sizeof(struct Dsd555CcSet)};
const struct ArcNodeKind arcNode_dsd_555_vco1 = {.step = dsd555Vco1Step, .reset = dsd555Vco1Reset, .outputs = 1, .state = sizeof(struct Dsd555Vco1), .set = sizeof(struct Dsd555Vco1Set)};
const struct ArcNodeKind arcNode_dsd_566 = {.step = dsd566Step, .reset = dsd566Reset, .outputs = 1, .state = sizeof(struct Dsd566), .set = sizeof(struct Dsd566Set)};
const struct ArcNodeKind arcNode_dsd_ls624 = {.step = dsdLs624Step, .reset = dsdLs624Reset, .outputs = 1, .state = sizeof(struct DsdLs624), .set = sizeof(struct DsdLs624Set)};
