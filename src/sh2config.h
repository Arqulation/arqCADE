/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The CPS3's side of the shared SH-2 (arqulators/cpu/sh2): what the core calls, and where it finds the board's memory.
// The board has one SH-2, so the core's second one stays switched off.

#ifndef SH2CONFIG_H
#define SH2CONFIG_H

#include "sh2base.h"

void cps3BusLow(uint32_t A, uint32_t* DB, unsigned size, bool write, int32_t* dma);
void cps3Bus(uint32_t A, uint32_t* DB, unsigned size, bool write, int32_t* dma);
void cps3BusFlash(uint32_t A, uint32_t* DB, unsigned size, bool write, int32_t* dma);
#define SH2_BUS_CS0(c, A, DB, size, write, burstHax, dmaHax) ((void) (burstHax), cps3BusLow((A), (DB), (size), (write), (dmaHax)))
#define SH2_BUS_CS12(c, A, DB, size, write, burstHax, dmaHax) ((void) (burstHax), cps3Bus((A), (DB), (size), (write), (dmaHax)))
#define SH2_BUS_CS3(c, A, DB, size, write, burstHax, dmaHax) ((void) (burstHax), cps3BusFlash((A), (DB), (size), (write), (dmaHax)))

#define SH2_TS_DISABLED 0x7FFFFFFF
void cps3DmaEvent(int32_t at);
#define SH2_DMA_EVENT(c, ts) ((c)->which ? (void) 0 : cps3DmaEvent(ts))

// One way of running it: the board's code and data come from memory that a cache only makes faster
#define SH2_MODE SH2_MODE_FAST
#define SH2_TURN() 64
#define SH2_NO_DMA_PENALTY 1

// Memory without side effects (A: the low 27 bits): the boot ROM, the main RAM, and the flash while no chip is in a command
extern bool cps3FlashQuiet;
#define SH2_PLAIN(A) ((A) < 0x80000 || ((A) >> 19) == 0x02000000 >> 19 || ((A) >> 24 == 6 && cps3FlashQuiet))

// The program as the CPU executes it, decrypted
extern uintptr_t cps3Fetch[1u << 16];
#define SH2_FETCH_MAP(c, A) cps3Fetch[(A) >> 16]
#define SH2_FETCH_TABLE cps3Fetch
uint16_t cps3Opcode(uint32_t A, uint16_t word);
#define SH2_FETCH_ARRAY(c, A, V) cps3Opcode((A), (uint16_t) (V))

// For the recompiler: the main RAM, which it reads in line, and where the program is, in the boot ROM and in the flash. Only
// the flash's commands change either (cps3.c programChanged), and while they do nothing is compiled from the flash. What runs
// from the main RAM is interpreted: the board doesn't tell the recompiler of its writes there.
extern uint16_t* const cps3Ram;
#define SH2_JIT_RAM cps3Ram
#define SH2_JIT_RAM_BITS 19
#define SH2_JIT_RAM_BASE 0x02000000u
#define SH2_JIT_RAM_AREA 19
extern bool cps3FlashStill;
#define SH2_CODE(A) ((A) < 0x80000 || ((A) >> 24 == 6 && cps3FlashStill))
#define SH2_CODE_STILL(A) (!((A) >> 30) && SH2_CODE((A) & 0x07FFFFFF))
#define SH2_JIT_KEPT(A) SH2_CODE_STILL(A)

#define SH2_DBG(...) ((void) 0)

struct Cps3State;
void cps3StateBytes(struct Cps3State* s, bool load, void* data, size_t size);
#define SH2_STATE struct Cps3State
#define SH2_STATE_BYTES(s, load, p, n) cps3StateBytes((s), (load), (p), (n))

#endif
