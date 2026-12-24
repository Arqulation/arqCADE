/* Copyright (c) Nicola Salmoria, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause
 * Ported from MAME (src/devices/machine/segacrp2_device.cpp, BSD-3-Clause) */

#include "segacrp2.h"

#include <stddef.h>

// For each of the 64 addresses that count (bits 14, 12, 9, 6, 3 and 0) an opcode's and a datum's: a letter for the order that bits 6, 4, 2
// and 0 come in, and a digit of 16 for which of them are turned over.
struct Key {
	uint16_t chip;
	const char* orders;
	const char* over;
};
static const struct Key keys[] = {
	{ 5136, "UUUUUUUUUUUUUUUUVVVVVVVVVVVVVVVVWWWWWWWWWWWWWWWWXXXXXXXXXXXXXXXX"
		"AAAAAAAAAAAAAABBBBBBBBBBBBBBBBCCCCCCCCCCCCCCCCDDDDDDDDDDDDDDDDEE",
		"084C2A6E195D3B7F084C2A6E195D3B7F084C2A6E195D3B7F084C2A6E195D3B7F"
		"C4A2E691D5B3F780C4A2E691D5B3F780C4A2E691D5B3F780C4A2E691D5B3F780" },
	{ 5162, "EEEEEEEEEEEEEEEFFFFFFFFFFFFFFFFGGGGGGGGGGGGGGGGHHHHHHHHHHHHHHHHI"
		"IIIIIIIIIIIIIIIJJJJJJJJJJJJJJJJKKKKKKKKKKKKKKKKLLLLLLLLLLLLLLLLM",
		"84C2A6E195D3B7F084C2A6E195D3B7F084C2A6E195D3B7F084C2A6E195D3B7F0"
		"84C2A6E195D3B7F084C2A6E195D3B7F084C2A6E195D3B7F084C2A6E195D3B7F0" },
	{ 5176, "AAAABBBBBCCCCCCDDDDDEEEEEFFFFFFGGGGGHHHHHIIIIIIJJJJJKKKKKLLLLLLM"
		"IIIIJJJJJKKKKKKLLLLLMMMMMNNNNNNOOOOOPPPPPQQQQQQRRRRRSSSSSTTTTTTU",
		"A1D782E5B0C693F4A1D782E5B0C693F4A1D782E5B0C693F4A1D782E5B0C693F4"
		"A1D782E5B0C693F4A1D782E5B0C693F4A1D782E5B0C693F4A1D782E5B0C693F4" },
	{ 5177, "AAAABBBBBCCCCCDDDDEEEEEFFFFFGGGGGHHHHHIIIIJJJJJKKKKKLLLLLMMMMMNN"
		"IIIIJJJJJKKKKKLLLLMMMMMNNNNNOOOOOPPPPPQQQQRRRRRSSSSSTTTTTUUUUUVV",
		"2ED78A1DF4A93FC69B0CE5B82ED78A1DF4A93FC69B0CE5B82ED78A1DF4A93FC6"
		"2ED78A1DF4A93FC69B0CE5B82ED78A1DF4A93FC69B0CE5B82ED78A1DF4A93FC6" },
	{ 5178, "CDFHBDFHBDFHACEGACEGACEFHBDFHBDFHBDEGACEGACEGIBDFHBDFHBDFGACEGAC"
		"KLNPJLNPJLNPIKMOIKMOIKMNPJLNPJLNPJLMOIKMOIKMOQJLNPJLNPJLNOIKMOIK",
		"0FB35916AC40F73D916A248F73D51EA24807BD51E62C807B359E62C40FB35916"
		"0FB35916AC40F73D916A248F73D51EA24807BD51E62C807B359E62C40FB35916" },
	{ 5179, "IJLNPACEGIJLNPBCEGIJLNPBCEGIJLNPBCEGIKLNPBCEGIKLNPBCEGIKLNPBDEGI"
		"HBCEGABDFHBCEGABDFHBCEGACDFHBCEGACDFHBCEGACDFHBDEGACDFHBDEGACEFH",
		"0B964FD128B56C039A47DE20B964F31A875EC039A47D128B56CF31A875E20B96"
		"C039A47DE20B96CF31A875EC039A4FD128B56CF31A87DE20B964FD128B5EC039" },
};
// The 317-0004 to 317-0007 start one further each in a key of their own
static const char laterOrders[] = "HHMBSLIXVRAXWAVPNTVUUMNKUAOSGSDFFUUNIAUSEOIFRGWKAVABGLRJRDJVAEQBNR"
	"VFDHCQSNGTLXDUDCSKSXTXDPAKFMAALWIOIGBPHLCRKPIVKACGBBDBMSQFAPRPKUB";
static const char laterOver[] = "2EA677D9964C7FE329D134FD33E5B3264F19D3F2B9F6B42BFC805B7010801B50B0"
	"AE8237747213C50AA221C3D0BAC7E89B84678DCCB0473DCA17821ACACCC4A2824";
static const uint8_t orders[24][4] = {
	{ 6, 4, 2, 0 }, { 4, 6, 2, 0 }, { 2, 4, 6, 0 }, { 0, 4, 2, 6 }, { 6, 2, 4, 0 }, { 6, 0, 2, 4 }, { 6, 4, 0, 2 }, { 2, 6, 4, 0 },
	{ 4, 2, 6, 0 }, { 4, 6, 0, 2 }, { 6, 0, 4, 2 }, { 0, 6, 4, 2 }, { 4, 0, 6, 2 }, { 0, 4, 6, 2 }, { 6, 2, 0, 4 }, { 2, 6, 0, 4 },
	{ 0, 6, 2, 4 }, { 2, 0, 6, 4 }, { 0, 2, 6, 4 }, { 4, 2, 0, 6 }, { 2, 4, 0, 6 }, { 4, 0, 2, 6 }, { 2, 0, 4, 6 }, { 0, 2, 4, 6 },
};

static uint8_t one(uint8_t from, char letter, char digit) {
	const uint8_t* const o = orders[letter - 'A'];
	unsigned const v = (unsigned) (digit <= '9' ? digit - '0' : digit - 'A' + 10);
	uint8_t const over = (uint8_t) ((v >> 3) << 6 | (v >> 2 & 1) << 4 | (v >> 1 & 1) << 2 | (v & 1));
	return (uint8_t) (((from & 0xAA) | (from >> o[0] & 1) << 6 | (from >> o[1] & 1) << 4 | (from >> o[2] & 1) << 2 | (from >> o[3] & 1)) ^ over);
}

int segacrp2Decrypt(unsigned chip, uint8_t* rom, uint8_t* opcodes) {
	const char *order = NULL, *over = NULL;
	if (chip >= 4 && chip <= 7) {
		order = laterOrders + chip - 4, over = laterOver + chip - 4;
	}
	for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		if (keys[i].chip == chip) {
			order = keys[i].orders, over = keys[i].over;
		}
	}
	for (unsigned a = 0; order && a < 0x8000; a++) {
		unsigned const n = 2 * ((a >> 14 & 1) << 5 | (a >> 12 & 1) << 4 | (a >> 9 & 1) << 3 | (a >> 6 & 1) << 2 | (a >> 3 & 1) << 1 | (a & 1));
		uint8_t const from = rom[a];
		opcodes[a] = one(from, order[n], over[n]);
		rom[a] = one(from, order[n + 1], over[n + 1]);
	}
	return order != NULL;
}
