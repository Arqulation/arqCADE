/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "s32cd.h"
#include "disc.h"

#include <string.h>

enum { OWN, CONTROL, ORDER, ASKS = 4, LINES, STATE, ERRORS, WANTED, DATA = 10, BY_HAND, COUNT_HIGH, COUNT_MIDDLE, COUNT_LOW };  // the registers
enum { ASK_TIMEOUT = 0x04, ASK_SERVICE = 0x08, ASK_DONE = 0x10, ASK_GONE = 0x20 };
enum { STATE_EMPTY = 1, STATE_FULL = 2, STATE_ZERO = 4, STATE_MOVES = 0x10, STATE_BUSY = 0x20, STATE_JOINED = 0x80 };
enum { DATA_OUT, DATA_IN, COMMAND, STATUS, MESSAGE_IN = 7, NONE = 8 };
enum { LINE_BUSY = 0x08, LINE_ACK = 0x40, LINE_ASKS = 0x80 };
enum { GOOD, CHECK = 2 };
enum { SECTOR_PAIRS = 588, SECTOR_RAW = 2352 + 96, LEAD = 150 };

static struct {
	struct Disc* disc;
	struct Toc toc;
	int32_t sector;           // the one that is read
	uint8_t raw[SECTOR_RAW];
} drive;

bool s32CdOpen(const char* path) {
	drive.disc = discOpen(path);
	if (!drive.disc) {
		return false;
	}
	discToc(drive.disc, &drive.toc);
	drive.sector = -1;
	return true;
}

void s32CdClose(void) {
	if (drive.disc) {
		discClose(drive.disc);
	}
	memset(&drive, 0, sizeof(drive));
}

// --- The drive ---

static uint32_t trackAt(unsigned track) {                // its first sector, or the disc's end
	const struct Toc* const t = &drive.toc;
	return track <= t->last_track ? t->tracks[track].lba : t->tracks[100].lba;
}

static void place(uint8_t* to, uint32_t sector, bool minutes) {
	uint32_t const v = minutes ? sector / 4500 << 16 | sector / 75 % 60 << 8 | sector % 75 : sector;
	to[0] = (uint8_t) (v >> 24), to[1] = (uint8_t) (v >> 16), to[2] = (uint8_t) (v >> 8), to[3] = (uint8_t) v;
}

static void failed(struct S32Cd* c, uint8_t sense, uint8_t code) {
	c->status = CHECK, c->sense = sense, c->senseCode = code;
}

static void answer(struct S32Cd* c, const uint8_t* data, unsigned size, unsigned asked) {
	memset(c->data, 0, sizeof(c->data));
	memcpy(c->data, data, size);
	c->size = asked < sizeof(c->data) ? asked : sizeof(c->data);
	c->phase = c->size ? DATA_IN : STATUS;
}

static void positionTell(struct S32Cd* c) {              // where it plays
	bool const minutes = c->command[1] & 2;
	uint8_t data[16] = { 0, c->plays ? c->paused ? 0x12 : 0x11 : c->ended ? 0x13 : 0x15 };
	if (c->command[2] & 0x40) {
		uint32_t const now = c->at / SECTOR_PAIRS;
		int const track = tocFindTrackByLba(&drive.toc, now);
		uint32_t const first = trackAt((unsigned) track);
		data[3] = 12, data[4] = 1, data[5] = 0x10, data[6] = (uint8_t) track, data[7] = 1;
		place(data + 8, minutes ? now + LEAD : now, minutes);
		place(data + 12, now >= first ? now - first : 0, minutes);
	}
	answer(c, data, sizeof(data), c->command[7] << 8 | c->command[8]);
}

static void trackPlay(struct S32Cd* c) {
	unsigned const first = c->command[4], last = c->command[7];
	if (first < drive.toc.first_track || first > drive.toc.last_track || last < first) {
		failed(c, 5, 0x24);
		return;
	} else if (drive.toc.tracks[first].control & SUBQ_CTRLF_DATA) {
		failed(c, 5, 0x64);
		return;
	}
	c->at = trackAt(first) * SECTOR_PAIRS, c->end = trackAt((c->alone ? first : last) + 1) * SECTOR_PAIRS;
	c->plays = 1, c->paused = c->ended = 0;
}

