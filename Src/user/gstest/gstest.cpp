// gstest: a GS base per thread (the system call SET_THREAD_BASE,
// Docs/Threads.md): kept in calls and across switches on a shared core,
// each thread its own on one core and on several, none at the start of a
// thread (so not the one that ran there before) unless threads::start gave
// it one, and threads that don't use it aren't touched. The main thread's is its thread-local storage
// (the runtime's, qos/runtime/thread_storage.h), so it only checks that;
// the threads here have none and use GS themselves. Prints each check; the
// exit code is the number that failed.
#include "qos/modules/threads.h"
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"
#include "qos/runtime/system_call.h"

#include <atomic>
#include <cstdint>
#include <span>
#include <string_view>

namespace gstest::detail {

// What a thread gets that has no use for its argument: threads::start
// refuses 0
constexpr std::uintptr_t NO_ARGUMENT = 1;
constexpr std::uint32_t STACK_BYTES = 16384;
constexpr std::uint32_t STACKS = 12;
constexpr std::uint32_t TURNS = 300;
constexpr std::uint32_t READS = 3000000;	// without a call: some ms at the same time on several cores
constexpr std::uint32_t USER_DATA = 0x2B;	// GS at the start
constexpr std::uint32_t THREAD_DATA = 0x3B;	// SET_THREAD_BASE's selector

alignas(16) char stacks[STACKS][STACK_BYTES];
std::uint32_t next_stack;
std::uint32_t failed;
std::atomic<std::uint32_t> running;	// threads in reads_a_lot at the same time
std::atomic<std::uint32_t> most_running;

// What a thread's base points at
struct Block {
	const Block *self;
	std::uint32_t value;
};
Block blocks[STACKS];

void check(const std::string_view what, const bool ok)
{
	failed += ok ? 0 : 1;
	qos::runtime::println("gstest: {} {}", what, ok ? "ok" : "FAILED");
	qos::runtime::stream::out().flush();
}

std::uint32_t read_gs()
{
	std::uint32_t gs;
	asm volatile("mov %0, gs" : "=r"(gs));
	return gs & 0xFFFF;
}

void write_gs(const std::uint32_t gs)
{
	asm volatile("mov gs, %0" : : "r"(gs) : "memory");
}

std::uint32_t word_at_gs(const std::uint32_t offset)
{
	std::uint32_t word;
	asm volatile("mov %0, dword ptr gs:[%1]" : "=r"(word) : "r"(offset) : "memory");
	return word;
}

std::uint32_t set_base(const void *base)
{
	return qos::runtime::system_call(qos::syscall::SET_THREAD_BASE, reinterpret_cast<std::uintptr_t>(base));
}

void use(Block &block, const std::uint32_t value)
{
	block = Block{&block, value};
	write_gs(set_base(&block));
}

bool is_at(const Block &block)
{
	return read_gs() == THREAD_DATA && word_at_gs(0) == reinterpret_cast<std::uintptr_t>(&block)
		&& word_at_gs(4) == block.value;
}

void yield(const std::uint32_t microseconds)
{
	qos::runtime::system_call(qos::syscall::YIELD, microseconds);
}

// The threads; each returns how often something was wrong

std::uint32_t wrong_in_turns(const Block &block)
{
	std::uint32_t wrong = 0;
	for (std::uint32_t turn = 0; turn < TURNS; ++turn) {
		yield(turn % 50 == 49 ? 100 : 0);	// also by resting
		wrong += is_at(block) ? 0 : 1;
	}
	return wrong;
}

void keeps_its_own(const std::uintptr_t index)
{
	use(blocks[index], 100 + index);
	threads::exit(wrong_in_turns(blocks[index]));
}

void has_none(std::uintptr_t)
{
	std::uint32_t wrong = 0;
	for (std::uint32_t turn = 0; turn < TURNS; ++turn) {
		wrong += read_gs() == USER_DATA ? 0 : 1;
		yield(0);
	}
	threads::exit(wrong);
}

// With the selector, but without a base of its own: gs:[address] is
// address, not something of a thread that ran here before
bool is_base_0()
{
	static volatile std::uint32_t marker = 0x51A5E;
	const bool starts_flat = read_gs() == USER_DATA;
	write_gs(THREAD_DATA);
	const bool is_flat = word_at_gs(reinterpret_cast<std::uintptr_t>(&marker)) == marker;
	write_gs(USER_DATA);
	return starts_flat && is_flat;
}

void starts_without(std::uintptr_t)
{
	threads::exit(is_base_0() ? 0 : 1);
}

// Without a base at its start, then one of its own, kept in a system call,
// then another at once without loading GS again: how many of
// those were wrong
void sets_bases(std::uintptr_t)
{
	std::uint32_t wrong = is_base_0() ? 0 : 1;
	use(blocks[0], 7);
	wrong += is_at(blocks[0]) ? 0 : 1;
	yield(0);	// a system call
	wrong += is_at(blocks[0]) ? 0 : 1;
	blocks[1] = Block{&blocks[1], 8};
	static_cast<void>(set_base(&blocks[1]));
	wrong += is_at(blocks[1]) ? 0 : 1;
	threads::exit(wrong);
}

// The main thread's GS: its block of thread-local storage, which points
// at itself
bool has_thread_storage()
{
	const auto self = word_at_gs(0);
	return read_gs() == THREAD_DATA && self != 0 && *reinterpret_cast<const std::uint32_t *>(self) == self;
}

void reads_a_lot(const std::uintptr_t index)
{
	use(blocks[index], 200 + index);
	const auto now = running.fetch_add(1) + 1;
	for (auto most = most_running.load(); now > most && !most_running.compare_exchange_weak(most, now);) {
	}
	std::uint32_t wrong = 0;
	for (std::uint32_t i = 0; i < READS; ++i) {
		wrong += word_at_gs(4) == 200 + index ? 0 : 1;
	}
	running.fetch_sub(1);
	threads::exit(wrong + wrong_in_turns(blocks[index]));
}

// Given a base by threads::start: on it from its first instruction, and keeps it
void starts_with_it(const std::uintptr_t index)
{
	const bool was_at = is_at(blocks[index]);
	threads::exit((was_at ? 0 : 1000) + wrong_in_turns(blocks[index]));
}

std::uint32_t start(void (*entry)(std::uintptr_t), const std::uintptr_t argument, const threads::Work work,
	const Block *base = nullptr)
{
	return threads::start(reinterpret_cast<std::uintptr_t>(entry), reinterpret_cast<void *>(argument),
		reinterpret_cast<std::uintptr_t>(stacks[next_stack++ % STACKS] + STACK_BYTES), reinterpret_cast<std::uintptr_t>(base),
		static_cast<std::uint32_t>(work),
		static_cast<std::uint32_t>(threads::SharedMemory::RARELY), static_cast<std::uint32_t>(threads::IfUnmet::FAIL));
}

// Its exit value, or FAILED
std::uint32_t join(const std::uint32_t thread)
{
	std::uint32_t value = 0;
	return thread != threads::FAILED && threads::join(thread, std::span<char>{reinterpret_cast<char *>(&value), sizeof(value)})
		? value : threads::FAILED;
}

} // namespace gstest::detail

