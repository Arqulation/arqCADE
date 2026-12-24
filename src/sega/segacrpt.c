/* Copyright (c) Nicola Salmoria, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause
 * Ported from MAME (src/devices/machine/segacrpt_device.cpp, BSD-3-Clause) */

#include "segacrpt.h"

#include <stddef.h>

// A letter for each of 16 addresses' opcode and data, one after the other: which of the six orders bits 3, 5 and 7 come in (eight letters
// each), and which of them are turned over.
static const struct {
	uint16_t chip[4];
	char ways[33];
} chips[] = {
	{ { 5006, 5096, 5111 }, "dArrLLddAdmMdmdLrMMALrAUMmUmmULA" },
	{ { 5010 }, "WrrWmmhWJrmJmmmANmNAhhWmJNANhhJm" },
	{ { 5013 }, "VLhNfqVLhNVLfqhNhNVLVLfqfqfqhNVL" },
	{ { 5014 }, "cLVmrHcLVmcLrHVmrHcLcLVmcLVmVmrH" },
	{ { 5015 }, "iHiHiHdWdWiHdWrNiHdWdWiHdWrNiHdW" },
	{ { 5018 }, "lVaVVVVallVVaaVValaLuaLaallludaA" },
	{ { 5028 }, "rNHgHgrNXerNHgHgrNrNHgHgrNXerNrN" },
	{ { 5033 }, "jNjrNddrjNNNddWWkjrjkkrkWjkWWkWW" },
	{ { 5041 }, "rNdNjrddjNNrWjWWNNdNmjmdjmmmWjmW" },
	{ { 5048, 5133 }, "dGdVmdGdLGVLmGLGmmuVuuuummVLGmLG" },
	{ { 5051 }, "ZWsNWTTWZssNTTTNZnnsTNnNZsnsTTZN" },
	{ { 5061 }, "TTsZsZmKTFsZsKKZFTsmKZsKFFsZsTKm" },
	{ { 5064 }, "VmZViKKmvvZvvKvvKVVKKmKKiKvmKKvv" },
	{ { 5065, 5099 }, "OkCCORttOCbCORttbOtkbRbkCCtCRkRt" },
	{ { 5084 }, "jOEOOqOEZZVZqqZZVOEEOqOEZjZEjqEZ" },
	{ { 5093 }, "WWpbWWOOWibiOObOiEEEOWEbiEEiOWEb" },
	{ { 5098 }, "ZuPVNjVjVuPPNVVVuuZjVNVjVVVVNNZj" },
	{ { 5102 }, "VdrGPPrGjjrdjjrPdVGrPVPrjVjjVVPj" },
	{ { 5110 }, "dggdtggtgJgKKgKtdJJdRRdRRJRKKRKR" },
	{ { 5128 }, "HrjHLrjLHHLLLLHLHLLHLWjjWHLfWHHf" },
	{ { 5132 }, "iUiUHHZUiriZrHZHriUiUUHUNNNZNHNH" },
	{ { 5135 }, "VWVNWVVNWNNNWNNjeVeVeVVjreerrejr" },
	{ { 5155 }, "CsCOjWOWCjOOWjOjsseOeWWWsCOesWOe" },
};
static const uint8_t orders[6][3] = { { 3, 5, 7 }, { 3, 7, 5 }, { 5, 3, 7 }, { 5, 7, 3 }, { 7, 3, 5 }, { 7, 5, 3 } };

static uint8_t one(uint8_t from, char letter) {
	unsigned const way = (unsigned) (letter <= 'Z' ? letter - 'A' : letter - 'a' + 26);
	const uint8_t* const o = orders[way >> 3];
	uint8_t const over = (uint8_t) ((way & 1) << 3 | (way >> 1 & 1) << 5 | (way >> 2 & 1) << 7);
	return (uint8_t) (((from & 0x57) | (from >> o[0] & 1) << 3 | (from >> o[1] & 1) << 5 | (from >> o[2] & 1) << 7) ^ over);
}

int segacrptDecrypt(unsigned chip, uint8_t* rom, uint8_t* opcodes, uint32_t size) {
	const char* ways = NULL;
	for (unsigned i = 0; i < sizeof(chips) / sizeof(chips[0]); i++) {
		for (unsigned n = 0; n < 4; n++) {
			ways = chips[i].chip[n] == chip ? chips[i].ways : ways;
		}
	}
	for (uint32_t a = 0; ways && a < size; a++) {
		uint8_t const from = rom[a];
		const char* const way = ways + 2 * ((a & 1) | (a >> 4 & 1) << 1 | (a >> 8 & 1) << 2 | (a >> 12 & 1) << 3);
		opcodes[a] = one(from, way[0]);
		rom[a] = one(from, way[1]);
	}
	return ways != NULL;
}
