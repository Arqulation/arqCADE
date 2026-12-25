/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The SH-3's instructions, once for those in a row and once (with SLOT) for those in a delay slot. cpush3.c says what the names mean.
// pc is the address of the instruction and 2; what an instruction takes besides its one clock is added to clock.

// 0xxx
L(STC_SR) RN = p->sr | t; NEXT;
L(STC_GBR) RN = p->gbr; NEXT;
L(STC_VBR) RN = p->vbr; NEXT;
L(STC_SSR) RN = p->ssr; NEXT;
L(STC_SPC) RN = p->spc; NEXT;
L(STC_BANK) RN = p->bank[op >> 4 & 7]; NEXT;
L(PREF) prefetch(p, RN, clock); NEXT;
L(MOVB_S0) STORE1(RN + r[0], RM); NEXT;
L(MOVW_S0) STORE2(RN + r[0], RM); NEXT;
L(MOVL_S0) STORE4(RN + r[0], RM); NEXT;
L(MULL) p->macl = RN * RM; clock++; NEXT;
L(CLRT) t = 0; NEXT;
L(SETT) t = 1; NEXT;
L(CLRMAC) p->mach = p->macl = 0; NEXT;
L(CLRS) p->sr &= ~SR_S; NEXT;
L(SETS) p->sr |= SR_S; NEXT;
L(NOP) NEXT;
L(DIV0U) p->sr &= ~(SR_M | SR_Q); t = 0; NEXT;
L(MOVT) RN = t; NEXT;
L(STS_MACH) RN = p->mach; NEXT;
L(STS_MACL) RN = p->macl; NEXT;
L(STS_PR) RN = p->pr; NEXT;
L(MOVB_L0) RN = (uint32_t) (int8_t) LOAD1(RM + r[0]); NEXT;
L(MOVW_L0) RN = (uint32_t) (int16_t) LOAD2(RM + r[0]); NEXT;
L(MOVL_L0) RN = LOAD4(RM + r[0]); NEXT;
L(MACL) {
	int64_t const a = (int32_t) LOAD4(RN);
	RN += 4;
	int64_t const b = (int32_t) LOAD4(RM);
	RM += 4;
	macLong(p, a * b);
	TAKES(1, 2);
	NEXT;
}

// 1xxx, 5xxx: with a displacement
L(MOVL_S4) STORE4(RN + (op & 15) * 4, RM); NEXT;
L(MOVL_L4) RN = LOAD4(RM + (op & 15) * 4); NEXT;

// 2xxx
L(MOVB_S) STORE1(RN, RM); NEXT;
L(MOVW_S) STORE2(RN, RM); NEXT;
L(MOVL_S) STORE4(RN, RM); NEXT;
L(MOVB_M) address = RN - 1; STORE1(address, RM); RN = address; NEXT;
L(MOVW_M) address = RN - 2; STORE2(address, RM); RN = address; NEXT;
L(MOVL_M) address = RN - 4; STORE4(address, RM); RN = address; NEXT;
L(DIV0S) {
	uint32_t const q = RN >> 31, m = RM >> 31;
	p->sr = (p->sr & ~(SR_M | SR_Q)) | q << 8 | m << 9;
	t = q ^ m;
	NEXT;
}
L(TST) t = !(RN & RM); NEXT;
L(AND) RN &= RM; NEXT;
L(XOR) RN ^= RM; NEXT;
L(OR) RN |= RM; NEXT;
L(CMPSTR) address = RN ^ RM; t = ((address - 0x01010101) & ~address & 0x80808080) != 0; NEXT;
L(XTRCT) RN = RM << 16 | RN >> 16; NEXT;
L(MULUW) p->macl = (RN & 0xFFFF) * (RM & 0xFFFF); NEXT;
L(MULSW) p->macl = (uint32_t) ((int32_t) (int16_t) RN * (int16_t) RM); NEXT;

// 3xxx
L(CMPEQ) t = RN == RM; NEXT;
L(CMPHS) t = RN >= RM; NEXT;
L(CMPGE) t = (int32_t) RN >= (int32_t) RM; NEXT;
L(CMPHI) t = RN > RM; NEXT;
L(CMPGT) t = (int32_t) RN > (int32_t) RM; NEXT;
L(DIV1) {
	uint32_t const m = p->sr >> 9 & 1, by = RM, before = RN << 1 | t;
	uint32_t const out = RN >> 31, less = (p->sr >> 8 & 1) == m;
	uint32_t const after = less ? before - by : before + by;
	uint32_t const q = out ^ m ^ (less ? after > before : after < before);
	RN = after;
	p->sr = (p->sr & ~SR_Q) | q << 8;
	t = q == m;
	NEXT;
}
L(DMULUL) {
	uint64_t const product = (uint64_t) RN * RM;
	p->mach = (uint32_t) (product >> 32), p->macl = (uint32_t) product;
	clock++;
	NEXT;
}
L(DMULSL) {
	int64_t const product = (int64_t) (int32_t) RN * (int32_t) RM;
	p->mach = (uint32_t) ((uint64_t) product >> 32), p->macl = (uint32_t) product;
	clock++;
	NEXT;
}
L(SUB) RN -= RM; NEXT;
L(SUBC) {
	uint32_t const less = RN - RM, borrow = RN < RM;
	RN = less - t;
	t = borrow | (less < t);
	NEXT;
}
L(SUBV) address = RN - RM; t = ((RN ^ RM) & (RN ^ address)) >> 31; RN = address; NEXT;
L(ADD) RN += RM; NEXT;
L(ADDC) {
	uint32_t const sum = RN + RM, carry = sum < RN;
	RN = sum + t;
	t = carry | (RN < sum);
	NEXT;
}
L(ADDV) address = RN + RM; t = (~(RN ^ RM) & (RN ^ address)) >> 31; RN = address; NEXT;

