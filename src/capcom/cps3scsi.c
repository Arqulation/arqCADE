/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "cps3scsi.h"

#include <string.h>

enum { AUX_READY = 0x01, AUX_COMMAND = 0x10, AUX_BUSY = 0x20, AUX_IRQ = 0x80 };
enum { R_COUNT = 0x12, R_TARGET = 0x15, R_LUN = 0x0F, R_PHASE = 0x10, R_CDB = 0x03, R_STATUS = 0x17, R_COMMAND = 0x18, R_DATA = 0x19 };
// As the bus's MSG, C/D and I/O lines have them
enum { DATA_OUT, DATA_IN, COMMAND, STATUS, MESSAGE_OUT = 6, MESSAGE_IN = 7, NONE = 8 };
enum { DRIVE = 1 };

static uint32_t counter(const struct Cps3Scsi* s) {
	return (uint32_t) s->reg[R_COUNT] << 16 | (uint32_t) s->reg[R_COUNT + 1] << 8 | s->reg[R_COUNT + 2];
}

static void count(struct Cps3Scsi* s, uint32_t n) {
	s->reg[R_COUNT] = (uint8_t) (n >> 16), s->reg[R_COUNT + 1] = (uint8_t) (n >> 8), s->reg[R_COUNT + 2] = (uint8_t) n;
}

static void interrupt(struct Cps3Scsi* s, uint8_t status, uint8_t next) {
	s->reg[R_STATUS] = status;
	s->next = next;
	s->aux = AUX_IRQ;
}

// The next data for the host: false when the phase is over
static bool more(struct Cps3Scsi* s) {
	if (s->place < s->size) {
		return true;
	}
	if (!s->sectors) {
		return false;
	}
	if (!cps3DiscRead(s->sector, s->data)) {
		s->sectors = 0;
		s->status = 2, s->sense = 3, s->senseCode = 0x11;
		return false;
	}
	s->sector++, s->sectors--;
	s->place = 0, s->size = sizeof(s->data);
	return true;
}

static void answer(struct Cps3Scsi* s, const uint8_t* data, uint32_t size, uint32_t asked) {
	memset(s->data, 0, 256);
	memcpy(s->data, data, size);
	s->size = size < asked ? size : asked;
}

static uint32_t big(const uint8_t* p, unsigned bytes) {
	uint32_t v = 0;
	while (bytes--) {
		v = v << 8 | *p++;
	}
	return v;
}

static void failed(struct Cps3Scsi* s, uint8_t sense, uint8_t code) {
	s->status = 2, s->sense = sense, s->senseCode = code;
}

