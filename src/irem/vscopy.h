/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's vsystem/pspikes.cpp (BSD-3-Clause). */

// The sound of the copies of Video System's boards: an MSM6295, for the main processor or for a Z80, or a Z80 with a YM2151, or with a YM3812 beside an
// MSM6295 or a µPD7759. (The one with the YM2151 has an MSM5205 as well, which nobody has found out about: it is silent here as in MAME.) Times are the
// board's own ticks from the frame's start.

#ifndef ARQCADE_IREM_VSCOPY_H
#define ARQCADE_IREM_VSCOPY_H

#include "../board.h"

enum VsCopyKind { VS_COPY_PLAIN, VS_COPY_Z80, VS_COPY_2151, VS_COPY_3812, VS_COPY_PORTS, VS_COPY_SPEECH };  // the last three with a YM3812
struct VsCopyWires {
	enum VsCopyKind kind;
	uint32_t hertz;               // the Z80's clock, and the YM2151's
	uint32_t okiHertz, fmHertz;   // the MSM6295's clock, and the YM3812's
	bool high;                    // the MSM6295's pin 7: a sample every 132 clocks, else every 165
	uint32_t firstBank;           // where in the samples' ROM the banks begin that are at 20000h; all banks have 128 KiB
	bool flat;                    // there are none
	double gain, spoken;          // as MAME has them; the second one for the speech beside a YM3812
};
void vsCopyLoad(const struct VsCopyWires* wires, const uint8_t* program, const struct ArcMemory* samples, uint32_t base);
void vsCopyPower(void);
void vsCopyTo(uint64_t ticks);
void vsCopySend(uint64_t ticks, uint8_t data);
bool vsCopyWaits(uint64_t ticks);
uint8_t vsCopyOkiRead(uint64_t ticks);
void vsCopyOkiWrite(uint64_t ticks, uint8_t data);
void vsCopyBank(uint64_t ticks, unsigned bank);
void vsCopyFrame(uint32_t length);

#endif
