#pragma once

// For user programs (Src/user/): the system calls as inline functions.
// See qos/abi/syscall.h for the numbers and what they do.
//
// A program is int main() (no parameters). The runtime's _start
// (Src/user/runtime/crt0.cpp) runs the global constructors, calls main()
// and exits with its result; a program may also call exit() itself.
//
// Functions that ring 0 modules export (qos/kernel/symbols.h) are normally just
// called: include the module's header (qos/modules/testmod.h) and call
// testmod::add(2, 3); the program is linked against the module's import
// library and QKernel binds the import when it loads the program. To look
// one up at run time instead (e.g. to see whether it exists):
//
//   const auto add = qos::user::lookup_export("_ZN7testmod3addEjj"sv);	// ERROR if missing
//   const auto five = qos::user::call<decltype(testmod::add)>(add, 2u, 3u);
//
// call() pushes the arguments the System V way and calls a stub that
// leaves the stack exactly as a trampoline does (return address, then the
// arguments) and does INT 0x81 with EAX = Id.

#include "qos/abi/arguments.h"
#include "qos/modules/events.h"
#include "qos/abi/syscall.h"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <ranges>
#include <string_view>

namespace qos::user {

namespace detail {
// Flush the standard streams (Src/user/runtime/stream.cpp, qos/user/stream.h)
void flush_streams();
} // namespace detail

inline std::uint32_t system_call(const std::uint32_t number, const std::uint32_t a = 0,
	const std::uint32_t b = 0, const std::uint32_t c = 0)
{
	std::uint32_t result;
	asm volatile("int 0x80" : "=a"(result) : "a"(number), "b"(a), "c"(b), "d"(c) : "memory");
	return result;
}

// End the program; what the standard streams have buffered is written first
[[noreturn]] inline void exit(const std::uint32_t code)
{
	detail::flush_streams();
	system_call(syscall::EXIT, code);
	__builtin_unreachable();
}

// Grow the program's heap by pages (4KB each, zeroed, writable); the
// address of the first new page, nullptr if refused. grow_heap(0) gives
// the current end. Consecutive calls give consecutive pages.
inline void *grow_heap(const std::uint32_t pages)
{
	const auto address = system_call(syscall::GROW_HEAP, pages);
	return address == syscall::ERROR ? nullptr : reinterpret_cast<void *>(address);
}

} // namespace qos::user

// The heap (Src/user/runtime/heap.cpp, linked into every program):
// requests up to 4080 bytes, rounded up to a size class; bigger ones get
// nullptr. operator new / delete use it too (a failed new ends the program).
// noexcept, as the C library's <cstdlib> declares them (programs are
// compiled hosted, so both declarations may meet).
extern "C" void *malloc(std::size_t size) noexcept;
extern "C" void free(void *block) noexcept;
extern "C" void *calloc(std::size_t count, std::size_t size) noexcept;
extern "C" void *realloc(void *block, std::size_t size) noexcept;

namespace qos::user {

// Id of the module export with this mangled name, or syscall::ERROR
inline std::uint32_t lookup_export(const std::string_view name)
{
	return system_call(syscall::LOOKUP, reinterpret_cast<std::uintptr_t>(name.data()), name.size());
}

namespace detail {

// Called as stub(id, args...): takes the Id off the stack so the
// arguments sit right above the return address, as with a trampoline,
// does INT 0x81, and puts a word back where the Id was, because the
// caller removes as many words as it pushed.
[[gnu::naked]] inline void module_call_stub()
{
	asm volatile(
		"pop ecx\n\t"			// return address
		"pop eax\n\t"			// Id
		"push ecx\n\t"		// [return address][arguments...]
		"int 0x81\n\t"
		"push dword ptr [esp]\n\t"	// [return][return][arguments...]
		"ret");
}

template <typename Function>
struct Caller;

template <typename Result, typename... Parameters>
struct Caller<Result(Parameters...)> {
	static Result call(const std::uint32_t id, const Parameters... arguments)
	{
		using Stub = Result(std::uint32_t, Parameters...);
		return reinterpret_cast<Stub *>(&module_call_stub)(id, arguments...);
	}
};

} // namespace detail

// Call the export with this Id; Function is its type, e.g.
// decltype(testmod::add). syscall::ERROR if the kernel refuses the call.
template <typename Function, typename... Arguments>
auto call(const std::uint32_t id, const Arguments... arguments)
{
	return detail::Caller<Function>::call(id, arguments...);
}

// Events (qos/modules/events.h), on the program's own mailbox; see
// EVENT_* in qos/abi/syscall.h. Ids are syscall::ERROR (= events::NONE) when
// refused.
//
//   const auto topic = qos::user::create_topic("mine"sv);
//   qos::user::subscribe(topic, events::ANY);
//   qos::user::publish(events::Event{topic, KIND, key, 0, {value, 0}});	// the kernel sets the sequence
//   events::Event event;
//   while (qos::user::receive(event)) { ... }

// A new topic owned by this program (it goes when the program ends);
// flags: 0 or events::MERGE
inline std::uint32_t create_topic(const std::string_view name, const std::uint32_t flags = 0)
{
	return system_call(syscall::EVENT_CREATE, reinterpret_cast<std::uintptr_t>(name.data()), name.size(), flags);
}

// An existing topic, unless it is for modules only
inline std::uint32_t find_topic(const std::string_view name)
{
	return system_call(syscall::EVENT_FIND, reinterpret_cast<std::uintptr_t>(name.data()), name.size());
}

// Subscribe the program's mailbox to topic's events with key (events::ANY: all)
inline std::uint32_t subscribe(const std::uint32_t topic, const std::uint32_t key)
{
	return system_call(syscall::EVENT_SUBSCRIBE, topic, key);
}

// Only the program's own subscriptions
inline bool unsubscribe(const std::uint32_t subscription)
{
	return system_call(syscall::EVENT_UNSUBSCRIBE, subscription) == 0;
}

// Only on the program's own topics
inline bool publish(const events::Event &event)
{
	return system_call(syscall::EVENT_PUBLISH, reinterpret_cast<std::uintptr_t>(&event)) == 0;
}

// The oldest event in the program's mailbox; false if there is none
inline bool receive(events::Event &event)
{
	return system_call(syscall::EVENT_RECEIVE, reinterpret_cast<std::uintptr_t>(&event)) == 0;
}

// Sleep until an event waits in the program's mailbox (true) or timeout
// timer ticks (100 per second; 0: no timeout) went by (false). Subscribe
// first: without a mailbox it returns false at once.
inline bool wait_event(const std::uint32_t timeout = 0)
{
	return system_call(syscall::EVENT_WAIT, timeout) == 0;
}

// The program's name and arguments, as QKernel put them on its stack
// (qos/abi/arguments.h). The name is not one of the arguments:
//
//   for (const std::string_view argument : qos::user::arguments()) { ... }
//   if (std::ranges::contains(qos::user::arguments(), "-l"sv)) { ... }
//   const auto first = qos::user::arguments()[0];	// "" if there is none
//   qos::user::program_name();			// "bin/ls"
//
// The texts stay valid for the whole run (they are on the stack, above
// everything main() uses) and end with a '\0' that isn't part of them.

namespace detail {
extern const arguments::Block *argument_block;	// from _start (crt0.cpp)
} // namespace detail

// A range of std::string_view over the arguments
class Arguments : public std::ranges::view_interface<Arguments> {
public:
	// Random access; gives each argument as a std::string_view (by value)
	class iterator {
	public:
		using iterator_concept = std::random_access_iterator_tag;
		using iterator_category = std::random_access_iterator_tag;
		using value_type = std::string_view;
		using difference_type = std::ptrdiff_t;
		using reference = std::string_view;