// The drive has a whole command.
static void execute(struct Cps3Scsi* s) {
	const uint8_t* const c = s->command;
	uint32_t const sectors = cps3DiscSectors();
	s->place = s->size = s->sectors = 0;
	s->status = 0;
	s->phase = STATUS;
	switch (c[0]) {
	case 0x03: {  // request sense
		uint8_t const data[18] = { 0x70, 0, s->sense, 0, 0, 0, 0, 10, 0, 0, 0, 0, s->senseCode };
		answer(s, data, sizeof(data), c[4]);
		s->sense = s->senseCode = 0;
		break;
	}
	case 0x12: {  // inquiry
		uint8_t data[36] = { 5, 0x80, 2, 2, 31 };
		memcpy(data + 8, "ARQCADE CD-ROM DRIVE    1.0 ", 28);
		answer(s, data, sizeof(data), c[4]);
		break;
	}
	case 0x1A: {  // mode sense
		uint8_t const data[12] = { 11, 1, 0x80, 8, 0, 0, 0, 0, 0, 0, 8, 0 };
		answer(s, data, sizeof(data), c[4]);
		break;
	}
	case 0x15: case 0x55:  // mode select: taken, and nothing done with it
		s->size = c[0] == 0x15 ? c[4] : big(c + 7, 2);
		s->size = s->size < sizeof(s->data) ? s->size : sizeof(s->data);
		s->phase = s->size ? DATA_OUT : STATUS;
		return;
	case 0x00: case 0x01: case 0x0B: case 0x1B: case 0x1E: case 0x2B: case 0x2F:  // ready?, rewind, seek, start, lock, verify
		if (!sectors) {
			failed(s, 2, 0x3A);
		}
		break;
	case 0x25: {
		uint32_t const last = sectors ? sectors - 1 : 0;
		uint8_t const data[8] = { (uint8_t) (last >> 24), (uint8_t) (last >> 16), (uint8_t) (last >> 8), (uint8_t) last, 0, 0, 8, 0 };
		if (sectors) {
			answer(s, data, sizeof(data), sizeof(data));
		} else {
			failed(s, 2, 0x3A);
		}
		break;
	}
	case 0x08: case 0x28: case 0xA8: {
		s->sector = c[0] == 0x08 ? big(c + 1, 3) & 0x1FFFFF : big(c + 2, 4);
		s->sectors = c[0] == 0x08 ? c[4] ? c[4] : 256 : c[0] == 0x28 ? big(c + 7, 2) : big(c + 6, 4);
		if (!sectors) {
			failed(s, 2, 0x3A);
			s->sectors = 0;
		} else if (s->sector >= sectors || s->sectors > sectors - s->sector) {
			failed(s, 5, 0x21);
			s->sectors = 0;
		}
		break;
	}
	case 0x43: {  // the table of contents: one track of data
		bool const minutes = c[1] & 2;
		uint32_t const first = minutes ? 2u << 8 : 0, end = sectors + 150;
		uint32_t const last = minutes ? end / 4500 << 16 | end / 75 % 60 << 8 | end % 75 : sectors;
		uint8_t const data[20] = { 0, 18, 1, 1, 0, 0x14, 1, 0, 0, (uint8_t) (first >> 16), (uint8_t) (first >> 8), (uint8_t) first,
			0, 0x14, 0xAA, 0, 0, (uint8_t) (last >> 16), (uint8_t) (last >> 8), (uint8_t) last };
		if (sectors) {
			answer(s, data, sizeof(data), big(c + 7, 2));
		} else {
			failed(s, 2, 0x3A);
		}
		break;
	}
	default:
		failed(s, 5, 0x20);
		break;
	}
	if (more(s)) {
		s->phase = DATA_IN;
	}
}

static void commandByte(struct Cps3Scsi* s, uint8_t data) {
	if (!s->got) {
		s->wanted = data < 0x20 ? 6 : data < 0xA0 ? 10 : 12;
	}
	if (s->got < sizeof(s->command)) {
		s->command[s->got++] = data;
	}
	if (s->got == s->wanted) {
		execute(s);
	}
}

// What the drive says when the data is over, taken by the chip itself
static void finish(struct Cps3Scsi* s) {
	s->reg[R_LUN] = s->status;
	s->reg[R_PHASE] = 0x60;
	s->phase = NONE;
	s->whole = 0;
	interrupt(s, 0x16, s->reg[1] & 0x08 ? 0 : 0x85);
}

// A select-and-transfer as far as it goes without the host
static void go(struct Cps3Scsi* s) {
	bool const data = s->phase == DATA_IN || s->phase == DATA_OUT;
	if (data && s->left) {
		s->aux = AUX_BUSY | AUX_COMMAND | AUX_READY;
	} else if (data) {
		s->whole = 0;
		s->reg[R_PHASE] = 0x46;
		interrupt(s, (uint8_t) (0x48 | s->phase), 0);  // more data than was asked for
	} else {
		finish(s);
	}
}

static void start(struct Cps3Scsi* s, uint8_t command) {
	bool const single = command & 0x80;
	switch (command & 0x7F) {
	case 0x00:  // reset
		memset(s->reg + 1, 0, 0x16);
		s->phase = NONE;
		s->whole = 0;
		interrupt(s, s->reg[0] & 0x08 ? 1 : 0, 0);
		break;
	case 0x01:  // abort
		interrupt(s, 0x22, 0);
		break;
	case 0x03: case 0x02:  // negate ACK, assert ATN
		break;
	case 0x04:
		s->phase = NONE;
		break;
	case 0x06: case 0x07: case 0x08: case 0x09:
		s->got = 0;
		if ((s->reg[R_TARGET] & 7) != DRIVE) {
			s->phase = NONE;
			interrupt(s, 0x42, 0);  // nobody there
			break;
		}
		if ((command & 0x7F) < 8) {
			s->phase = command & 1 ? COMMAND : MESSAGE_OUT;
			interrupt(s, 0x11, (uint8_t) (0x88 | s->phase));
			break;
		}
		s->whole = 1;
		s->left = counter(s);
		s->phase = COMMAND;
		for (unsigned i = 0; s->phase == COMMAND && i < 12; i++) {
			commandByte(s, s->reg[R_CDB + i]);
		}
		go(s);
		break;
	case 0x20:  // transfer
		if (s->phase == NONE) {
			interrupt(s, 0x40, 0);
			break;
		}
		s->left = single ? 1 : counter(s);
		s->aux = AUX_BUSY | AUX_COMMAND | AUX_READY;
		break;
	default:
		interrupt(s, 0x40, 0);  // no such command
		break;
	}
}

