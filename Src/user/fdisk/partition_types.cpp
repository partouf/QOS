// fdisk's partition types (partition_types.h)
#include "partition_types.h"

#include "qos/guid.h"
#include "qos/runtime/print.h"

#include <algorithm>
#include <cstring>

using namespace std::literals;

namespace fdisk::partition_types::detail {

struct Named {
	std::string_view name;
	std::uint8_t mbr_type;		// 0: none
	std::string_view mbr_description;
	std::string_view guid;		// "": none
	std::string_view gpt_description;
};

constexpr Named NAMED[] = {
	{"fat32", 0x0C, "FAT32 (LBA)", "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7", "Microsoft basic data"},
	{"ntfs", 0x07, "NTFS/exFAT", "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7", "Microsoft basic data"},
	{"fat16", 0x0E, "FAT16 (LBA)", "", ""},
	{"linux", 0x83, "Linux", "0FC63DAF-8483-4772-8E79-3D69D8477DE4", "Linux file system"},
	{"swap", 0x82, "Linux swap", "0657FD6D-A4AB-43C4-84E5-0933C84B4F4F", "Linux swap"},
	{"lvm", 0x8E, "Linux LVM", "E6D6D379-F507-44C2-A23C-238F2A3DF928", "Linux LVM"},
	{"raid", 0xFD, "Linux RAID", "A19D880F-05FC-4D3B-A006-743F0F84911E", "Linux RAID"},
	{"efi", 0xEF, "EFI system", "C12A7328-F81F-11D2-BA4B-00A0C93EC93B", "EFI system"},
	{"bios", 0x00, "", "21686148-6449-6E6F-744E-656564454649", "BIOS boot"},
	{"msreserved", 0x00, "", "E3C9E316-0B5C-4DB8-817D-F92DF00215AE", "Microsoft reserved"},
	{"qos", 0x7F, "QOS", "", ""},
};

int hex_digit(const char c)
{
	if (c >= '0' && c <= '9') {
		return c - '0';
	}
	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	if (c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}
	return -1;
}

// "0FC63DAF-8483-4772-8E79-3D69D8477DE4" into GPT's byte order: the first
// three groups little endian, the rest as written
bool parse_guid(const std::string_view text, std::uint8_t (&guid)[16])
{
	constexpr std::uint32_t DASHES[] = {8, 13, 18, 23};
	constexpr std::uint8_t ORDER[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
	if (text.size() != 36) {
		return false;
	}
	int digits[32];
	std::uint32_t count = 0;
	for (std::uint32_t at = 0; at < text.size(); ++at) {
		const bool is_dash_place = std::ranges::find(DASHES, at) != std::end(DASHES);
		if (is_dash_place != (text[at] == '-')) {
			return false;
		}
		if (!is_dash_place) {
			digits[count] = hex_digit(text[at]);
			if (digits[count++] < 0) {
				return false;
			}
		}
	}
	for (std::uint32_t byte = 0; byte < 16; ++byte) {
		guid[ORDER[byte]] = static_cast<std::uint8_t>(digits[2 * byte] << 4 | digits[2 * byte + 1]);
	}
	return true;
}

// "0x0C" or "0c": one byte in hex
std::optional<std::uint8_t> parse_byte(std::string_view text)
{
	if (text.starts_with("0x"sv) || text.starts_with("0X"sv)) {
		text.remove_prefix(2);
	}
	if (text.empty() || text.size() > 2) {
		return std::nullopt;
	}
	std::uint32_t value = 0;
	for (const char c : text) {
		const auto digit = hex_digit(c);
		if (digit < 0) {
			return std::nullopt;
		}
		value = value << 4 | static_cast<std::uint32_t>(digit);
	}
	return static_cast<std::uint8_t>(value);
}

Type type_of(const Named &named)
{
	Type type{named.mbr_type, {}};
	if (!named.guid.empty()) {
		parse_guid(named.guid, type.guid);
	}
	return type;
}

} // namespace fdisk::partition_types::detail

namespace fdisk::partition_types {

std::optional<Type> parse(const std::string_view text)
{
	const auto *named = std::ranges::find(detail::NAMED, text, &detail::Named::name);
	if (named != std::end(detail::NAMED)) {
		return detail::type_of(*named);
	}
	Type type{};
	if (detail::parse_guid(text, type.guid)) {
		return type;
	}
	if (const auto byte = detail::parse_byte(text)) {
		type.mbr_type = *byte;
		return type;
	}
	return std::nullopt;
}

std::string_view mbr_name(const std::uint8_t type)
{
	const auto *named = std::ranges::find(detail::NAMED, type, &detail::Named::mbr_type);
	return type != 0 && named != std::end(detail::NAMED) ? named->mbr_description : ""sv;
}

std::string_view gpt_name(const std::uint8_t (&guid)[16])
{
	char text[36];
	qos::format_guid(guid, text);
	const auto *named = std::ranges::find(detail::NAMED, std::string_view{text, sizeof(text)}, &detail::Named::guid);
	return named != std::end(detail::NAMED) ? named->gpt_description : ""sv;
}

void print_names(qos::runtime::stream::Stream &stream)
{
	for (const auto &named : detail::NAMED) {
		qos::runtime::print(stream, " {}", named.name);
	}
}

} // namespace fdisk::partition_types
