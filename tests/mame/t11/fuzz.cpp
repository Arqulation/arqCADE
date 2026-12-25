/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// arqCADE's T-11 beside MAME's, one instruction at a time from random states: fuzz CASES SEED [INSTRUCTION, in octal]
// What they read and write has to be the same and in the same order, but for what is left out below with the reason beside it.
#include "emu.h"
#define private public
#define protected public
#include "t11.cpp"
extern "C" {
#include "cput11.h"
}
#include <cstdio>
#include <cstdlib>
struct Log { u32 at; u8 data, kind; bool operator==(const Log& o) const { return at == o.at && data == o.data && kind == o.kind; } };
static std::vector<Log> logs[2];
static std::vector<std::pair<u32, u8>> undo;
static u8 memory[1 << 16];
static int who;
static u8 vec;
extern "C" u8 theirRead(u32 a) { a &= 0xFFFF; logs[who].push_back({ a, memory[a], 0 }); return memory[a]; }
extern "C" void theirWrite(u32 a, u8 d) { a &= 0xFFFF; logs[who].push_back({ a, d, 1 }); undo.push_back({ a, memory[a] }); memory[a] = d; }
extern "C" u8 theirIn(u16) { return 0; }
extern "C" void theirOut(u16, u8) {}
extern "C" u8 theirVector(void) { return vec; }
static uint16_t readOther(uint16_t at, uint16_t mask) {
	u16 data = 0;
	if (mask & 0xFF) data = theirRead(at);
	if (mask & 0xFF00) data |= theirRead(at + 1) << 8;
	return data;
}
static void writeOther(uint16_t at, uint16_t data, uint16_t mask) {
	if (mask & 0xFF) theirWrite(at, u8(data));
	if (mask & 0xFF00) theirWrite(at + 1, u8(data >> 8));
}
static uint8_t taken(unsigned) { return vec; }

static uint64_t rng;
static u32 rnd() { rng ^= rng << 13, rng ^= rng >> 7, rng ^= rng << 17; return u32(rng >> 16); }
static void back() { while (!undo.empty()) { memory[undo.back().first] = undo.back().second; undo.pop_back(); } }

int main(int argc, char** argv) {
	long const cases = argc > 1 ? atol(argv[1]) : 1000000;
	rng = 0x9E3779B97F4A7C15ull ^ (argc > 2 ? strtoull(argv[2], 0, 0) * 0x1234567 : 1);
	long const only = argc > 3 ? strtol(argv[3], 0, 8) : -1;
	for (auto& m : memory) m = u8(rnd());
	t11_device d{ machine_config(), "", nullptr, 0 };
	d.m_in_iack_func.call = [] { return vec; };
	static ArcT11 p;
	static ArcT11Bus bus;
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	long wrong = 0, all = 0, whole[16] = {};
	for (long n = 0; n < cases; n++) {
		u16 const mode = u16(rnd());
		d.set_initial_mode(mode);
		d.device_start();
		d.device_reset();
		arcT11Power(&p, mode);
		if (p.start != d.m_initial_pc || p.r[7] != d.m_reg[7].w.l || p.r[6] != d.m_reg[6].w.l || p.psw != d.m_psw.b.l) printf("after a reset it isn't the same\n"), wrong++;
		for (int i = 0; i < 8; i++) d.m_reg[i].d = p.r[i] = u16(rnd() % 8 ? rnd() : rnd() % 2 ? 0 : rnd() % 2 ? 0xFFFF : rnd() % 2 ? 0x7FFF : 0x8000);
		d.m_psw.d = p.psw = u8(rnd()) & 0xEF;      // (without the trace trap)
		d.m_reg[7].d = p.r[7] &= 0xFFFE;
		u16 const code = u16(only >= 0 ? only : rnd() % 4 ? rnd() : rnd() & 0x8FFF);
		undo.clear();
		undo.push_back({ p.r[7], memory[p.r[7]] }), undo.push_back({ p.r[7] + 1u, memory[p.r[7] + 1] });
		memory[p.r[7]] = u8(code), memory[p.r[7] + 1] = u8(code >> 8);
		auto const start = undo;
		if (code == 1 || code == 7) { back(); continue; }     // WAIT, whose time is whatever is left; MFPT, which takes none in MAME
		bool const changes = code < 8 || (code & 0177700) == 0106400 || (code & 0177000) == 0104000;
		bool const traps = !changes && rnd() % 16 == 0;
		d.m_cp_state = p.lines = traps ? rnd() & 15 : 0;
		d.m_vec_active = p.vectored = rnd() & 1;
		vec = u8(rnd()), memory[0xFFFF] = memory[0xFFFF];
		ArcT11 const before = p;
		logs[0].clear(), logs[1].clear();
		who = 0;
		d.m_icount = 1;
		d.execute_run();
		int const took = 1 - d.m_icount;
		undo.erase(undo.begin(), undo.begin() + 2);
		back();
		memory[before.r[7]] = u8(code), memory[before.r[7] + 1] = u8(code >> 8);
		who = 1;
		arcT11Run(&p, &bus, 1);
		if (traps && took == p.clock + 114) arcT11Run(&p, &bus, p.clock + 1);  // (after a trap MAME looks for interrupts in the same step)
		back();
		undo = start;
		back();
		// An instruction with bytes whose first number stands behind it: MAME takes the whole word, which spoils the carry and the overflow
		unsigned const what = code >> 12;
		bool const byte = what >= 011 && what <= 015 && (code & 07700) == 02700;
		unsigned const skip = byte && what == 012 ? 3 : 0;
		bool const only114 = traps && took == 114;           // (an interrupt alone, whose vector may lie where the instruction does)
		if (byte && !only114 && logs[0].size() > 3 && logs[0][3].at == u16(before.r[7] + 3)) logs[0].erase(logs[0].begin() + 3);
		// (an address that wraps round within a word is another matter in the two)
		bool wraps = false;
		for (auto& l : logs) for (Log& x : l) wraps = wraps || x.at >= 0xFFFE;
		if (wraps) continue;
		all++, whole[code >> 12]++;
		bool bad = p.clock != took || ((p.psw ^ d.m_psw.b.l) & ~skip) || logs[0] != logs[1];
		for (int i = 0; i < 8; i++) bad = bad || p.r[i] != d.m_reg[i].w.l;
		if (bad && wrong++ < 12) {
			printf("%06o (lines %d, vectored %d): cycles %d/%d psw %03o/%03o was %03o\n", code, before.lines, before.vectored, int(p.clock), took, p.psw, d.m_psw.b.l, before.psw);
			for (int i = 0; i < 8; i++) if (p.r[i] != d.m_reg[i].w.l) printf("   r%d %06o/%06o was %06o\n", i, p.r[i], d.m_reg[i].w.l, before.r[i]);
			for (size_t i = 0; i < std::max(logs[0].size(), logs[1].size()); i++) {
				if (i < logs[1].size() && i < logs[0].size() && logs[0][i] == logs[1][i]) continue;
				if (i < logs[1].size()) printf("   %d:%06o=%03o", logs[1][i].kind, logs[1][i].at, logs[1][i].data);
				if (i < logs[0].size()) printf(" / %d:%06o=%03o", logs[0][i].kind, logs[0][i].at, logs[0][i].data);
				printf("\n");
			}
		}
	}
	printf("%ld cases compared, %ld wrong; by their first four bits:", all, wrong);
	for (long const n : whole) printf(" %ld", n);
	printf("\n");
	return wrong != 0;
}
