/* Copyright (c) Nicola Salmoria, David Widel, David Haywood (MAME)
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause
 * Ported from MAME (src/devices/cpu/z80/mc8123.cpp, BSD-3-Clause), as arqGEN has it. The decryption below is MAME's, put into C. */
#include "mc8123.h"

#include <stdbool.h>

#define BIT(x, n) ((x) >> (n) & 1)

typedef uint8_t u8;
typedef uint32_t u32;

// The value's bits taken from these of it, the 7th's first.
static u8 bitswap8(u8 val, int b7, int b6, int b5, int b4, int b3, int b2, int b1, int b0) {
	return (u8) (BIT(val, b7) << 7 | BIT(val, b6) << 6 | BIT(val, b5) << 5 | BIT(val, b4) << 4 | BIT(val, b3) << 3 |
	             BIT(val, b2) << 2 | BIT(val, b1) << 1 | BIT(val, b0));
}

// The MC-8123: a Z80 with a battery-backed key of 8 KiB, a byte of it for each of 4096 groups of addresses
// for opcodes and another for data, each choosing one of a few hundred ways the byte was encrypted.

static u8 type0(u8 val, u8 param, unsigned swap)
{
	if (swap == 0) val = bitswap8(val,7,5,3,1,2,0,6,4);
	if (swap == 1) val = bitswap8(val,5,3,7,2,1,0,4,6);
	if (swap == 2) val = bitswap8(val,0,3,4,6,7,1,5,2);
	if (swap == 3) val = bitswap8(val,0,7,3,2,6,4,1,5);

	if (BIT(param,3) && BIT(val,7))
		val ^= (u8) (1u << 5 | 1u << 3 | 1u << 0);

	if (BIT(param,2) && BIT(val,6))
		val ^= (u8) (1u << 7 | 1u << 2 | 1u << 1);

	if (BIT(val,6)) val ^= (u8) (1u << 7);

	if (BIT(param,1) && BIT(val,7))
		val ^= (u8) (1u << 6);

	if (BIT(val,2)) val ^= (u8) (1u << 5 | 1u << 0);

	val ^= (u8) (1u << 4 | 1u << 3 | 1u << 1);

	if (BIT(param,2)) val ^= (u8) (1u << 5 | 1u << 2 | 1u << 0);
	if (BIT(param,1)) val ^= (u8) (1u << 7 | 1u << 6);
	if (BIT(param,0)) val ^= (u8) (1u << 5 | 1u << 0);

	if (BIT(param,0)) val = bitswap8(val,7,6,5,1,4,3,2,0);

	return val;
}


static u8 type1a(u8 val, u8 param, unsigned swap)
{
	if (swap == 0) val = bitswap8(val,4,2,6,5,3,7,1,0);
	if (swap == 1) val = bitswap8(val,6,0,5,4,3,2,1,7);
	if (swap == 2) val = bitswap8(val,2,3,6,1,4,0,7,5);
	if (swap == 3) val = bitswap8(val,6,5,1,3,2,7,0,4);

	if (BIT(param,2)) val = bitswap8(val,7,6,1,5,3,2,4,0);

	if (BIT(val,1)) val ^= (u8) (1u << 0);
	if (BIT(val,6)) val ^= (u8) (1u << 3);
	if (BIT(val,7)) val ^= (u8) (1u << 6 | 1u << 3);
	if (BIT(val,2)) val ^= (u8) (1u << 6 | 1u << 3 | 1u << 1);
	if (BIT(val,4)) val ^= (u8) (1u << 7 | 1u << 6 | 1u << 2);

	if (BIT(val,7) ^ BIT(val,2))
		val ^= (u8) (1u << 4);

	val ^= (u8) (1u << 6 | 1u << 3 | 1u << 1 | 1u << 0);

	if (BIT(param,3)) val ^= (u8) (1u << 7 | 1u << 2);
	if (BIT(param,1)) val ^= (u8) (1u << 6 | 1u << 3);

	if (BIT(param,0)) val = bitswap8(val,7,6,1,4,3,2,5,0);

	return val;
}