// 4xxx
L(SHLL) t = RN >> 31; RN <<= 1; NEXT;
L(SHLR) t = RN & 1; RN >>= 1; NEXT;
L(SHAR) t = RN & 1; RN = (uint32_t) ((int32_t) RN >> 1); NEXT;
L(DT) t = !--RN; NEXT;
L(CMPPZ) t = (int32_t) RN >= 0; NEXT;
L(CMPPL) t = (int32_t) RN > 0; NEXT;
L(ROTL) t = RN >> 31; RN = RN << 1 | t; NEXT;
L(ROTR) t = RN & 1; RN = RN >> 1 | t << 31; NEXT;
L(ROTCL) address = RN >> 31; RN = RN << 1 | t; t = address; NEXT;
L(ROTCR) address = RN & 1; RN = RN >> 1 | t << 31; t = address; NEXT;
L(SHLL2) RN <<= 2; NEXT;
L(SHLL8) RN <<= 8; NEXT;
L(SHLL16) RN <<= 16; NEXT;
L(SHLR2) RN >>= 2; NEXT;
L(SHLR8) RN >>= 8; NEXT;
L(SHLR16) RN >>= 16; NEXT;
L(SHAD) {
	uint32_t const by = RM;
	RN = !(by >> 31) ? RN << (by & 31) : by & 31 ? (uint32_t) ((int32_t) RN >> (32 - (by & 31))) : (uint32_t) ((int32_t) RN >> 31);
	NEXT;
}
L(SHLD) {
	uint32_t const by = RM;
	RN = !(by >> 31) ? RN << (by & 31) : by & 31 ? RN >> (32 - (by & 31)) : 0;
	NEXT;
}
L(STSL_MACH) address = RN - 4; STORE4(address, p->mach); RN = address; NEXT;
L(STSL_MACL) address = RN - 4; STORE4(address, p->macl); RN = address; NEXT;
L(STSL_PR) address = RN - 4; STORE4(address, p->pr); RN = address; NEXT;
L(STCL_SR) address = RN - 4; STORE4(address, p->sr | t); RN = address; TAKES(0, 1); NEXT;
L(STCL_GBR) address = RN - 4; STORE4(address, p->gbr); RN = address; TAKES(0, 1); NEXT;
L(STCL_VBR) address = RN - 4; STORE4(address, p->vbr); RN = address; TAKES(0, 1); NEXT;
L(STCL_SSR) address = RN - 4; STORE4(address, p->ssr); RN = address; NEXT;
L(STCL_SPC) address = RN - 4; STORE4(address, p->spc); RN = address; NEXT;
L(STCL_BANK) address = RN - 4; STORE4(address, p->bank[op >> 4 & 7]); RN = address; clock++; NEXT;
L(LDSL_MACH) p->mach = LOAD4(RN); RN += 4; NEXT;
L(LDSL_MACL) p->macl = LOAD4(RN); RN += 4; NEXT;
L(LDSL_PR) p->pr = LOAD4(RN); RN += 4; NEXT;
L(LDCL_SR) address = LOAD4(RN); RN += 4; statusSet(p, address); t = address & 1; TAKES(6, 2); NEXT;
L(LDCL_GBR) p->gbr = LOAD4(RN); RN += 4; TAKES(0, 2); NEXT;
L(LDCL_VBR) p->vbr = LOAD4(RN); RN += 4; TAKES(0, 2); NEXT;
L(LDCL_SSR) p->ssr = LOAD4(RN); RN += 4; NEXT;
L(LDCL_SPC) p->spc = LOAD4(RN); RN += 4; NEXT;
L(LDCL_BANK) p->bank[op >> 4 & 7] = LOAD4(RN); RN += 4; NEXT;
L(LDS_MACH) p->mach = RN; NEXT;
L(LDS_MACL) p->macl = RN; NEXT;
L(LDS_PR) p->pr = RN; NEXT;
L(LDC_SR) address = RN; statusSet(p, address); t = address & 1; TAKES(4, 0); NEXT;
L(LDC_GBR) p->gbr = RN; NEXT;
L(LDC_VBR) p->vbr = RN; NEXT;
L(LDC_SSR) p->ssr = RN; NEXT;
L(LDC_SPC) p->spc = RN; NEXT;
L(LDC_BANK) p->bank[op >> 4 & 7] = RN; NEXT;
L(TAS) address = LOAD1(RN); t = !address; STORE1(RN, address | 0x80); TAKES(2, 3); NEXT;
L(MACW) {
	int32_t const a = (int16_t) LOAD2(RN);
	RN += 2;
	int32_t const b = (int16_t) LOAD2(RM);
	RM += 2;
	macWord(p, a * b);
	TAKES(1, 2);
	NEXT;
}

