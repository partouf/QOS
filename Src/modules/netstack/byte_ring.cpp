// A ring of bytes (see byte_ring.h)
#include "byte_ring.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace netstack {

ByteRing::ByteRing(const std::span<std::byte> buffer) : buffer_{buffer}
{
}

std::uint32_t ByteRing::write(const std::span<const std::byte> bytes)
{
	const std::uint32_t count = bytes.size() < free() ? static_cast<std::uint32_t>(bytes.size()) : free();
	if (count == 0) {
		return 0;
	}
	const std::uint32_t end = (start_ + size_) % capacity();
	const std::uint32_t first = count < capacity() - end ? count : capacity() - end;
	memcpy(buffer_.data() + end, bytes.data(), first);
	if (count > first) {
		memcpy(buffer_.data(), bytes.data() + first, count - first);
	}
	size_ += count;
	return count;
}

std::array<std::span<const std::byte>, 2> ByteRing::pieces(const std::uint32_t offset, const std::uint32_t length) const
{
	if (offset >= size_) {
		return {};
	}
	const std::uint32_t count = length < size_ - offset ? length : size_ - offset;
	const std::uint32_t from = (start_ + offset) % capacity();
	const std::uint32_t first = count < capacity() - from ? count : capacity() - from;
	return {std::span<const std::byte>{buffer_.data() + from, first},
		std::span<const std::byte>{buffer_.data(), count - first}};
}

std::uint32_t ByteRing::peek(const std::uint32_t offset, const std::span<std::byte> out) const
{
	const auto found = pieces(offset, out.size() < size_ ? static_cast<std::uint32_t>(out.size()) : size_);
	std::size_t copied = 0;
	for (const auto piece : found) {
		if (!piece.empty()) {
			memcpy(out.data() + copied, piece.data(), piece.size());
			copied += piece.size();
		}
	}
	return static_cast<std::uint32_t>(copied);
}

void ByteRing::consume(const std::uint32_t count)
{
	const std::uint32_t dropped = count < size_ ? count : size_;
	size_ -= dropped;
	start_ = size_ == 0 ? 0 : (start_ + dropped) % capacity();
}

std::uint32_t ByteRing::read(const std::span<std::byte> out)
{
	const auto count = peek(0, out);
	consume(count);
	return count;
}

void ByteRing::clear()
{
	start_ = 0;
	size_ = 0;
}

} // namespace netstack
