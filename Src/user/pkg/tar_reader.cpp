// A tar archive read a piece at a time (see tar_reader.h)
#include "tar_reader.h"

#include <algorithm>
#include <charconv>
#include <optional>
#include <utility>

namespace pkg::detail {

constexpr std::size_t BLOCK = 512;

struct Field {
	std::size_t offset;
	std::size_t length;
};
constexpr Field NAME{0, 100};
constexpr Field MODE{100, 8};
constexpr Field SIZE{124, 12};
constexpr Field CHECKSUM{148, 8};
constexpr std::size_t TYPE = 156;
constexpr Field TARGET{157, 100};
constexpr Field MAGIC{257, 6};
constexpr Field PREFIX{345, 155};

std::string_view field(const std::string_view block, const Field where)
{
	const auto text = block.substr(where.offset, where.length);
	return text.substr(0, std::min(text.find('\0'), text.size()));
}

// An octal number of the header (spaces and NULs around it), or base-256
// (the first byte's top bit set) for sizes of 8GB and more
std::optional<std::uint64_t> number_of(const std::string_view block, const Field where)
{
	const auto raw = block.substr(where.offset, where.length);
	if ((static_cast<unsigned char>(raw.front()) & 0x80) != 0) {
		std::uint64_t value = static_cast<unsigned char>(raw.front()) & 0x7F;
		for (const char c : raw.substr(1)) {
			if (value >> 56 != 0) {
				return std::nullopt;
			}
			value = (value << 8) | static_cast<unsigned char>(c);
		}
		return value;
	}
	auto text = raw;
	while (!text.empty() && (text.front() == ' ' || text.front() == '\0')) {
		text.remove_prefix(1);
	}
	text = text.substr(0, std::min(text.find_first_of(std::string_view{" \0", 2}), text.size()));
	if (text.empty()) {
		return 0;
	}
	std::uint64_t value = 0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, 8);
	if (error != std::errc{} || end != text.data() + text.size()) {
		return std::nullopt;
	}
	return value;
}

bool is_checksum_right(const std::string_view block)
{
	const auto stored = number_of(block, CHECKSUM);
	if (!stored) {
		return false;
	}
	std::uint64_t sum = 0;
	for (std::size_t i = 0; i < BLOCK; ++i) {
		const bool is_checksum_field = i >= CHECKSUM.offset && i < CHECKSUM.offset + CHECKSUM.length;
		sum += is_checksum_field ? ' ' : static_cast<unsigned char>(block[i]);
	}
	return sum == *stored;
}

// "./bin/x" as "bin/x", "lib/" as "lib"
std::string cleaned(std::string path)
{
	while (path.starts_with("./")) {
		path.erase(0, 2);
	}
	while (path.ends_with('/')) {
		path.pop_back();
	}
	return path;
}

// The value of key in a pax header's records ("LENGTH KEY=VALUE\n" ...); empty if none
std::string pax_value(const std::string_view records, const std::string_view key)
{
	std::string value;
	for (std::size_t at = 0; at < records.size();) {
		std::size_t length = 0;
		const auto space = records.find(' ', at);
		if (space == std::string_view::npos) {
			break;
		}
		const auto [end, error] = std::from_chars(records.data() + at, records.data() + space, length);
		if (error != std::errc{} || length <= space - at + 1 || at + length > records.size()) {
			break;
		}
		auto record = records.substr(space + 1, at + length - space - 1);
		if (record.ends_with('\n')) {
			record.remove_suffix(1);
		}
		if (record.starts_with(key) && record.substr(key.size()).starts_with('=')) {
			value = record.substr(key.size() + 1);
		}
		at += length;
	}
	return value;
}

} // namespace pkg::detail

