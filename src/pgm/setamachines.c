/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seta/seta.cpp (BSD-3-Clause). */

#include "setamachines.h"

enum { MHZ_16 = 16000000, MHZ_14 = 14318181 };

static const struct SetaArea standard[] = {  // where most boards of 1992 and later have the layers and sprites
	{ 0x800000, 0x803FFF, SETA_MAP, 0 }, { 0x880000, 0x883FFF, SETA_MAP, 1 }, { 0x900000, 0x900005, SETA_CONTROL, 0 },
	{ 0x980000, 0x980005, SETA_CONTROL, 1 }, { 0xA00000, 0xA005FF, SETA_LINES, 0 }, { 0xA00600, 0xA00607, SETA_PLACE, 0 },
	{ 0xA80000, 0xA80001, SETA_FLAG, 0 }, { 0xB00000, 0xB03FFF, SETA_CODES, 0 },
	{ 0 },
};
static const struct SetaArea panel[] = {  // and the controls
	{ 0x400000, 0x400005, SETA_PORTS, SETA_P1 }, { 0x500001, 0x500001, SETA_COUNTERS, 0 }, { 0x500003, 0x500003, SETA_ORDER, 0 },
	{ 0x600000, 0x600003, SETA_SWITCHES, 0 },
	{ 0 },
};
static const struct SetaArea usual[] = {  // and memories
	{ 0x200000, 0x20FFFF, SETA_WORK, 0 }, { 0x700400, 0x700FFF, SETA_PALETTE, 0 }, { 0xC00000, 0xC03FFF, SETA_SOUND, 0 },
	{ 0 },
};
static const struct SetaArea early[] = {  // the boards of 1990 and 1991
	{ 0x100000, 0x103FFF, SETA_SOUND, 0 }, { 0x600000, 0x600003, SETA_SWITCHES, 0 }, { 0x700000, 0x7003FF, SETA_PALETTE, 0 },
	{ 0xB00000, 0xB00005, SETA_PORTS, SETA_P1 }, { 0xC00000, 0xC00001, SETA_FLAG, 0 }, { 0xD00000, 0xD005FF, SETA_LINES, 0 },
	{ 0xD00600, 0xD00607, SETA_PLACE, 0 }, { 0xE00000, 0xE03FFF, SETA_CODES, 0 },
	{ 0 },
};
static const struct SetaArea late[] = {  // those with sprites only of 1991 to 1995
	{ 0x300000, 0x300003, SETA_SWITCHES, 0 }, { 0x500000, 0x500005, SETA_PORTS, SETA_P1 }, { 0xA00000, 0xA03FFF, SETA_SOUND, 0 },
	{ 0xB00000, 0xB003FF, SETA_PALETTE, 0 }, { 0xC00000, 0xC03FFF, SETA_CODES, 0 }, { 0xD00000, 0xD00001, SETA_FLAG, 0 },
	{ 0xE00000, 0xE005FF, SETA_LINES, 0 }, { 0xE00600, 0xE00607, SETA_PLACE, 0 }, { 0xF00000, 0xF0FFFF, SETA_WORK, 0 },
	{ 0 },
};
static const struct SetaArea races[] = {  // jockeyc and its kin
	{ 0x200000, 0x200001, SETA_KEYS, 0 }, { 0x200002, 0x200003, SETA_PORTS, SETA_RACE_COINS }, { 0x200010, 0x200011, SETA_PORTS, SETA_RACE_SERVICE },
	{ 0x200010, 0x200011, SETA_RACE_OUT, 0 }, { 0x300000, 0x300001, SETA_DOG, 0 }, { 0x500000, 0x500003, SETA_RACE_SWITCHES, 0 },
	{ 0x800000, 0x80001F, SETA_CLOCK, 0 }, { 0x900000, 0x903FFF, SETA_SOUND, 0 }, { 0xA00000, 0xA00005, SETA_CONTROL, 0 },
	{ 0xB00000, 0xB03FFF, SETA_MAP, 0 }, { 0xC00000, 0xC00001, SETA_FLAG, 0 }, { 0xD00000, 0xD005FF, SETA_LINES, 0 },
	{ 0xD00600, 0xD00607, SETA_PLACE, 0 }, { 0xE00000, 0xE03FFF, SETA_CODES, 0 }, { 0xFFC000, 0xFFFFFF, SETA_WORK, 0 },
	{ 0xFFC000, 0xFFFFFF, SETA_KEPT, 0 },
	{ 0 },
};
static const struct SetaArea atehate[] = {
	{ 0x900000, 0x9FFFFF, SETA_WORK, 0 }, { 0xA00000, 0xA005FF, SETA_LINES, 0 }, { 0xA00600, 0xA00607, SETA_PLACE, 0 },
	{ 0 },
};
static const struct SetaArea blandia[] = {
	{ 0x210000, 0x21FFFF, SETA_RAM, 0 }, { 0x300000, 0x30FFFF, SETA_RAM, 0 }, { 0x703C00, 0x7047FF, SETA_PALETTE2, 0 },
	{ 0x800000, 0x8005FF, SETA_LINES, 0 }, { 0x800600, 0x800607, SETA_PLACE, 0 }, { 0x880000, 0x880001, SETA_FLAG, 0 },
	{ 0x900000, 0x903FFF, SETA_CODES, 0 }, { 0xA00000, 0xA00005, SETA_CONTROL, 0 }, { 0xA80000, 0xA80005, SETA_CONTROL, 1 },
	{ 0xB00000, 0xB03FFF, SETA_MAP, 0 }, { 0xB04000, 0xB0FFFF, SETA_RAM, 0 }, { 0xB80000, 0xB83FFF, SETA_MAP, 1 }, { 0xB84000, 0xB8FFFF, SETA_RAM, 0 },
	{ 0xE00000, 0xE00001, SETA_ACK, 2 }, { 0xF00000, 0xF00001, SETA_ACK, 4 },
	{ 0 },
};
static const struct SetaArea blandiap[] = {
	{ 0x210000, 0x21FFFF, SETA_RAM, 0 }, { 0x300000, 0x30FFFF, SETA_RAM, 0 }, { 0x703C00, 0x7047FF, SETA_PALETTE2, 0 },
	{ 0x804000, 0x80FFFF, SETA_RAM, 0 }, { 0x884000, 0x88FFFF, SETA_RAM, 0 }, { 0xE00000, 0xE00001, SETA_ACK, 2 }, { 0xF00000, 0xF00001, SETA_ACK, 4 },
	{ 0 },
};
static const struct SetaArea blockcar[] = {
	{ 0x200001, 0x200001, SETA_ACK_ZERO, 3 }, { 0x400001, 0x400001, SETA_LOCKS, 0 },
	{ 0 },
};
static const struct SetaArea blockcarb[] = {  // the copies' sound is another board's
	{ 0x500009, 0x500009, SETA_OKI, 0 }, { 0x50000D, 0x50000D, SETA_LATCH, 0 },
	{ 0 },
};
static const struct SetaArea daioh[] = {
	{ 0x100000, 0x10FFFF, SETA_WORK, 0 }, { 0x500001, 0x500001, SETA_LOCKS, 0 }, { 0x500006, 0x500007, SETA_PORTS, SETA_EXTRA },
	{ 0x700400, 0x700FFF, SETA_PALETTE, 0 }, { 0x701000, 0x70FFFF, SETA_RAM, 0 }, { 0x804000, 0x80FFFF, SETA_RAM, 0 },
	{ 0x884000, 0x88FFFF, SETA_RAM, 0 }, { 0xB04000, 0xB13FFF, SETA_RAM, 0 }, { 0xC00000, 0xC03FFF, SETA_SOUND, 0 },
	{ 0 },
};
static const struct SetaArea daiohp[] = {
	{ 0x080000, 0x0FFFFF, SETA_ROM, 0 }, { 0x180000, 0x1FFFFF, SETA_ROM, 2 }, { 0x500001, 0x500001, SETA_LOCKS, 0 },
	{ 0x500006, 0x500007, SETA_PORTS, SETA_EXTRA }, { 0x701000, 0x70FFFF, SETA_RAM, 0 }, { 0x804000, 0x80FFFF, SETA_RAM, 0 },
	{ 0x884000, 0x88FFFF, SETA_RAM, 0 }, { 0xB04000, 0xB13FFF, SETA_RAM, 0 },
	{ 0 },
};
static const struct SetaArea drgnunit[] = {
	{ 0x500001, 0x500001, SETA_LOCKS, 0 }, { 0x500003, 0x500003, SETA_ORDER, 0 }, { 0x800000, 0x800005, SETA_CONTROL, 0 },
	{ 0x900000, 0x903FFF, SETA_MAP, 0 }, { 0xF00000, 0xF0FFFF, SETA_WORK, 0 }, { 0xFFC000, 0xFFFFFF, SETA_RAM, 0 },
	{ 0 },
};
static const struct SetaArea extdwnhl[] = {
	{ 0x200000, 0x20FFFF, SETA_WORK, 0 }, { 0x210000, 0x23FFFF, SETA_RAM, 0 }, { 0x400008, 0x40000B, SETA_SWITCHES, 0 },
	{ 0x40000C, 0x40000D, SETA_DOG, 0 }, { 0x600400, 0x600FFF, SETA_PALETTE, 0 }, { 0x601000, 0x610FFF, SETA_RAM, 0 },
	{ 0x804000, 0x80FFFF, SETA_RAM, 0 }, { 0x884000, 0x88FFFF, SETA_RAM, 0 }, { 0xB04000, 0xB13FFF, SETA_RAM, 0 },
	{ 0xE00000, 0xE03FFF, SETA_SOUND, 0 },
	{ 0 },
};
static const struct SetaArea jjsquawb[] = {
	{ 0x200000, 0x20FFFF, SETA_WORK, 0 }, { 0x210000, 0x21FFFF, SETA_RAM, 0 }, { 0x300000, 0x30FFFF, SETA_RAM, 0 },
	{ 0x500001, 0x500001, SETA_LOCKS, 0 }, { 0x700000, 0x70FFFF, SETA_RAM, 0 }, { 0x70B400, 0x70BFFF, SETA_PALETTE, 0 },
	{ 0x800000, 0x803FFF, SETA_MAP, 0 }, { 0x804000, 0x807FFF, SETA_MAP, 1 }, { 0x884000, 0x88FFFF, SETA_RAM, 0 },
	{ 0x908000, 0x908005, SETA_CONTROL, 0 }, { 0x909000, 0x909005, SETA_CONTROL, 1 }, { 0xA0A000, 0xA0A5FF, SETA_LINES, 0 },
	{ 0xA0A600, 0xA0A607, SETA_PLACE, 0 }, { 0xB0C000, 0xB0FFFF, SETA_CODES, 0 }, { 0xC00000, 0xC03FFF, SETA_SOUND, 0 },
	{ 0 },
};
static const struct SetaArea kamenrid[] = {
	{ 0x500000, 0x500003, SETA_PORTS, SETA_P1 }, { 0x500004, 0x500007, SETA_SWITCHES, 0 }, { 0x500008, 0x500009, SETA_PORTS, SETA_COINS },
	{ 0x50000C, 0x50000D, SETA_DOG, 0 }, { 0x600001, 0x600001, SETA_COUNTERS, 0 }, { 0x600003, 0x600003, SETA_ORDER, 0 },
	{ 0x600004, 0x600005, SETA_ACK, 2 }, { 0x600006, 0x600007, SETA_ACK, 4 }, { 0x701000, 0x703FFF, SETA_RAM, 0 }, { 0x804000, 0x807FFF, SETA_RAM, 0 },
	{ 0x884000, 0x887FFF, SETA_RAM, 0 }, { 0xB04000, 0xB07FFF, SETA_RAM, 0 }, { 0xC00000, 0xC00007, SETA_TIMER, 0 },
	{ 0xD00000, 0xD03FFF, SETA_SOUND, 0 },
	{ 0 },
};
static const struct SetaArea krzybowl[] = {
	{ 0x800000, 0x800FFF, SETA_RAM, 0 }, { 0x600000, 0x60000F, SETA_DIALS, 0 },
	{ 0 },
};
static const struct SetaArea keroppi[] = {
	{ 0x800000, 0x800FFF, SETA_RAM, 0 }, { 0x100000, 0x100001, SETA_WORDS, 0 }, { 0x200000, 0x200001, SETA_WORDS_START, 0 }, { 0x500004, 0x500005, SETA_PRIZE_COINS, 0 },
	{ 0x900002, 0x900003, SETA_PRIZE, 0 },
	{ 0 },
};
static const struct SetaArea madshark[] = {
	{ 0x500000, 0x500005, SETA_PORTS, SETA_P1 }, { 0x500008, 0x50000B, SETA_SWITCHES, 0 }, { 0x50000C, 0x50000D, SETA_DOG, 0 },
	{ 0x600001, 0x600001, SETA_LOCKS, 0 }, { 0x600003, 0x600003, SETA_ORDER, 0 }, { 0x600004, 0x600005, SETA_ACK, 2 },
	{ 0x600006, 0x600007, SETA_ACK, 4 }, { 0xC00000, 0xC00007, SETA_TIMER, 0 }, { 0xD00000, 0xD03FFF, SETA_SOUND, 0 },
	{ 0 },
};
static const struct SetaArea madsharkbl[] = {
	{ 0x100001, 0x100001, SETA_OKI, 0 }, { 0x500000, 0x500005, SETA_PORTS, SETA_P1 }, { 0x500008, 0x50000B, SETA_SWITCHES, 0 },
	{ 0x50000D, 0x50000D, SETA_VOICES, 0 }, { 0x600001, 0x600001, SETA_LOCKS, 0 }, { 0x600003, 0x600003, SETA_ORDER, 0 },
	{ 0x600004, 0x600005, SETA_ACK, 2 }, { 0x600006, 0x600007, SETA_ACK, 4 },
	{ 0 },
};
static const struct SetaArea magspeed[] = {
	{ 0x500000, 0x500005, SETA_PORTS, SETA_P1 }, { 0x500008, 0x50000B, SETA_SWITCHES, 0 }, { 0x50000C, 0x50000D, SETA_DOG, 0 },
	{ 0x500011, 0x500011, SETA_COUNTERS, 0 }, { 0x500015, 0x500015, SETA_ORDER, 0 }, { 0x500018, 0x500019, SETA_ACK, 2 },
	{ 0x50001C, 0x50001D, SETA_ACK, 4 }, { 0x701000, 0x703FFF, SETA_RAM, 0 }, { 0x804000, 0x807FFF, SETA_RAM, 0 }, { 0x884000, 0x887FFF, SETA_RAM, 0 },
	{ 0xB04000, 0xB07FFF, SETA_RAM, 0 }, { 0xC00000, 0xC00007, SETA_TIMER, 0 }, { 0xD00000, 0xD03FFF, SETA_SOUND, 0 },
	{ 0 },
};
static const struct SetaArea msgundam[] = {
	{ 0x200000, 0x27FFFF, SETA_WORK, 0 }, { 0x400000, 0x400001, SETA_ACK, 2 }, { 0x400004, 0x400005, SETA_ACK, 4 },
	{ 0x500001, 0x500001, SETA_LOCKS, 0 }, { 0x500005, 0x500005, SETA_ORDER, 0 }, { 0x800000, 0x8005FF, SETA_LINES, 0 },
	{ 0x800600, 0x800607, SETA_PLACE, 0 }, { 0x880000, 0x880001, SETA_FLAG, 0 }, { 0x900000, 0x903FFF, SETA_CODES, 0 },
	{ 0xA00000, 0xA03FFF, SETA_MAP, 0 }, { 0xA80000, 0xA83FFF, SETA_MAP, 1 }, { 0xB00000, 0xB00005, SETA_CONTROL, 0 },
	{ 0xB80000, 0xB80005, SETA_CONTROL, 1 }, { 0xD00000, 0xD00007, SETA_TIMER, 0 },
	{ 0 },
};
static const struct SetaArea msgundamb[] = {
	{ 0x400000, 0x400001, SETA_ACK, 2 }, { 0x400004, 0x400005, SETA_ACK, 4 }, { 0xD00000, 0xD00007, SETA_TIMER, 0 },
	{ 0 },
};
static const struct SetaArea oisipuzl[] = {
	{ 0x200000, 0x20FFFF, SETA_WORK, 0 }, { 0x300000, 0x300003, SETA_SWITCHES, 0 }, { 0x500001, 0x500001, SETA_LOCKS, 0 },
	{ 0x700000, 0x703FFF, SETA_SOUND, 0 }, { 0xC00400, 0xC00FFF, SETA_PALETTE, 0 },
	{ 0 },
};
static const struct SetaArea triplfun[] = {
	{ 0x200000, 0x20FFFF, SETA_WORK, 0 }, { 0x300000, 0x300003, SETA_SWITCHES, 0 }, { 0x500001, 0x500001, SETA_LOCKS, 0 },
	{ 0x500007, 0x500007, SETA_OKI, 0 }, { 0xC00400, 0xC00FFF, SETA_PALETTE, 0 },
	{ 0 },
};
static const struct SetaArea pairlove[] = {
	{ 0x400001, 0x400001, SETA_LOCKS, 0 }, { 0x900000, 0x9001FF, SETA_PAIRS, 0 }, { 0xB00000, 0xB00FFF, SETA_PALETTE, 0 },
	{ 0 },
};
static const struct SetaArea orbs[] = {
	{ 0x800000, 0x800FFF, SETA_RAM, 0 },
	{ 0 },
};
static const struct SetaArea rezon[] = {
	{ 0x500004, 0x500005, SETA_ACK, 2 }, { 0x701000, 0x70FFFF, SETA_RAM, 0 }, { 0x804000, 0x80FFFF, SETA_RAM, 0 }, { 0x884000, 0x88FFFF, SETA_RAM, 0 },
	{ 0 },
};
static const struct SetaArea thunderl[] = {
	{ 0x200000, 0x200001, SETA_ACK_BOTH, 2 }, { 0x400000, 0x41FFFF, SETA_LOGIC_SET, 0 }, { 0x500001, 0x500001, SETA_LOCKS, 0 },
	{ 0xB0000C, 0xB0000D, SETA_LOGIC, 0 }, { 0xFFC000, 0xFFFFFF, SETA_WORK, 0 },
	{ 0 },
};
static const struct SetaArea thunderlbl[] = {
	{ 0x200000, 0x200001, SETA_ACK_BOTH, 2 }, { 0x500001, 0x500001, SETA_LOCKS, 0 }, { 0xB00008, 0xB00008, SETA_LATCH_HIGH, 0 },
	{ 0xB0000C, 0xB0000D, SETA_PLACE_HIGH, 0 }, { 0xFFC000, 0xFFFFFF, SETA_WORK, 0 },
	{ 0 },
};
static const struct SetaArea umanclub[] = {
	{ 0x200000, 0x20FFFF, SETA_WORK, 0 }, { 0x300000, 0x300FFF, SETA_PALETTE, 0 }, { 0x500001, 0x500001, SETA_LOCKS, 0 },
	{ 0xC00000, 0xC03FFF, SETA_SOUND, 0 },
	{ 0 },
};
static const struct SetaArea utoukond[] = {
	{ 0x500001, 0x500001, SETA_LOCKS, 0 }, { 0xC00001, 0xC00001, SETA_LATCH, 0 },
	{ 0 },
};
static const struct SetaArea wiggie[] = {
	{ 0x200000, 0x200001, SETA_ACK_BOTH, 2 }, { 0x500001, 0x500001, SETA_LOCKS, 0 }, { 0xB00008, 0xB00008, SETA_LATCH_HIGH, 0 },
	{ 0xFFC000, 0xFFFFFF, SETA_WORK, 0 },
	{ 0 },
};
static const struct SetaArea wits[] = {
	{ 0x200000, 0x200001, SETA_ACK_BOTH, 2 }, { 0x500001, 0x500001, SETA_LOCKS, 0 }, { 0xB00008, 0xB0000B, SETA_PORTS, SETA_P3 },
	{ 0xE04000, 0xE07FFF, SETA_RAM, 0 }, { 0xFFC000, 0xFFFFFF, SETA_WORK, 0 },
	{ 0 },
};
static const struct SetaArea zingzip[] = {
	{ 0x210000, 0x21FFFF, SETA_RAM, 0 }, { 0x300000, 0x30FFFF, SETA_RAM, 0 }, { 0x701000, 0x70FFFF, SETA_RAM, 0 }, { 0x804000, 0x80FFFF, SETA_RAM, 0 },
	{ 0x884000, 0x88FFFF, SETA_RAM, 0 }, { 0xE00000, 0xE00001, SETA_DOG, 0 },
	{ 0 },
};
static const struct SetaArea timer[] = {
	{ 0xD00000, 0xD00007, SETA_TIMER, 0 }, { 0xF00000, 0xF00001, SETA_ACK, 4 },
	{ 0 },
};
static const struct SetaArea guns[] = {
	{ 0x300000, 0x30FFFF, SETA_KEPT, 0 }, { 0xF00000, 0xF00001, SETA_GUN_SET, 0 }, { 0xF00002, 0xF00003, SETA_GUN, 0 },
	{ 0 },
};
static const struct SetaArea crazyfgt[] = {
	{ 0x400000, 0x40FFFF, SETA_WORK, 0 }, { 0x610000, 0x610005, SETA_PORTS, SETA_FIGHT_COINS }, { 0x620001, 0x620001, SETA_COUNTERS, 0 },
	{ 0x620003, 0x620003, SETA_ONE_LINE, 0 }, { 0x630000, 0x630003, SETA_SWITCHES, 0 }, { 0x640400, 0x640FFF, SETA_PALETTE, 0 },
	{ 0x650000, 0x650003, SETA_OPL, 0 }, { 0x658001, 0x658001, SETA_OKI, 0 }, { 0x670000, 0x670001, SETA_ACK_BOTH, 1 },
	{ 0x800000, 0x803FFF, SETA_MAP, 1 }, { 0x880000, 0x883FFF, SETA_MAP, 0 }, { 0x900000, 0x900005, SETA_CONTROL, 1 },
	{ 0x980000, 0x980005, SETA_CONTROL, 0 },
	{ 0 },
};
static const struct SetaArea jockeyc[] = {
	{ 0x600000, 0x600003, SETA_ONES, 0 },
	{ 0 },
};
static const struct SetaArea inttoote[] = {
	{ 0x700000, 0x700101, SETA_SIX, 0 },
	{ 0 },
};
static const struct SetaArea setaroul[] = {
	{ 0xC00000, 0xC03FFF, SETA_WORK, 0 }, { 0xC00000, 0xC03FFF, SETA_KEPT, 0 }, { 0xCC0000, 0xCC001F, SETA_CLOCK, 0 }, { 0xD00000, 0xD00001, SETA_DOG, 0 },
	{ 0xD40000, 0xD4001F, SETA_TABLE, 0 }, { 0xDC0000, 0xDC3FFF, SETA_SOUND, 0 }, { 0xE00000, 0xE03FFF, SETA_MAP, 0 },
	{ 0xE40000, 0xE40005, SETA_CONTROL, 0 }, { 0xF00000, 0xF03FFF, SETA_CODE_BYTES, 0 }, { 0xF40000, 0xF40BFF, SETA_LINE_BYTES, 0 },
	{ 0xF40C00, 0xF40C11, SETA_PLACE_BYTES, 0 },
	{ 0 },
};

