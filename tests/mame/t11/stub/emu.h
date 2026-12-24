/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What MAME's t11.cpp needs beyond what its i86.cpp does
#ifndef ARQCADE_TESTS_MAME_T11_EMU_H
#define ARQCADE_TESTS_MAME_T11_EMU_H

#include "../../i8088/stub/emu.h"

#include <cassert>

union PAIR {
	struct { u8 l, h, h2, h3; } b;
	struct { u16 l, h; } w;
	u32 d;
};
template<int N, typename T, typename... B> constexpr T bitswap(T v, B... bits) {
	T out = 0;
	((out = T(out << 1 | (v >> bits & 1))), ...);
	return out;
}
struct t11_disassembler : util::disasm_interface {};

#endif
