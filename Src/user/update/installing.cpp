// Installing a module or QKernel (see installing.h)
#include "installing.h"
#include "protocol.h"

#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/signed_file.h"

#include <algorithm>
#include <optional>
#include <vector>

using namespace std::literals;

namespace update::installing::detail {

namespace signed_file = qos::signed_file;

constexpr std::string_view MODULES_DIRECTORY = "mods/";
constexpr std::size_t NAME_MAX_LENGTH = 12;	// the QOS format's
constexpr std::uint32_t PIECE = 64 * 1024;

bool is_module_target(const std::string_view target)
{
	if (!target.starts_with(MODULES_DIRECTORY)) {
		return false;
	}
	const auto name = target.substr(MODULES_DIRECTORY.size());
	return !name.empty() && name.size() <= NAME_MAX_LENGTH && name != "." && name != ".."
		&& std::ranges::all_of(name, [](const char c) { return c > ' ' && c < 0x7F && c != '/'; });
}

bool is_elf(const std::span<const std::uint8_t> content)
{
	return content.size() >= 4 && content[0] == 0x7F && content[1] == 'E' && content[2] == 'L' && content[3] == 'F';
}

// The whole file at path; nullopt if it can't be read
std::optional<std::vector<std::uint8_t>> read_whole(const std::string_view path)
{
	const auto size = fs::size(path);
	if (size == fs::NO_SIZE) {
		return std::nullopt;
	}
	std::vector<std::uint8_t> bytes(size);
	std::uint32_t done = 0;
	while (done < size) {
		const auto got = fs::read(path, done, {reinterpret_cast<char *>(bytes.data() + done), size - done});
		if (got == 0 || got == fs::NO_SIZE) {
			return std::nullopt;
		}
		done += got;
	}
	return bytes;
}

// The trusted keys, if the key file is of group 0
std::optional<std::vector<signed_file::TrustedKey>> trusted_keys()
{
	fs::Entry entry;
	if (!fs::status(KEY_FILE, entry) || entry.group != programs::GROUP_SYSTEM) {
		return std::nullopt;
	}
	const auto bytes = read_whole(KEY_FILE);
	if (!bytes) {
		return std::nullopt;
	}
	const std::string_view text{reinterpret_cast<const char *>(bytes->data()), bytes->size()};
	std::vector<signed_file::TrustedKey> keys(signed_file::parse_keys(text, {}).keys);
	static_cast<void>(signed_file::parse_keys(text, keys));
	return keys;
}

bool write_whole(const std::string_view path, const std::span<const std::uint8_t> bytes)
{
	std::uint32_t done = 0;
	while (done < bytes.size()) {
		const auto piece = std::min<std::size_t>(bytes.size() - done, PIECE);
		const auto written = fs::write(path, done, {reinterpret_cast<const char *>(bytes.data() + done), piece});
		if (written == 0 || written == fs::NO_SIZE) {
			return false;
		}
		done += written;
	}
	return true;
}

// The new file written whole, marked a module and read back the same
std::string_view written_as_module(const std::span<const std::uint8_t> file)
{
	if (fs::exists(NEW_FILE) && !fs::remove(NEW_FILE)) {
		return "can't remove an earlier etc/update.new";
	}
	if (!fs::create(NEW_FILE)) {
		return "can't create etc/update.new";
	}
	if (!write_whole(NEW_FILE, file)) {
		return "can't write etc/update.new (no room?)";
	}
	if (!fs::set_flags(NEW_FILE, fs::MODULE)) {
		return "can't mark etc/update.new a module";
	}
	const auto back = read_whole(NEW_FILE);
	if (!back || !std::ranges::equal(*back, file)) {
		return "etc/update.new reads back differently";
	}
	return {};
}

} // namespace update::installing::detail

namespace update::installing::detail {

// What fs::replace_kernel's answer means, for the answer line
std::string_view describe(const fs::KernelReplacement replacement)
{
	switch (replacement) {
	case fs::KernelReplacement::REPLACED: return "replaced";
	case fs::KernelReplacement::TOO_BIG: return "empty, or bigger than stage 2 loads (1MB)";
	case fs::KernelReplacement::NO_ROOM: return "no free run of sectors that big on the QOS volume";
	case fs::KernelReplacement::IN_MEMORY: return "booted from a disk in memory (memdisk): nothing to write to";
	case fs::KernelReplacement::NOT_QOS_ROOT: return "the root is a FAT volume (the test mode), which stage 2 doesn't read";
	case fs::KernelReplacement::NO_KERNEL: return "the QOS volume has no QKernel";
	case fs::KernelReplacement::NOT_WRITTEN: return "writing the new QKernel failed: the old one holds";
	case fs::KernelReplacement::READS_BACK_DIFFERENTLY: return "the new QKernel reads back differently: the old one holds";
	case fs::KernelReplacement::SWITCH_FAILED:
		return "writing the root table failed: the old QKernel or the new one is used, each whole";
	}
	return "an unknown answer from fs";
}

std::string_view key_kind_name(const qos::signed_file::KeyKind kind)
{
	return kind == qos::signed_file::KeyKind::RELEASE ? "release" : "development";
}

std::string install_module(const std::string_view target, const std::span<const std::uint8_t> file,
	const qos::signed_file::Checked &checked)
{
	if (!is_elf(file.first(checked.content_size))) {
		return "refused: not an ELF file";
	}
	if (const auto problem = written_as_module(file); !problem.empty()) {
		static_cast<void>(fs::remove(NEW_FILE));
		return "refused: " + std::string{problem};
	}
	if (!fs::rename(NEW_FILE, target)) {
		static_cast<void>(fs::remove(NEW_FILE));
		return "refused: can't rename etc/update.new to " + std::string{target} + " (mods/ full?)";
	}
	return std::string{protocol::INSTALLED} + " " + std::string{target} + " (signed with a "
		+ std::string{key_kind_name(checked.kind)} + " key): used from the next boot";
}

// QKernel's content (without the signature: stage 2 loads the file whole)
std::string install_kernel(const std::span<const std::uint8_t> file, const qos::signed_file::Checked &checked)
{
	const auto content = file.first(checked.content_size);
	const auto replaced = fs::replace_kernel({reinterpret_cast<const char *>(content.data()), content.size()});
	if (replaced != fs::KernelReplacement::REPLACED) {
		return "refused: " + std::string{describe(replaced)};
	}
	return std::string{protocol::INSTALLED} + " " + std::string{KERNEL_TARGET} + " (signed with a "
		+ std::string{key_kind_name(checked.kind)} + " key): QKernel replaced: restart to use it";
}

} // namespace update::installing::detail

namespace update::installing {

std::string install(const std::string_view target, const std::span<const std::uint8_t> file)
{
	namespace signed_file = qos::signed_file;
	const bool is_kernel = target == KERNEL_TARGET;
	if (!is_kernel && !detail::is_module_target(target)) {
		return "refused: the target must be mods/NAME (a name of up to 12 characters) or QKernel";
	}
	const auto keys = detail::trusted_keys();
	if (!keys) {
		return "refused: no etc/trusted_keys of group 0";
	}
	const bool accepts_development = std::ranges::any_of(*keys,
		[](const signed_file::TrustedKey &key) { return key.kind == signed_file::KeyKind::DEVELOPMENT; });
	const auto checked = signed_file::check(file, *keys, accepts_development);
	if (checked.check != signed_file::Check::VALID) {
		return "refused: " + std::string{signed_file::describe(checked.check)};
	}
	return is_kernel ? detail::install_kernel(file, checked) : detail::install_module(target, file, checked);
}

} // namespace update::installing