static void obey(struct S32Cd* c) {                      // the drive has a whole command
	c->place = c->size = 0;
	c->status = GOOD, c->phase = STATUS;
	switch (c->command[0]) {
	case 0x00: break;                                // is it ready?
	case 0x01: c->plays = c->paused = c->ended = 0, c->at = 0; break;
	case 0x03: {                                     // what was wrong?
		uint8_t const data[18] = { 0x70, 0, c->sense, 0, 0, 0, 0, 10, 0, 0, 0, 0, c->senseCode };
		c->sense = c->senseCode = 0;
		answer(c, data, sizeof(data), c->command[4]);
		break;
	}
	case 0x12: {                                     // what is it?
		uint8_t data[36] = { 5, 0x80, 2, 2, 31 };
		memcpy(data + 8, "ARQCADE CD-ROM DRIVE    1.0 ", 28);
		answer(c, data, sizeof(data), c->command[4]);
		break;
	}
	case 0x15:                                       // settings, the volume among them
		c->size = c->command[4], c->phase = c->size ? DATA_OUT : STATUS;
		break;
	case 0x1B:                                       // turn, or stop
		if (!(c->command[4] & 1) || c->command[4] & 2) {
			c->plays = c->paused = c->ended = 0;
		}
		break;
	case 0x42: positionTell(c); break;
	case 0x48: trackPlay(c); break;
	case 0x4B: c->paused = c->plays && !(c->command[8] & 1); break;
	case 0xC0: break;                                // (a maker's own, whose meaning isn't known)
	default: failed(c, 5, 0x20); break;
	}
}

static void settingsTake(struct S32Cd* c) {
	unsigned const page = 4u + c->data[3];
	if (page + 12 <= c->size && (c->data[page] & 0x3F) == 0x0E) {
		c->alone = c->data[page + 2] >> 1 & 1, c->loud[0] = c->data[page + 9], c->loud[1] = c->data[page + 11];
	}
}

static uint8_t byteOut(struct S32Cd* c) {                // from the drive, and on to what comes next
	uint8_t data = 0;
	switch (c->phase) {
	case DATA_IN:
		data = c->data[c->place & 0xFF];
		if (++c->place >= c->size) {
			c->phase = STATUS;
		}
		break;
	case STATUS: data = c->status, c->phase = MESSAGE_IN; break;
	case MESSAGE_IN: c->phase = NONE; break;             // (command complete: 0)
	default: break;
	}
	return data;
}

static uint8_t byteSeen(const struct S32Cd* c) {
	return c->phase == DATA_IN ? c->data[c->place & 0xFF] : c->phase == STATUS ? c->status : 0;
}

static void byteIn(struct S32Cd* c, uint8_t data) {
	if (c->phase == COMMAND) {
		c->command[c->got++] = data;
		static const uint8_t sizes[8] = { 6, 10, 10, 10, 10, 12, 10, 10 };
		if (c->got >= sizes[c->command[0] >> 5]) {
			obey(c);
		}
	} else if (c->phase == DATA_OUT) {
		c->data[c->place & 0xFF] = data;
		if (++c->place >= c->size) {
			settingsTake(c);
			c->phase = STATUS;
		}
	}
}

// --- The controller ---

static void gone(struct S32Cd* c) {
	c->phase = NONE, c->busy = c->held = 0;
	c->asks = ASK_GONE;
}

static void moved(struct S32Cd* c) {                     // whether the transfer has come to its end
	if (c->busy && !c->count) {
		c->busy = 0, c->asks |= ASK_DONE;
	} else if (c->busy && c->phase != (c->wanted & 7)) {
		c->busy = 0, c->asks |= ASK_SERVICE;
	}
}

static void order(struct S32Cd* c, uint8_t data) {
	c->order = data;
	if (data & 0x10) {                                   // the bus's reset line
		c->phase = NONE, c->busy = c->held = 0;
		c->plays = c->paused = c->ended = 0;
		return;
	}
	switch (data >> 5) {
	case 1:                                              // select the drive whose bit is set
		if (c->phase == NONE && c->last & 1) {
			c->phase = COMMAND, c->got = 0, c->asks |= ASK_DONE;
		} else {
			c->count = 0, c->asks |= ASK_TIMEOUT;
		}
		break;
	case 4:                                              // move bytes
		if (c->phase != NONE) {
			c->busy = 1;
			moved(c);
		}
		break;
	case 6:                                              // a byte by hand: the line let go, and pulled
		if (c->held) {
			c->held = 0;
			if (c->phase == NONE) {
				gone(c);
			}
		}
		break;
	case 7:
		if (c->phase != NONE && !c->held) {
			c->held = 1;
			if (c->phase & 1) {
				c->last = byteOut(c);
			} else {
				byteIn(c, c->last);
			}
		}
		break;
	default: break;
	}
}