static u8 type1b(u8 val, u8 param, unsigned swap)
{
	if (swap == 0) val = bitswap8(val,1,0,3,2,5,6,4,7);
	if (swap == 1) val = bitswap8(val,2,0,5,1,7,4,6,3);
	if (swap == 2) val = bitswap8(val,6,4,7,2,0,5,1,3);
	if (swap == 3) val = bitswap8(val,7,1,3,6,0,2,5,4);

	if (BIT(val,2) && BIT(val,0))
		val ^= (u8) (1u << 7 | 1u << 4);

	if (BIT(val,7)) val ^= (u8) (1u << 2);
	if (BIT(val,5)) val ^= (u8) (1u << 7 | 1u << 2);
	if (BIT(val,1)) val ^= (u8) (1u << 5);
	if (BIT(val,6)) val ^= (u8) (1u << 1);
	if (BIT(val,4)) val ^= (u8) (1u << 6 | 1u << 5);
	if (BIT(val,0)) val ^= (u8) (1u << 6 | 1u << 2 | 1u << 1);
	if (BIT(val,3)) val ^= (u8) (1u << 7 | 1u << 6 | 1u << 2 | 1u << 1 | 1u << 0);

	val ^= (u8) (1u << 6 | 1u << 4 | 1u << 0);

	if (BIT(param,3)) val ^= (u8) (1u << 4 | 1u << 1);
	if (BIT(param,2)) val ^= (u8) (1u << 7 | 1u << 6 | 1u << 3 | 1u << 0);
	if (BIT(param,1)) val ^= (u8) (1u << 4 | 1u << 3);
	if (BIT(param,0)) val ^= (u8) (1u << 6 | 1u << 2 | 1u << 1 | 1u << 0);

	return val;
}

static u8 type2a(u8 val, u8 param, unsigned swap)
{
	if (swap == 0) val = bitswap8(val,0,1,4,3,5,6,2,7);
	if (swap == 1) val = bitswap8(val,6,3,0,5,7,4,1,2);
	if (swap == 2) val = bitswap8(val,1,6,4,5,0,3,7,2);
	if (swap == 3) val = bitswap8(val,4,6,7,5,2,3,1,0);

	if (BIT(val,3) || (BIT(param,1) && BIT(val,2)))
		val = bitswap8(val,6,0,7,4,3,2,1,5);

	if (BIT(val,5)) val ^= (u8) (1u << 7);
	if (BIT(val,6)) val ^= (u8) (1u << 5);
	if (BIT(val,0)) val ^= (u8) (1u << 6);
	if (BIT(val,4)) val ^= (u8) (1u << 3 | 1u << 0);
	if (BIT(val,1)) val ^= (u8) (1u << 2);

	val ^= (u8) (1u << 7 | 1u << 6 | 1u << 5 | 1u << 4 | 1u << 1);

	if (BIT(param,2)) val ^= (u8) (1u << 4 | 1u << 3 | 1u << 2 | 1u << 1 | 1u << 0);

	if (BIT(param,3))
	{
		if (BIT(param,0))
			val = bitswap8(val,7,6,5,3,4,1,2,0);
		else
			val = bitswap8(val,7,6,5,1,2,4,3,0);
	}
	else if (BIT(param,0))
	{
		val = bitswap8(val,7,6,5,2,1,3,4,0);
	}

	return val;
}