namespace pkg {

TarReader::TarReader(TarSink &sink)
	: sink_{sink}
{
}

bool TarReader::fail(std::string why)
{
	state_ = State::FAILED;
	error_ = std::move(why);
	return false;
}

bool TarReader::add(std::span<const std::byte> bytes)
{
	while (!bytes.empty()) {
		switch (state_) {
		case State::FAILED:
			return false;
		case State::END:
			return true;	// what follows the end (the rest of the last record) doesn't count
		case State::HEADER: {
			const auto count = std::min(detail::BLOCK - block_.size(), bytes.size());
			block_.append(reinterpret_cast<const char *>(bytes.data()), count);
			bytes = bytes.subspan(count);
			if (block_.size() == detail::BLOCK && !header_complete()) {
				return false;
			}
			break;
		}
		case State::FILE_DATA: {
			const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(left_, bytes.size()));
			if (!sink_.file_data(bytes.first(count))) {
				return fail("the file's data couldn't be written");
			}
			bytes = bytes.subspan(count);
			left_ -= count;
			if (left_ == 0) {
				if (!sink_.end_file()) {
					return fail("the file couldn't be finished");
				}
				state_ = padding_ != 0 ? State::PADDING : State::HEADER;
			}
			break;
		}
		case State::LONG_NAME: {
			const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(left_, bytes.size()));
			long_text_.append(reinterpret_cast<const char *>(bytes.data()), count);
			bytes = bytes.subspan(count);
			left_ -= count;
			if (left_ == 0 && !long_name_complete()) {
				return false;
			}
			break;
		}
		case State::PADDING: {
			const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(padding_, bytes.size()));
			bytes = bytes.subspan(count);
			padding_ -= count;
			if (padding_ == 0) {
				state_ = State::HEADER;
			}
			break;
		}
		}
	}
	return state_ != State::FAILED;
}

bool TarReader::header_complete()
{
	const std::string block = std::move(block_);
	block_.clear();
	if (std::ranges::all_of(block, [](const char c) { return c == '\0'; })) {
		if (++empty_blocks_ == 2) {
			state_ = State::END;
		}
		return true;
	}
	empty_blocks_ = 0;
	if (!detail::is_checksum_right(block)) {
		return fail("a header's checksum is wrong");
	}
	const auto magic = block.substr(detail::MAGIC.offset, detail::MAGIC.length);
	const bool is_posix = magic == std::string_view{"ustar\0", 6};
	if (!is_posix && magic != "ustar ") {
		return fail("not a ustar archive");
	}
	const auto size = detail::number_of(block, detail::SIZE);
	if (!size) {
		return fail("a header's size isn't a number");
	}
	std::string path;
	if (!next_path_.empty()) {
		path = std::move(next_path_);
		next_path_.clear();
	} else {
		const auto prefix = is_posix ? detail::field(block, detail::PREFIX) : std::string_view{};
		path = prefix.empty() ? std::string{detail::field(block, detail::NAME)}
				      : std::string{prefix} + "/" + std::string{detail::field(block, detail::NAME)};
	}
	path = detail::cleaned(std::move(path));
	std::string target = std::exchange(next_target_, {});
	if (target.empty()) {
		target = detail::field(block, detail::TARGET);
	}
	const char type = block[detail::TYPE];
	left_ = *size;
	padding_ = (detail::BLOCK - *size % detail::BLOCK) % detail::BLOCK;
	switch (type) {
	case '0':
	case '\0':
	case '7':
		if (path.empty() || !sink_.begin_file(path, *size, static_cast<std::uint32_t>(detail::number_of(block, detail::MODE).value_or(0)))) {
			return fail("a file that can't be made: " + path);
		}
		if (*size == 0) {
			if (!sink_.end_file()) {
				return fail("the file couldn't be finished: " + path);
			}
			state_ = State::HEADER;
		} else {
			state_ = State::FILE_DATA;
		}
		return true;
	case '1':
	case '2':
		left_ = 0;	// a link has no data, whatever its size says
		padding_ = 0;
		state_ = State::HEADER;
		if (path.empty() || !(type == '2' ? sink_.symbolic_link(path, target) : sink_.hard_link(path, detail::cleaned(target)))) {
			return fail("a link that can't be made: " + path);
		}
		return true;
	case '5':
		if (!path.empty() && !sink_.directory(path)) {
			return fail("a directory that can't be made: " + path);
		}
		padding_ += left_;	// a directory's data (there should be none) is skipped
		left_ = 0;
		state_ = padding_ != 0 ? State::PADDING : State::HEADER;
		return true;
	case 'x':
	case 'g':
	case 'L':
	case 'K':
		long_kind_ = type;
		long_text_.clear();
		state_ = left_ != 0 ? State::LONG_NAME : State::HEADER;
		return true;
	default:
		return fail("neither a file, a directory nor a link: " + path);
	}
}

bool TarReader::long_name_complete()
{
	if (long_kind_ == 'L' || long_kind_ == 'K') {
		(long_kind_ == 'L' ? next_path_ : next_target_) = long_text_.substr(0, std::min(long_text_.find('\0'), long_text_.size()));
	} else if (long_kind_ == 'x') {
		next_path_ = detail::pax_value(long_text_, "path");
		next_target_ = detail::pax_value(long_text_, "linkpath");
	}
	long_text_.clear();
	state_ = padding_ != 0 ? State::PADDING : State::HEADER;
	return true;
}

} // namespace pkg
