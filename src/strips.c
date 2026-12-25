/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "strips.h"
#include "arcade.h"
#include "board.h"

#include <pthread.h>
#include <stdatomic.h>
#include <unistd.h>

enum { HELPERS = 2, EACH = 2, LEAST = 16 };  // threads beside the board's own, strips for every thread, and the fewest lines of one

static void (*drawing)(int top, int bottom);
static int lines;
// The strips of the picture that is being drawn in the upper half, and the next one that nobody has taken in the lower. In one word, so that a thread
// that looks late can't take a strip of one picture by the count of another.
static _Alignas(64) atomic_uint tickets;
static _Alignas(64) atomic_uint drawn;
static unsigned helpers;
static bool tried, quit;
static unsigned pictures;
static pthread_t threads[HELPERS];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;

static inline void relax(void) {
#if defined(__aarch64__) || defined(__arm__)
	__asm__ volatile("yield");
#elif defined(__x86_64__) || defined(__i386__)
	__builtin_ia32_pause();
#endif
}

// Draws strips until all are taken. Nothing of the picture changes before the strips that are taken are drawn.
static void take(void) {
	for (;;) {
		unsigned const ticket = atomic_fetch_add(&tickets, 1), count = ticket >> 16, n = ticket & 0xFFFF;
		if (n >= count) {
			return;
		}
		drawing((int) ((unsigned) lines * n / count), (int) ((unsigned) lines * (n + 1) / count));
		atomic_fetch_add(&drawn, 1);
	}
}

static void* help(void* unused) {
	(void) unused;
	unsigned seen = 0;
	for (;;) {
		pthread_mutex_lock(&lock);
		while (pictures == seen && !quit) {
			pthread_cond_wait(&wake, &lock);
		}
		seen = pictures;
		bool const over = quit;
		pthread_mutex_unlock(&lock);
		if (over) {
			return NULL;
		}
		take();
	}
}

static void start(void) {
	tried = true;
	long const processors = sysconf(_SC_NPROCESSORS_ONLN);
	quit = false, pictures = 0;
	while (helpers < HELPERS && (long) helpers + 1 < processors && !pthread_create(&threads[helpers], NULL, help, NULL)) {
		helpers++;
	}
}

void arcStripsStop(void) {
	if (helpers) {
		pthread_mutex_lock(&lock);
		quit = true;
		pthread_cond_broadcast(&wake);
		pthread_mutex_unlock(&lock);
		while (helpers) {
			pthread_join(threads[--helpers], NULL);
		}
	}
	tried = false;
}

void arcStrips(void (*draw)(int top, int bottom), int height) {
	bool const shared = arcMode == ARC_MODE_FAST && arcThreads && height >= 2 * LEAST;
	if (shared && !tried) {
		start();
	}
	if (!shared || !helpers) {
		draw(0, height);
		return;
	}
	unsigned count = (helpers + 1) * EACH;
	count = count > (unsigned) height / LEAST ? (unsigned) height / LEAST : count;
	drawing = draw, lines = height;
	atomic_store(&drawn, 0);
	atomic_store(&tickets, count << 16);
	pthread_mutex_lock(&lock);
	pictures++;
	pthread_cond_broadcast(&wake);
	pthread_mutex_unlock(&lock);
	take();
	for (unsigned i = 0; atomic_load(&drawn) != count; i++) {
		if (i < 20000) {
			relax();
		} else {
			usleep(20);  // (the thread that has the last strip isn't running)
		}
	}
}