// 6xxx
L(MOVB_L) RN = (uint32_t) (int8_t) LOAD1(RM); NEXT;
L(MOVW_L) RN = (uint32_t) (int16_t) LOAD2(RM); NEXT;
L(MOVL_L) RN = LOAD4(RM); NEXT;
L(MOV) RN = RM; NEXT;
L(MOVB_P) address = (uint32_t) (int8_t) LOAD1(RM); RM += 1; RN = address; NEXT;
L(MOVW_P) address = (uint32_t) (int16_t) LOAD2(RM); RM += 2; RN = address; NEXT;
L(MOVL_P) address = LOAD4(RM); RM += 4; RN = address; NEXT;
L(NOT) RN = ~RM; NEXT;
L(SWAPB) RN = (RM & 0xFFFF0000) | (RM & 0xFF) << 8 | (RM >> 8 & 0xFF); NEXT;
L(SWAPW) RN = RM << 16 | RM >> 16; NEXT;
L(NEGC) address = 0 - RM; RN = address - t; t = (address != 0) | (address < t); NEXT;
L(NEG) RN = 0 - RM; NEXT;
L(EXTUB) RN = RM & 0xFF; NEXT;
L(EXTUW) RN = RM & 0xFFFF; NEXT;
L(EXTSB) RN = (uint32_t) (int8_t) RM; NEXT;
L(EXTSW) RN = (uint32_t) (int16_t) RM; NEXT;

// 7xxx, 9xxx, Dxxx, Exxx
L(ADDI) RN += (uint32_t) (int8_t) op; NEXT;
L(MOVW_PC) RN = (uint32_t) (int16_t) LOAD2(PC4 + (op & 0xFF) * 2); NEXT;
L(MOVL_PC) RN = LOAD4((PC4 & ~3u) + (op & 0xFF) * 4); NEXT;
L(MOVI) RN = (uint32_t) (int8_t) op; NEXT;

// 8xxx: with R0
L(MOVB_S4) STORE1(RM + (op & 15), r[0]); NEXT;
L(MOVW_S4) STORE2(RM + (op & 15) * 2, r[0]); NEXT;
L(MOVB_L4) r[0] = (uint32_t) (int8_t) LOAD1(RM + (op & 15)); NEXT;
L(MOVW_L4) r[0] = (uint32_t) (int16_t) LOAD2(RM + (op & 15) * 2); NEXT;
L(CMPEQI) t = r[0] == (uint32_t) (int8_t) op; NEXT;

// Cxxx: with GBR, and immediate
L(MOVB_SG) STORE1(p->gbr + (op & 0xFF), r[0]); NEXT;
L(MOVW_SG) STORE2(p->gbr + (op & 0xFF) * 2, r[0]); NEXT;
L(MOVL_SG) STORE4(p->gbr + (op & 0xFF) * 4, r[0]); NEXT;
L(MOVB_LG) r[0] = (uint32_t) (int8_t) LOAD1(p->gbr + (op & 0xFF)); NEXT;
L(MOVW_LG) r[0] = (uint32_t) (int16_t) LOAD2(p->gbr + (op & 0xFF) * 2); NEXT;
L(MOVL_LG) r[0] = LOAD4(p->gbr + (op & 0xFF) * 4); NEXT;
L(MOVA) r[0] = (PC4 & ~3u) + (op & 0xFF) * 4; NEXT;
L(TSTI) t = !(r[0] & op & 0xFF); NEXT;
L(ANDI) r[0] &= op & 0xFF; NEXT;
L(XORI) r[0] ^= op & 0xFF; NEXT;
L(ORI) r[0] |= op & 0xFF; NEXT;
L(TSTB) t = !(LOAD1(p->gbr + r[0]) & op & 0xFF); clock += 2; NEXT;
L(ANDB) address = p->gbr + r[0]; STORE1(address, LOAD1(address) & op & 0xFF); clock += 2; NEXT;
L(XORB) address = p->gbr + r[0]; STORE1(address, LOAD1(address) ^ (op & 0xFF)); clock += 2; NEXT;
L(ORB) address = p->gbr + r[0]; STORE1(address, LOAD1(address) | (op & 0xFF)); clock += 2; NEXT;
