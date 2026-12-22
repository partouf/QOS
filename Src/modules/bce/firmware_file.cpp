// The firmware file lib/bce.fw (firmware_file.h)
#include "firmware_file.h"

#include <cstring>

namespace bce::firmware::detail {

constexpr std::byte MAGIC[] = {std::byte{'B'}, std::byte{'C'}, std::byte{'F'}, std::byte{'W'}};
constexpr std::uint32_t FORMAT = 1;
constexpr std::uint32_t HEADER_BYTES = 20;	// magic, format, release, notice length, part count
constexpr std::uint32_t PART_HEADER_BYTES = 16;	// target, kind, address, length

// Reads little-endian words from the file, and knows whether it ran past its end
class Reader {
public:
	explicit Reader(const std::span<const std::byte> file) : file_{file} {}

	std::uint32_t word()
	{
		std::uint32_t value = 0;
		if (!has(4)) {
			is_short_ = true;
			return 0;
		}
		memcpy(&value, file_.data() + at_, 4);	// x86, and the host test's machine: little-endian
		at_ += 4;
		return value;
	}

	std::span<const std::byte> bytes(const std::uint32_t count)
	{
		if (!has(count)) {
			is_short_ = true;
			return {};
		}
		const auto taken = file_.subspan(at_, count);
		at_ += count;
		return taken;
	}

	bool is_short() const { return is_short_; }
	bool is_at_end() const { return at_ == file_.size(); }

private:
	bool has(const std::size_t count) const { return file_.size() - at_ >= count; }

	std::span<const std::byte> file_;
	std::size_t at_ = 0;
	bool is_short_ = false;
};

bool is_processor(const Target target)
{
	return target >= Target::RXP && target <= Target::CP;
}

bool is_valid(const Part &part)
{
	const auto target = static_cast<std::uint32_t>(part.target);
	if (target < 1 || target > TARGETS || part.length % 4 != 0) {
		return false;
	}
	if (!is_processor(part.target)) {
		// an RV2P program: instructions of two words, no address
		return part.kind == Kind::CONTENTS && part.address == 0 && part.length != 0 && part.length % 8 == 0;
	}
	if (part.kind != Kind::START && part.kind != Kind::CONTENTS && part.kind != Kind::ZEROS) {
		return false;
	}
	if (part.address < PROCESSOR_VIEW) {
		return false;
	}
	const std::uint32_t offset = part.address - PROCESSOR_VIEW;
	return offset < SCRATCHPAD_REACH && part.length <= SCRATCHPAD_REACH - offset;
}

} // namespace bce::firmware::detail

namespace bce::firmware {

std::optional<Firmware> parse(const std::span<const std::byte> file)
{
	detail::Reader reader{file};
	const auto magic = reader.bytes(sizeof(detail::MAGIC));
	if (reader.is_short() || memcmp(magic.data(), detail::MAGIC, sizeof(detail::MAGIC)) != 0) {
		return std::nullopt;
	}
	Firmware firmware{};
	const auto format = reader.word();
	firmware.release = reader.word();
	const auto notice_length = reader.word();
	const auto count = reader.word();
	if (reader.is_short() || format != detail::FORMAT || notice_length > file.size()) {
		return std::nullopt;
	}
	const auto notice = reader.bytes(notice_length + (4 - notice_length % 4) % 4);
	if (reader.is_short() || count > file.size() / detail::PART_HEADER_BYTES) {
		return std::nullopt;
	}
	firmware.notice = {reinterpret_cast<const char *>(notice.data()), notice_length};

	std::uint32_t starts[TARGETS + 1]{};
	bool has_contents[TARGETS + 1]{};
	firmware.parts.reserve(count);
	for (std::uint32_t i = 0; i < count; ++i) {
		Part part{};
		part.target = static_cast<Target>(reader.word());
		part.kind = static_cast<Kind>(reader.word());
		part.address = reader.word();
		part.length = reader.word();
		if (reader.is_short() || !detail::is_valid(part)) {
			return std::nullopt;
		}
		if (part.kind == Kind::CONTENTS) {
			part.contents = reader.bytes(part.length);
			if (reader.is_short()) {
				return std::nullopt;
			}
		}
		const auto target = static_cast<std::uint32_t>(part.target);
		if (starts[target] != 0) {
			return std::nullopt;	// a processor's parts after its start
		}
		if (part.kind == Kind::START) {
			++starts[target];
		} else {
			has_contents[target] = true;
		}
		firmware.parts.push_back(part);
	}
	if (!reader.is_at_end()) {
		return std::nullopt;
	}
	for (std::uint32_t target = 1; target <= TARGETS; ++target) {
		const bool needs_start = detail::is_processor(static_cast<Target>(target));
		if (!has_contents[target] || (needs_start && starts[target] != 1)) {
			return std::nullopt;
		}
	}
	return firmware;
}

std::uint32_t bytes_for(const Firmware &firmware, const Target target)
{
	std::uint32_t bytes = 0;
	for (const auto &part : firmware.parts) {
		if (part.target == target) {
			bytes += part.length;
		}
	}
	return bytes;
}

std::string_view name_of(const Target target)
{
	switch (target) {
	case Target::RXP: return "RXP";
	case Target::TXP: return "TXP";
	case Target::TPAT: return "TPAT";
	case Target::COM: return "COM";
	case Target::CP: return "CP";
	case Target::RV2P_PROGRAM_1: return "RV2P 1";
	case Target::RV2P_PROGRAM_2: return "RV2P 2";
	}
	return "?";
}

} // namespace bce::firmware
