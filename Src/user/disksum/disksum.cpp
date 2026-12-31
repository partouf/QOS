// disksum DISK [FIRST_MB] [MB]: the SHA-256 of a part of a disk as the
// module ata reads it (1024MB from the start), and how fast that went. It
// only reads. On Linux the same is
//   dd if=/dev/DISK bs=1M skip=FIRST_MB count=MB | sha256sum
// Needs clearance 2 (the module probe). Exits with 0, 1 if a read failed, 2
// for wrong arguments.
#include "qos/modules/ata.h"
#include "qos/modules/probe.h"
#include "qos/runtime/clock.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <openssl/evp.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace std::literals;

namespace disksum::detail {

constexpr std::uint32_t SECTORS_PER_MB = 2048;
constexpr std::uint32_t DEFAULT_MB = 1024;

std::optional<std::uint32_t> number_in(const std::string_view text)
{
	std::uint32_t number = 0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
	return error == std::errc{} && end == text.data() + text.size() ? std::optional{number} : std::nullopt;
}

struct ContextFree {
	void operator()(EVP_MD_CTX *context) const { EVP_MD_CTX_free(context); }
};

} // namespace disksum::detail

int main()
{
	namespace detail = disksum::detail;
	const auto arguments = qos::runtime::arguments();
	const auto disk = detail::number_in(arguments[0]);
	const auto first = arguments.size() > 1 ? detail::number_in(arguments[1]) : 0u;
	const auto wanted = arguments.size() > 2 ? detail::number_in(arguments[2]) : detail::DEFAULT_MB;
	const auto disk_mb = disk && *disk < ata::DISKS ? ata::sectors(static_cast<ata::Disk>(*disk)) / detail::SECTORS_PER_MB : 0u;
	if (!first || !wanted || *first >= disk_mb) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: disksum DISK [FIRST_MB] [MB] (on a disk there is, within it)");
		return 2;
	}
	const auto megabytes = std::min(*wanted, disk_mb - *first);
	const std::unique_ptr<EVP_MD_CTX, detail::ContextFree> context{EVP_MD_CTX_new()};
	EVP_DigestInit_ex(context.get(), EVP_sha256(), nullptr);
	std::vector<char> piece(detail::SECTORS_PER_MB * 512);
	std::chrono::nanoseconds reading{};
	for (std::uint32_t i = 0; i < megabytes; ++i) {
		const auto start = qos::runtime::clock::monotonic().value_or(0ns);
		if (!probe::disk_read(*disk, (*first + i) * detail::SECTORS_PER_MB, piece)) {
			qos::runtime::println("disksum: disk {}: reading MB {} failed", *disk, *first + i);
			return 1;
		}
		reading += qos::runtime::clock::monotonic().value_or(0ns) - start;
		EVP_DigestUpdate(context.get(), piece.data(), piece.size());
	}
	unsigned char digest[EVP_MAX_MD_SIZE];
	unsigned int length = 0;
	EVP_DigestFinal_ex(context.get(), digest, &length);
	std::string text;
	for (unsigned int i = 0; i < length; ++i) {
		constexpr std::string_view HEX_DIGITS = "0123456789abcdef";
		text += HEX_DIGITS[digest[i] >> 4];
		text += HEX_DIGITS[digest[i] & 0xF];
	}
	const auto milliseconds = std::max<std::int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(reading).count(), 1);
	qos::runtime::println("disk {}, MB {} to {}, SHA-256:\n{}", *disk, *first, *first + megabytes - 1, text);
	qos::runtime::println("read in {} ms: {} MB/s", milliseconds, std::int64_t{megabytes} * 1000 / milliseconds);
	return 0;
}