// After each byte of a transfer
static void moved(struct Cps3Scsi* s, unsigned before) {
	if (s->left) {
		s->left--;
	}
	count(s, s->left);
	if (s->whole) {
		if (s->phase != before || !s->left) {
			go(s);
		}
	} else if (s->phase == NONE) {
		interrupt(s, 0x85, 0);
	} else if (s->phase != before) {
		interrupt(s, (uint8_t) (0x18 | s->phase), 0);
	} else if (!s->left) {
		interrupt(s, (uint8_t) (0x18 | s->phase), 0);
	}
}

static uint8_t dataRead(struct Cps3Scsi* s) {
	unsigned const before = s->phase;
	uint8_t data = 0;
	if (!(s->aux & AUX_READY)) {
		return s->reg[R_DATA];
	}
	switch (s->phase) {
	case DATA_IN:
		data = s->data[s->place++ & 2047];
		if (!more(s)) {
			s->phase = STATUS;
		}
		break;
	case STATUS:
		data = s->status;
		s->phase = MESSAGE_IN;
		break;
	case MESSAGE_IN:
		s->reg[R_DATA] = 0;
		s->left = 0;
		count(s, 0);
		interrupt(s, 0x20, 0x85);  // paused with the message in, then let go
		s->phase = NONE;
		return 0;
	}
	s->reg[R_DATA] = data;
	moved(s, before);
	return data;
}

static void dataWrite(struct Cps3Scsi* s, uint8_t data) {
	unsigned const before = s->phase;
	s->reg[R_DATA] = data;
	if (!(s->aux & AUX_READY)) {
		return;
	}
	switch (s->phase) {
	case MESSAGE_OUT:
		s->phase = COMMAND;
		break;
	case COMMAND:
		commandByte(s, data);
		break;
	case DATA_OUT:
		if (++s->place >= s->size) {
			s->phase = STATUS;
		}
		break;
	}
	moved(s, before);
}

uint8_t cps3ScsiRead(struct Cps3Scsi* s, unsigned port) {
	if (!port) {
		return s->aux;
	}
	unsigned const at = s->at;
	if (at != R_DATA && at != R_COMMAND && at != 0x1F) {
		s->at = (at + 1) & 31;
	}
	if (at == 0x1F) {
		return s->aux;
	}
	if (at == R_DATA) {
		return dataRead(s);
	}
	uint8_t const value = s->reg[at];
	if (at == R_STATUS) {
		s->aux &= (uint8_t) ~AUX_IRQ;
		if (s->next) {
			interrupt(s, s->next, 0);
		}
	}
	return value;
}

void cps3ScsiWrite(struct Cps3Scsi* s, unsigned port, uint8_t data) {
	if (!port) {
		s->at = data & 31;
		return;
	}
	unsigned const at = s->at;
	if (at != R_DATA && at != R_COMMAND && at != 0x1F) {
		s->at = (at + 1) & 31;
	}
	if (at == R_DATA) {
		dataWrite(s, data);
	} else if (at == R_COMMAND) {
		s->reg[at] = data;
		s->next = 0;
		start(s, data);
	} else if (at != R_STATUS && at != 0x1F) {
		s->reg[at] = data;
	}
}

void cps3ScsiPower(struct Cps3Scsi* s) {
	memset(s, 0, sizeof(*s));
	s->phase = NONE;
}

void cps3ScsiLoaded(struct Cps3Scsi* s) {
	s->at &= 31;
	s->phase = s->phase > NONE ? NONE : s->phase;
	s->got = s->got > sizeof(s->command) ? 0 : s->got;
	s->size = s->size > sizeof(s->data) ? sizeof(s->data) : s->size;
	s->place = s->place > s->size ? s->size : s->place;
}
