/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "s16cipher.h"
#include "fd1089.h"
#include "fd1094.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct Cipher {
	enum S16Cipher which;
	struct Arc68kBus* bus;
	struct S16Key* key;
	uint16_t* opcodes;
	uint32_t pages;
	struct Fd1094 fd1094;
} ciphers[2], *cipherNow = ciphers;
#define cipher (*cipherNow)

void s16CipherSide(unsigned side) {
	cipherNow = &ciphers[side & 1];
}

static uint8_t keyNow(void) {
	return cipher.key->interrupted ? cipher.fd1094.key[0] : cipher.key->key;
}

// The encrypted program is read from the ROMs' start, wherever a board puts them for data.
static void mapProgram(void) {
	uint16_t* const* const made = cipher.which == S16_FD1094 ? fd1094State(&cipher.fd1094, keyNow()) : NULL;
	for (uint32_t page = 0; page < cipher.pages; page++) {
		cipher.bus->fetch[page] = cipher.which != S16_FD1094 ? (const uint8_t*) cipher.opcodes + ((size_t) page << ARC_68K_PAGE)
			: made ? (const uint8_t*) made[page] : NULL;
	}
}

static const uint8_t* opcodePage(uint32_t page) {
	return cipher.which == S16_FD1094 ? (const uint8_t*) fd1094Page(&cipher.fd1094, keyNow(), page) : NULL;
}

static void keyChange(int change) {
	struct S16Key* const k = cipher.key;
	struct S16Key const old = *k;
	if (change == ARC_68K_KEY_RETURN) {
		k->interrupted = false;
	} else if (change == ARC_68K_KEY_INTERRUPT) {
		k->interrupted = true;
	} else {
		switch (change >> 8 & 3) {
		case 0: k->key = (uint8_t) change; break;
		case 1: k->key = (uint8_t) change, k->interrupted = false; break;
		case 2: k->interrupted = true; break;
		case 3: k->interrupted = false; break;
		}
	}
	if (old.key != k->key || old.interrupted != k->interrupted) {
		mapProgram();
	}
}

static uint16_t bytesTurned(uint16_t w) {
	w = (uint16_t) ((w & 0x5555) << 1 | (w >> 1 & 0x5555));
	w = (uint16_t) ((w & 0x3333) << 2 | (w >> 2 & 0x3333));
	return (uint16_t) ((w & 0x0F0F) << 4 | (w >> 4 & 0x0F0F));
}

bool s16CipherLoad(enum S16Cipher which, struct ArcMemory* program, struct Arc68kBus* bus, struct S16Key* key, char* problem, size_t size) {
	s16CipherFree();
	uint16_t* const words = (uint16_t*) (void*) program->data;
	uint32_t const bytes = (uint32_t) program->size;
	cipher.which = which, cipher.bus = bus, cipher.key = key, cipher.pages = bytes >> ARC_68K_PAGE;
	bus->encrypted = which != S16_PLAIN, bus->opcodes = opcodePage, bus->key = which == S16_FD1094 ? keyChange : NULL;
	if (which == S16_PLAIN) {
		return true;
	}
	const struct ArcMemory* table = arcMemory(program == arcMemory("subcpu") ? "subcpu:key" : "maincpu:key");
	table = cipherNow != ciphers ? arcMemory("subpcb:maincpu:key") : table ? table : arcMemory("subcpu:key");
	struct ArcMemory* const apart = arcMemory("maincpux");
	if (which == S16_APART ? !apart : which != S16_SWAPPED && which != S16_MOVED && (!table || table->size < 0x2000)) {
		snprintf(problem, size, "This set's %s is missing", which == S16_APART ? "second program" : "decryption key");
		return false;
	}
	if (which == S16_FD1094) {
		fd1094Load(&cipher.fd1094, words, bytes, table->data);
		return true;
	}
	cipher.opcodes = malloc(bytes);
	if (!cipher.opcodes) {
		snprintf(problem, size, "There isn't enough memory");
		return false;
	}
	if (which == S16_APART) {
		memcpy(cipher.opcodes, words, bytes);
		arcWordsToHost(apart->data, apart->size);
		memcpy(cipher.opcodes, apart->data, apart->size < bytes ? apart->size : bytes);
	} else if (which == S16_MOVED) {
		memcpy(cipher.opcodes, words, bytes);
		if (bytes >= 0x40000) {
			memcpy(cipher.opcodes, words + 0x30000 / 2, 0x10000);
		}
	} else if (which == S16_SWAPPED) {
		for (uint32_t i = 0; i < bytes / 2; i++) {
			cipher.opcodes[i] = bytesTurned(words[i]);
		}
	} else {
		fd1089Decrypt(words, cipher.opcodes, bytes, table->data, which == S16_FD1089B);
	}
	return true;
}

void s16CipherFree(void) {
	free(cipher.opcodes);
	fd1094Free(&cipher.fd1094);
	memset(&cipher, 0, sizeof(cipher));
}

void s16CipherMap(void) {
	if (cipher.which != S16_PLAIN) {
		memcpy(cipher.bus->fetch, cipher.bus->read, sizeof(cipher.bus->fetch));
		mapProgram();
	}
}

void s16CipherForget(void) {
	if (cipher.which == S16_FD1094) {
		struct Fd1094 const f = cipher.fd1094;
		fd1094Free(&cipher.fd1094);
		fd1094Load(&cipher.fd1094, f.rom, f.pages * FD1094_PAGE, f.key);
	}
}

void s16CipherReset(void) {
	*cipher.key = (struct S16Key) { 0, 0 };
	s16CipherMap();
}