// name, maps, the 68000's clock, picture rate, the X1-010's clock, interrupts, colors, what else it has, what is seen, sprites and layers to the right
const struct SetaMachine setaMachines[] = {
	{ "atehate", { early, atehate }, MHZ_16, 600000, MHZ_16, SETA_TWICE_1_2, 0, SETA_NO_LAYERS, 0, 0, 8, 384, 240, 0, 0, 0, 0 },
	{ "blandia", { panel, usual, blandia }, MHZ_16, 600000, MHZ_16, SETA_TWICE_2_4, 0, SETA_SIX_OR_FOUR,
		SETA_HOLDS | SETA_COPIES | SETA_COPIES_FIRST | SETA_BANKS, 0, 8, 384, 240, 0, 8, -2, 6 },
	{ "blandiap", { panel, standard, usual, blandiap }, MHZ_16, 600000, MHZ_16, SETA_TWICE_2_4, 0, SETA_SIX_OR_FOUR,
		SETA_HOLDS | SETA_COPIES | SETA_COPIES_FIRST | SETA_BANKS, 0, 8, 384, 240, 0, 8, -2, 6 },
	{ "blockcar", { late, blockcar }, MHZ_16 / 2, 600000, MHZ_16, SETA_BLANK, 3, SETA_NO_LAYERS, SETA_HOLDS, 0, 8, 384, 240, 0, 0, 0, 0 },
	{ "blockcarb", { late, blockcar, blockcarb }, MHZ_16 / 2, 600000, 0, SETA_BLANK, 3, SETA_NO_LAYERS, SETA_HOLDS | SETA_NO_SOUND, 0, 8, 384, 240, 0, 0, 0, 0 },
	{ "daioh", { panel, standard, daioh }, MHZ_16, 574200, MHZ_16, SETA_TWICE_1_2, 0, SETA_FOURS, 0, 0, 8, 384, 240, 0, 0, -2, -2 },
	{ "daiohp", { panel, standard, usual, daiohp }, MHZ_16, 574200, MHZ_16, SETA_TWICE_1_2, 0, SETA_FOURS, 0, 0, 8, 384, 240, 0, 0, -2, -2 },
	{ "drgnunit", { early, drgnunit }, MHZ_16 / 2, 600000, MHZ_16, SETA_TWICE_1_2, 0, SETA_ONE_LAYER, SETA_COPIES, 0, 8, 384, 240, 2, 2, -2, -2 },
	{ "stg", { early, drgnunit }, MHZ_16 / 2, 600000, MHZ_16, SETA_TWICE_1_2, 0, SETA_ONE_LAYER, SETA_COPIES, 0, 8, 384, 240, 0, 0, -2, -2 },
	{ "qzkklogy", { early, drgnunit }, MHZ_16 / 2, 600000, MHZ_16, SETA_TWICE_1_2, 0, SETA_ONE_LAYER, SETA_COPIES, 0, 8, 384, 240, 1, 1, -1, -1 },
	{ "qzkklgy2", { early, drgnunit }, MHZ_16, 600000, MHZ_16, SETA_TWICE_1_2, 0, SETA_ONE_LAYER, SETA_COPIES, 0, 8, 384, 240, 0, 0, -1, -3 },
	{ "eightfrc", { panel, standard, usual, zingzip }, MHZ_16, 600000, MHZ_16, SETA_TWICE_1_2, 0, SETA_FOURS, SETA_BANKS, 0, 16, 384, 224, 3, 4, 0, 0 },
	{ "extdwnhl", { panel, standard, extdwnhl }, MHZ_16, 600000, MHZ_16, SETA_TWICE_1_2, 0, SETA_SIX_AND_FOUR,
		SETA_TWO_SPEAKERS, 0, 8, 320, 240, 0, 0, -2, -2 },
	{ "gundhara", { panel, standard, usual, zingzip, timer }, MHZ_16, 600000, MHZ_16, SETA_TWICE_1_2, 0, SETA_SIXES_BY_64, 0, 0, 8, 384, 240, 0, 0, 0, 0 },
	{ "zombraid", { panel, standard, usual, zingzip, guns }, MHZ_16, 600000, MHZ_16, SETA_TWICE_1_2, 0, SETA_SIXES_BY_64,
		SETA_LONG_BANKS, 0, 8, 384, 240, 0, 0, -2, -2 },
	{ "jjsquawk", { panel, standard, usual, zingzip }, MHZ_16, 600000, MHZ_16, SETA_TWICE_1_2, 0, SETA_SIXES, 0, 0, 8, 384, 240, 1, 1, -1, -1 },
	{ "jjsquawb", { panel, jjsquawb }, MHZ_16, 600000, MHZ_16, SETA_TWICE_1_2, 0, SETA_SIXES_APART, 0, 0, 8, 384, 240, 1, 1, -1, -1 },
	{ "kamenrid", { standard, usual, kamenrid }, MHZ_16, 600000, MHZ_16, SETA_BLANK, 2, SETA_FOURS, SETA_HOLDS, 0, 8, 384, 240, 0, 0, -2, -2 },
	{ "madshark", { standard, usual, madshark }, MHZ_16, 600000, MHZ_16, SETA_BLANK, 2, SETA_SIXES, SETA_HOLDS, 0, 16, 384, 224, 0, 0, 0, 0 },
	{ "madsharkbl", { standard, usual, madsharkbl }, MHZ_16, 600000, 0, SETA_BLANK, 2, SETA_SIXES, SETA_HOLDS | SETA_NO_SOUND, 0, 16, 384, 224, 0, 0, 0, 0 },
	{ "magspeed", { standard, usual, magspeed }, MHZ_16, 600000, MHZ_16, SETA_BLANK, 2, SETA_FOURS, SETA_HOLDS, 0, 8, 384, 240, 0, 0, -2, -2 },
	{ "orbs", { late, orbs }, MHZ_14 / 2, 600000, MHZ_14, SETA_TWICE_1_2, 0, SETA_NO_LAYERS, SETA_TWO_SPEAKERS, 8, 8, 304, 240, 0, 0, 0, 0 },
	{ "keroppi", { late, keroppi }, MHZ_14 / 2, 600000, MHZ_14, SETA_TWICE_1_2, 0, SETA_NO_LAYERS, SETA_TWO_SPEAKERS, 0, 8, 320, 240, 0, 0, 0, 0 },
	{ "krzybowl", { late, krzybowl }, MHZ_14, 600000, MHZ_14, SETA_TWICE_1_2, 0, SETA_NO_LAYERS, 0, 8, 8, 304, 240, 0, 0, 0, 0 },
	{ "msgundam", { panel, usual, msgundam }, MHZ_16, 566600, MHZ_16, SETA_BLANK, 2, SETA_FOURS, SETA_HOLDS | SETA_COPIES, 0, 8, 384, 240, 0, 0, -2, -2 },
	{ "msgundamb", { panel, standard, usual, msgundamb }, MHZ_16, 566600, MHZ_16, SETA_BLANK, 2, SETA_FOURS,
		SETA_HOLDS | SETA_COPIES, 0, 8, 384, 240, 0, 0, -2, -2 },
	{ "oisipuzl", { panel, standard, oisipuzl }, MHZ_16, 600000, MHZ_16, SETA_TWICE_1_2, 0, SETA_FOURS,
		SETA_TURNED | SETA_TWO_SPEAKERS, 0, 16, 320, 224, 1, 1, -1, -1 },
	{ "triplfun", { panel, standard, triplfun }, MHZ_16, 600000, 0, SETA_BLANK, 3, SETA_FOURS,
		SETA_TURNED | SETA_TWO_SPEAKERS | SETA_NO_SOUND, 0, 16, 320, 224, 1, 1, -1, -1 },
	{ "rezon", { panel, standard, usual, rezon }, MHZ_16, 574200, MHZ_16, SETA_BLANK, 2, SETA_FOURS, SETA_HOLDS, 0, 8, 384, 240, 0, 0, -2, -2 },
	{ "thunderl", { early, thunderl }, MHZ_16 / 2, 600000, MHZ_16, SETA_BLANK, 2, SETA_NO_LAYERS, SETA_HOLDS, 0, 8, 384, 240, 0, 0, 0, 0 },
	{ "thunderlbl", { early, thunderlbl }, MHZ_16 / 2, 600000, 0, SETA_BLANK, 2, SETA_NO_LAYERS, SETA_HOLDS | SETA_NO_SOUND, 0, 8, 384, 240, 0, 0, 0, 0 },
	{ "wits", { early, wits }, MHZ_16 / 2, 600000, MHZ_16, SETA_BLANK, 2, SETA_NO_LAYERS, SETA_HOLDS, 0, 8, 384, 240, 0, 0, 0, 0 },
	{ "wiggie", { early, wiggie }, MHZ_16 / 2, 600000, 0, SETA_BLANK, 2, SETA_NO_LAYERS, SETA_HOLDS | SETA_NO_SOUND, 0, 8, 384, 240, 0, 0, 0, 0 },
	{ "superbar", { early, wiggie }, MHZ_16 / 2, 600000, 0, SETA_BLANK, 2, SETA_NO_LAYERS, SETA_HOLDS | SETA_NO_SOUND, 0, 8, 384, 240, 0, 0, 0, 0 },
	{ "umanclub", { panel, standard, umanclub }, MHZ_16, 600000, MHZ_16, SETA_BLANK, 3, SETA_NO_LAYERS, 0, 0, 8, 384, 240, 0, 0, 0, 0 },
	{ "utoukond", { panel, standard, usual, utoukond }, MHZ_16, 600000, MHZ_16, SETA_TWICE_1_2, 0, SETA_FOURS, 0, 0, 16, 384, 224, 0, 0, -2, 0 },
	{ "wrofaero", { panel, standard, usual, zingzip, timer }, MHZ_16, 600000, MHZ_16, SETA_BLANK, 2, SETA_FOURS, 0, 0, 8, 384, 240, 0, 0, 0, 0 },
	{ "zingzip", { panel, standard, usual, zingzip }, MHZ_16, 574200, MHZ_16, SETA_BLANK, 3, SETA_SIX_AND_FOUR, 0, 0, 8, 384, 240, 0, 0, -1, -2 },
	{ "pairlove", { late, pairlove }, MHZ_16 / 2, 600000, MHZ_16, SETA_TWICE_1_2, 0, SETA_NO_LAYERS, 0, 0, 8, 384, 240, 0, 0, 0, 0 },
	{ "crazyfgt", { standard, crazyfgt }, MHZ_16, 591851, 0, SETA_BLANK, 1, SETA_SIXES_BY_64_OTHER,
		SETA_HOLDS | SETA_NO_SOUND, 0, 16, 384, 224, 0, 0, -2, 0 },
	{ "jockeyc", { races, jockeyc }, MHZ_16 / 2, 600000, MHZ_16, SETA_RACE, 0, SETA_ONE_LAYER, SETA_TWO_SPEAKERS, 0, 8, 384, 240, 0, 0, -2, 126 },
	{ "inttoote", { races, inttoote }, MHZ_16, 600000, MHZ_16, SETA_RACE, 0, SETA_ONE_LAYER, SETA_TWO_SPEAKERS, 0, 8, 384, 240, 0, 0, -2, 0 },
	{ "setaroul", { setaroul }, MHZ_16 / 2, 600000, MHZ_16, SETA_EVERY_32, 0, SETA_ONE_OF_8,
		SETA_TWO_SPEAKERS | SETA_COPIES, 0, 8, 384, 240, 7, 0, 5, 0 },
};
const unsigned setaMachineCount = sizeof(setaMachines) / sizeof(setaMachines[0]);
