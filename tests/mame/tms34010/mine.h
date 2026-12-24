/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// arqCADE's core as the test sees it (its own headers aren't C++)
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
struct Seen { uint32_t r[31], pc, st, pitch[3]; uint16_t io[64]; int32_t busy; int64_t clock; int line, steady; int64_t due; };
void mineStart(int is34020, int paged, uint16_t* memory);                       // 65,536 words that repeat all over the addresses
void mineSet(const struct Seen* s);
uint32_t mineAt(void);
void mineSee(struct Seen* s);
void mineRegister(unsigned n, uint16_t data);
uint16_t mineRegisterRead(unsigned n);
void mineRun(int64_t cycles);                                                   // from where its clock is
void mineIrq(unsigned line, int high);
uint16_t mineHostRead(unsigned n);
void mineHostWrite(unsigned n, uint16_t data, uint16_t mask);
struct SeenScreen { int64_t line; int dots, lines, left, right, top, bottom; };  // the last ones seen
struct SeenLine { int line, left, right, top, bottom, row, column, repeat, on; };
void mineScreen(struct SeenScreen* s, int set);
void mineLine(int64_t now, uint32_t videoTicks, unsigned dots, int monitor);
void mineLook(struct SeenLine* l);
extern int mineDrawn;                                                          // the line of the last call to draw, or -1
// Both sides' log of what they write
void logWrite(int side, uint32_t at, uint16_t data);
#ifdef __cplusplus
}
#endif
