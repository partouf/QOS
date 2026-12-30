// The blocks of an ext4 volume on its device (ext4_device.h)
#include "ext4/ext4_device.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <span>

namespace fs::ext4::detail {

constexpr std::uint32_t GATHERED_BYTES = 128 * 1024;

} // namespace fs::ext4::detail

namespace fs::ext4 {

bool Blocks::read(const std::uint64_t first, const std::span<std::byte> out)
{
	return device_->read(sector_of(first), out);
}

bool Blocks::write(const std::uint64_t first, const std::span<const std::byte> data)
{
	return device_->write(sector_of(first), data);
}

bool Blocks::read_part(const std::uint64_t block, const std::uint32_t offset, const std::span<std::byte> out)
{
	std::byte sector[SECTOR_SIZE];
	for (std::size_t done = 0; done < out.size();) {
		const auto at = offset + static_cast<std::uint32_t>(done);
		const std::uint32_t in_sector = at % SECTOR_SIZE;
		const std::size_t size = std::min<std::size_t>(SECTOR_SIZE - in_sector, out.size() - done);
		const bool is_whole = size == SECTOR_SIZE;
		if (!device_->read(sector_of(block) + at / SECTOR_SIZE, is_whole ? out.subspan(done, size) : std::span{sector})) {
			return false;
		}
		if (!is_whole) {
			std::memcpy(out.data() + done, sector + in_sector, size);
		}
		done += size;
	}
	return true;
}

bool Blocks::write_part(const std::uint64_t block, const std::uint32_t offset, const std::span<const std::byte> data)
{
	std::byte sector[SECTOR_SIZE];
	for (std::size_t done = 0; done < data.size();) {
		const auto at = offset + static_cast<std::uint32_t>(done);
		const std::uint32_t in_sector = at % SECTOR_SIZE;
		const auto left = data.size() - done;
		// Whole sectors in one write: a superblock cut off between its two has a wrong checksum
		const bool is_whole = in_sector == 0 && left >= SECTOR_SIZE;
		const std::size_t size = is_whole ? left / SECTOR_SIZE * SECTOR_SIZE : std::min<std::size_t>(SECTOR_SIZE - in_sector, left);
		const auto number = sector_of(block) + at / SECTOR_SIZE;
		if (is_whole) {
			if (!device_->write(number, data.subspan(done, size))) {
				return false;
			}
		} else {
			if (!device_->read(number, sector)) {
				return false;
			}
			std::memcpy(sector + in_sector, data.data() + done, size);
			if (!device_->write(number, sector)) {
				return false;
			}
		}
		done += size;
	}
	return true;
}

bool Blocks::flush()
{
	return device_->flush();
}

Gathering::Gathering(Blocks &blocks, const std::uint32_t block_size)
	: blocks_{blocks}, block_size_{block_size},
	  buffer_{new (std::nothrow) std::byte[std::max(detail::GATHERED_BYTES, block_size)]},
	  room_{std::max(detail::GATHERED_BYTES, block_size) / block_size}
{
}

bool Gathering::add(const std::uint64_t number, const std::span<const std::byte> block)
{
	if (buffer_ == nullptr) {
		return blocks_.write(number, block);
	}
	if (count_ == room_ || (count_ != 0 && number != first_ + count_)) {
		if (!finish()) {
			return false;
		}
	}
	if (count_ == 0) {
		first_ = number;
	}
	std::memcpy(buffer_.get() + std::size_t{count_} * block_size_, block.data(), block_size_);
	++count_;
	return true;
}

bool Gathering::finish()
{
	const std::size_t size = std::size_t{count_} * block_size_;
	count_ = 0;
	return size == 0 || blocks_.write(first_, {buffer_.get(), size});
}

} // namespace fs::ext4
