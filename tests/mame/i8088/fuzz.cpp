/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// arqCADE's 8088 beside MAME's, one instruction at a time from random states: fuzz CASES SEED [FIRST OPCODE]
// Where the two are meant to differ is left out below, with the reason beside it. One case in several million is wrong by chance: an
// interrupt's stack that lies on its own program, or a division by zero behind a prefix, after which MAME runs one instruction more.
#include "emu.h"
#define private public
#define protected public
#include "cpu/i86/i86.cpp"
extern "C" {
#include "cpu8088.h"
bool arcMameLike = true;
}
#include <cstdio>
#include <cstdlib>
struct Log { u32 at; u8 data, kind; bool operator==(const Log& o) const { return at == o.at && data == o.data && kind == o.kind; } };
static std::vector<Log> logs[2];
static std::vector<std::pair<u32, u8>> undo;
static u8 memory[1 << 20], *seen = memory;
static int who;
static u8 vec = 0x21;
extern "C" u8 theirRead(u32 a) { return memory[a]; }
extern "C" void theirWrite(u32 a, u8 d) { logs[who].push_back({a, d, 1}); undo.push_back({a, memory[a]}); memory[a] = d; }
extern "C" u8 theirIn(u16 p) { logs[who].push_back({p, 0, 2}); return u8(p * 7 + 3); }
extern "C" void theirOut(u16 p, u8 d) { logs[who].push_back({p, d, 3}); }
extern "C" u8 theirVector(void) { return vec; }

