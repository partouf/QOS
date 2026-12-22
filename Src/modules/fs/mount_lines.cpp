// A partition to mount, as etc/mounts.conf and sbin/mount name it (mount_lines.h)
#include "mount_lines.h"

#include "qos/config_reader.h"
#include "qos/guid.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace fs::mount_lines::detail {

constexpr std::string_view RESERVED[] = {"bin", "sbin", "mods", "etc", "lib", "data", "tmp", "dev", "proc", "streams"};

char lower(const char c)
{
	return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool is_same_ignoring_case(const std::string_view a, const std::string_view b)
{
	if (a.size() != b.size()) {
		return false;
	}
	for (std::size_t i = 0; i < a.size(); ++i) {
		if (lower(a[i]) != lower(b[i])) {
			return false;
		}
	}
	return true;
}

// 0-15; nothing for anything but a hexadecimal digit
std::optional<std::uint8_t> hex_digit(const char c)
{
	if (c >= '0' && c <= '9') {
		return static_cast<std::uint8_t>(c - '0');
	}
	const auto small = lower(c);
	if (small >= 'a' && small <= 'f') {
		return static_cast<std::uint8_t>(small - 'a' + 10);
	}
	return std::nullopt;
}

// 1 to 8 hexadecimal digits, with or without "0x"
std::optional<std::uint32_t> signature_in(std::string_view text)
{
	if (text.size() > 2 && text[0] == '0' && lower(text[1]) == 'x') {
		text.remove_prefix(2);
	}
	if (text.empty() || text.size() > 8) {
		return std::nullopt;
	}
	std::uint32_t value = 0;
	for (const char c : text) {
		const auto digit = hex_digit(c);
		if (!digit) {
			return std::nullopt;
		}
		value = value << 4 | *digit;
	}
	return value;
}

void append_hex(std::string &text, const std::uint32_t value)
{
	constexpr char DIGITS[] = "0123456789ABCDEF";
	for (int shift = 28; shift >= 0; shift -= 4) {
		text += DIGITS[value >> shift & 0xF];
	}
}

} // namespace fs::mount_lines::detail

namespace fs::mount_lines {

bool is_reserved(const std::string_view name)
{
	for (const auto reserved : detail::RESERVED) {
		if (detail::is_same_ignoring_case(name, reserved)) {
			return true;
		}
	}
	return false;
}

bool is_good_name(const std::string_view name)
{
	if (name.empty() || name.size() > NAME_LIMIT) {
		return false;
	}
	for (const char c : name) {
		const auto small = detail::lower(c);
		if (!((small >= 'a' && small <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) {
			return false;
		}
	}
	return !is_reserved(name);
}

std::optional<std::array<std::uint8_t, 16>> guid_in(const std::string_view text)
{
	// Text order of the bytes: the first three groups are little endian on disk
	constexpr std::uint8_t ORDER[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
	if (text.size() != 36) {
		return std::nullopt;
	}
	std::array<std::uint8_t, 16> guid{};
	std::size_t at = 0;
	for (std::uint32_t i = 0; i < 16; ++i) {
		if (i == 4 || i == 6 || i == 8 || i == 10) {
			if (text[at++] != '-') {
				return std::nullopt;
			}
		}
		const auto high = detail::hex_digit(text[at++]);
		const auto low = detail::hex_digit(text[at++]);
		if (!high || !low) {
			return std::nullopt;
		}
		guid[ORDER[i]] = static_cast<std::uint8_t>(*high << 4 | *low);
	}
	return guid;
}

std::optional<Request> partition_of(qos::config::Reader &line, const std::string_view point)
{
	Request request{point, {}, false};
	const auto finding = line.one_of<Finding>({
		{"guid", Finding::GPT_GUID},
		{"mbr", Finding::MBR_SIGNATURE},
		{"disk", Finding::DISK_NUMBER},
	});
	request.partition.finding = finding;
	switch (finding) {
	case Finding::GPT_GUID: {
		const auto text = line.word();
		if (const auto guid = guid_in(text)) {
			request.partition.guid = *guid;
		} else {
			line.refuse("needs the partition's GUID, as 0FC63DAF-8483-4772-8E79-3D69D8477DE4");
		}
		break;
	}
	case Finding::MBR_SIGNATURE: {
		const auto text = line.word();
		if (const auto signature = detail::signature_in(text)) {
			request.partition.signature = *signature;
		} else {
			line.refuse("needs the disk signature in hexadecimal, as 0x2C6709B7");
		}
		request.partition.number = line.number<std::uint32_t>(1, 0xFFFFFFFFu);
		break;
	}
	case Finding::DISK_NUMBER:
		request.partition.disk = line.number<std::uint32_t>(0, 0xFFFFFFFFu);
		static_cast<void>(line.one_of<bool>({{"partition", true}}));
		request.partition.number = line.number<std::uint32_t>(1, 0xFFFFFFFFu);
		break;
	}
	if (auto more = line.word(); !more.empty()) {
		if (more == "read-only") {
			request.is_read_only = true;
		} else {
			std::string why = "'";
			why += more;
			why += "' is none of: read-only";
			line.refuse(why);
		}
	}
	if (!line.is_line_good()) {
		return std::nullopt;
	}
	return request;
}

std::optional<Request> request_of(qos::config::Reader &line)
{
	const auto point = line.word();
	if (!is_good_name(point)) {
		line.refuse(is_reserved(point) ? "the name is QOS's own"
			: "a name is 1 to 15 letters, digits, '-' and '_'");
	}
	return partition_of(line, point);
}

std::string text_of(const PartitionId &partition)
{
	std::string text;
	switch (partition.finding) {
	case Finding::GPT_GUID: {
		std::uint8_t bytes[16];
		for (std::uint32_t i = 0; i < 16; ++i) {
			bytes[i] = partition.guid[i];
		}
		char guid[36];
		qos::format_guid(bytes, guid);
		text = "guid ";
		text.append(guid, sizeof(guid));
		break;
	}
	case Finding::MBR_SIGNATURE:
		text = "mbr 0x";
		detail::append_hex(text, partition.signature);
		text += ' ';
		text += std::to_string(partition.number);
		break;
	case Finding::DISK_NUMBER:
		text = "disk ";
		text += std::to_string(partition.disk);
		text += " partition ";
		text += std::to_string(partition.number);
		break;
	}
	return text;
}

} // namespace fs::mount_lines
