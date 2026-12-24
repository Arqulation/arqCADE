/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "cpu8048.h"

#include <string.h>

struct Pins {
	struct Arc8048* chip;
	const struct Arc8048Bus* bus;
};

static bool levelAt(const struct Pins* m, int cycle) {  // T1's in that machine cycle of the instruction
	m->chip->clock += cycle;
	bool const level = m->bus->test && m->bus->test(1);
	m->chip->clock -= cycle;
	return level;
}

#define MCS48_NAME(x) arc8048Cpu##x
#define MCS48_BUS const struct Pins
#define MCS48_ROM(m, a) (m)->bus->program[(a) & (m)->bus->lines]
#define MCS48_XRD(m, a) ((m)->bus->read ? (m)->bus->read(a) : 0xFF)
#define MCS48_XWR(m, a, v) ((m)->bus->write ? (m)->bus->write(a, v) : (void) 0)
#define MCS48_IN(m, p) ((m)->bus->in ? (m)->bus->in(p) : 0xFF)
#define MCS48_OUT(m, p, v) ((m)->bus->out ? (m)->bus->out(p, v) : (void) 0)
#define MCS48_T0(m) ((m)->bus->test && (m)->bus->test(0))
#define MCS48_T1(m) ((m)->bus->test && (m)->bus->test(1))
#define MCS48_T1_CLOCKED(m) (m)->chip->clocked
#define MCS48_T1_AT(m, n) levelAt(m, n)
#define MCS48_INT(m) (!(m)->chip->irq)
#define MCS48_EXPANDER(m, op, p, v) ((m)->bus->expander ? (m)->bus->expander(op, p, v) : 15)
#define MCS48_RAM_MASK (m)->bus->ram
#include "mcs48.inc"

void arc8048Power(struct Arc8048* p) {
	memset(p, 0, sizeof(*p));
	arc8048CpuReset(&p->cpu);
}

void arc8048Reset(struct Arc8048* p) {
	arc8048CpuReset(&p->cpu);
}

void arc8048Hold(struct Arc8048* p, bool held) {
	if (held && !p->held) {
		arc8048CpuReset(&p->cpu);
	}
	p->held = held;
}

void arc8048Run(struct Arc8048* p, const struct Arc8048Bus* b, int64_t until) {
	struct Pins const pins = { p, b };
	while (p->clock < until && !p->held) {
		p->clock += arc8048CpuStep(&pins, &p->cpu);
	}
	p->clock = p->clock < until ? until : p->clock;
}

void arc8048Frame(struct Arc8048* p, int64_t cycles) {
	p->clock -= cycles;
}

void arc8048Loaded(struct Arc8048* p) {
	arc8048CpuLoaded(&p->cpu);
	p->clock = p->clock < 0 || p->clock > 4 ? 0 : p->clock;
	p->irq &= 1, p->held &= 1, p->clocked &= 1;
}
