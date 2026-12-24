/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Just enough of MAME's framework for its cpu/tms34010 to compile and run by itself: what fuzz.cpp and lines.cpp are built with. Written for them; none of it is MAME's
#pragma once
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64; typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;
typedef uint32_t offs_t; typedef uint32_t pen_t; typedef int64_t attoseconds_t;
#define LSB_FIRST
#define ATTR_COLD
#define NAME(x) x
#define FUNC(x) &x, #x
#define BIT(x, n) (((x) >> (n)) & 1)
#define TIMER_CALLBACK_MEMBER(name) void name(s32 param)
#define DECLARE_DEVICE_TYPE(a, b) extern int const a;
#define DEFINE_DEVICE_TYPE(a, b, c, d) int const a = 0;
#define HZ_TO_ATTOSECONDS(x) (attoseconds_t(x))  // (the tests give a period in place of a rate)
#define ATTOSECONDS_TO_HZ(x) (1e18 / double(x))
enum { ENDIANNESS_LITTLE, AS_PROGRAM = 0, CLEAR_LINE = 0, ASSERT_LINE = 1, INPUT_LINE_HALT = 99, STATE_GENPC = -1, STATE_GENPCBASE = -2, STATE_GENFLAGS = -3 };
typedef int device_type;
template <typename... A> inline void logerror(A...) {}
template <typename... A> inline void osd_printf_debug(A...) {}
template <typename... A> [[noreturn]] inline void fatalerror(const char* f, A... a) { printf(f, a...); exit(2); }
template <typename... A> inline std::string string_format(const char*, A...) { return ""; }
inline int64_t mul_32x32(int32_t a, int32_t b) { return int64_t(a) * b; }
inline uint64_t mulu_32x32(uint32_t a, uint32_t b) { return uint64_t(a) * b; }
namespace util { inline int32_t sext(uint32_t v, unsigned n) { return int32_t(v << (32 - n)) >> (32 - n); } struct disasm_interface {}; }

// What the harness gives
uint16_t testRead(uint32_t at); void testWrite(uint32_t at, uint16_t data, uint16_t mask);
struct tms340x0_device; extern tms340x0_device* testChip; extern int64_t testLeft, testNow; extern int testHalted;

struct attotime { attoseconds_t t = 0; attotime() {} attotime(int, attoseconds_t v) : t(v) {} static attotime const zero; static attotime from_hz(double) { return attotime(0, 1000); }
	bool operator<(attotime const& o) const { return t < o.t; } attotime operator+(attotime const& o) const { return attotime(0, t + o.t); } };
