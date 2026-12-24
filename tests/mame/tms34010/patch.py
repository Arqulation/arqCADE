#!/usr/bin/env python3
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""Makes a copy of MAME's tms34010 with the slips put right that arqCADE's core doesn't share, so that all else can be compared: patch.py <MAME 0.289 source folder> <folder>"""
import re, os, sys
M = os.path.join(sys.argv[1], "src/devices/cpu/tms34010/")
OUT = sys.argv[2]
os.makedirs(OUT, exist_ok=True)
files = {n: open(M + n).read() for n in ("tms34010.cpp", "tms34010.h", "34010fld.hxx", "34010gfx.hxx", "34010ops.h", "34010ops.hxx", "34010tbl.hxx")}
def put(name, old, new, count=1):
	assert files[name].count(old) == count, (name, old, files[name].count(old))
	files[name] = files[name].replace(old, new)
def within(name, start, old, new):  # the first after a place
	i = files[name].index(start); j = files[name].index(old, i)
	assert j - i < 2500, (name, start, old)
	files[name] = files[name][:j] + new + files[name][j + len(old):]
# The last part of a long field landed on its first word
put("34010ops.h", "TMS34010_WRMEM_WORD(offset, (masked_data >> shift) | old);  ", "TMS34010_WRMEM_WORD(offset + 0x20, (masked_data >> shift) | old);  ")
# The carry out where one came in
ops = "34010ops.hxx"
within(ops, "#define ADDC(R)", "CLR_NCZV();", "uint32_t const all_ = (uint64_t(uint32_t(a)) + uint32_t(b) + (C_FLAG() ? 1 : 0)) >> 32; CLR_NCZV();")
within(ops, "#define ADDC(R)", "SET_NZCV_ADD(a,b,r);", "SET_NZCV_ADD(a,b,r); m_st = (m_st & ~STBIT_C) | (all_ ? STBIT_C : 0);")
within(ops, "#define SUBB(R)", "CLR_NCZV();", "bool const all_ = uint64_t(uint32_t(t)) + (C_FLAG() ? 1 : 0) > uint32_t(*rd); CLR_NCZV();")
within(ops, "#define SUBB(R)", "SET_NZCV_SUB(*rd,t,r);", "SET_NZCV_SUB(*rd,t,r); m_st = (m_st & ~STBIT_C) | (all_ ? STBIT_C : 0);")
within(ops, "#define NEGB(R)", "CLR_NCZV();", "bool const all_ = uint64_t(uint32_t(*rd)) + (C_FLAG() ? 1 : 0) > 0; int32_t const was_ = *rd; CLR_NCZV();")
within(ops, "#define NEGB(R)", "SET_NZCV_SUB(0,t,r);", "SET_NZCV_SUB(0,was_,r); m_st = (m_st & ~STBIT_C) | (all_ ? STBIT_C : 0);")
# Divisions that the host's processor can't do
within(ops, "#define DIVS(R)", "int64_t quotient = dividend / *rs;", "if (*rs == -1 && dividend == INT64_MIN) { SET_V_LOG(1); COUNT_CYCLES(40); return; } int64_t quotient = dividend / *rs;")
within(ops, "#define DIVS(R)", "*rd1 /= *rs;", "*rd1 = int32_t(int64_t(*rd1) / *rs);")
within(ops, "#define MODS(R)", "*rd %= *rs;", "*rd = int32_t(int64_t(*rd) % *rs);")
# Two of the raster operations of rectangles
gfx = "34010gfx.hxx"
put(gfx, "pixel_op13(uint32_t dstpix, uint32_t mask, uint32_t srcpix) { return (~srcpix & dstpix) & mask; }", "pixel_op13(uint32_t dstpix, uint32_t mask, uint32_t srcpix) { return (~srcpix | dstpix) & mask; }")
put(gfx, "int32_t tmp = srcpix - (dstpix & mask); return (tmp < 0) ? 0 : tmp;", "int64_t tmp = int64_t(dstpix & mask) - int64_t(srcpix); return (tmp < 0) ? 0 : tmp;")
# A sum of 16-bit dots in the upper half of 32 bits lost its carry
put(gfx, "int32_t tmp = srcpix + (dstpix & mask); return (tmp > mask) ? mask : tmp;", "uint64_t tmp = uint64_t(srcpix) + (dstpix & mask); return (tmp > mask) ? mask : tmp;")
# Dots of 16 bits kept more than those
cpp = "tms34010.cpp"
within(cpp, "::write_pixel_t_16(", "if (data)", "data &= 0xffff; if (data)")
within(cpp, "::write_pixel_r_16(", "(this->*m_raster_op)(data, ", "(this->*m_raster_op)(data & 0xffff, ")
within(cpp, "::write_pixel_r_t_16(", "data = (this->*m_raster_op)(data, TMS34010_RDMEM_WORD(a));", "data = (this->*m_raster_op)(data & 0xffff, TMS34010_RDMEM_WORD(a)) & 0xffff;")
put(cpp, "raster_op_12(uint32_t newpix, uint32_t oldpix) { return 0xffff; }", "raster_op_12(uint32_t newpix, uint32_t oldpix) { return 0xffffffff; }")
within(cpp, "raster_op_17(uint32_t newpix", "uint32_t res = newpix + oldpix;", "uint64_t res = uint64_t(newpix) + oldpix;")
# The 34020's pitch
within(ops, "::setcdp(uint16_t op)", "m_convdp = std::bit_width(uint32_t(dptch));", "m_convdp = dptch;")
within(ops, "::setcdp(uint16_t op)", "m_convdp = v2 | (v1 << 8);", "m_convdp = dptch;")
within(ops, "tms34020_device::cvdxyl_b(uint16_t op)", "DADDR() = result;", "BREG(DSTREG(op)) = result;")
# A refresh rate of 0
within(cpp, "case REG020_REFADR:\n\t\t{", "if (refreshrate < 6)", "if (refreshrate && refreshrate < 6)")
# Interrupts that a register's write lets through come right after its instruction, not in the middle of it
within(cpp, "case REG_INTENB:\n", "check_interrupt();", "testLate = true;")
within(cpp, "case REG020_INTENB:\n", "check_interrupt();", "testLate = true;")
within(cpp, "void tms340x0_device::execute_run()", "execute_op(op);", "execute_op(op); if (testLate) { testLate = false; if (!(IOREG(REG_HSTCTLH) & 0x8000)) check_interrupt(); }")
# Vectors with odd bits, which no program has
for n in (cpp, ops, gfx):
	files[n] = re.sub(r"m_pc = RLONG\(([^;]*)\);", r"m_pc = RLONG(\1) & 0xfffffff0;", files[n])
# The pitch that is no power of two
for n in (gfx, ops):
	files[n] = re.sub(r"\bm_convsp\b(?! = )", "(m_convsp ? m_convsp : uint32_t(SPTCH()))", files[n])
	files[n] = re.sub(r"\bm_convdp\b(?! = )", "(m_convdp ? m_convdp : uint32_t(DPTCH()))", files[n])
for r, n in (("SP", "sp"), ("DP", "dp"), ("MP", "mp")):
	within(cpp, "case REG020_CONV%s:" % r, "m_conv%s = data;" % n, "m_conv%s = 0;" % n)
# (the test counts block moves from or to the middle of a word apart)
within(ops, "void tms34020_device::blmove(uint16_t op)", "	bool S = op", "	testUneven |= (src | dst) & 15; bool S = op")
for n, t in files.items():
	open(os.path.join(OUT, n), "w").write(t)
print("patched")