static u8 type2b(u8 val, u8 param, unsigned swap)
{
	// only 0x20 possible encryptions for this method - all others have 0x40
	// this happens because BIT(param,2) cancels the other three

	if (swap == 0) val = bitswap8(val,1,3,4,6,5,7,0,2);
	if (swap == 1) val = bitswap8(val,0,1,5,4,7,3,2,6);
	if (swap == 2) val = bitswap8(val,3,5,4,1,6,2,0,7);
	if (swap == 3) val = bitswap8(val,5,2,3,0,4,7,6,1);

	if (BIT(val,7) && BIT(val,3))
		val ^= (u8) (1u << 6 | 1u << 4 | 1u << 0);

	if (BIT(val,7)) val ^= (u8) (1u << 2);
	if (BIT(val,5)) val ^= (u8) (1u << 7 | 1u << 3);
	if (BIT(val,1)) val ^= (u8) (1u << 5);
	if (BIT(val,4)) val ^= (u8) (1u << 7 | 1u << 5 | 1u << 3 | 1u << 1);

	if (BIT(val,7) && BIT(val,5))
		val ^= (u8) (1u << 4 | 1u << 0);

	if (BIT(val,5) && BIT(val,1))
		val ^= (u8) (1u << 4 | 1u << 0);

	if (BIT(val,6)) val ^= (u8) (1u << 7 | 1u << 5);
	if (BIT(val,3)) val ^= (u8) (1u << 7 | 1u << 6 | 1u << 5 | 1u << 1);
	if (BIT(val,2)) val ^= (u8) (1u << 3 | 1u << 1);

	val ^= (u8) (1u << 7 | 1u << 3 | 1u << 2 | 1u << 1);

	if (BIT(param,3)) val ^= (u8) (1u << 6 | 1u << 3 | 1u << 1);
	if (BIT(param,2)) val ^= (u8) (1u << 7 | 1u << 6 | 1u << 5 | 1u << 3 | 1u << 2 | 1u << 1); // same as the other three combined
	if (BIT(param,1)) val ^= (u8) (1u << 7);
	if (BIT(param,0)) val ^= (u8) (1u << 5 | 1u << 2);

	return val;
}

static u8 type3a(u8 val, u8 param, unsigned swap)
{
	if (swap == 0) val = bitswap8(val,5,3,1,7,0,2,6,4);
	if (swap == 1) val = bitswap8(val,3,1,2,5,4,7,0,6);
	if (swap == 2) val = bitswap8(val,5,6,1,2,7,0,4,3);
	if (swap == 3) val = bitswap8(val,5,6,7,0,4,2,1,3);

	if (BIT(val,2)) val ^= (u8) (1u << 7 | 1u << 5 | 1u << 4);
	if (BIT(val,3)) val ^= (u8) (1u << 0);

	if (BIT(param,0)) val = bitswap8(val,7,2,5,4,3,1,0,6);

	if (BIT(val,1)) val ^= (u8) (1u << 6 | 1u << 0);
	if (BIT(val,3)) val ^= (u8) (1u << 4 | 1u << 2 | 1u << 1);

	if (BIT(param,3)) val ^= (u8) (1u << 4 | 1u << 3);

	if (BIT(val,3)) val = bitswap8(val,5,6,7,4,3,2,1,0);

	if (BIT(val,5)) val ^= (u8) (1u << 2 | 1u << 1);

	val ^= (u8) (1u << 6 | 1u << 5 | 1u << 4 | 1u << 3);

	if (BIT(param,2)) val ^= (u8) (1u << 7);
	if (BIT(param,1)) val ^= (u8) (1u << 4);
	if (BIT(param,0)) val ^= (u8) (1u << 0);

	return val;
}