		constexpr iterator() = default;
		constexpr explicit iterator(const arguments::Argument *at) : at_{at} {}

		std::string_view operator*() const
		{
			return {reinterpret_cast<const char *>(at_->data), at_->size};
		}
		std::string_view operator[](const difference_type n) const { return *(*this + n); }

		constexpr iterator &operator++() { ++at_; return *this; }
		constexpr iterator operator++(int) { auto old = *this; ++at_; return old; }
		constexpr iterator &operator--() { --at_; return *this; }
		constexpr iterator operator--(int) { auto old = *this; --at_; return old; }
		constexpr iterator &operator+=(const difference_type n) { at_ += n; return *this; }
		constexpr iterator &operator-=(const difference_type n) { at_ -= n; return *this; }
		friend constexpr iterator operator+(iterator i, const difference_type n) { return i += n; }
		friend constexpr iterator operator+(const difference_type n, iterator i) { return i += n; }
		friend constexpr iterator operator-(iterator i, const difference_type n) { return i -= n; }
		friend constexpr difference_type operator-(const iterator a, const iterator b) { return a.at_ - b.at_; }
		friend constexpr bool operator==(const iterator, const iterator) = default;
		friend constexpr auto operator<=>(const iterator, const iterator) = default;

	private:
		const arguments::Argument *at_ = nullptr;
	};

	constexpr Arguments() = default;
	constexpr Arguments(const arguments::Argument *list, const std::uint32_t count) : list_{list}, count_{count} {}

	constexpr iterator begin() const { return iterator{list_}; }
	constexpr iterator end() const { return iterator{list_ + count_}; }
	constexpr std::uint32_t size() const { return count_; }

	// Argument index, "" past the end (instead of view_interface's unchecked [])
	std::string_view operator[](const std::uint32_t index) const
	{
		return index < count_ ? begin()[index] : std::string_view{};
	}

private:
	const arguments::Argument *list_ = nullptr;
	std::uint32_t count_ = 0;
};
static_assert(std::ranges::random_access_range<Arguments> && std::ranges::sized_range<Arguments>
	&& std::ranges::view<Arguments>);
static_assert(std::random_access_iterator<Arguments::iterator>);

// The program's arguments (without its name)
inline Arguments arguments()
{
	const auto *block = detail::argument_block;
	return block != nullptr ? Arguments{reinterpret_cast<const arguments::Argument *>(block->list), block->count}
				: Arguments{};
}

// The path the program was started as ("bin/ls")
inline std::string_view program_name()
{
	const auto *block = detail::argument_block;
	return block != nullptr ? std::string_view{reinterpret_cast<const char *>(block->name.data), block->name.size}
				: std::string_view{};
}

// Switched off: programs print through qos::user::stream::out() / err()
// (qos/user/stream.h), which go through the module channels (redirectable, and
// copied to the serial port). DEBUG_PRINT itself still exists in the
// kernel (qos/abi/syscall.h); put this back when something really needs to
// bypass the streams.
//
// inline std::uint32_t debug_print(const std::string_view text)
// {
// 	return system_call(syscall::DEBUG_PRINT, reinterpret_cast<std::uintptr_t>(text.data()), text.size());
// }

// For testing only, see DEBUG_SYMBOLS in qos/abi/syscall.h
inline std::uint32_t debug_symbols()
{
	return system_call(syscall::DEBUG_SYMBOLS);
}

} // namespace qos::user