inline attotime const attotime::zero;
struct machine_config {}; struct address_map { address_map& operator()(offs_t, offs_t) { return *this; } template <typename... A> address_map& rw(A...) { return *this; } };
struct address_map_constructor { template <typename... A> address_map_constructor(A...) {} };
struct address_space_config { template <typename... A> address_space_config(A...) {} };
struct XTAL { uint32_t v; uint32_t value() const { return v; } };
struct rectangle { int min_x = 0, max_x = 0, min_y = 0, max_y = 0; };
struct rgb_t { static pen_t black() { return 0; } };
struct bitmap_ind16 { uint16_t row[4096]; uint16_t& pix(int, int x = 0) { return row[x]; } }; struct bitmap_rgb32 { uint32_t row[4096]; uint32_t& pix(int, int x = 0) { return row[x]; } };
struct palette_device { pen_t black_pen() { return 0; } };
struct emu_timer { int param = 0; int64_t left = 0; void adjust(attotime t, int p = 0) { param = p, left = t.t; } attotime remaining() { return attotime(0, testLeft); } };
struct screen_device {  // its times as MAME's emu/screen.cpp has them, from the blank's start
	int m_width = 512, m_height = 256; rectangle m_visarea; int configured = 0, partial = -1; bool begun = false; palette_device pal; std::function<void(int)> update; attoseconds_t now = 0, m_scantime = 1 << 20, m_pixeltime = 1 << 10, m_frame_period = 1 << 28;
	const rectangle& visible_area() const { return m_visarea; } int width() const { return m_width; } int height() const { return m_height; }
	int vpos() const { attoseconds_t delta = now + m_pixeltime / 2; int const v = int(delta / m_scantime); return (m_visarea.max_y + 1 + v) % m_height; }
	int hpos() const { attoseconds_t delta = now + m_pixeltime / 2; int const v = int(delta / m_scantime); delta -= v * m_scantime; return int(delta / m_pixeltime); }
	void configure(int w, int h, rectangle const& r, attoseconds_t p) { m_width = w, m_height = h, m_visarea = r, m_frame_period = p, m_scantime = p / h, m_pixeltime = p / (attoseconds_t(h) * w), configured++; if (now >= p) now = 0, begun = true; }
	void update_partial(int line) { partial = line; if (update) update(line); }
	attotime time_until_pos(int vpos) const { vpos += m_height - (m_visarea.max_y + 1); vpos %= m_height; attoseconds_t targetdelta = attoseconds_t(vpos) * m_scantime; if (targetdelta <= now + m_pixeltime / 2) targetdelta += m_frame_period; while (targetdelta <= now) targetdelta += m_frame_period; return attotime(0, targetdelta - now); }
	palette_device& palette() { return pal; }
};
extern screen_device testScreen; extern uint32_t testUneven;
struct timer_expired_delegate { std::function<void(int)> f; template <typename C, typename O> timer_expired_delegate(void (C::*m)(s32), const char*, O* o) { f = [=](int p) { (o->*m)(p); }; } };
extern bool testLate;
struct scheduler_t { void synchronize(timer_expired_delegate d, int p = 0) { d.f(p); testLate = true; } };
enum { KEYCODE_L }; struct input_t { bool code_pressed(int) { return false; } };
struct running_machine { input_t i; input_t& input() { return i; } scheduler_t s; scheduler_t& scheduler() { return s; } bool side_effects_disabled() { return false; } std::string describe_context() { return ""; } void debug_break() {} };
struct device_state_entry { int index() const { return 0; } device_state_entry& noshow() { return *this; } device_state_entry& formatstr(const char*) { return *this; } };
struct space_t { template <typename T> void cache(T&) {} template <typename T> void specific(T&) {} };
template <int W, int S, int L, int E> struct memory_access {
	struct cache { uint16_t read_word(offs_t a) { return testRead(a); } uint32_t read_dword_unaligned(offs_t a) { return testRead(a) | testRead(a + 16) << 16; } };
	struct specific { uint16_t read_word(offs_t a) { return testRead(a); } void write_word(offs_t a, uint16_t v) { testWrite(a, v, 0xffff); }
		uint32_t read_dword_unaligned(offs_t a) { return testRead(a) | testRead(a + 16) << 16; }
		void write_dword(offs_t a, uint32_t v, uint32_t m = 0xffffffff) { if (m & 0xffff) testWrite(a, uint16_t(v), uint16_t(m)); if (m >> 16) testWrite(a + 16, uint16_t(v >> 16), uint16_t(m >> 16)); } };
};
template <typename T> struct device_delegate; template <typename... A> struct device_delegate<void(A...)> { std::function<void(A...)> f; template <typename O> device_delegate(O&&) {} void resolve() {} bool isnull() const { return !f; } void operator()(A... a) { f(a...); }
	template <typename F> void set(F g) { f = g; } };
struct devcb_write_line { std::function<void(int)> f; template <typename O> devcb_write_line(O&&) {} devcb_write_line& bind() { return *this; } void operator()(int s) { if (f) f(s); } };
struct devcb_write16 { template <typename O> devcb_write16(O&&) {} devcb_write16& bind() { return *this; } bool isunset() const { return true; } void operator()(offs_t, u16, u16) {} };
struct device_t { running_machine mm; device_state_entry entry; space_t sp; running_machine& machine() { return mm; } space_t& space(int) { return sp; } virtual ~device_t() {}
	template <typename... A> device_state_entry& state_add(A...) { return entry; } template <typename... A> void save_item(A&...) {} template <typename... A> void save_pointer(A...) {} void set_icountptr(int&) {}
	template <typename... A> emu_timer* timer_alloc(A...) { static emu_timer t[4]; static int n; return &t[n++ & 3]; } };
struct device_video_interface { device_video_interface(machine_config const&, device_t&) {} screen_device& screen() { return testScreen; } };
struct cpu_device : device_t { cpu_device(machine_config const&, device_type, const char*, device_t*, uint32_t) {}
	typedef std::vector<std::pair<int, const address_space_config*>> space_config_vector;
	virtual void device_start() {} virtual void device_reset() {} virtual void device_post_load() {} virtual uint32_t execute_min_cycles() const noexcept { return 1; } virtual uint32_t execute_max_cycles() const noexcept { return 1; }
	virtual void execute_run() {} virtual void execute_set_input(int, int) {} virtual space_config_vector memory_space_config() const { return {}; } virtual void state_string_export(const device_state_entry&, std::string&) const {}
	virtual uint64_t execute_clocks_to_cycles(uint64_t c) const noexcept { return c; } virtual uint64_t execute_cycles_to_clocks(uint64_t c) const noexcept { return c; } virtual std::unique_ptr<util::disasm_interface> create_disassembler() { return nullptr; }
	void standard_irq_callback(int, uint32_t) {} void set_input_line(int, int state) { testHalted = state; } void signal_interrupt_trigger() {} void debugger_wait_hook() {} void debugger_instruction_hook(uint32_t) {} bool debugger_enabled() { return false; }
	uint64_t total_cycles(); uint32_t pc() { return 0; } };
struct device_memory_interface { typedef cpu_device::space_config_vector space_config_vector; };
#define LOG_GENERAL 1
