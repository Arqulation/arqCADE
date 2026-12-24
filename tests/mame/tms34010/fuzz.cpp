/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Runs random instructions on MAME's TMS34010 or TMS34020 (as patch.py leaves it) and on arqCADE's, and compares all that they leave: fuzz TESTS [SEED [34020]]
#include "emu.h"
#define private public
#define protected public
#include "tms34010.cpp"
#undef private
#undef protected
#include "mine.h"
#include <map>

screen_device testScreen; tms340x0_device* testChip; int64_t testLeft, testNow; int testHalted; bool testLate;
static uint16_t memA[65536], memB[65536], start[65536];
static struct Write { uint32_t at; uint16_t data; } logA[1 << 20], logB[1 << 20];
static int na, nb, budget; static bool reads;
uint64_t cpu_device::total_cycles() { return uint64_t(testNow + budget - testChip->m_icount); }
void logWrite(int side, uint32_t at, uint16_t data) { Write* l = side ? logB : logA; int& n = side ? nb : na; if (n < 1 << 20) l[n++] = { at, data }; }
static bool ours(uint32_t at) { return at - 0xC0000000u < (testChip->m_is_34020 ? 0x400u : 0x200u); }
uint16_t testRead(uint32_t at) {
	if (!ours(at)) return memA[at >> 4 & 0xFFFF];
	unsigned const n = at >> 4 & 63, hcount = testChip->m_is_34020 ? 29 : 28;
	return n == hcount ? mineRegisterRead(n) : testChip->io_register_r(n);
}
void testWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (ours(at)) { testChip->io_register_w(at >> 4 & 63, data, mask); return; }
	uint16_t& m = memA[at >> 4 & 0xFFFF]; uint16_t const was = m; m = (m & ~mask) | (data & mask); if (m != was) logWrite(0, at & ~15u, m);  // (it writes whole words back that it hasn't changed)
}
static uint64_t state = 1;
static uint32_t rnd() { state ^= state << 13, state ^= state >> 7, state ^= state << 17; return uint32_t(state >> 16); }
static uint32_t below(uint32_t n) { return rnd() % n; }
static uint32_t xy(int x, int y) { return uint32_t(x & 0xFFFF) | uint32_t(y & 0xFFFF) << 16; }
static uint32_t value() {
	static uint32_t const edge[] = { 0, 1, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0x8000, 0x7FFF, 0xFFFF, 0x10000, 0xFFFF0000 };
	switch (below(8)) {
	case 0: return below(70);
	case 1: return 0 - below(70);
	case 2: return edge[below(10)];
	case 3: case 4: return 0x00200000 + below(1 << 14);
	case 5: return xy(int(below(80)) - 16, int(below(40)) - 8);
	default: return rnd();
	}
}
static void see(Seen& s) {
	for (int i = 0; i < 31; i++) s.r[i] = uint32_t(testChip->m_regs[i].reg);
	memcpy(s.io, testChip->m_IOregs, sizeof(s.io));
	s.pc = testChip->m_pc, s.st = testChip->m_st, s.pitch[0] = testChip->m_convsp, s.pitch[1] = testChip->m_convdp, s.pitch[2] = testChip->m_convmp;
	s.busy = testChip->m_gfxcycles;
}
static const char* name(int i) { static char t[8]; snprintf(t, 8, i < 15 ? "A%d" : i == 15 ? "SP" : "B%d", i < 15 ? i : 30 - i); return t; }
static long number; static uint64_t atStart; static bool replay;
uint32_t testUneven; static int wrong, shown, odd; static bool narrow; static std::map<unsigned, int> of;
static bool same(uint16_t op, Seen const& before, int64_t usedA, int64_t usedB, bool all) {
	Seen a, b; see(a); mineSee(&b); std::string t; char s[200];
	for (int i = 0; i < 31; i++) if (a.r[i] != b.r[i]) { snprintf(s, 200, " %s:%08x/%08x", name(i), b.r[i], a.r[i]); t += s; }
	if (a.pc != b.pc) { snprintf(s, 200, " PC:%08x/%08x", b.pc, a.pc); t += s; }
	if (a.st != b.st) { snprintf(s, 200, " ST:%08x/%08x", b.st, a.st); t += s; }
	if (usedA != usedB && !testHalted) { snprintf(s, 200, " cycles:%d/%d", int(usedB), int(usedA)); t += s; }
	for (int i = 0; i < 64; i++) if (a.io[i] != b.io[i] && !(i == 20 && testChip->m_is_34020)) { snprintf(s, 200, " io%d:%04x/%04x", i, b.io[i], a.io[i]); t += s; }
	for (int i = 0; i < 3; i++) if (a.pitch[i] != b.pitch[i] && (i < 2 || testChip->m_is_34020)) { snprintf(s, 200, " pitch%d:%x/%x", i, b.pitch[i], a.pitch[i]); t += s; }
	if (a.st & b.st & 0x02000000 && a.busy != b.busy && (op & 0xFF00) == 0x0F00) { snprintf(s, 200, " busy:%d/%d", b.busy, a.busy); t += s; }
	int bad = 0;
	if (all) { for (int i = 0; i < 65536; i++) if (memA[i] != memB[i] && bad++ < 4) { snprintf(s, 200, " [%x]:%04x/%04x", i << 4, memB[i], memA[i]); t += s; } }
	else {
		for (int k = 0; k < 2; k++) for (int i = 0; i < (k ? nb : na); i++) { unsigned const at = (k ? logB : logA)[i].at >> 4 & 0xFFFF; if (memA[at] != memB[at] && bad++ < 4) { snprintf(s, 200, " [%x]:%04x/%04x (was %04x)", at << 4, memB[at], memA[at], start[at]); t += s; } }
		if (t.empty() && (na != nb || memcmp(logA, logB, size_t(na) * sizeof(Write)))) { int i = 0; while (i < na && i < nb && !memcmp(&logA[i], &logB[i], sizeof(Write))) i++; snprintf(s, 200, " order: %d/%d writes, first %d %08x=%04x/%08x=%04x", nb, na, i, logB[i].at, logB[i].data, logA[i].at, logA[i].data); t += s; }
	}
	if (bad > 4) { snprintf(s, 200, " (%d words)", bad); t += s; }
	if (t.empty()) return true;
	if ((a.r[29] | a.r[27]) & 15 || testUneven) { odd++; return false; }  // (a pitch or a block that isn't on a whole word)
	wrong++; if (of[op >> 5]++ < 2 && (shown++ < 40 || (op >> 11 == 0x1D && shown < 90))) {
		printf("%04x at %08x:%s\n   before: ST %08x PSIZE %d CONTROL %04x DPYCTL %04x pitch %x %x", op, before.pc, t.c_str(), before.st, before.io[21], before.io[11], before.io[8], before.pitch[0], before.pitch[1]);
		for (int i = 0; i < 31; i++) printf(" %s=%x", name(i), before.r[i]);
		printf("\n   test %ld", number);
		if (replay) for (int i = 0; i < na || i < nb; i++) printf("\n   %3d  %08x=%04x  %08x=%04x%s", i, i < nb ? logB[i].at : 0, i < nb ? logB[i].data : 0, i < na ? logA[i].at : 0, i < na ? logA[i].data : 0, i < na && i < nb && !memcmp(&logA[i], &logB[i], sizeof(Write)) ? "" : " *");
		printf("\n   the last one: %04x at %08x\n", memA[testChip->m_ppc >> 4 & 0xFFFF], testChip->m_ppc);
		if (op == 0xFFFF || ((testChip->m_ppc ^ before.pc) & 0xFFFF0)) { printf("   after:"); for (int i = 0; i < 31; i++) printf(" %s=%x", name(i), a.r[i]); printf(" CONTROL %04x\n", a.io[11]); }
	}
	return false;
}
// A state for both. draws: its registers make sense to the instructions that draw
static void setup(Seen& s, bool draws, bool paged) {
	bool const newer = testChip->m_is_34020;
	memset(&s, 0, sizeof(s));
	static bool filled; if (!filled || below(64) == 0 || paged) { filled = true; for (auto& m : start) m = below(4) ? rnd() : below(2) ? 0 : 0xFFFF; }
	memcpy(memA, start, sizeof(start)); memcpy(memB, start, sizeof(start)); na = nb = 0;
	for (int i = 0; i < 31; i++) s.r[i] = value();
	int const dot = below(newer && !narrow ? 6 : 5);
	uint32_t const spitch = 1u << (6 + below(5)), dpitch = below(2) ? spitch : 1u << (6 + below(5));
	if (draws) {
		uint32_t const base = below(16) << 16;
		auto reg = [&](int b) -> uint32_t& { return s.r[30 - b]; };
		reg(0) = below(2) ? base + below(4096) : xy(below(60), below(20)), reg(2) = below(2) ? base + below(4096) : xy(int(below(60)) - 4, int(below(20)) - 2);
		reg(1) = below(4) ? spitch : below(64) * 16, reg(3) = below(4) ? dpitch : below(64) * 16;
		reg(4) = base + (below(2) ? 0 : below(256) * 16);
		reg(5) = xy(int(below(30)) - 4, int(below(14)) - 4), reg(6) = xy(int(below(90)), int(below(30)));
		reg(7) = xy(below(20) ? below(below(4) ? 24 : 150) : -int(below(5)), below(20) ? below(9) : -int(below(5)));
		reg(10) = below(40), reg(11) = xy(int(below(5)) - 2, int(below(5)) - 2), reg(12) = xy(int(below(5)) - 2, int(below(5)) - 2);
		if (below(2)) reg(8) = below(2) ? 0 : 0xFFFFFFFF, reg(9) = below(2) ? rnd() : reg(8);
	}
	for (int i = 0; i < 64; i++) s.io[i] = below(3) ? rnd() : 0;
	s.io[15] = s.io[16] = 0; s.io[17] = below(8) ? 0 : rnd(), s.io[18] = below(8) ? 0 : rnd() & 0x0E06;
	s.io[8] = (rnd() & ~0x0800) | (below(8) ? 0 : 0x0800);
	s.io[11] = (rnd() & 0x03E0) | (below(2) ? 0 : below(24) << 10); if (below(2)) s.io[11] &= ~0xC0; if (below(2)) s.io[11] &= ~0x20;
	if (newer) s.io[25] = s.io[11];
	s.io[21] = 1 << dot;
	auto conv = [&](uint32_t p) { int k = 31 - __builtin_ctz(p); return uint16_t(newer && !below(3) ? (below(2) ? 0 : k | (27 - below(8)) << 8) : k | (newer ? 0 : rnd() & 0xFFE0)); };
	s.io[19] = conv(spitch), s.io[20] = conv(dpitch), s.io[24] = newer ? conv(dpitch) : s.io[24];
	s.st = (rnd() & 0xF0000000) | (rnd() & 0xFFF) | (below(4) ? 0 : 0x00200000);
	s.pc = 0x00300000 + below(4096) * 16;
	s.clock = 0, s.due = below(4) ? 1000000 : 0, testLeft = s.due ? 2000 : 0;
	mineStart(newer, paged, memB); mineSet(&s);
	auto* c = testChip;
	for (int i = 0; i < 31; i++) c->m_regs[i].reg = int32_t(s.r[i]);
	memcpy(c->m_IOregs, s.io, sizeof(s.io)); memset(c->m_shiftreg, 0, sizeof(c->m_shiftreg));
	c->m_pc = s.pc, c->m_st = s.st, c->m_gfxcycles = 0, c->m_reset_deferred = false, c->m_hblank_stable = 0, c->m_external_host_access = false, testNow = 0, testHalted = 0, testLate = false;
	for (int n : { 21, 11, 8, 19, 20, 24 }) if (n != 24 || newer) { c->io_register_w(n, s.io[n], 0xffff); mineRegister(n, s.io[n]); }
	Seen t; mineSee(&t); memcpy(s.pitch, t.pitch, sizeof(s.pitch));
}
static void both(int n, int64_t& usedA, int64_t& usedB) {
	Seen t; mineSee(&t); int64_t const at = t.clock;
	budget = n; testChip->m_icount = n; testChip->execute_run(); usedA = n - testChip->m_icount; testNow += usedA; budget = testChip->m_icount = 0;
	mineRun(n); mineSee(&t); usedB = t.clock - at;
}
 static uint16_t opNow; static Seen* stateNow;
