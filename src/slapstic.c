/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/slapstic.cpp (BSD-3-Clause). */

#include "slapstic.h"

#include <stddef.h>

// Every way to a bank begins with a read of the ROM's first address. Then one of four others picks its bank at once, or a longer way does:
// four addresses in a row of which the third has the bank's number, or a switching of its two bits (the first ten chips) or a counting up of it
// (the later ones), of which the last step is that of the first way.
enum State { IDLE, ACTIVE, ALT_VALID, ALT_SELECT, ALT_COMMIT, BIT_LOAD, BIT_ODD, BIT_EVEN, ADD_LOAD, ADD_SET, STATES };

struct Pair {
	uint16_t mask, value;
};
struct Kind {
	uint16_t bank[4];
	struct Pair alt[4];
	uint8_t shift;             // where in the third the bank's number is
	uint16_t bits;             // where the switching of bits begins
	struct Pair add[5];        // the counting's two first, one more, two more, and its end
};
static const struct Kind kinds[18] = {
	{ { 0x0080, 0x0090, 0x00A0, 0x00B0 }, { { 0x1F00, 0x1E00 }, { 0x1FFF, 0x1FFF }, { 0x1FFC, 0x1B5C }, { 0x1FCF, 0x0080 } }, 0, 0x1540, { { 0, 0 } } },
	{ { 0, 0, 0, 0 }, { { 0, 0 } }, 0, 0, { { 0, 0 } } },  // (never seen)
	{ { 0x0040, 0x0050, 0x0060, 0x0070 }, { { 0x007F, 0x002D }, { 0x3FFF, 0x3D14 }, { 0x3FFC, 0x3D24 }, { 0x3FCF, 0x0040 } }, 0, 0x34C0, { { 0, 0 } } },
	{ { 0x0020, 0x0028, 0x0030, 0x0038 }, { { 0x007F, 0x0069 }, { 0x3FFF, 0x3735 }, { 0x3FFC, 0x3764 }, { 0x3FE7, 0x0020 } }, 0, 0x3D90, { { 0, 0 } } },
	{ { 0x0010, 0x0014, 0x0018, 0x001C }, { { 0x007F, 0x003D }, { 0x3FFF, 0x0092 }, { 0x3FFC, 0x00A4 }, { 0x3FF3, 0x0010 } }, 0, 0x35B0, { { 0, 0 } } },
	{ { 0x0008, 0x000A, 0x000C, 0x000E }, { { 0x007F, 0x002B }, { 0x3FFF, 0x0052 }, { 0x3FFC, 0x0064 }, { 0x3FF9, 0x0008 } }, 0, 0x3DA0, { { 0, 0 } } },
	{ { 0x0018, 0x001A, 0x001C, 0x001E }, { { 0x007F, 0x006B }, { 0x3FFF, 0x3D52 }, { 0x3FFC, 0x3D64 }, { 0x3FF9, 0x0018 } }, 0, 0x00A0, { { 0, 0 } } },
	{ { 0x0028, 0x002A, 0x002C, 0x002E }, { { 0x007F, 0x001F }, { 0x3FFF, 0x3772 }, { 0x3FFC, 0x3764 }, { 0x3FF9, 0x0028 } }, 0, 0x0060, { { 0, 0 } } },
	{ { 0x0008, 0x000A, 0x000C, 0x000E }, { { 0x007F, 0x002B }, { 0x3FFF, 0x0052 }, { 0x3FFC, 0x0064 }, { 0x3FF9, 0x0008 } }, 0, 0x3DA0, { { 0, 0 } } },
	{ { 0x0040, 0x0050, 0x0060, 0x0070 }, { { 0x007F, 0x002D }, { 0x3FFF, 0x3D14 }, { 0x3FFC, 0x3D24 }, { 0x3FCF, 0x0040 } }, 0, 0x34C0, { { 0, 0 } } },
	{ { 0x0042, 0x0052, 0x0062, 0x0072 }, { { 0x007F, 0x000A }, { 0x3FFF, 0x28A4 }, { 0x0784, 0x0080 }, { 0x3FCF, 0x0042 } }, 0, 0,
		{ { 0x3FFF, 0x00A1 }, { 0x3FFF, 0x00A2 }, { 0x3C4F, 0x284D }, { 0x3A5F, 0x285D }, { 0x3FF8, 0x2800 } } },
	{ { 0x002C, 0x003C, 0x006C, 0x007C }, { { 0x007F, 0x0014 }, { 0x3FFF, 0x29A0 }, { 0x0073, 0x0010 }, { 0x3FAF, 0x002C } }, 2, 0,
		{ { 0x3FFF, 0x2DCE }, { 0x3FFF, 0x2DCF }, { 0x3DEF, 0x15E2 }, { 0x3FBF, 0x15A2 }, { 0x3FFC, 0x1450 } } },
	{ { 0x0008, 0x0018, 0x0028, 0x0038 }, { { 0x007F, 0x0059 }, { 0x3FFF, 0x11A5 }, { 0x0860, 0x0800 }, { 0x3FCF, 0x0008 } }, 3, 0,
		{ { 0x3FFF, 0x049B }, { 0x3FFF, 0x049C }, { 0x3FCF, 0x3EC7 }, { 0x3EDF, 0x3ED7 }, { 0x3FFF, 0x3FB2 } } },
	{ { 0x0040, 0x0048, 0x0050, 0x0058 }, { { 0x007F, 0x0016 }, { 0x3FFF, 0x24DE }, { 0x3871, 0x0000 }, { 0x3FE7, 0x0040 } }, 1, 0,
		{ { 0x3FFF, 0x0AB7 }, { 0x3FFF, 0x0AB8 }, { 0x3F63, 0x0D40 }, { 0x3FD9, 0x0DC8 }, { 0x3FFF, 0x0AB0 } } },
	{ { 0x0020, 0x0022, 0x0024, 0x0026 }, { { 0x007F, 0x0054 }, { 0x3FFF, 0x3E01 }, { 0x3879, 0x0029 }, { 0x3FF9, 0x0020 } }, 1, 0,
		{ { 0x3FFF, 0x2591 }, { 0x3FFF, 0x2592 }, { 0x3FE6, 0x3402 }, { 0x3FB4, 0x3410 }, { 0x3FFF, 0x34A2 } } },
	{ { 0x0044, 0x004C, 0x0054, 0x005C }, { { 0x007F, 0x0069 }, { 0x3FFF, 0x2BAB }, { 0x387C, 0x0808 }, { 0x3FE7, 0x0044 } }, 0, 0,
		{ { 0x3FFF, 0x3F7C }, { 0x3FFF, 0x3F7D }, { 0x3DB2, 0x3C12 }, { 0x3FE3, 0x3E43 }, { 0x3FFF, 0x2BA8 } } },
	{ { 0x0008, 0x001A, 0x002C, 0x003E }, { { 0x007F, 0x007D }, { 0x3FFF, 0x3580 }, { 0x0079, 0x0020 }, { 0x3FC9, 0x0008 } }, 1, 0,
		{ { 0x3FFF, 0x0676 }, { 0x3FFF, 0x0677 }, { 0x3E62, 0x1A42 }, { 0x3E35, 0x1A11 }, { 0x3FFF, 0x1A42 } } },
	{ { 0x0014, 0x0034, 0x0054, 0x0074 }, { { 0x007F, 0x0002 }, { 0x3FFF, 0x1950 }, { 0x0067, 0x0020 }, { 0x3F9F, 0x0014 } }, 3, 0,
		{ { 0x3FFF, 0x1958 }, { 0x3FFF, 0x1959 }, { 0x3F73, 0x3052 }, { 0x3F67, 0x3042 }, { 0x3FF8, 0x30E0 } } },
};

