// A .deb file read as it arrives (see deb_file.h)
#include "deb_file.h"

#include <algorithm>
#include <charconv>
#include <string_view>

namespace pkg::ubuntu::detail {

constexpr std::string_view AR_START = "!<arch>\n";
constexpr std::size_t HEADER = 60;	// name 16, time 12, user 6, group 6, mode 8, size 10, "`\n"
constexpr std::size_t NAME = 16;
constexpr std::size_t SIZE_AT = 48;
constexpr std::string_view HEADER_END = "`\n";

} // namespace pkg::ubuntu::detail

namespace pkg::ubuntu {

DebFile::DebFile(TarSink &control, TarSink &data)
	: control_{control}, data_{data}
{
}

DebFile::~DebFile() = default;

bool DebFile::fail(std::string why)
{
	error_ = std::move(why);
	return false;
}

bool DebFile::add(std::span<const std::byte> bytes)
{
	if (!error_.empty()) {
		return false;
	}
	while (!bytes.empty()) {
		if (state_ == State::MEMBER) {
			const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(left_, bytes.size()));
			if (decompressor_ != nullptr && !decompressor_->add(bytes.first(count))) {
				return fail(member_ + ": " + (decompressor_->error().empty() ? tar_->error() : decompressor_->error()));
			}
			bytes = bytes.subspan(count);
			left_ -= count;
			if (left_ == 0 && !end_member()) {
				return false;
			}
			continue;
		}
		if (state_ == State::PADDING) {
			bytes = bytes.subspan(1);
			state_ = State::HEADER;
			continue;
		}
		const auto wanted = state_ == State::START ? detail::AR_START.size() : detail::HEADER;
		const auto count = std::min(wanted - gathered_.size(), bytes.size());
		gathered_.append(reinterpret_cast<const char *>(bytes.data()), count);
		bytes = bytes.subspan(count);
		if (gathered_.size() < wanted) {
			continue;
		}
		if (state_ == State::START) {
			if (gathered_ != detail::AR_START) {
				return fail("not a .deb file");
			}
			state_ = State::HEADER;
		} else if (!begin_member()) {
			return false;
		}
		gathered_.clear();
	}
	return true;
}

bool DebFile::begin_member()
{
	const std::string_view header{gathered_};
	member_ = header.substr(0, detail::NAME);
	member_.resize(std::min(member_.find_first_of("/ "), member_.size()));
	std::uint64_t size = 0;
	const auto digits = header.substr(detail::SIZE_AT);
	if (!header.ends_with(detail::HEADER_END)
		|| std::from_chars(digits.data(), digits.data() + digits.size(), size).ec != std::errc{}) {
		return fail("a member's header is damaged");
	}
	left_ = size;
	is_padded_ = size % 2 != 0;
	const bool is_control = member_.starts_with("control.tar");
	const bool is_data = member_.starts_with("data.tar");
	if ((is_control && has_control_) || (is_data && (has_data_ || !has_control_))) {
		return fail(member_ + ": not where it belongs");
	}
	if (is_control || is_data) {
		tar_ = std::make_unique<TarReader>(is_control ? control_ : data_);
		decompressor_ = std::make_unique<Decompressor>([this](const std::span<const std::byte> unpacked) { return tar_->add(unpacked); });
	}
	state_ = State::MEMBER;
	return left_ != 0 || end_member();
}

bool DebFile::end_member()
{
	if (decompressor_ != nullptr) {
		if (!decompressor_->is_complete() || !tar_->is_complete()) {
			return fail(member_ + ": cut short");
		}
		(member_.starts_with("control.tar") ? has_control_ : has_data_) = true;
		decompressor_.reset();
		tar_.reset();
	}
	state_ = is_padded_ ? State::PADDING : State::HEADER;
	return true;
}

} // namespace pkg::ubuntu
