// fputest: the x87, SSE and AVX registers of threads (qos/kernel/fpu.h): each
// thread its own, on a shared core and on cores of their own, clean at the
// start of a thread or program (nothing of what ran there before), and an
// unmasked error ends the thread. Without SSE only the x87's part, without
// AVX not the upper halves. Prints
// each check; the exit code is the number that failed. Compiled for an i686:
// the compiler itself uses no SSE here, and nothing in here computes with
// floating point, so only the asm below touches the registers.
#include "qos/modules/threads.h"
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"
#include "qos/runtime/system_call.h"

#include <algorithm>
#include <array>
#include <cpuid.h>
#include <cstdint>
#include <span>
#include <string_view>

namespace fputest::detail {

// What a thread gets that has no use for its argument: threads::start
// refuses 0
constexpr std::uintptr_t NO_ARGUMENT = 1;
constexpr std::uint32_t STACK_BYTES = 16384;
constexpr std::uint32_t STACKS = 12;
constexpr std::uint32_t TURNS = 300;
constexpr std::uint32_t READS = 1000000;
constexpr std::uint32_t ENDED_ARITHMETIC = 136;	// 128 + SIGFPE
constexpr std::uint32_t DEFAULT_MXCSR = 0x1F80;
constexpr std::uint32_t ROUND_DOWN = 0x2000;	// in MXCSR: a setting to recognise
constexpr std::uint32_t DIVIDE_MASK = 0x200;	// in MXCSR: division by zero isn't reported

alignas(16) char stacks[STACKS][STACK_BYTES];
std::uint32_t next_stack;
std::uint32_t failed;

using Registers = std::array<std::uint32_t, 32>;	// xmm0 to xmm7

void check(const std::string_view what, const bool ok)
{
	failed += ok ? 0 : 1;
	qos::runtime::println("fputest: {} {}", what, ok ? "ok" : "FAILED");
	qos::runtime::stream::out().flush();
}

bool find_sse()
{
	std::uint32_t eax, ebx, ecx, edx;
	return __get_cpuid(1, &eax, &ebx, &ecx, &edx) != 0 && (edx & bit_SSE2) != 0;
}
const bool has_sse = find_sse();

void load_xmm(const Registers &from)
{
	asm volatile("movups xmm0, [%0]\n\tmovups xmm1, [%0+16]\n\tmovups xmm2, [%0+32]\n\tmovups xmm3, [%0+48]\n\t"
		"movups xmm4, [%0+64]\n\tmovups xmm5, [%0+80]\n\tmovups xmm6, [%0+96]\n\tmovups xmm7, [%0+112]" : : "r"(from.data()) : "memory");
}

Registers store_xmm()
{
	Registers into;
	asm volatile("movups [%0], xmm0\n\tmovups [%0+16], xmm1\n\tmovups [%0+32], xmm2\n\tmovups [%0+48], xmm3\n\t"
		"movups [%0+64], xmm4\n\tmovups [%0+80], xmm5\n\tmovups [%0+96], xmm6\n\tmovups [%0+112], xmm7" : : "r"(into.data()) : "memory");
	return into;
}

// AVX's registers are SSE's made twice as wide; the upper halves are kept
// apart (Docs/Avx.md). What is tried with them: all sixteen.
#if defined(__x86_64__)
bool find_avx()
{
	constexpr std::uint32_t SSE_AND_AVX = 6;	// in XCR0
	std::uint32_t eax, ebx, ecx, edx;
	if (__get_cpuid(1, &eax, &ebx, &ecx, &edx) == 0 || (ecx & bit_OSXSAVE) == 0 || (ecx & bit_AVX) == 0) {
		return false;
	}
	asm volatile("xgetbv" : "=a"(eax), "=d"(edx) : "c"(0));
	return (eax & SSE_AND_AVX) == SSE_AND_AVX;
}

using Upper = std::array<std::uint32_t, 64>;	// of ymm0 to ymm15

void load_upper(const Upper &from)
{
	asm volatile(".irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15\n\tvinsertf128 ymm\\n, ymm\\n, [%0 + 16 * \\n], 1\n\t.endr"
		: : "r"(from.data()) : "memory");
}

Upper store_upper()
{
	Upper into;
	asm volatile(".irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15\n\tvextractf128 [%0 + 16 * \\n], ymm\\n, 1\n\t.endr"
		: : "r"(into.data()) : "memory");
	return into;
}
#else
bool find_avx()
{
	return false;
}

using Upper = std::array<std::uint32_t, 1>;

void load_upper(const Upper &) {}

Upper store_upper()
{
	return {};
}
#endif
const bool has_avx = find_avx();

std::uint32_t read_mxcsr()
{
	std::uint32_t value;
	asm volatile("stmxcsr %0" : "=m"(value));
	return value;
}

void write_mxcsr(const std::uint32_t value)
{
	asm volatile("ldmxcsr %0" : : "m"(value));
}

// The x87's control and tag words (0xFFFF: every register empty)
struct X87 {
	std::uint16_t control;
	std::uint16_t tags;
};

X87 read_x87()
{
	std::uint32_t environment[7];
	asm volatile("fnstenv %0\n\tfldenv %0" : "=m"(environment));
	return {static_cast<std::uint16_t>(environment[0]), static_cast<std::uint16_t>(environment[2])};
}

void push_x87(const std::uint32_t value)
{
	asm volatile("fild dword ptr %0" : : "m"(value));
}

// The top of the x87's stack, which stays
std::uint32_t top_of_x87()
{
	std::uint32_t value;
	asm volatile("fist dword ptr %0" : "=m"(value));
	return value;
}

template <typename Registers>
Registers pattern(const std::uint32_t value)
{
	Registers registers;
	std::ranges::generate(registers, [value, i = 0u]() mutable { return value << 16 | i++; });
	return registers;
}

// Values to recognise in all of them
void use(const std::uint32_t value)
{
	push_x87(value);
	if (has_sse) {
		load_xmm(pattern<Registers>(value));
		write_mxcsr(DEFAULT_MXCSR | ROUND_DOWN);
	}
	if (has_avx) {
		load_upper(pattern<Upper>(~value));
	}
}

bool holds_upper(const std::uint32_t value)
{
	return !has_avx || store_upper() == pattern<Upper>(~value);
}

bool holds(const std::uint32_t value)
{
	return top_of_x87() == value && holds_upper(value)
		&& (!has_sse || (store_xmm() == pattern<Registers>(value) && read_mxcsr() == (DEFAULT_MXCSR | ROUND_DOWN)));
}

bool is_clean()
{
	const auto x87 = read_x87();
	return x87.control == 0x37F && x87.tags == 0xFFFF && (!has_avx || store_upper() == Upper{})
		&& (!has_sse || (store_xmm() == Registers{} && read_mxcsr() == DEFAULT_MXCSR));
}

void yield(const std::uint32_t microseconds)
{
	qos::runtime::system_call(qos::syscall::YIELD, microseconds);
}

// The threads; the first few return how often something was wrong, and
// leave their values behind

void keeps_its_own(const std::uintptr_t value)
{
	use(value);
	std::uint32_t wrong = 0;
	for (std::uint32_t turn = 0; turn < TURNS; ++turn) {
		yield(turn % 50 == 49 ? 100 : 0);
		wrong += holds(value) ? 0 : 1;
	}
	threads::exit(wrong);
}

void computes_alone(const std::uintptr_t value)
{
	use(value);
	std::uint32_t wrong = 0;
	for (std::uint32_t i = 0; i < READS; ++i) {
		wrong += top_of_x87() == value ? 0 : 1;
	}
	threads::exit(wrong + (holds(value) ? 0 : 1));
}

void stays_clean(std::uintptr_t)
{
	std::uint32_t wrong = 0;
	for (std::uint32_t turn = 0; turn < TURNS; ++turn) {
		wrong += is_clean() ? 0 : 1;
		yield(0);
	}
	threads::exit(wrong);
}

void divides_by_0_x87(std::uintptr_t)
{
	const std::uint16_t control = 0x37B;	// division by zero unmasked
	asm volatile("fldcw %0\n\tfld1\n\tfldz\n\tfdivp\n\tfwait" : : "m"(control));
	threads::exit(0);
}

void divides_by_0_sse(std::uintptr_t)
{
	write_mxcsr(DEFAULT_MXCSR & ~DIVIDE_MASK);
	asm volatile("xorps xmm0, xmm0\n\tmov eax, 1\n\tcvtsi2ss xmm1, eax\n\tdivss xmm1, xmm0" : : : "eax");
	threads::exit(0);
}

std::uint32_t start(void (*entry)(std::uintptr_t), const std::uintptr_t argument, const threads::Work work)
{
	return threads::start(reinterpret_cast<std::uintptr_t>(entry), reinterpret_cast<void *>(argument),
		reinterpret_cast<std::uintptr_t>(stacks[next_stack++ % STACKS] + STACK_BYTES), 0, static_cast<std::uint32_t>(work),
		static_cast<std::uint32_t>(threads::SharedMemory::RARELY), static_cast<std::uint32_t>(threads::IfUnmet::FAIL));
}

std::uint32_t join(const std::uint32_t thread)
{
	std::uint32_t value = 0;
	return thread != threads::FAILED && threads::join(thread, std::span<char>{reinterpret_cast<char *>(&value), sizeof(value)})
		? value : threads::FAILED;
}

} // namespace fputest::detail

