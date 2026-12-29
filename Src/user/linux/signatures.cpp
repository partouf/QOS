// Signatures on Linux programs' files (signatures.h)
#include "signatures.h"

#include "qos/modules/fs.h"
#include "qos/modules/programs.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace linux_layer::signatures::detail {

namespace signed_file = qos::signed_file;

constexpr std::uint32_t BLOCK = signed_file::BLOCK_BYTES;

bool read_all(const int descriptor, const std::uint64_t offset, const std::span<char> into)
{
	for (std::size_t done = 0; done < into.size();) {
		const auto read = pread(descriptor, into.data() + done, into.size() - done, static_cast<off_t>(offset + done));
		if (read <= 0) {
			return false;
		}
		done += static_cast<std::size_t>(read);
	}
	return true;
}

// As sbin/pkg: only while the key file is of clearance 0; development keys
// count when it lists them
const std::vector<signed_file::TrustedKey> &trusted_keys()
{
	static const auto keys = [] {
		std::vector<signed_file::TrustedKey> found;
		fs::Entry entry;
		if (!fs::status("etc/trusted_keys", entry) || entry.clearance != programs::CLEARANCE_SYSTEM) {
			return found;
		}
		struct Close {
			void operator()(std::FILE *file) const { std::fclose(file); }
		};
		const std::unique_ptr<std::FILE, Close> file{std::fopen("/etc/trusted_keys", "rb")};
		std::string text(entry.size, '\0');
		if (file == nullptr || std::fread(text.data(), 1, text.size(), file.get()) != text.size()) {
			return found;
		}
		found.resize(signed_file::parse_keys(text, {}).keys);
		static_cast<void>(signed_file::parse_keys(text, found));
		return found;
	}();
	return keys;
}

} // namespace linux_layer::signatures::detail

namespace linux_layer::signatures {

SignedFile::SignedFile(const int descriptor, const qos::signed_file::Trailer &trailer, std::vector<std::uint8_t> table)
	: descriptor_{descriptor}, trailer_{trailer}, table_{std::move(table)}
{
}

std::optional<SignedFile> SignedFile::open(const int descriptor)
{
	namespace signed_file = qos::signed_file;
	struct stat status;
	char tail[signed_file::TRAILER_BYTES];
	if (fstat(descriptor, &status) != 0 || status.st_size < static_cast<off_t>(sizeof(tail))
		|| !detail::read_all(descriptor, static_cast<std::uint64_t>(status.st_size) - sizeof(tail), tail)) {
		return std::nullopt;
	}
	const auto trailer = signed_file::trailer_of({reinterpret_cast<const std::uint8_t *>(tail), sizeof(tail)},
		static_cast<std::uint64_t>(status.st_size));
	if (!trailer) {
		return std::nullopt;
	}
	const auto *const key = signed_file::find_key(detail::trusted_keys(), trailer->key_id, true);
	std::vector<std::uint8_t> table(signed_file::table_bytes(trailer->content_size));
	if (key == nullptr || !detail::read_all(descriptor, trailer->content_size, {reinterpret_cast<char *>(table.data()), table.size()})
		|| !signed_file::is_signed_by(*trailer, table, key->key)) {
		return std::nullopt;
	}
	return SignedFile{descriptor, *trailer, std::move(table)};
}

bool SignedFile::read(const std::uint64_t offset, const std::span<char> into) const
{
	if (offset > size() || into.size() > size() - offset) {
		return false;
	}
	const auto matches = [this](const std::uint64_t block, const std::span<const char> bytes) {
		const auto hash = qos::signed_file::block_hash({reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()});
		return std::memcmp(hash.data(), table_.data() + block * hash.size(), hash.size()) == 0;
	};
	const auto bytes_of = [this](const std::uint64_t block) {
		return static_cast<std::size_t>(std::min<std::uint64_t>(detail::BLOCK, size() - block * detail::BLOCK));
	};
	const auto end = offset + into.size();
	// whole blocks where they go, in one read; the parts at either end apart
	const auto first_whole = (offset + detail::BLOCK - 1) / detail::BLOCK;
	const auto end_whole = end == size() ? (end + detail::BLOCK - 1) / detail::BLOCK : end / detail::BLOCK;
	if (first_whole < end_whole) {
		const auto start = first_whole * detail::BLOCK;
		const auto whole = into.subspan(start - offset, std::min(end_whole * detail::BLOCK, end) - start);
		if (!detail::read_all(descriptor_, start, whole)) {
			return false;
		}
		for (auto block = first_whole; block < end_whole; ++block) {
			if (!matches(block, whole.subspan((block - first_whole) * detail::BLOCK, bytes_of(block)))) {
				return false;
			}
		}
	}
	for (auto at = offset; at < end;) {
		const auto block = at / detail::BLOCK;
		if (block >= first_whole && block < end_whole) {
			at = std::min(end_whole * detail::BLOCK, end);
			continue;
		}
		char bytes[detail::BLOCK];
		const std::span<char> content{bytes, bytes_of(block)};
		if (!detail::read_all(descriptor_, block * detail::BLOCK, content) || !matches(block, content)) {
			return false;
		}
		const auto in_block = static_cast<std::size_t>(at % detail::BLOCK);
		const auto taken = static_cast<std::size_t>(std::min<std::uint64_t>(content.size() - in_block, end - at));
		std::memcpy(into.data() + (at - offset), bytes + in_block, taken);
		at += taken;
	}
	return true;
}

} // namespace linux_layer::signatures