bool slapsticKnown(unsigned chip) {
	return chip >= 101 && chip <= 118 && chip != 102;
}

void slapsticReset(struct Slapstic* s, const struct SlapsticWiring* w) {
	s->state = IDLE;
	s->bank = w->chip < 111 ? 3 : 0;
}

bool slapsticListens(const struct Slapstic* s, const struct SlapsticWiring* w) {
	return s->state == ALT_VALID || s->state == ALT_SELECT || (s->state == ACTIVE && w->chip > 102);
}

bool slapsticSee(struct Slapstic* s, const struct SlapsticWiring* w, uint32_t address) {
	const struct Kind* const k = &kinds[w->chip - 101];
	uint32_t const range = ~((w->end - w->start) | w->mirror), bits = (w->chip == 101 ? 0x1FFFu : 0x3FFFu) << w->isWide;
	bool const isIn = (address & range) == w->start, isFirst = (address & (range | bits)) == w->start;
	if (isFirst) {
		s->state = ACTIVE;
		return false;
	}
	if (s->state == IDLE) {
		return false;
	}
#define IS(p) ((address & (uint32_t) (p).mask << w->isWide) == (uint32_t) (p).value << w->isWide)
#define IS_IN(p) ((address & (range | (uint32_t) (p).mask << w->isWide)) == (w->start | (uint32_t) (p).value << w->isWide))
	unsigned const top = w->chip == 101 ? 0x1FFF : 0x3FFF;
	unsigned before = s->bank;
	switch (s->state) {
	case ACTIVE:
		for (unsigned i = 0; i < 4; i++) {
			if ((address & (range | bits)) == (w->start | (uint32_t) k->bank[i] << w->isWide)) {
				s->bank = (uint8_t) i, s->state = IDLE;
				return s->bank != before;
			}
		}
		if (w->chip == 101 ? IS_IN(k->alt[0]) : IS(k->alt[0])) {
			s->state = ALT_VALID;
		} else if (w->chip < 111) {
			struct Pair const p = { (uint16_t) (top & ~15u), k->bits };
			s->state = IS_IN(p) ? BIT_LOAD : ACTIVE;
		} else {
			s->state = IS_IN(k->add[0]) ? ADD_LOAD : ACTIVE;
		}
		break;
	case ALT_VALID:
		if (w->chip == 101 ? !isIn && IS(k->alt[1]) : IS_IN(k->alt[1])) {   // (a 6809 has this address on its bus in cycles in which it does nothing)
			s->state = ALT_SELECT;
		} else {
			s->state = w->chip >= 111 && IS_IN(k->add[0]) ? ADD_LOAD : ACTIVE;
		}
		break;
	case ALT_SELECT:
		if (w->chip < 111 ? IS_IN(k->alt[2]) : IS(k->alt[2])) {
			s->loaded = address >> (w->isWide + k->shift) & 3, s->state = ALT_COMMIT;
		} else {
			s->state = ACTIVE;
		}
		break;
	case ALT_COMMIT:
		if (IS_IN(k->alt[3])) {
			s->bank = s->loaded, s->state = IDLE;
		}
		break;
	case BIT_LOAD:
		if (IS_IN(k->alt[3])) {
			s->loaded = s->bank, s->state = BIT_ODD;
		}
		break;
	case BIT_ODD:
	case BIT_EVEN: {
		struct Pair const one = { (uint16_t) (top & ~12u & ~3u), k->bits }, end = { (uint16_t) (top & ~7u), (uint16_t) (k->bits + 0x10) };
		if (IS_IN(one)) {              // every other time the four stand for the opposite
			unsigned const at = address >> w->isWide & 3, does = s->state == BIT_ODD ? at : 3 - at, bit = 1u << (does >> 1);
			s->loaded = (uint8_t) (does & 1 ? s->loaded | bit : s->loaded & ~bit);
			s->state = s->state == BIT_ODD ? BIT_EVEN : BIT_ODD;
		} else if (IS_IN(end)) {
			s->bank = s->loaded, s->state = IDLE;
		}
		break;
	}
	case ADD_LOAD:
		if (IS_IN(k->add[1])) {
			s->loaded = s->bank, s->state = ADD_SET;
		} else {
			s->state = ACTIVE;
		}
		break;
	case ADD_SET:
		if (IS_IN(k->add[2])) {
			s->loaded = (s->loaded + 1) & 3;
		} else if (IS_IN(k->add[3])) {
			s->loaded = (s->loaded + 2) & 3;
		} else if (IS_IN(k->add[4])) {
			s->state = ALT_COMMIT;
		}
		break;
	default: break;
	}
	return s->bank != before;
}

void slapsticLoaded(struct Slapstic* s) {
	s->state = s->state < STATES ? s->state : IDLE;
	s->bank &= 3, s->loaded &= 3;
}