int main()
{
	namespace t = fputest::detail;
	const bool starts_clean = t::is_clean();
	t::check("a program starts with clean registers", starts_clean);
	qos::runtime::println("fputest: {}", t::has_avx ? "x87, SSE and AVX" : t::has_sse ? "x87 and SSE, no AVX" : "no SSE2: only the x87");
	t::use(7);
	const std::uint32_t shared[] = {t::start(t::keeps_its_own, 2, threads::Work::LIGHT), t::start(t::stays_clean, t::NO_ARGUMENT, threads::Work::LIGHT),
		t::start(t::keeps_its_own, 3, threads::Work::LIGHT)};
	t::check("kept on a shared core", t::join(shared[0]) == 0);
	t::check("a thread that uses none beside it", t::join(shared[1]) == 0);
	t::check("a second thread's", t::join(shared[2]) == 0);
	t::check("a new thread there starts clean", t::join(t::start(t::stays_clean, t::NO_ARGUMENT, threads::Work::LIGHT)) == 0);
	t::check("an x87 error ends the thread", t::join(t::start(t::divides_by_0_x87, t::NO_ARGUMENT, threads::Work::LIGHT)) == t::ENDED_ARITHMETIC);
	if (t::has_sse) {
		t::check("an SSE error ends the thread", t::join(t::start(t::divides_by_0_sse, t::NO_ARGUMENT, threads::Work::LIGHT)) == t::ENDED_ARITHMETIC);
	}
	const auto first = t::start(t::computes_alone, 5, threads::Work::HEAVY);
	const auto second = t::start(t::computes_alone, 6, threads::Work::HEAVY);
	if (first != threads::FAILED && second != threads::FAILED) {
		t::check("on a core of its own", t::join(first) == 0);
		t::check("and on another", t::join(second) == 0);
		t::check("a new thread on such a core starts clean", t::join(t::start(t::stays_clean, t::NO_ARGUMENT, threads::Work::HEAVY)) == 0);
	} else {
		t::join(first);
		t::join(second);
		qos::runtime::println("fputest: no two cores free, not tried on cores of their own");
	}
#if defined(__x86_64__)
	// a 64-bit program's own code uses XMM0..7 between (System V: any call may
	// change them, println does): what is left, the x87's, MXCSR and the upper
	// halves (nothing in here is compiled for AVX)
	t::check("the main thread's are still there", t::top_of_x87() == 7 && t::holds_upper(7)
		&& (!t::has_sse || t::read_mxcsr() == (t::DEFAULT_MXCSR | t::ROUND_DOWN)));
#else
	t::check("the main thread's are still there", t::holds(7));
#endif
	qos::runtime::println("fputest: {} failed", t::failed);
	return static_cast<int>(t::failed);
}
