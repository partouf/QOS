#pragma once

// For user programs (Src/user/): the program itself, its name and
// arguments, and its end.
//
// A program is int main() (no parameters). The runtime's _start
// (Src/user/runtime/crt0.cpp) keeps the name and arguments, runs the
// global constructors, calls main() and exits with its result; a program
// may also call exit() itself.

#include "qos/abi/arguments.h"
#include "qos/runtime/system_call.h"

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

// End the program; what the standard streams have buffered is written first
[[noreturn]] inline void exit(const std::uint32_t code)
{
	detail::flush_streams();
	system_call(syscall::EXIT, code);
	__builtin_unreachable();
}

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

} // namespace qos::runtime
