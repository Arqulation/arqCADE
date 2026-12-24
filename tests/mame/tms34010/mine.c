/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "mine.h"
#include "cpu34010.h"
#include <string.h>

static struct Arc34010 chip;
static struct Arc34010Bus bus;
static struct ArcClock clock;
static struct Arc34010Screen screen;
static uint16_t* memory;
int mineDrawn = -1;

static uint16_t readOther(uint32_t at) { return memory[at >> 4 & 0xFFFF]; }
static void writeOther(uint32_t at, uint16_t data) { if (memory[at >> 4 & 0xFFFF] != data) { memory[at >> 4 & 0xFFFF] = data; logWrite(1, at, data); } }
static void rowRead(uint32_t at, uint16_t* row) { for (unsigned i = 0; i < 256; i++) { row[i] = memory[((at >> 4 & 0xFF00) + i) & 0xFFFF]; } logWrite(1, at | 1, 1); }
static void rowWrite(uint32_t at, const uint16_t* row) { for (unsigned i = 0; i < 256; i++) { memory[((at >> 4 & 0xFF00) + i) & 0xFFFF] = row[i]; } logWrite(1, at | 1, 2); }
static void draw(const struct Arc34010Line* line) { mineDrawn = line->line; }

void mineStart(int is34020, int paged, uint16_t* m) {
	memset(&bus, 0, sizeof(bus));
	memory = m;
	bus.readOther = readOther, bus.writeOther = writeOther, bus.rowRead = rowRead, bus.rowWrite = rowWrite;
	bus.clock = &clock, bus.is34020 = is34020, bus.videoTicks = 1, bus.dots = 1;
	arcClockSet(&clock, 1, 1);
	for (unsigned i = 0; paged && i < ARC_34010_PAGES; i++) {
		if (i != 0xC000) {
			bus.read[i] = bus.write[i] = memory + (i & 15) * 4096;
		}
	}
	memset(&chip, 0, sizeof(chip));
}

void mineSet(const struct Seen* s) {
	memcpy(chip.r, s->r, sizeof(chip.r));
	memcpy(chip.pitch, s->pitch, sizeof(chip.pitch));
	memcpy(chip.io, s->io, sizeof(chip.io));
	chip.pc = s->pc, chip.st = s->st, chip.busy = s->busy, chip.clock = s->clock, chip.asks = 1, chip.line = s->line, chip.steady = (uint8_t) s->steady, chip.due = s->due;
	mineRegister(21, s->io[21]);
}

uint32_t mineAt(void) { return chip.pc; }
void mineSee(struct Seen* s) {
	memcpy(s->r, chip.r, sizeof(chip.r));
	memcpy(s->pitch, chip.pitch, sizeof(chip.pitch));
	memcpy(s->io, chip.io, sizeof(chip.io));
	s->pc = chip.pc, s->st = chip.st, s->busy = chip.busy, s->clock = chip.clock, s->line = chip.line, s->steady = chip.steady, s->due = chip.due;
}

// Its registers are reached as the program reaches them: by an instruction that isn't one. The functions for them are the core's own.
uint16_t arc34010TestRead(struct Arc34010* p, const struct Arc34010Bus* b, unsigned n);
void arc34010TestWrite(struct Arc34010* p, const struct Arc34010Bus* b, unsigned n, uint16_t data);
void mineRegister(unsigned n, uint16_t data) { arc34010TestWrite(&chip, &bus, n, data); }
uint16_t mineRegisterRead(unsigned n) { return arc34010TestRead(&chip, &bus, n); }
void mineRun(int64_t cycles) { arc34010Run(&chip, &bus, chip.clock + cycles); }
void mineIrq(unsigned line, int high) { arc34010Irq(&chip, line, high); }
uint16_t mineHostRead(unsigned n) { return arc34010HostRead(&chip, &bus, n); }
void mineHostWrite(unsigned n, uint16_t data, uint16_t mask) { arc34010HostWrite(&chip, &bus, n, data, mask); }
void mineScreen(struct SeenScreen* s, int set) {
	if (set) {
		arc34010ScreenSet(&screen, s->line, s->dots, s->left, s->right + 1, s->lines, s->top, s->bottom + 1);
	} else {
		*s = (struct SeenScreen) { screen.line, screen.dots, screen.lines, screen.left, screen.right, screen.top, screen.bottom };
	}
}
void mineLine(int64_t now, uint32_t videoTicks, unsigned dots, int monitor) {
	bus.videoTicks = videoTicks, bus.dots = dots, bus.draw = monitor ? draw : NULL, mineDrawn = -1;
	arc34010LineStart(&chip, &bus, &screen, now);
}
void mineLook(struct SeenLine* l) {
	struct Arc34010Line line;
	arc34010LineLook(&chip, &bus, &line);
	*l = (struct SeenLine) { line.line, line.left, line.right, line.top, line.bottom, line.row, line.column, line.repeat, line.on };
}
#include "cpu34010.c"
uint16_t arc34010TestRead(struct Arc34010* p, const struct Arc34010Bus* b, unsigned n) { return registerRead(p, b, n); }
void arc34010TestWrite(struct Arc34010* p, const struct Arc34010Bus* b, unsigned n, uint16_t data) { registerWrite(p, b, n, data, false); }
