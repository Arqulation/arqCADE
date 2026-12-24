/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What the shared SH-2 (arqulators/cpu/sh2) has from the board that it runs on: the functions of its bus, where its memories are, and which of
// them its recompiler may compile from. One board runs at a time, and has one SH-2, so the core's second one stays switched off. CPS3 fills
// these in itself; the other boards do it through cpush2.h.

#ifndef SH2CONFIG_H
#define SH2CONFIG_H

#include "sh2base.h"

enum {                     // what each 64 KiB of the 27 bits of address that go outside are
	ARC_SH2_PLAIN = 1,     // memory whose reads change nothing
	ARC_SH2_CODE = 2,      // programs there are compiled
	ARC_SH2_STILL = 4,     // and change only when the board says so (sh2CodeChanged)
	ARC_SH2_TOLD = 8,      // or by writes, each of which the board tells (sh2CodeWrite, sh2CodeWriteCpu): the RAM of the hooks
};
typedef void ArcSh2Access(uint32_t at, uint32_t* data, unsigned size, bool write, int32_t* dma);
struct ArcSh2Hooks {
	ArcSh2Access *low, *middle, *high;               // below 02000000; up to 05FFFFFF; and above
	void (*dmaEvent)(int32_t at);                    // when the processor's own DMA wants to go on (sh2DmaUpdate), or SH2_TS_DISABLED
	uint16_t (*opcode)(uint32_t at, uint16_t word);  // for an encrypted program: what a word in the cache's own memory stands for. Or NULL
	uint16_t* ram;                                   // up to 1 MiB that compiled code reads by itself
	uint32_t ramBase;
	unsigned ramBits;                                // its size
	uint8_t timing;                                  // of the bus: one of these
	bool burst;                                      // during an access: it goes on with the one before (the rest of a line of the cache, or of the DMA's four longwords)
	bool wide;                                       // it has 32 bits below 02000000, too, and `middle` serves what is there. Otherwise 16
};
enum {
	ARC_SH2_SYNCHRONOUS,   // a synchronous DRAM is in the area above, and the core counts its cycles, and one where the bus changes its direction or area
	ARC_SH2_AS_TOLD,       // the core counts only a synchronous DRAM's, and only where the program has said (BCR1) that there is one
	ARC_SH2_UNTIMED,       // the core counts nothing of the bus
};
extern struct ArcSh2Hooks arcSh2Hooks;
extern uint8_t arcSh2Kind[1u << 11];
extern uintptr_t arcSh2Fetch[1u << 16];              // the program as it is executed: for each 64 KiB of all 32 bits, where it is, less its address
struct ArcSh2Bytes {                                 // a state on its way out or in
	uint8_t* at;
	const uint8_t* end;
	bool over;                                       // there wasn't room
};
void arcSh2Bytes(struct ArcSh2Bytes* s, bool load, void* data, size_t size);

#define SH2_BUS_CS0(c, A, DB, size, write, burstHax, dmaHax) (arcSh2Hooks.burst = (burstHax), arcSh2Hooks.low((A), (DB), (size), (write), (dmaHax)))
#define SH2_BUS_CS12(c, A, DB, size, write, burstHax, dmaHax) (arcSh2Hooks.burst = (burstHax), arcSh2Hooks.middle((A), (DB), (size), (write), (dmaHax)))
#define SH2_BUS_CS3(c, A, DB, size, write, burstHax, dmaHax) (arcSh2Hooks.burst = (burstHax), arcSh2Hooks.high((A), (DB), (size), (write), (dmaHax)))

#define SH2_RAM_SYNCHRONOUS(c) (!arcSh2Hooks.timing || (arcSh2Hooks.timing == ARC_SH2_AS_TOLD && ((c)->BSC.BCR1 & 3) == 1))
#define SH2_BUS_IDLES (arcSh2Hooks.timing == ARC_SH2_SYNCHRONOUS)
#define SH2_CS0_WIDE arcSh2Hooks.wide

#define SH2_TS_DISABLED 0x7FFFFFFF
#define SH2_DMA_EVENT(c, ts) ((c)->which ? (void) 0 : arcSh2Hooks.dmaEvent(ts))

// One way of running it: the board's code and data come from memory that a cache only makes faster
#define SH2_MODE SH2_MODE_FAST
#define SH2_TURN() 64
#define SH2_NO_DMA_PENALTY 1

#define SH2_PLAIN(A) (arcSh2Kind[(A) >> 16] & ARC_SH2_PLAIN)
#define SH2_FETCH_MAP(c, A) arcSh2Fetch[(A) >> 16]
#define SH2_FETCH_TABLE arcSh2Fetch
#define SH2_FETCH_ARRAY(c, A, V) (arcSh2Hooks.opcode ? arcSh2Hooks.opcode((A), (uint16_t) (V)) : (V))

// For the recompiler. (The RAM's size and place are looked at only while it compiles.)
#define SH2_JIT_RAM arcSh2Hooks.ram
#define SH2_JIT_RAM_BITS 20
#define SH2_JIT_RAM_BASE arcSh2Hooks.ramBase
#define SH2_JIT_RAM_AREA arcSh2Hooks.ramBits
#define SH2_CODE(A) (arcSh2Kind[(A) >> 16] & ARC_SH2_CODE)
#define SH2_CODE_STILL(A) (!((A) >> 30) && (arcSh2Kind[((A) & 0x07FFFFFF) >> 16] & ARC_SH2_STILL))
#define SH2_JIT_KEPT(A) (!((A) >> 30) && (arcSh2Kind[((A) & 0x07FFFFFF) >> 16] & (ARC_SH2_STILL | ARC_SH2_TOLD)))

#define SH2_DBG(...) ((void) 0)

#define SH2_STATE struct ArcSh2Bytes
#define SH2_STATE_BYTES(s, load, p, n) arcSh2Bytes((s), (load), (p), (n))

#endif
