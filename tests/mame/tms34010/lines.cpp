/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The same for what a line's start does, the display's addresses, the counters and the host's port: lines TESTS [SEED [34020]]
#include "emu.h"
#define private public
#define protected public
#include "tms34010.cpp"
#undef private
#undef protected
#include "mine.h"
screen_device testScreen; tms340x0_device* testChip; int64_t testLeft, testNow; int testHalted; bool testLate; uint32_t testUneven;
static uint16_t memA[65536], memB[65536];
uint64_t cpu_device::total_cycles() { return uint64_t(testNow); }
void logWrite(int, uint32_t, uint16_t) {}
uint16_t testRead(uint32_t at) { return at - 0xC0000000u < (testChip->m_is_34020 ? 0x400u : 0x200u) ? testChip->io_register_r(at >> 4 & 63) : memA[at >> 4 & 0xFFFF]; }
void testWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (at - 0xC0000000u < (testChip->m_is_34020 ? 0x400u : 0x200u)) testChip->io_register_w(at >> 4 & 63, data, mask);
	else { uint16_t& m = memA[at >> 4 & 0xFFFF]; m = (m & ~mask) | (data & mask); }
}
static uint64_t state = 1;
static uint32_t rnd() { state ^= state << 13, state ^= state >> 7, state ^= state << 17; return uint32_t(state >> 16); }
static uint32_t below(uint32_t n) { return rnd() % n; }
static long wrong;
#define SAME(what, a, b) do { long long const x = (long long) (b), y = (long long) (a); if (x != y) { if (wrong++ < 12) printf("test %ld line %d: %s %lld/%lld; now %lld, frame %lld (%d lines of %lld), was %lld, bottom %d, line %d -> %d, set %d\n", n, step, what, x, y, (long long) now, (long long) (testScreen.m_frame_period / UNIT), testScreen.m_height, (long long) (testScreen.m_scantime / UNIT), (long long) m.line * m.lines, testScreen.m_visarea.max_y, param, c->m_scantimer->param, testScreen.configured); bad = true; } } while (0)
enum { UNIT = 1000 };  // MAME's time in a tick
int main(int argc, char** argv) {
	long const tests = argc > 1 ? atol(argv[1]) : 20000; state = (argc > 2 ? strtoull(argv[2], 0, 0) : 1) * 0x9E3779B97F4A7C15ull | 1; bool const newer = argc > 3 && atoi(argv[3]);
	setvbuf(stdout, nullptr, _IOLBF, 0);
	machine_config config; tms34010_device old(config, "a", nullptr, 0); tms34020_device fresh(config, "b", nullptr, 0);
	testChip = newer ? static_cast<tms340x0_device*>(&fresh) : &old; auto* const c = testChip; c->device_start();
	static uint8_t const place[2][8] = { { 0, 1, 2, 3, 4, 5, 6, 7 }, { 1, 3, 5, 7, 0, 2, 4, 6 } };
	long lines = 0, drawn = 0, set = 0, before = 0;
	for (long n = 0; n < tests && wrong < 1000; n++) {
		Seen s; memset(&s, 0, sizeof(s)); int step = -1; bool bad = false;
		for (int i = 0; i < 64; i++) s.io[i] = rnd();
		for (int i = 0; i < 65536 && n % 256 == 0; i++) memA[i] = memB[i] = rnd();
		auto reg = [&](int r) -> uint16_t& { return s.io[place[newer][r]]; };
		int const across = 20 + below(80), down = 10 + below(40), dots = 1 << below(4), ticks = 1 + below(12);
		reg(3) = across, reg(7) = down, reg(1) = below(across / 2), reg(2) = reg(1) + below(across), reg(5) = below(down / 2), reg(6) = reg(5) + below(down + 1 - reg(5)) + below(2);
		if (below(4)) reg(2) = below(across + 1);
		s.io[8] = (rnd() & 0xCFFF) | 0x4000 | (below(3) ? 0x2000 : 0), s.io[10] = below(down + 2), s.io[15] = s.io[16] = 0;
		if (below(3)) s.io[8] = (s.io[8] & ~0x3FC) | 4 << below(8), s.io[9] = (s.io[9] & 0xFFFC) | below(4);
		if (newer) { s.io[37] = below(3) ? 0 : rnd(), s.io[36] = (below(2) ? 0 : 1 << below(5)) | below(2000) << 5; if (!(s.io[36] & 31) || below(2)) s.io[32] &= 0xFFE0; }
		// The monitor as it was
		SeenScreen m; m.dots = (below(2) ? across + 1 : 20 + int(below(90))) * dots, m.lines = below(2) ? down + 1 : 10 + int(below(40)), m.line = int64_t(m.dots) * ticks;
		m.left = below(m.dots / 2), m.right = m.left + below(m.dots - m.left), m.top = below(m.lines / 2), m.bottom = m.top + below(m.lines - m.top); if (m.bottom >= m.lines) m.bottom = m.lines - 1;
		bool const monitor = below(8); unsigned const videoTicks = unsigned(ticks * dots);
		rectangle r; r.min_x = m.left, r.max_x = m.right, r.min_y = m.top, r.max_y = m.bottom;
		testScreen.configure(m.dots, m.lines, r, attoseconds_t(m.line) * m.lines * UNIT);
		c->m_pixclock = videoTicks * UNIT, c->m_pixperclock = dots; c->m_scanline_ind16_cb.f = nullptr; if (monitor) c->m_scanline_ind16_cb.set([](screen_device&, bitmap_ind16&, int, const tms340x0_device::display_params*) {});
		s.steady = below(6), s.line = below(down + 1); mineStart(newer, 0, memB); mineSet(&s); mineScreen(&m, 1);
		memcpy(c->m_IOregs, s.io, sizeof(s.io)); c->m_hblank_stable = uint8_t(s.steady);
		int64_t now = int64_t((s.line + 2 * m.lines - (m.bottom + 1)) % m.lines) * m.line; int param = s.line;
		for (step = 0; step < 90 && !bad; step++) {
			lines++;
			testScreen.now = now * UNIT, testScreen.partial = -1, testScreen.configured = 0, testScreen.begun = false;
			c->scanline_callback(param); set += testScreen.configured, drawn += testScreen.partial >= 0;
			mineLine(now, videoTicks, unsigned(dots), monitor);
			Seen a; mineSee(&a);
			for (int i = 0; i < 64; i++) if (a.io[i] != c->m_IOregs[i]) { char t[30]; snprintf(t, 30, "register %d", i); SAME(t, c->m_IOregs[i], a.io[i]); }
			SAME("draws", testScreen.partial, mineDrawn); SAME("next line", c->m_scantimer->param, a.line); SAME("its time", now + c->m_scantimer->left / UNIT, a.due); SAME("steady", c->m_hblank_stable, uint8_t(a.steady));
			SeenScreen k; mineScreen(&k, 0);
			SAME("dots", testScreen.m_width, k.dots); SAME("lines", testScreen.m_height, k.lines); SAME("left", testScreen.m_visarea.min_x, k.left); SAME("right", testScreen.m_visarea.max_x, k.right); SAME("top", testScreen.m_visarea.min_y, k.top); SAME("bottom", testScreen.m_visarea.max_y, k.bottom); SAME("a line", testScreen.m_scantime / UNIT, k.line);
			tms340x0_device::display_params p; c->get_display_params(&p); SeenLine l; mineLook(&l);
			SAME("look: line", p.vcount, l.line); SAME("look: left", p.heblnk, l.left); SAME("look: right", p.hsblnk, l.right); SAME("look: top", p.veblnk, l.top); SAME("look: bottom", p.vsblnk, l.bottom); SAME("look: row", p.rowaddr, l.row); SAME("look: column", p.coladdr, l.column); SAME("look: repeat", p.yoffset, l.repeat); SAME("look: on", p.enabled, l.on);
			// Somewhere in the line: the counters
			int64_t const next = a.due, in = now + int64_t(rnd() % uint32_t(next - now < 1 ? 1 : next - now > k.line ? k.line : next - now)); int const dot = int((in - now) * k.dots / (k.line ? k.line : 1));
			if (!bad && !testScreen.begun && (in - now) * 2 * k.dots % (2 * k.line) == 0 && k.dots == (reg(3) + 1) * dots) {  // (on a dot: MAME rounds in its own units)
				testScreen.now = in * UNIT, testNow = in; a.clock = in; mineSet(&a); (void) dot; before++;
				unsigned const h = newer ? 29 : 28; SAME("HCOUNT", c->io_register_r(h), mineRegisterRead(h)); SAME("REFCNT", c->io_register_r(31), mineRegisterRead(31));
			}
			// The host's port
			for (int i = below(3); i-- && !bad;) {
				unsigned const what = below(4); uint16_t const data = rnd(), mask = below(2) ? 0xFFFF : below(2) ? 0xFF00 : 0x00FF;
				if (below(2)) { uint16_t const d = what == 3 ? data & 0x3FFF : data; c->host_w(what, d, mask); mineHostWrite(what, d, mask); } else SAME("host's read", c->host_r(what), mineHostRead(what));
				mineSee(&a); for (int j = 0; j < 64; j++) if (a.io[j] != c->m_IOregs[j]) { char t[30]; snprintf(t, 30, "host: register %d", j); SAME(t, c->m_IOregs[j], a.io[j]); }
			}
			if (below(12) == 0) { unsigned const r = place[newer][1 + below(2)]; uint16_t const v = below(across); c->io_register_w(r, v, 0xffff); mineRegister(r, v); }
			now = testScreen.begun ? next - now : next, param = c->m_scantimer->param;
			int64_t const frame = testScreen.m_frame_period / UNIT; if (now >= frame) now -= frame;
		}
		if (memcmp(memA, memB, sizeof(memA))) { printf("test %ld: memory\n", n); wrong++; memcpy(memB, memA, sizeof(memA)); }
	}
	printf("%ld lines, %ld drawn, %ld pictures set up, %ld counters read, %ld wrong\n", lines, drawn, set, before, wrong);
	return wrong != 0;
}