static u8 type3b(u8 val, u8 param, unsigned swap)
{
	if (swap == 0) val = bitswap8(val,3,7,5,4,0,6,2,1);
	if (swap == 1) val = bitswap8(val,7,5,4,6,1,2,0,3);
	if (swap == 2) val = bitswap8(val,7,4,3,0,5,1,6,2);
	if (swap == 3) val = bitswap8(val,2,6,4,1,3,7,0,5);

	if (BIT(val,2)) val ^= (u8) (1u << 7);

	if (BIT(val,7)) val = bitswap8(val,7,6,3,4,5,2,1,0);

	if (BIT(param,3)) val ^= (u8) (1u << 7);

	if (BIT(val,4)) val ^= (u8) (1u << 6);
	if (BIT(val,1)) val ^= (u8) (1u << 6 | 1u << 4 | 1u << 2);

	if (BIT(val,7) && BIT(val,6))
		val ^= (u8) (1u << 1);

	if (BIT(val,7)) val ^= (u8) (1u << 1);

	if (BIT(param,3)) val ^= (u8) (1u << 7);
	if (BIT(param,2)) val ^= (u8) (1u << 0);

	if (BIT(param,3)) val = bitswap8(val,4,6,3,2,5,0,1,7);

	if (BIT(val,4)) val ^= (u8) (1u << 1);
	if (BIT(val,5)) val ^= (u8) (1u << 4);
	if (BIT(val,7)) val ^= (u8) (1u << 2);

	val ^= (u8) (1u << 5 | 1u << 3 | 1u << 2);

	if (BIT(param,1)) val ^= (u8) (1u << 7);
	if (BIT(param,0)) val ^= (u8) (1u << 3);

	return val;
}

static u8 decryptByte(u8 val, u8 key, bool opcode)
{
	unsigned type = 0;
	unsigned swap = 0;
	u8 param = 0;

	key ^= 0xff;

	// no encryption
	if (key == 0x00)
		return val;

	type ^= BIT(key,0) << 0;
	type ^= BIT(key,2) << 0;
	type ^= BIT(key,0) << 1;
	type ^= BIT(key,1) << 1;
	type ^= BIT(key,2) << 1;
	type ^= BIT(key,4) << 1;
	type ^= BIT(key,4) << 2;
	type ^= BIT(key,5) << 2;

	swap ^= BIT(key,0) << 0;
	swap ^= BIT(key,1) << 0;
	swap ^= BIT(key,2) << 1;
	swap ^= BIT(key,3) << 1;

	param ^= BIT(key,0) << 0;
	param ^= BIT(key,0) << 1;
	param ^= BIT(key,2) << 1;
	param ^= BIT(key,3) << 1;
	param ^= BIT(key,0) << 2;
	param ^= BIT(key,1) << 2;
	param ^= BIT(key,6) << 2;
	param ^= BIT(key,1) << 3;
	param ^= BIT(key,6) << 3;
	param ^= BIT(key,7) << 3;

	if (!opcode)
	{
		param ^= (1u << 0);
		type ^= (1u << 0);
	}

	switch (type)
	{
		default:
		case 0: return type0(val, param, swap);
		case 1: return type0(val, param, swap);
		case 2: return type1a(val, param, swap);
		case 3: return type1b(val, param, swap);
		case 4: return type2a(val, param, swap);
		case 5: return type2b(val, param, swap);
		case 6: return type3a(val, param, swap);
		case 7: return type3b(val, param, swap);
	}
}


static u8 mc8123Byte(const u8* key, u32 addr, u8 val, bool opcode)
{
	// pick the translation table from bits fd57 of the address
	u32 const table = BIT(addr, 15) << 11 | BIT(addr, 14) << 10 | BIT(addr, 13) << 9 | BIT(addr, 12) << 8 | BIT(addr, 11) << 7 | BIT(addr, 10) << 6 |
	                  BIT(addr, 8) << 5 | BIT(addr, 6) << 4 | BIT(addr, 4) << 3 | BIT(addr, 2) << 2 | BIT(addr, 1) << 1 | BIT(addr, 0);

	return decryptByte(val, key[table | (opcode ? 0x0000 : 0x1000)], opcode);
}


void mc8123Decrypt(const u8* key, u8* rom, u8* opcodes, u32 length) {
	for (u32 i = 0; i < length; i++) {
		// (the banks from $10000 as the CPU sees them, at $8000)
		u32 const address = i >= 0xc000 ? (i & 0x3fff) | 0x8000 : i;
		u8 const src = rom[i];
		opcodes[i] = mc8123Byte(key, address, src, true);
		rom[i] = mc8123Byte(key, address, src, false);
	}
}
