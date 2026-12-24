/* Copyright (c) Raphael Nabet
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/machine/nandflash.cpp (BSD-3-Clause). */

#include "k9f1g08.h"

#include <string.h>

enum { IDLE, PAGE, COLUMN, STATUS, NUMBER, MODES };  // what comes out of the port: nothing, a page, one from another column on, the status, the maker's number
enum { READ = 0x00, READ_GOES = 0x30, OTHER_COLUMN = 0x05, OTHER_COLUMN_GOES = 0xE0, READ_STATUS = 0x70, READ_NUMBER = 0x90 };
enum { READY = 0x40, WRITABLE = 0x80, COLUMN_CYCLES = 2, CYCLES = 4 };

void k9f1g08Power(struct K9f1g08* f) {
	memset(f, 0, sizeof(*f));
}

// The commands that write a page (80, 10) or erase a block (60, D0) do nothing. Programs have routines for them, which nothing calls in those that were read.
void k9f1g08Command(struct K9f1g08* f, uint8_t data) {
	switch (data) {
	case READ:
		f->mode = PAGE;
		f->cycle = 0;
		break;
	case OTHER_COLUMN:
		f->mode = f->mode == PAGE || f->mode == COLUMN ? COLUMN : IDLE;
		f->cycle = 0;
		break;
	case READ_NUMBER:
		f->mode = NUMBER;
		f->cycle = 0;
		break;
	case READ_STATUS:
		f->mode = STATUS;
		break;
	case READ_GOES:
	case OTHER_COLUMN_GOES:
		break;
	default:
		f->mode = IDLE;
		break;
	}
}

void k9f1g08Address(struct K9f1g08* f, uint8_t data) {
	if (f->mode == NUMBER) {
		f->column = f->cycle ? f->column : data;
	} else if (f->mode == PAGE || f->mode == COLUMN) {
		if (f->cycle < COLUMN_CYCLES) {
			f->column = (uint16_t) (f->cycle ? (f->column & 0xFF) | data << 8 : (f->column & 0xFF00) | data);
		} else if (f->mode == PAGE && f->cycle < CYCLES) {
			f->page = f->cycle == COLUMN_CYCLES ? data : f->page | (uint32_t) data << 8;
		}
	}
	f->cycle += f->cycle < CYCLES;
}

uint8_t k9f1g08Read(struct K9f1g08* f, const uint8_t* flash, uint32_t size) {
	static const uint8_t number[4] = { 0xEC, 0xF1, 0x00, 0x15 };
	unsigned const column = f->column;
	if (f->mode == PAGE || f->mode == COLUMN) {
		uint32_t const at = f->page * K9F1G08_PAGE + column;
		f->column++;
		return column < K9F1G08_PAGE && at < size ? flash[at] : 0xFF;
	}
	if (f->mode == NUMBER) {
		f->column++;
		return column < sizeof(number) ? number[column] : 0;
	}
	return f->mode == STATUS ? READY | WRITABLE : 0;
}

void k9f1g08Loaded(struct K9f1g08* f) {
	f->mode = f->mode < MODES ? f->mode : IDLE;
	f->page &= K9F1G08_PAGES - 1;
}
