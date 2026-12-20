#pragma once

// A ring of bytes over a buffer it is given (it owns no memory): written
// at its end, read and consumed from its start, and readable anywhere in
// between without consuming (a TCP send ring keeps what is sent until it
// is acknowledged). Not locked: its owner locks it.
//
//   netstack::ByteRing ring{buffer};		// std::span<std::byte>
//   ring.write(data);				// how much fit
//   ring.peek(offset, out);			// copied, still there
//   ring.consume(count);

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace netstack {

class ByteRing {
public:
	ByteRing() = default;
	explicit ByteRing(std::span<std::byte> buffer);

	[[nodiscard]] std::uint32_t capacity() const { return static_cast<std::uint32_t>(buffer_.size()); }
	[[nodiscard]] std::uint32_t size() const { return size_; }
	[[nodiscard]] std::uint32_t free() const { return capacity() - size_; }
	[[nodiscard]] bool is_empty() const { return size_ == 0; }

	// Add bytes at the end; how many fit
	std::uint32_t write(std::span<const std::byte> bytes);

	// Bytes that belong offset after its end, into the free room there
	// without counting them (a TCP receive ring: what came after a gap);
	// whether they fit. extend counts the first count of them once write has
	// closed the gap; they stay where they are when bytes are consumed.
	bool place(std::uint32_t offset, std::span<const std::byte> bytes);
	void extend(std::uint32_t count);

	// Copy out the bytes from offset on (without consuming them); how many
	// were there (out may be longer)
	std::uint32_t peek(std::uint32_t offset, std::span<std::byte> out) const;

	// The bytes from offset on, length of them (at most what is there),
	// where they are in the buffer: one piece, or two where it wraps (the
	// second then empty or not)
	[[nodiscard]] std::array<std::span<const std::byte>, 2> pieces(std::uint32_t offset, std::uint32_t length) const;

	// Drop the first count bytes (at most what is there)
	void consume(std::uint32_t count);

	// peek(0, out), then consume what was copied
	std::uint32_t read(std::span<std::byte> out);

	void clear();

	// Everything into bigger (at least capacity() bytes): what it holds and
	// what was placed after its end, in the same order from bigger's start;
	// the old buffer isn't used any more
	void move_to(std::span<std::byte> bigger);

private:
	void copy_in(std::uint32_t offset, std::span<const std::byte> bytes);	// offset after its end

	std::span<std::byte> buffer_;
	std::uint32_t start_ = 0;
	std::uint32_t size_ = 0;
};

} // namespace netstack
