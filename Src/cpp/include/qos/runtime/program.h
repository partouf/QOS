#pragma once

// For user programs (Src/user/): the program itself, its name and
// arguments, and its end.
//
// A program is int main(), or int main(int argc, char *argv[]) as in C
// (argv[0] is the name, the texts end with '\0'). The runtime's _start
// (Src/user/runtime/crt0.cpp) keeps the name and arguments, runs the
// global constructors, calls main() and exits with its result; a program
// may also call exit() itself.

#include "qos/abi/arguments.h"
#include "qos/modules/userenv.h"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <ranges>
#include <string_view>

namespace qos::runtime {

namespace detail {
// Flush the standard streams (Src/user/runtime/stream.cpp, qos/runtime/stream.h)
void flush_streams();
} // namespace detail

// End the program as std::exit does: atexit handlers, the destructors of
// static objects, the C library's files and the standard streams flushed
[[noreturn]] void exit(std::uint32_t code);

// The program's name and arguments, as QKernel put them on its stack
// (qos/abi/arguments.h). The name is not one of the arguments:
//
//   for (const std::string_view argument : qos::runtime::arguments()) { ... }
//   if (std::ranges::contains(qos::runtime::arguments(), "-l"sv)) { ... }
//   const auto first = qos::runtime::arguments()[0];	// "" if there is none
//   qos::runtime::program_name();			// "bin/ls"
//
// The texts stay valid for the whole run (they are on the stack, above
// everything main() uses) and end with a '\0' that isn't part of them.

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

		std::string_view operator*() const;
		std::string_view operator[](difference_type n) const;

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
		friend constexpr bool operator==(iterator, iterator) = default;
		friend constexpr auto operator<=>(iterator, iterator) = default;

	private:
		const arguments::Argument *at_ = nullptr;
	};

	constexpr Arguments() = default;
	constexpr Arguments(const arguments::Argument *list, const std::uint32_t count) : list_{list}, count_{count} {}

	constexpr iterator begin() const { return iterator{list_}; }
	constexpr iterator end() const { return iterator{list_ + count_}; }
	constexpr std::uint32_t size() const { return count_; }

	// Argument index, "" past the end (instead of view_interface's unchecked [])
	std::string_view operator[](std::uint32_t index) const;

private:
	const arguments::Argument *list_ = nullptr;
	std::uint32_t count_ = 0;
};
static_assert(std::ranges::random_access_range<Arguments> && std::ranges::sized_range<Arguments>
	&& std::ranges::view<Arguments>);
static_assert(std::random_access_iterator<Arguments::iterator>);

// The program's arguments (without its name)
Arguments arguments();

// The path the program was started as ("bin/ls")
std::string_view program_name();

// This program's number (1, 2, ... never reused: the system call
// PROGRAM; libposix's getpid)
std::uint32_t program_number();

// The number of the program that started this one (the system call RUN),
// 0 if none did (a module did, as at boot)
std::uint32_t parent();

// The clearance the program runs with (0 the most privileged ... 9; programs
// started at boot 4): the files fs lets it change are those of
// its clearance and higher numbers (Docs/FileSys.txt)
std::uint32_t clearance();

// The environment group the program is in (qos/modules/userenv.h): its
// starter's, or one of its own; joined before the constructors run.
// userenv::Group::NONE if joining failed.
userenv::Group userenv_group();

} // namespace qos::runtime