using u64 = uint64_t;
static u64 rng;
static u32 rnd() { rng ^= rng << 13, rng ^= rng >> 7, rng ^= rng << 17; return u32(rng >> 16); }
static void back() { while (!undo.empty()) { memory[undo.back().first] = undo.back().second; undo.pop_back(); } }
static Arc8088 p;
static Arc8088Bus bus;
int main(int argc, char** argv) {
	long const cases = argc > 1 ? atol(argv[1]) : 1000000;
	rng = 0x9E3779B97F4A7C15ull ^ (argc > 2 ? strtoull(argv[2], 0, 0) * 0x1234567 : 1);
	int const only = argc > 3 ? int(strtol(argv[3], 0, 16)) : -1;
	for (auto& m : memory) m = u8(rnd());
	for (u32 v : { 0 * 4, 2 * 4, 0x21 * 4 })   // an interrupt's program begins with a NOP, so that the instruction before it is what is looked at
		memory[((u32(memory[v + 3] << 8 | memory[v + 2]) << 4) + (memory[v + 1] << 8 | memory[v])) & 0xFFFFF] = 0x90;
	i8088_cpu_device d{ machine_config(), "", nullptr, 0 };
	d.spaces[AS_IO].kind = AS_IO;
	d.device_start();
	d.device_reset();
	bus.readOther = theirRead, bus.writeOther = theirWrite, bus.in = theirIn, bus.out = theirOut, bus.acknowledge = theirVector;
	long wrong[256] = {}, shown = 0, all = 0;
	for (long n = 0; n < cases; n++) {
		arc8088Power(&p);
		d.device_reset();
		d.m_pending_irq = 0;
		for (int i = 0; i < 8; i++) d.m_regs.w[i] = p.r[i] = u16(rnd() % 8 ? rnd() : rnd() % 2 ? 0 : rnd() % 2 ? 0xFFFF : rnd() & 0xFF);
		for (int i = 0; i < 4; i++) d.m_sregs[i] = p.segment[i] = u16(rnd());
		u16 const f = u16(rnd());
		d.ExpandFlags(f | 0xF000), p.flags = f & 0xFD5;
		d.m_ip = p.pc = u16(rnd());
		u8 code[8];
		for (u8& c : code) c = u8(rnd());
		code[0] = u8(only >= 0 ? only : n & 255);
		auto prefix = [](u8 c) { return (c & 0xE7) == 0x26 || (c & 0xFC) == 0xF0; };
		if ((code[0] & 0xFE) == 0xF0) continue;
		if (prefix(code[0])) {   // one more prefix at most, then a string instruction often
			static const u8 strings[10] = { 0xA4, 0xA5, 0xA6, 0xA7, 0xAA, 0xAB, 0xAC, 0xAD, 0xAE, 0xAF };
			int i = 1;
			if (rnd() % 3 == 0) code[1] = (code[0] & 0xFE) == 0xF2 ? u8(0x26 | rnd() % 4 << 3) : u8(0xF2 | (rnd() & 1)), i = 2;
			bool const rep = (code[0] & 0xFE) == 0xF2 || (i == 2 && (code[1] & 0xFE) == 0xF2);
			if (rep || rnd() % 2) code[i] = strings[rnd() % 10];
			while (prefix(code[i])) code[i] = u8(rnd());
			if (rnd() % 2) d.m_regs.w[1] = p.r[1] = u16(rnd() % 40);
		}
		if ((code[0] & 0xFE) == 0xD2 && rnd() % 4) d.m_regs.w[1] = p.r[1] = u16(rnd() % 20);
		u32 const base = (u32(p.segment[1]) << 4);
		for (int i = 0; i < 8; i++) {
			u32 const a = (base + u16(p.pc + i)) & 0xFFFFF;
			undo.push_back({a, memory[a]});
			memory[a] = code[i];
		}
		for (int i = 0; i < 170 && prefix(code[0]); i++) {   // nothing to do after a repeated instruction
			int const from = prefix(code[1]) ? 3 : 2;
			u32 const a = (base + u16(p.pc + from + i)) & 0xFFFFF;
			bool const rep = (code[0] & 0xFE) == 0xF2 || (prefix(code[1]) && (code[1] & 0xFE) == 0xF2);
			if (!rep) break;
			undo.push_back({a, memory[a]});
			memory[a] = 0x90;
		}
		auto const start = undo;
		bool const calm = prefix(code[0]), irq = !calm && rnd() % 32 == 0, nmi = !calm && rnd() % 64 == 0;
		p.irq = irq, p.nmi = nmi;
		d.m_pending_irq = (irq ? 1 : 0) | (nmi ? 2 : 0);
		u8 const deaf = rnd() % 32 == 0;
		d.m_no_interrupt = deaf, p.deaf = deaf;
		bool const rep = (code[0] & 0xFE) == 0xF2 || (prefix(code[0]) && prefix(code[1]) && (code[1] & 0xFE) == 0xF2);
		int const slice = rep ? 1 + rnd() % 300 : 1;
		Arc8088 const before = p;
		logs[0].clear(), logs[1].clear();
		who = 0;
		undo.clear();
		d.m_icount = slice;
		d.execute_run();
		int took = slice - d.m_icount;
		while (d.m_seg_prefix_next) { d.m_icount = 1; d.execute_run(); took += 1 - d.m_icount; }
		back();
		who = 1;
		arc8088Run(&p, &bus, slice);
		back();
		undo = start;
		back();
		u8 op = code[0];
		for (int i = 0; prefix(op) && i < 3; i++) op = code[i + 1];
		// what is meant to be otherwise: see the messages
		u16 skip = 0;
		u8 const form = code[prefix(code[0]) ? prefix(code[1]) ? 3 : 2 : 1], how = form >> 3 & 7;
		if ((op & 0xFE) == 0xF6 && how == 5) skip |= 0x801;                  // IMUL's carry
		if (op == 0xD4) skip |= 0xC0;                                        // AAM's sign and zero
		if (op == 0xD2 || op == 0xD3) skip |= 0x800;                         // the overflow after more than one shift
		if (op == 0x27 || op == 0x2F) skip |= 0x10;                          // the half carry after DAA without one
		if (op >= 0xD0 && op < 0xD4 && how == 6) continue;                   // an instruction that isn't in the manual
		if ((op == 0xC4 || op == 0xC5 || op == 0x8D) && form >= 0xC0) continue;
		if (op == 0xFF && (how == 3 || how == 5) && form >= 0xC0) continue;
		if (op == 0xFF && how == 6 && form == 0xF4) continue;                // PUSH SP by its long form
		if (op == 0xFE && how > 1) continue;
		if ((op == 0x27 || op == 0x2F || op == 0x37 || op == 0x3F)) {
			u8 const al = u8(before.r[0]);
			if ((al & 15) > 9 || al > 0x99 || (before.flags & 0x10 && ((al & 15) > 5 || op == 0x2F || op == 0x3F))) continue;   // not the digits of a sum
		}
		if (op == 0x9B || op == 0xCD || op == 0xF4) continue;
		if (op == 0x82) continue;                          // MAME extends the sign of its byte into the carry
		if ((op & 0xEE) == 0x6C && (before.flags & 0x40)) continue;  // "less" with a zero, which no sum gives
		if ((op & 0xFE) == 0xF6 && how < 2) skip |= 0x10;                     // TEST's half carry
		all++;
		u16 const mine = (p.flags | 0xF002) & ~skip, his = d.CompressFlags() & ~skip;
		bool bad = memcmp(p.r, d.m_regs.w, 16) || memcmp(p.segment, d.m_sregs, 8) || p.pc != d.m_ip || p.clock != took || !(logs[0] == logs[1]);
		bool const pushed = logs[0].size() && skip;   // (flags that were pushed after it can't be told apart)
		if (mine != his && !pushed) bad = true;
		if (bad) {
			wrong[op]++;
			if (shown++ < 12) {
				printf("%02x %02x %02x %02x %02x %02x (slice %d, irq %d nmi %d deaf %d): cycles %d/%d ip %04x/%04x flags %04x/%04x writes %zu/%zu\n", code[0], code[1], code[2], code[3],
					code[4], code[5], slice, irq, nmi, deaf, int(p.clock), took, p.pc, d.m_ip, mine, his, logs[1].size(), logs[0].size());
				if (irq || nmi || logs[0].size() == 6) {   // (the program that an interrupt went to: what the last instruction's bytes are laid over isn't a NOP)
					u32 const v = irq && !nmi ? 0x21 * 4 : nmi ? 2 * 4 : 0, at = (u32(memory[v + 3] << 8 | memory[v + 2]) << 4) + (memory[v + 1] << 8 | memory[v]);
					printf("   an interrupt's program at %05x, the instruction at %05x\n", at & 0xFFFFF, base & 0xFFFFF);
				}
				for (int i = 0; i < 8; i++) if (p.r[i] != d.m_regs.w[i]) printf("   r%d %04x/%04x was %04x\n", i, p.r[i], d.m_regs.w[i], before.r[i]);
				for (int i = 0; i < 4; i++) if (p.segment[i] != d.m_sregs[i]) printf("   s%d %04x/%04x was %04x\n", i, p.segment[i], d.m_sregs[i], before.segment[i]);
				for (size_t i = 0; i < 6 && i < std::max(logs[0].size(), logs[1].size()); i++) {
					if (i < logs[1].size()) printf("   %d:%05x=%02x", logs[1][i].kind, logs[1][i].at, logs[1][i].data);
					if (i < logs[0].size()) printf(" / %d:%05x=%02x", logs[0][i].kind, logs[0][i].at, logs[0][i].data);
					printf("\n");
				}
			}
		}
	}
	long sum = 0;
	for (int i = 0; i < 256; i++) if (wrong[i]) printf("op %02x: %ld wrong\n", i, wrong[i]), sum += wrong[i];
	printf("%ld cases compared, %ld wrong\n", all, sum);
	return sum != 0;
}