uint8_t s32CdRead(struct S32Cd* c, unsigned port) {
	switch (port) {
	case OWN: return (uint8_t) (1u << c->own);
	case CONTROL: return c->control;
	case ORDER: return c->order;
	case ASKS: return c->asks;
	case LINES: return c->held ? LINE_BUSY | LINE_ACK : c->phase == NONE ? 0 : LINE_BUSY | LINE_ASKS | c->phase;
	case STATE: {
		bool const joined = c->phase != NONE || c->held, reads = c->busy && c->phase == DATA_IN;
		return (uint8_t) ((joined ? STATE_JOINED : 0) | (c->busy ? STATE_BUSY | STATE_MOVES : 0) | (c->count ? 0 : STATE_ZERO) | (reads ? 0 : STATE_EMPTY));
	}
	case WANTED: return c->wanted;
	case DATA:
		if (c->busy && c->wanted & 1) {
			c->last = byteOut(c), c->count--;
			moved(c);
		}
		return c->last;
	case BY_HAND: return c->last;
	case COUNT_HIGH: return (uint8_t) (c->count >> 16);
	case COUNT_MIDDLE: return (uint8_t) (c->count >> 8);
	case COUNT_LOW: return (uint8_t) c->count;
	default: return 0;
	}
}

void s32CdWrite(struct S32Cd* c, unsigned port, uint8_t data) {
	switch (port) {
	case OWN: c->own = data & 7; break;
	case CONTROL:
		c->control = data;
		if (data & 0x80) {                               // off
			c->phase = NONE, c->busy = c->held = c->asks = 0;
		}
		break;
	case ORDER: order(c, data); break;
	case ASKS: c->asks &= (uint8_t) ~data; break;
	case WANTED: c->wanted = data; break;
	case DATA:
		if (c->busy && !(c->wanted & 1)) {
			byteIn(c, data), c->count--;
			moved(c);
		}
		break;
	case BY_HAND: c->last = data; break;
	case COUNT_HIGH: c->count = (c->count & 0x00FFFF) | (uint32_t) data << 16; break;
	case COUNT_MIDDLE: c->count = (c->count & 0xFF00FF) | (uint32_t) data << 8; break;
	case COUNT_LOW: c->count = (c->count & 0xFFFF00) | data; break;
	default: break;
	}
}

// --- The lines ---

uint8_t s32CdLines(const struct S32Cd* c, unsigned port, const uint8_t* lines) {
	return port < 5 ? (uint8_t) ((lines[port] & c->inputs[port] & (port == 4 ? 0x0F : 0xFF)) | (c->latch[port] & ~c->inputs[port])) : 0;
}

void s32CdLinesWrite(struct S32Cd* c, unsigned port, uint8_t data) {
	if (port < 5) {
		c->latch[port] = port == 4 ? data & 0x0F : data;
	} else if (port == 6) {
		for (unsigned i = 0; i < 4; i++) {
			c->inputs[i] = (uint8_t) ((data >> 2 * i & 1 ? 0x0F : 0) | (data >> 2 * i & 2 ? 0xF0 : 0));
		}
	} else if (port == 7) {
		c->inputs[4] = data | 0xF0;
	}
}

// --- The music ---

void s32CdPlay(struct S32Cd* c, struct ArcStream* to, unsigned samples) {
	for (unsigned i = 0; i < samples; i++) {
		if (!c->plays || c->paused) {
			arcStreamAdd(to, 0, 0);
			continue;
		}
		int32_t const sector = (int32_t) (c->at / SECTOR_PAIRS);
		if (sector != drive.sector) {
			discReadRaw(drive.disc, sector, drive.raw);
			drive.sector = sector;
		}
		const uint8_t* const from = drive.raw + 4 * (c->at % SECTOR_PAIRS);
		int32_t const left = (int16_t) (from[0] | from[1] << 8), right = (int16_t) (from[2] | from[3] << 8);
		arcStreamAdd(to, left * c->loud[0] / 255, right * c->loud[1] / 255);
		if (++c->at >= c->end) {
			c->plays = 0, c->ended = 1;
		}
	}
}

void s32CdPower(struct S32Cd* c) {
	memset(c, 0, sizeof(*c));
	c->phase = NONE, c->control = 0x80;
	c->loud[0] = c->loud[1] = 0xFF;
	memset(c->inputs, 0xFF, sizeof(c->inputs));
}

void s32CdLoaded(struct S32Cd* c) {
	uint32_t const most = drive.toc.tracks[100].lba * SECTOR_PAIRS;
	c->end = c->end < most ? c->end : most, c->plays = c->plays && c->at < c->end;
	c->at = c->at < most ? c->at : 0;
	c->own &= 7, c->got = c->got < sizeof(c->command) ? c->got : 0, c->phase = c->phase <= NONE ? c->phase : NONE;
	c->count &= 0xFFFFFF, c->size = c->size <= sizeof(c->data) ? c->size : 0;
}
