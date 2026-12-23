/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The CPS3's disc drive: a WD33C93A SCSI controller, polled by the program, with a CD-ROM drive as target 1. What the
// controller answers is from its data sheet, as far as a boot program needs it.

#ifndef ARQCADE_CPS3SCSI_H
#define ARQCADE_CPS3SCSI_H

#include <stdbool.h>
#include <stdint.h>

struct Cps3Scsi {
	uint8_t reg[32];
	uint8_t at;               // the register the next access is to
	uint8_t aux;              // the auxiliary status: bit 7 an interrupt, 5 busy, 4 a command going on, 0 a byte wanted
	uint8_t phase;            // the bus's phase as the drive has it, NONE without a connection
	uint8_t whole;            // a select-and-transfer goes on
	uint8_t next;             // an interrupt that follows the one waiting to be read (0: none)
	uint8_t sense, senseCode;
	uint8_t status;
	uint8_t command[12];
	uint32_t got, wanted;     // bytes of the command in, and its length
	uint32_t left;            // what the chip's counter has left of this transfer
	uint32_t place, size;     // in the data
	uint32_t sector, sectors; // still to be read after the data
	uint8_t data[2048];
};

void cps3ScsiPower(struct Cps3Scsi* s);
void cps3ScsiLoaded(struct Cps3Scsi* s);
uint8_t cps3ScsiRead(struct Cps3Scsi* s, unsigned port);
void cps3ScsiWrite(struct Cps3Scsi* s, unsigned port, uint8_t data);

// The disc in the drive (the board's): its sectors of 2,048 bytes, and one of them (false when it can't be read)
uint32_t cps3DiscSectors(void);
bool cps3DiscRead(uint32_t sector, uint8_t* to);

#endif
