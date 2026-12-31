/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The System 32's CD board (839-0572): an MB89352 SCSI controller that the program polls, with a CD drive as target 0 that plays a disc of music, and a
// CXD1095 with 36 lines for lamps and a printer. The controller is here as far as a program that waits for each step sees it: what it asks for is done
// at once. The registers are from the chip's data sheet, and the drive's answers from the SCSI-2 standard.

#ifndef ARQCADE_S32CD_H
#define ARQCADE_S32CD_H

#include "../board.h"

struct S32Cd {
	uint32_t at, end;         // the disc's sample that plays next, and the one where it stops
	uint32_t count;           // the controller's counter
	uint32_t place, size;     // in the data
	uint8_t own, control, order, asks, wanted, last;  // the controller's registers: its number, SCTL, SCMD, INTS, PCTL and the byte by hand
	uint8_t busy;             // a transfer goes on
	uint8_t phase;            // the bus's as the drive has it, NONE without a connection
	uint8_t held;             // the drive's byte is acknowledged, and the line not let go yet
	uint8_t plays, paused, ended, alone;  // alone: a track's end stops it
	uint8_t loud[2];
	uint8_t status, sense, senseCode;
	uint8_t got;
	uint8_t command[12];
	uint8_t latch[5], inputs[5];  // the CXD1095's
	uint8_t spare[3];
	uint8_t data[256];
};

bool s32CdOpen(const char* path);
void s32CdClose(void);
void s32CdPower(struct S32Cd* c);
void s32CdLoaded(struct S32Cd* c);
uint8_t s32CdRead(struct S32Cd* c, unsigned port);  // 0 to 15
void s32CdWrite(struct S32Cd* c, unsigned port, uint8_t data);
uint8_t s32CdLines(const struct S32Cd* c, unsigned port, const uint8_t* lines);  // the CXD1095's 8 ports, with what is on its lines
void s32CdLinesWrite(struct S32Cd* c, unsigned port, uint8_t data);
void s32CdPlay(struct S32Cd* c, struct ArcStream* to, unsigned samples);  // of 44,100 a second

#endif
