/* Copyright (c) smf
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/machine/atahle.cpp, atahle.h, atastorage.cpp, atastorage.h (BSD-3-Clause). */

// A hard disk on an ATA bus by itself, out of a CHD: its registers, the commands that move sectors through its buffer with an interrupt for each (no
// DMA), and the times its arm and its platters take. What a game writes never goes to the file: the board keeps it, as it does a battery's memory.

#ifndef ARQCADE_ATA_H
#define ARQCADE_ATA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { ATA_SECTOR = 512, ATA_KEPT = 512 };
enum { ATA_DATA, ATA_ERROR, ATA_COUNT, ATA_NUMBER, ATA_CYLINDER_LOW, ATA_CYLINDER_HIGH, ATA_HEAD, ATA_STATUS };  // its registers; written, 1 is the feature and 7 the command

struct AtaKept {                      // the sectors that were written, to be kept without power
	uint32_t count, spare;
	uint32_t numbers[ATA_KEPT];
	uint8_t data[ATA_KEPT][ATA_SECTOR];
};
struct Ata {                          // part of a board's state
	int64_t due;                      // when it is done with what it does; INT64_MAX for nothing
	int64_t turned;                   // when its index mark was last seen
	uint32_t arm;                     // the sector that its heads are over
	uint16_t at, count, untilIrq, block;
	uint16_t heads, sectors;          // as the game has set them
	uint8_t doing, status, error, feature, number, low, high, head, command, control;
	uint8_t irq, isResetting;
	uint8_t buffer[ATA_SECTOR];
};

bool ataOpen(const char* path, int64_t second, void (*irq)(bool on), char* problem, size_t size);  // second: units of time in one
void ataClose(void);
uint16_t* ataIdentity(void);          // 256 words, for a board whose game asks for a certain disk
void ataPower(struct Ata* a);
uint16_t ataRead(struct Ata* a, struct AtaKept* k, unsigned reg, int64_t now);
void ataWrite(struct Ata* a, struct AtaKept* k, unsigned reg, uint16_t data, int64_t now);
uint8_t ataState(struct Ata* a, int64_t now);  // the status, with the interrupt left as it is
void ataControl(struct Ata* a, uint8_t data, int64_t now);
void ataHappen(struct Ata* a, struct AtaKept* k, int64_t now);
void ataFrame(struct Ata* a, int64_t units);
void ataLoaded(struct Ata* a);
void ataKeptLoaded(struct AtaKept* k);

#endif
