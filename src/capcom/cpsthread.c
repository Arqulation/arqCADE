/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "cpsthread.h"

#include <pthread.h>
#include <stdatomic.h>
#include <string.h>

enum { RING = 1 << 15 };  // orders on their way, a power of two

static uint64_t ring[RING];
static uint32_t put, room;         // the board's side: how many put, and how far it may go before it looks again
static _Alignas(64) atomic_uint ready;  // how many the thread may do
static _Alignas(64) atomic_uint done;
static atomic_bool asleep, waiting;
static bool running, quit;
static pthread_t thread;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER, finished = PTHREAD_COND_INITIALIZER;

static struct CpsVideo video;
static uint16_t ram[CPSVIDEO_RAM / 2];
static const uint8_t* rom;
static size_t romSize;
static uint32_t* picture;
static struct Cps2Sprites sprites;
static bool cps2;

static inline void relax(void) {
#if defined(__aarch64__) || defined(__arm__)
	__asm__ volatile("yield");
#elif defined(__x86_64__) || defined(__i386__)
	__builtin_ia32_pause();
#endif
}

static void obey(uint64_t order) {
	uint32_t const where = (uint32_t) (order >> 32) & 0x1FFFFFFF;
	uint16_t const data = (uint16_t) order, mask = (uint16_t) (order >> 16);
	switch (order >> 61) {
	case CPSDRAW_RAM:
		ram[where] = (uint16_t) ((ram[where] & ~mask) | (data & mask));
		break;
	case CPSDRAW_A:
		cpsVideoWriteA(&video, where, data, mask);
		break;
	case CPSDRAW_B:
		cpsVideoWriteB(&video, where, data, mask);
		break;
	case CPSDRAW_STEP:
		cpsVideoStep(&video, where, ram);
		break;
	case CPSDRAW_LINE: {
		uint32_t* const line = picture + (where - CPSVIDEO_FIRST) * CPSVIDEO_WIDTH;
		if (cps2) {
			cps2VideoLine(&video, &sprites, where, ram, rom, romSize, line);
		} else {
			cpsVideoLine(&video, where, ram, rom, romSize, line);
		}
		break;
	}
	case CPSDRAW_MOVE:
		*(where ? &sprites.moveY : &sprites.moveX) = data;
		break;
	}
}

static void* work(void* unused) {
	(void) unused;
	uint32_t at = atomic_load(&done);
	for (;;) {
		uint32_t to = atomic_load_explicit(&ready, memory_order_acquire);
		for (int i = 0; i < 2000 && to == at; i++) {
			relax();
			to = atomic_load_explicit(&ready, memory_order_acquire);
		}
		if (to == at) {
			pthread_mutex_lock(&lock);
			atomic_store(&asleep, true);
			while (atomic_load(&ready) == at && !quit) {
				pthread_cond_wait(&wake, &lock);
			}
			atomic_store(&asleep, false);
			bool const over = quit;
			pthread_mutex_unlock(&lock);
			if (over) {
				return NULL;
			}
			continue;
		}
		while (at != to) {
			obey(ring[at++ & (RING - 1)]);
			if (!(at & 255)) {
				atomic_store_explicit(&done, at, memory_order_release);
			}
		}
		atomic_store(&done, at);
		if (atomic_load(&waiting)) {
			pthread_mutex_lock(&lock);
			pthread_cond_signal(&finished);
			pthread_mutex_unlock(&lock);
		}
	}
}

bool cpsThreadStart(void) {
	if (!running) {
		quit = false;
		atomic_store(&ready, 0);
		atomic_store(&done, 0);
		put = 0, room = RING;
		running = !pthread_create(&thread, NULL, work, NULL);
	}
	return running;
}

void cpsThreadStop(void) {
	if (running) {
		cpsThreadFinish();
		pthread_mutex_lock(&lock);
		quit = true;
		pthread_cond_signal(&wake);
		pthread_mutex_unlock(&lock);
		pthread_join(thread, NULL);
		running = false;
	}
}

void cpsThreadCopy(const struct CpsVideo* v, const uint16_t* from) {
	cpsThreadFinish();
	video = *v;
	memcpy(ram, from, sizeof(ram));
}

void cpsThreadRom(const uint8_t* data, size_t size, uint32_t* to) {
	cpsThreadFinish();
	rom = data, romSize = size, picture = to;
}

void cpsThreadSprites(const struct Cps2Sprites* from) {
	cpsThreadFinish();
	cps2 = from;
	if (from) {
		memcpy(&sprites, from, offsetof(struct Cps2Sprites, sprite) + from->count * sizeof(from->sprite[0]));
	}
}

void cpsThreadGo(void) {
	atomic_store(&ready, put);
	if (atomic_load(&asleep)) {
		pthread_mutex_lock(&lock);
		pthread_cond_signal(&wake);
		pthread_mutex_unlock(&lock);
	}
}

// Waits until at least `count` are done.
static void waitFor(uint32_t count) {
	cpsThreadGo();
	for (int i = 0; i < 4000; i++) {
		if ((int32_t) (atomic_load_explicit(&done, memory_order_acquire) - count) >= 0) {
			return;
		}
		relax();
	}
	pthread_mutex_lock(&lock);
	atomic_store(&waiting, true);
	while ((int32_t) (atomic_load(&done) - count) < 0) {
		pthread_cond_wait(&finished, &lock);
	}
	atomic_store(&waiting, false);
	pthread_mutex_unlock(&lock);
}

void cpsThreadPut(enum CpsDraw what, uint32_t where, uint16_t data, uint16_t mask) {
	if (put == room) {
		waitFor(put - RING / 2);
		room = atomic_load(&done) + RING;
	}
	ring[put++ & (RING - 1)] = (uint64_t) what << 61 | (uint64_t) where << 32 | (uint64_t) mask << 16 | data;
}

void cpsThreadFinish(void) {
	if (running) {
		waitFor(put);
		room = put + RING;
	}
}
