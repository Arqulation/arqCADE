/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/namcoio.cpp (BSD-3-Clause). */

// Namco's 56XX, 58XX and 59XX: small controllers that read a cabinet's coins, sticks and switches and count its credits. Nobody has read their programs
// out, so this is what they are seen to do: once a frame each looks at the order in its memory of sixteen half bytes and answers there.

#ifndef ARQCADE_NAMCOIO_H
#define ARQCADE_NAMCOIO_H

#include <stdint.h>

enum NamcoIoKind { NAMCOIO_56XX, NAMCOIO_58XX, NAMCOIO_59XX };
struct NamcoIo {                   // part of a board's state
	uint8_t ram[16];
	uint8_t coins, buttons;        // what it saw last
	uint8_t credits;
	uint8_t paid[2], coinsPer[2], creditsPer[2];
	uint8_t spare[7];
};
struct NamcoIoWiring {
	enum NamcoIoKind kind;
	uint8_t (*in)(unsigned port);              // four of them, of four bits each
	void (*out)(unsigned port, uint8_t data);  // two; NULL: nothing is on them
};

void namcoIoPower(struct NamcoIo* io);
void namcoIoReset(struct NamcoIo* io);         // its reset line: the credits are gone
void namcoIoRun(struct NamcoIo* io, const struct NamcoIoWiring* w);
static inline uint8_t namcoIoRead(const struct NamcoIo* io, unsigned at) {
	return 0xF0 | io->ram[at & 15];
}
static inline void namcoIoWrite(struct NamcoIo* io, unsigned at, uint8_t data) {
	io->ram[at & 15] = data & 15;
}
void namcoIoLoaded(struct NamcoIo* io);

#endif
