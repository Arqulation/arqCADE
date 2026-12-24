/* Copyright (c) Couriersud, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later */

// The resistors between a color PROM and the monitor, for boards on which the wire isn't only pulled at by the PROM's outputs: they have one to the
// supply as well, or a transistor behind them that lets nothing below some voltage through.

#ifndef ARQCADE_RESNET_H
#define ARQCADE_RESNET_H

#include <stdint.h>

enum NetDrive { NET_OPEN, NET_FULL, NET_TTL };          // the outputs: only pull to ground, or to 5 volts as well, or to the 4 volts of a TTL chip
enum NetAmp { NET_NONE, NET_DARLINGTON, NET_EMITTER };  // the transistors behind the wire
enum NetScreen { NET_PLAIN, NET_SANYO };                // the monitor's own part: straight, or one that is brighter the lower its voltage is
struct NetWire {
	uint8_t amp, count;
	uint16_t up, down;         // ohms to the supply and to ground, or 0
	uint16_t ohms[8];          // of the PROM's bits, the lowest first
};
struct Net {
	uint8_t drive, screen;
	uint16_t supply;           // of the resistor up, in millivolts
	struct NetWire wire[3];    // red, green and blue
};

uint8_t netLevel(const struct Net* n, unsigned wire, unsigned bits);
void netSpread(uint32_t* colors, unsigned count);       // as a monitor is set: the darkest of them black, the brightest white

#endif