#include <signal.h>
#include <unistd.h>
#include <setjmp.h>
#include <sys/time.h>
static sigjmp_buf out; static long before = -1, skipped;
static void late(int) { if (before == number) { skipped++; siglongjmp(out, 1); } before = number; }  // (rectangles of a billion dots)
int main(int argc, char** argv) {
	setvbuf(stdout, nullptr, _IOLBF, 0); signal(SIGALRM, late); struct itimerval const often = { { 0, 200000 }, { 0, 200000 } }; setitimer(ITIMER_REAL, &often, nullptr);
	long const tests = argc > 1 ? atol(argv[1]) : 1000000; state = (argc > 2 ? strtoull(argv[2], 0, 0) : 1) * 0x9E3779B97F4A7C15ull | 1; bool const newer = argc > 3 && atoi(argv[3]);
	machine_config config; tms34010_device old(config, "a", nullptr, 0); tms34020_device fresh(config, "b", nullptr, 0);
	testChip = newer ? static_cast<tms340x0_device*>(&fresh) : &old; testChip->device_start();
	testChip->m_to_shiftreg_cb.set([](offs_t at, uint16_t* row) { for (int i = 0; i < 256; i++) row[i] = memA[((at >> 4 & 0xFF00) + i) & 0xFFFF]; logWrite(0, at | 1, 1); });
	testChip->m_from_shiftreg_cb.set([](offs_t at, uint16_t* row) { for (int i = 0; i < 256; i++) memA[((at >> 4 & 0xFF00) + i) & 0xFFFF] = row[i]; logWrite(0, at | 1, 2); });
	static uint16_t const drawing[] = { 0x0F00, 0x0F20, 0x0F40, 0x0F60, 0x0F80, 0x0FA0, 0x0FC0, 0x0FE0, 0xDF1A, 0xDF9A };
	long steps = 0;
	long const from = 0, wanted = argc > 4 ? atol(argv[4]) : -1, to = wanted < 0 ? tests : wanted + 1;  // (all before it are run too: they leave memory as it finds it)
	for (long n = from; n < to && wrong < 20000; n++) {
		atStart = state, replay = n == wanted, testUneven = 0;
		Seen s; bool const program = n % 16 == 15, draws = n % 4 == 3 && !program; uint16_t op = uint16_t(n * 40503u >> 1); if (draws) op = drawing[below(10)];
		bool const pixels = op >= 0xF000 || (op >= 0xE000 && op < 0xEA00), rect = (op & 0xFF10) == 0x0F00 || (op & 0xFFF0) == 0x00F0 || (op & 0xFF70) == 0xDF10;
		bool const paged = program; number = n, opNow = op, stateNow = &s; if (sigsetjmp(out, 1)) continue;
		narrow = rect && op >= 0x0F00 && op < 0x1000; setup(s, draws || rect || (pixels && below(2)), paged);
		if ((op & 0xFFF0) == 0x00F0) { uint32_t const bits = below(400); s.r[23] = bits; Seen t; mineSee(&t); t.r[23] = bits; for (int i : { 28, 30 }) { t.r[i] = s.r[i] &= ~15u; testChip->m_regs[i].reg = int32_t(s.r[i]); } mineSet(&t); testChip->m_regs[23].reg = int32_t(bits); }  // (MAME's ignores the lowest bits)
		int64_t a, b;
		if (program) {  // a few dozen instructions in one go, and again
			for (int i = 0; i < 65536; i++) if ((memA[i] & 0xFF00) == 0x0F00 || (memA[i] & 0xFFF0) == 0x00F0) memA[i] = memB[i] = 0x0300;
			if (replay) {  // step by step until they part
				int64_t left = 0; for (int i = 0; i < 4; i++) left += 1 + below(120);
				for (int64_t used = 0; used < left; used += a) {
					uint32_t const at = mineAt(); both(1, a, b); Seen t; see(t); int64_t const took = t.clock; (void) took;
					bool apart = false; for (int i = 0; i < 31; i++) apart |= t.r[i] != uint32_t(testChip->m_regs[i].reg);
					bool const words = memcmp(memA, memB, sizeof(memA));
					printf("  %08x: %04x %04x %04x  ST %08x/%08x SP %08x/%08x PC %08x/%08x cycles %lld/%lld%s%s\n", at, memA[at >> 4 & 0xFFFF], memA[(at >> 4) + 1 & 0xFFFF], memA[(at >> 4) + 2 & 0xFFFF], t.st, testChip->m_st, t.r[15], uint32_t(testChip->m_regs[15].reg), t.pc, testChip->m_pc, (long long) b, (long long) a, apart ? " registers apart" : "", words ? " memory apart" : "");
					if (apart || words || t.pc != testChip->m_pc) { for (int i = 0; i < 65536; i++) if (memA[i] != memB[i]) printf("    [%x]: %04x/%04x\n", i << 4, memB[i], memA[i]); break; }
				}
				break;
			}
			for (int i = 0; i < 4; i++) { both(1 + below(120), a, b); steps++; if (!same(0xFFFF, s, a, b, true) || testHalted) break; }
			continue;
		}
		memA[s.pc >> 4 & 0xFFFF] = memB[s.pc >> 4 & 0xFFFF] = op;
		for (int i = 1; i < 40; i++) { unsigned const at = ((s.pc >> 4) + i) & 0xFFFF; uint16_t const w = memA[at]; if ((w & 0xFF00) == 0x0F00 || (w & 0xFFF0) == 0x00F0 || (w & 0xFF00) == 0xDF00) memA[at] = memB[at] = 0x0300; }  // (one that takes no time is followed by another)
		int const slice = below(2) ? 1 : 1 + below(60);
		if (replay && getenv("STEP")) {
			for (int64_t used = 0; used < atoi(getenv("STEP")); used += a) {
				Seen m; mineSee(&m); both(1, a, b); Seen k; mineSee(&k); Seen t; see(t);
				bool apart = false; for (int i = 0; i < 31; i++) apart |= t.r[i] != k.r[i];
				bool const words = memcmp(memA, memB, sizeof(memA));
				printf("  %08x: %04x %04x %04x  ST %08x/%08x SP %08x/%08x PC %08x/%08x INTPEND %04x/%04x INTENB %04x/%04x HSTCTLH %04x/%04x cycles %lld/%lld%s%s\n", m.pc, memA[m.pc >> 4 & 0xFFFF], memA[(m.pc >> 4) + 1 & 0xFFFF], memA[(m.pc >> 4) + 2 & 0xFFFF], k.st, t.st, k.r[15], t.r[15], k.pc, t.pc, k.io[18], t.io[18], k.io[17], t.io[17], k.io[16], t.io[16], (long long) b, (long long) a, apart ? " registers apart" : "", words ? " memory apart" : "");
				if (apart || words || t.pc != k.pc) { for (int i = 0; i < 65536; i++) if (memA[i] != memB[i]) printf("    [%x]: %04x/%04x\n", i << 4, memB[i], memA[i]); break; }
			}
			continue;
		}
		for (int i = 0; i < 3000; i++) { both(rect ? slice : 1, a, b); steps++; if (replay) { Seen t; see(t); printf("  step %d: ppc %08x op %04x budget %d st %08x busy %d B0=%x B1=%x B2=%x B3=%x B7=%x CONTROL %04x PSIZE %d pitch %x %x\n", i, testChip->m_ppc, memA[testChip->m_ppc >> 4 & 0xFFFF], slice, t.st, t.busy, t.r[30], t.r[29], t.r[28], t.r[27], t.r[23], t.io[11], t.io[21], t.pitch[0], t.pitch[1]); } if (!same(op, s, a, b, false) || testHalted || !(testChip->m_st & 0x02000000) || (testChip->m_pc >> 4 & 0xFFFF) != (s.pc >> 4 & 0xFFFF)) break; }
	}
	printf("%ld steps, %d wrong, %ld tests too long, %d not on whole words\n", steps, wrong, skipped, odd); for (auto& o : of) printf(" %04x:%d", o.first << 5, o.second); printf("\n");
	return wrong != 0;
}
