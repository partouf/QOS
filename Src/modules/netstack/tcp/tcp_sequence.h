#pragma once

// TCP sequence numbers (RFC 9293 §3.4): 32-bit counters that wrap, compared
// modulo 2^32: a is before b when b - a, as a signed 32-bit number, is
// positive. Only meaningful for numbers less than 2^31 apart, which a
// window of at most 64KB guarantees. constexpr, so defined here.
//
//   const netstack::tcp::SequenceNumber next = sent + length;
//   if (acknowledged > unacknowledged && acknowledged <= next) { ... new data acknowledged ... }

#include <cstdint>

namespace netstack::tcp {

class SequenceNumber {
public:
	constexpr SequenceNumber() = default;
	constexpr explicit SequenceNumber(const std::uint32_t value) : value_{value} {}

	constexpr std::uint32_t value() const { return value_; }

	friend constexpr SequenceNumber operator+(const SequenceNumber number, const std::uint32_t count)
	{
		return SequenceNumber{number.value_ + count};
	}
	friend constexpr SequenceNumber operator-(const SequenceNumber number, const std::uint32_t count)
	{
		return SequenceNumber{number.value_ - count};
	}
	constexpr SequenceNumber &operator+=(const std::uint32_t count)
	{
		value_ += count;
		return *this;
	}

	// How far later is ahead of earlier (modulo 2^32: call it in that order)
	friend constexpr std::uint32_t operator-(const SequenceNumber later, const SequenceNumber earlier)
	{
		return later.value_ - earlier.value_;
	}

	friend constexpr bool operator==(SequenceNumber, SequenceNumber) = default;
	friend constexpr bool operator<(const SequenceNumber a, const SequenceNumber b)
	{
		return static_cast<std::int32_t>(a.value_ - b.value_) < 0;
	}
	friend constexpr bool operator>(const SequenceNumber a, const SequenceNumber b) { return b < a; }
	friend constexpr bool operator<=(const SequenceNumber a, const SequenceNumber b) { return !(b < a); }
	friend constexpr bool operator>=(const SequenceNumber a, const SequenceNumber b) { return !(a < b); }

private:
	std::uint32_t value_ = 0;
};

// Whether low <= number < low + length (the window starting at low)
constexpr bool is_in_window(const SequenceNumber number, const SequenceNumber low, const std::uint32_t length)
{
	return number - low < length;
}

} // namespace netstack::tcp
