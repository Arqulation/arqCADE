/* Copyright (c) Ville Linde, hap, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seibu/seibuspi_m.cpp, seibu/seibuspi_v.cpp and seibu/seibu_helper.cpp (BSD-3-Clause). */

// How the pictures' ROMs of Seibu's 386 boards are encrypted. There are three generations of cartridges, each with its own keys; the first one's sprites
// are for the SEI252, the second one's for the RISE10 and the third one's for the RISE11.

#ifndef ARQCADE_IREM_SPICIPHER_H
#define ARQCADE_IREM_SPICIPHER_H

#include "../board.h"

enum SpiChip { SPI_SEI252, SPI_RISE10, SPI_RISE11 };
void spiTilesDecrypt(struct ArcMemory* m, enum SpiChip chip, bool letters);  // letters: the tiles of 8 dots
void spiBodiesDecrypt(struct ArcMemory* m, enum SpiChip chip);

#endif