int main()
{
	namespace t = gstest::detail;
	t::check("the main thread has its thread-local storage", t::has_thread_storage());
	t::check("a thread starts without, sets one, keeps it in calls, sets another",
		t::join(t::start(t::sets_bases, t::NO_ARGUMENT, threads::Work::LIGHT)) == 0);

	// Four on the shared core, in turns: three with a base, one without
	const std::uint32_t shared[] = {t::start(t::keeps_its_own, 2, threads::Work::LIGHT), t::start(t::has_none, t::NO_ARGUMENT, threads::Work::LIGHT),
		t::start(t::keeps_its_own, 3, threads::Work::LIGHT), t::start(t::keeps_its_own, 4, threads::Work::LIGHT)};
	t::check("a base kept on a shared core", t::join(shared[0]) == 0);
	t::check("a thread without one beside it", t::join(shared[1]) == 0);
	t::check("a second thread's", t::join(shared[2]) == 0);
	t::check("a third thread's", t::join(shared[3]) == 0);
	t::check("a new thread there starts without", t::join(t::start(t::starts_without, t::NO_ARGUMENT, threads::Work::LIGHT)) == 0);
	t::blocks[7] = t::Block{&t::blocks[7], 107};
	t::check("one given a base by start has it from its start, and keeps it",
		t::join(t::start(t::starts_with_it, 7, threads::Work::LIGHT, &t::blocks[7])) == 0);
	t::check("the next one there starts without again", t::join(t::start(t::starts_without, t::NO_ARGUMENT, threads::Work::LIGHT)) == 0);
	t::check("the main thread's is still there", t::has_thread_storage());

	// At the same time on cores of their own, if there are any
	const auto first = t::start(t::reads_a_lot, 5, threads::Work::HEAVY);
	const auto second = t::start(t::reads_a_lot, 6, threads::Work::HEAVY);
	if (first != threads::FAILED && second != threads::FAILED) {
		t::check("a base on another core", t::join(first) == 0);
		t::check("and on a third", t::join(second) == 0);
		t::check("they ran at the same time", t::most_running.load() == 2);
		t::check("a new thread on such a core starts without", t::join(t::start(t::starts_without, t::NO_ARGUMENT, threads::Work::HEAVY)) == 0);
		t::blocks[8] = t::Block{&t::blocks[8], 108};
		t::check("one given a base there has it from its start",
			t::join(t::start(t::starts_with_it, 8, threads::Work::HEAVY, &t::blocks[8])) == 0);
	} else {
		t::join(first);
		t::join(second);
		qos::runtime::println("gstest: no two cores free, not tried on cores of their own");
	}
	t::check("the main thread's is still there at the end", t::has_thread_storage());
	qos::runtime::println("gstest: {} failed", t::failed);
	return static_cast<int>(t::failed);
}
