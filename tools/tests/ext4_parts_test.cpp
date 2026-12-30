// ext4's checksum both ways it is calculated, and its bitmaps
// (Src/modules/fs/ext4/ext4_checksums.cpp, ext4_bits.h), against plain loops
#include "ext4/ext4_bits.h"
#include "ext4/ext4_structures.h"
#include "qos/cpuid.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <random>
#include <span>
#include <string_view>

namespace fs::ext4::checksums::detail {

std::uint32_t crc32c_by_tables(std::uint32_t crc, std::span<const std::byte> data);
std::uint32_t crc32c_by_instruction(std::uint32_t crc, std::span<const std::byte> data);

} // namespace fs::ext4::checksums::detail

namespace {

namespace bits = fs::ext4::bits;
namespace crc = fs::ext4::checksums::detail;

int checks = 0;
int failures = 0;

void check(const bool passed, const char *const what)
{
	++checks;
	if (!passed) {
		++failures;
		std::printf("FAILED: %s\n", what);
	}
}

std::uint32_t crc_bit_by_bit(std::uint32_t crc, const std::span<const std::byte> data)
{
	for (const auto byte : data) {
		crc ^= static_cast<std::uint8_t>(byte);
		for (int bit = 0; bit < 8; ++bit) {
			crc = (crc & 1) != 0 ? crc >> 1 ^ 0x82F63B78 : crc >> 1;
		}
	}
	return crc;
}

constexpr std::uint32_t BITS = 1024;
using Bitmap = std::array<std::byte, BITS / 8>;

template <typename IsIt>
std::uint32_t next(const std::uint32_t from, const std::uint32_t end, IsIt is_it)
{
	auto bit = from;
	while (bit < end && !is_it(bit)) {
		++bit;
	}
	return bit;
}

void check_checksums(std::mt19937 &random)
{
	constexpr std::string_view KNOWN = "123456789";	// its CRC-32C: 0xE3069283
	const auto known = std::as_bytes(std::span{KNOWN});
	const bool has_instruction = qos::cpuid::detect().has_ecx(qos::cpuid::ECX_SSE42);
	check(~crc::crc32c_by_tables(0xFFFFFFFF, known) == 0xE3069283, "the known checksum by tables");
	check(!has_instruction || ~crc::crc32c_by_instruction(0xFFFFFFFF, known) == 0xE3069283, "the known checksum by instruction");
	std::array<std::byte, 300> data{};
	std::ranges::generate(data, [&] { return static_cast<std::byte>(random()); });
	bool are_same = true;
	for (std::size_t start = 0; start < 9; ++start) {
		for (std::size_t size = 0; size <= data.size() - start; ++size) {
			const auto part = std::span<const std::byte>{data}.subspan(start, size);
			const auto seed = static_cast<std::uint32_t>(random());
			const auto right = crc_bit_by_bit(seed, part);
			are_same = are_same && crc::crc32c_by_tables(seed, part) == right
				&& (!has_instruction || crc::crc32c_by_instruction(seed, part) == right);
		}
	}
	check(are_same, "checksums of every length and alignment");
}

void check_bitmaps(std::mt19937 &random)
{
	bool are_found = true;
	bool are_counted = true;
	bool are_changed = true;
	bool are_added = true;
	for (int round = 0; round < 3000; ++round) {
		alignas(std::uint64_t) Bitmap bitmap{};
		const auto kind = round % 3;	// mixed, mostly clear, mostly set
		std::ranges::generate(bitmap, [&] {
			const auto byte = static_cast<std::byte>(random());
			return kind == 0 || random() % 16 == 0 ? byte : kind == 1 ? std::byte{} : std::byte{0xFF};
		});
		const auto a = static_cast<std::uint32_t>(random() % (BITS + 1));
		const auto b = static_cast<std::uint32_t>(random() % (BITS + 1));
		const auto from = std::min(a, b);
		const auto end = std::max(a, b);
		const auto is_set = [&](const std::uint32_t bit) { return bits::is_set(bitmap, bit); };
		const auto is_clear = [&](const std::uint32_t bit) { return !bits::is_set(bitmap, bit); };
		are_found = are_found && bits::next_set(bitmap, from, end) == next(from, end, is_set)
			&& bits::next_clear(bitmap, from, end) == next(from, end, is_clear);
		std::uint32_t clear = 0;
		for (std::uint32_t bit = 0; bit < end; ++bit) {
			clear += is_clear(bit) ? 1 : 0;
		}
		are_counted = are_counted && bits::count_clear(bitmap, end) == clear;

		alignas(std::uint64_t) auto with = bitmap;
		alignas(std::uint64_t) auto without = bitmap;
		alignas(std::uint64_t) Bitmap range{};
		bits::set(with, from, end);
		bits::clear(without, from, end);
		bits::set(range, from, end);
		for (std::uint32_t bit = 0; bit < BITS; ++bit) {
			const bool is_inside = bit >= from && bit < end;
			are_changed = are_changed && bits::is_set(with, bit) == (is_inside || is_set(bit))
				&& bits::is_set(without, bit) == (!is_inside && is_set(bit)) && bits::is_set(range, bit) == is_inside;
		}
		alignas(std::uint64_t) auto both = bitmap;
		bits::add(both, range);
		are_added = are_added && both == with;
	}
	check(are_found, "the next set and clear bit");
	check(are_counted, "clear bits counted");
	check(are_changed, "ranges set and cleared");
	check(are_added, "a bitmap added");
}

void check_views()
{
	alignas(fs::ext4::Inode) std::array<std::byte, 128> record{};
	const std::span<const std::byte> bytes{record};
	check(fs::ext4::view_of<fs::ext4::Inode>(bytes) == nullptr, "no view of a record that is too short");
	check(fs::ext4::views_of<fs::ext4::Extent>(bytes, 11).empty(), "no views of more than there is");
	check(fs::ext4::views_of<fs::ext4::Extent>(bytes, 10).size() == 10, "views of all that fit");
}

} // namespace

int main()
{
	std::mt19937 random{1};
	check_checksums(random);
	check_bitmaps(random);
	check_views();
	std::printf("ext4_parts: %d checks, %d failed\n", checks, failures);
	return failures;
}
