// Signatures on modules and privileged programs (see qos/kernel/signatures.h)
#include "qos/kernel/signatures.h"

#include "qos/kernel/heap.h"
#include "qos/kernel/screen.h"
#include "qos/vga.h"

#include <cstdint>
#include <span>
#include <string_view>

using namespace std::literals;

namespace qos::signatures::detail {

// The trusted keys, on the heap (set once by init)
constinit signed_file::TrustedKey *keys = nullptr;
constinit std::uint32_t key_count = 0;

// The key file's text, if stage 2 loaded it (of clearance 0)
std::string_view key_file_text(const BootInfo &boot_info)
{
	for (std::uint32_t i = 0; i < boot_info.file_count; ++i) {
		const auto &file = boot_info.files[i];
		if (file.path_view() == KEY_FILE) {
			return {reinterpret_cast<const char *>(static_cast<std::uintptr_t>(file.address)), file.size};
		}
	}
	return {};
}

// Only the keys this image trusts: release images drop the development keys
std::uint32_t keep_trusted(std::span<signed_file::TrustedKey> all)
{
	std::uint32_t kept = 0;
	for (const auto &key : all) {
		if (!IS_RELEASE_IMAGE || key.kind == signed_file::KeyKind::RELEASE) {
			all[kept++] = key;
		}
	}
	return kept;
}

} // namespace qos::signatures::detail

namespace qos::signatures {

QOS_CALL void init(const BootInfo &boot_info)
{
	const auto text = detail::key_file_text(boot_info);
	const auto counted = signed_file::parse_keys(text, {});
	auto *const room = counted.keys == 0 ? nullptr : static_cast<signed_file::TrustedKey *>(
		heap::allocate(static_cast<std::uint32_t>(counted.keys * sizeof(signed_file::TrustedKey))));
	std::uint32_t kept = 0;
	if (room != nullptr) {
		const std::span all{room, counted.keys};
		static_cast<void>(signed_file::parse_keys(text, all));
		kept = detail::keep_trusted(all);
	}
	detail::keys = room;
	detail::key_count = kept;

	const screen::Line line;
	vga_print(IS_RELEASE_IMAGE ? "Signatures: release image, 0x"sv : "Signatures: development image, 0x"sv);
	vga_printhex(kept, 2);
	vga_print(" trusted keys"sv);
	if (text.empty()) {
		vga_print(" (no "sv);
		vga_print(KEY_FILE);
		vga_print(" that requires clearance 0)"sv);
	} else if (counted.keys != 0 && room == nullptr) {
		vga_print(" (no memory for them)"sv);
	}
	if (kept != counted.keys && room != nullptr) {
		vga_print(", development keys ignored"sv);
	}
	if (counted.bad_lines != 0) {
		vga_print(", 0x"sv);
		vga_printhex(static_cast<std::uint32_t>(counted.bad_lines), 2);
		vga_print(" bad lines"sv);
	}
	vga_putchar('\n');
}

QOS_CALL std::span<const signed_file::TrustedKey> trusted_keys()
{
	return {detail::keys, detail::key_count};
}

QOS_CALL bool may_use(const std::string_view path, const signed_file::Check check)
{
	if (check == signed_file::Check::VALID) {
		return true;
	}
	const screen::Line line;
	vga_print(path);
	vga_print(": "sv);
	vga_print(signed_file::describe(check));
	vga_println(IS_RELEASE_IMAGE ? ": refused (release image)"sv : ": used anyway (development image)"sv);
	return !IS_RELEASE_IMAGE;
}

QOS_CALL Verdict check_image(const std::string_view path, const std::span<const char> image, bool &is_reported)
{
	const auto checked = signed_file::check({reinterpret_cast<const std::uint8_t *>(image.data()), image.size()},
		trusted_keys(), !IS_RELEASE_IMAGE);
	bool may_load = checked.check == signed_file::Check::VALID || !IS_RELEASE_IMAGE;
	if (!is_reported) {
		may_load = may_use(path, checked.check);
		is_reported = checked.check != signed_file::Check::VALID;
	}
	return {may_load, may_load ? image.first(checked.content_size) : std::span<const char>{}};
}

} // namespace qos::signatures
