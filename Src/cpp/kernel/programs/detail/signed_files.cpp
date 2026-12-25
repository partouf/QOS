// Reading a privileged program's files with their signatures checked (see
// signed_files.h)
#include "signed_files.h"
#include "starting.h"

#include "qos/kernel/heap.h"
#include "qos/kernel/signatures.h"
#include "qos/memory.h"
#include "qos/signed_file.h"

#include <cstdint>
#include <span>
#include <string_view>

using namespace std::literals;

namespace qos::programs::detail {

SignedFiles::SignedFiles(const program::Files &disk, const Need need, const std::string_view program_path)
	: disk_{disk}, need_{need}, program_path_{program_path}
{
}

SignedFiles::~SignedFiles()
{
	for (std::uint32_t i = 0; i < count_; ++i) {
		heap::free(files_[i].path);
		heap::free(files_[i].table);
	}
	heap::free(files_);
	heap::free(block_);
}

SignedFiles::Opened *SignedFiles::opened(const std::string_view path) const
{
	for (std::uint32_t i = 0; i < count_; ++i) {
		if (std::string_view{files_[i].path, files_[i].path_length} == path) {
			return &files_[i];
		}
	}
	return open(path);
}

SignedFiles::Opened *SignedFiles::open(const std::string_view path) const
{
	std::uint32_t file_size;
	if (!disk_.size(path, file_size)) {
		return nullptr;
	}
	if (count_ == room_) {	// room for one more entry
		const auto room = room_ == 0 ? 4 : room_ * 2;
		auto *const bigger = static_cast<Opened *>(heap::allocate(room * static_cast<std::uint32_t>(sizeof(Opened))));
		if (bigger == nullptr) {
			return nullptr;
		}
		if (files_ != nullptr) {
			memcpy(bigger, files_, count_ * sizeof(Opened));
		}
		heap::free(files_);
		files_ = bigger;
		room_ = room;
	}
	auto *const copy = static_cast<char *>(heap::allocate(static_cast<std::uint32_t>(path.size())));
	if (copy == nullptr) {
		return nullptr;
	}
	memcpy(copy, path.data(), path.size());
	auto &file = files_[count_++];
	file = Opened{copy, static_cast<std::uint32_t>(path.size()), file_size, nullptr, false, 0};
	const bool is_required = need_ == Need::SIGNED;

	// its trailer, its table, the signature over them
	std::uint8_t tail[signed_file::TRAILER_BYTES];
	const auto trailer = file_size < sizeof(tail)
			|| !disk_.read(path, file_size - static_cast<std::uint32_t>(sizeof(tail)), {reinterpret_cast<char *>(tail), sizeof(tail)})
		? std::nullopt : signed_file::trailer_of(tail, file_size);
	if (!is_required && path == program_path_ && (!trailer || trailer->permissions == 0)) {
		return &file;	// read as it is
	}
	auto check = signed_file::Check::UNSIGNED;
	if (trailer) {
		file.size = trailer->content_size;
		const auto table_bytes = static_cast<std::uint32_t>(signed_file::table_bytes(trailer->content_size));
		file.table = static_cast<std::uint8_t *>(heap::allocate(table_bytes));
		const auto *const key = signed_file::find_key(signatures::trusted_keys(), trailer->key_id, !signatures::IS_RELEASE_IMAGE);
		if (file.table == nullptr || !disk_.read(path, trailer->content_size, {reinterpret_cast<char *>(file.table), table_bytes})) {
			heap::free(file.table);
			file.table = nullptr;
			if (is_required) {
				print_line(path, ": its signature can't be read"sv);
				file.is_refused = true;
				has_refused_ = true;
			}
			return &file;
		}
		check = key == nullptr ? signed_file::Check::UNKNOWN_KEY
			: !signed_file::is_signed_by(*trailer, {file.table, table_bytes}, key->key) ? signed_file::Check::BAD_SIGNATURE
			: signed_file::Check::VALID;
	}
	if (check == signed_file::Check::VALID) {
		file.permissions = trailer->permissions;
	} else {
		heap::free(file.table);
		file.table = nullptr;	// read unchecked, if at all
		file.is_refused = is_required && !signatures::may_use(path, check);
		has_refused_ = has_refused_ || file.is_refused;
	}
	return &file;
}

bool SignedFiles::exists(const std::string_view path) const
{
	return disk_.exists(path);
}

bool SignedFiles::size(const std::string_view path, std::uint32_t &size) const
{
	const auto *const file = opened(path);
	if (file == nullptr || file->is_refused) {
		return false;
	}
	size = file->size;
	return true;
}

bool SignedFiles::read(const std::string_view path, const std::uint32_t offset, const std::span<char> into) const
{
	auto *const file = opened(path);
	if (file == nullptr || file->is_refused || std::uint64_t{offset} + into.size() > file->size) {
		return false;
	}
	if (file->table == nullptr) {
		return disk_.read(path, offset, into);
	}
	return read_checked(*file, offset, into);
}

bool SignedFiles::read_checked(Opened &file, const std::uint32_t offset, const std::span<char> into) const
{
	const std::string_view path{file.path, file.path_length};
	constexpr std::uint32_t BLOCK = signed_file::BLOCK_BYTES;
	const auto block_end = [&file](const std::uint32_t block) {
		return file.size - block * BLOCK < BLOCK ? file.size : (block + 1) * BLOCK;
	};
	const auto matches = [&file](const std::uint32_t block, const std::uint8_t *const bytes, const std::uint32_t length) {
		const auto hash = signed_file::block_hash({bytes, length});
		return memcmp(hash.data(), file.table + std::size_t{block} * signed_file::BLOCK_HASH_BYTES,
			signed_file::BLOCK_HASH_BYTES) == 0;
	};
	std::uint32_t position = offset;
	std::uint32_t done = 0;
	while (done < into.size()) {
		const auto block = position / BLOCK;
		const auto left = static_cast<std::uint32_t>(into.size()) - done;
		// whole blocks land where they go (the new program's pages, no one
		// else's yet), as many as fit, in one read; a part goes through block_
		std::uint32_t whole = 0;
		std::uint32_t whole_end = position;
		while (position % BLOCK == 0 && whole_end < file.size && block_end(block + whole) - position <= left) {
			whole_end = block_end(block + whole);
			++whole;
		}
		if (whole != 0) {
			const auto length = whole_end - position;
			auto *const bytes = reinterpret_cast<std::uint8_t *>(into.data() + done);
			if (!disk_.read(path, position, {into.data() + done, length})) {
				return false;
			}
			for (std::uint32_t i = 0; i < whole && file.table != nullptr; ++i) {
				const auto start = (block + i) * BLOCK;
				if (!matches(block + i, bytes + (start - position), block_end(block + i) - start) && !block_changed(file)) {
					return false;
				}
			}
			done += length;
			position += length;
		} else {
			if (block_ == nullptr && (block_ = static_cast<std::uint8_t *>(heap::allocate(BLOCK))) == nullptr) {
				return false;
			}
			const auto start = block * BLOCK;
			const auto length = block_end(block) - start;
			if (!disk_.read(path, start, {reinterpret_cast<char *>(block_), length})) {
				return false;
			}
			if (!matches(block, block_, length) && !block_changed(file)) {
				return false;
			}
			const auto in_block = position - start;
			const auto taken = left < length - in_block ? left : length - in_block;
			memcpy(into.data() + done, block_ + in_block, taken);
			done += taken;
			position += taken;
		}
		if (file.table == nullptr && done < into.size()) {	// unchecked from now on (development image)
			return disk_.read(path, position, into.subspan(done));
		}
	}
	return true;
}

bool SignedFiles::block_changed(Opened &file) const
{
	heap::free(file.table);
	file.table = nullptr;
	file.is_refused = need_ == Need::SIGNED && !signatures::may_use({file.path, file.path_length}, signed_file::Check::CHANGED);
	has_refused_ = has_refused_ || file.is_refused;
	return !file.is_refused;
}

bool SignedFiles::is_checked(const std::string_view path) const
{
	for (std::uint32_t i = 0; i < count_; ++i) {
		if (std::string_view{files_[i].path, files_[i].path_length} == path) {
			return files_[i].table != nullptr && !files_[i].is_refused;
		}
	}
	return false;
}

bool SignedFiles::may_share_unchecked(const std::string_view path) const
{
	has_shared_unchecked_ = true;
	if (need_ != Need::SIGNED) {
		return true;
	}
	print_line(path, signatures::IS_RELEASE_IMAGE ? ": loaded unchecked by another program: refused (release image)"sv
		: ": loaded unchecked by another program: used anyway (development image)"sv);
	has_refused_ = has_refused_ || signatures::IS_RELEASE_IMAGE;
	return !signatures::IS_RELEASE_IMAGE;
}

bool SignedFiles::allows_writable_code() const
{
	bool is_allowed = false;
	for (std::uint32_t i = 0; i < count_; ++i) {
		const auto &file = files_[i];
		if (file.table == nullptr) {
			return false;
		}
		is_allowed = is_allowed || (std::string_view{file.path, file.path_length} == program_path_
			&& (file.permissions & signed_file::WRITABLE_CODE) != 0);
	}
	return is_allowed && !has_shared_unchecked_;
}

bool SignedFiles::has_refused() const
{
	return has_refused_;
}

} // namespace qos::programs::detail
