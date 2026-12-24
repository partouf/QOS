// Installing a module or QKernel (see installing.h)
#include "installing.h"
#include "protocol.h"

#include "manifest.h"	// sbin/pkg's (Src/user/pkg)

#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/sha256.h"
#include "qos/signed_file.h"

#include <algorithm>
#include <expected>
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

// The new file written whole, given flags (fs::MODULE, fs::EXECUTABLE)
// and read back the same
std::string_view written_new(const std::span<const std::uint8_t> file, const std::uint32_t flags)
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
	if (flags != 0 && !fs::set_flags(NEW_FILE, flags)) {
		return "can't set etc/update.new's flags";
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
	if (const auto problem = written_new(file, fs::MODULE); !problem.empty()) {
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

std::string sha256_hex(const std::span<const std::uint8_t> bytes)
{
	std::string hex(qos::sha256::DIGEST_BYTES * 2, '0');
	qos::sha256::to_hex(qos::sha256::of(bytes), std::span<char, qos::sha256::DIGEST_BYTES * 2>{hex.data(), hex.size()});
	return hex;
}

// The system file target of a package whose manifest is validly signed,
// with "NAME VERSION" for the answer; or why not
struct Listed {
	pkg::PackageFile file;
	std::string package;
};
std::expected<Listed, std::string> listed_file(const std::string_view target, const std::string_view manifest,
	const std::string_view signature, const std::uint32_t caller_group)
{
	namespace signed_file = qos::signed_file;
	if (caller_group > programs::GROUP_PRIVILEGED_USERS) {
		return std::unexpected("a package's files only for groups 0 to 3 (sudo pkg), not group " + std::to_string(caller_group));
	}
	if (pkg::system_place_of(target) != pkg::SystemPlace::QOS_VOLUME) {
		return std::unexpected(std::string{target} + " isn't a place on the QOS volume a package may use (bin/, sbin/, lib/, etc/)");
	}
	const auto keys = trusted_keys();
	if (!keys) {
		return std::unexpected("no etc/trusted_keys of group 0");
	}
	if (signature.size() != signed_file::table_bytes(static_cast<std::uint32_t>(manifest.size())) + signed_file::TRAILER_BYTES) {
		return std::unexpected("manifest.sig isn't a signature of this manifest (its size)");
	}
	std::vector<std::uint8_t> signed_bytes(manifest.begin(), manifest.end());
	signed_bytes.insert(signed_bytes.end(), signature.begin(), signature.end());
	const bool accepts_development = std::ranges::any_of(*keys,
		[](const signed_file::TrustedKey &key) { return key.kind == signed_file::KeyKind::DEVELOPMENT; });
	const auto checked = signed_file::check(signed_bytes, *keys, accepts_development);
	if (checked.check != signed_file::Check::VALID) {
		return std::unexpected("the manifest: " + std::string{signed_file::describe(checked.check)});
	}
	if (checked.content_size != manifest.size()) {
		return std::unexpected("manifest.sig signs other content");
	}
	auto parsed = pkg::parse_manifest(std::string{manifest});
	if (!parsed) {
		return std::unexpected("the manifest: " + parsed.error());
	}
	const auto file = std::ranges::find_if(parsed->files,
		[target](const pkg::PackageFile &file) { return file.is_system && file.path == target; });
	if (file == parsed->files.end()) {
		return std::unexpected(parsed->name + " " + parsed->version + " has no system file " + std::string{target});
	}
	return Listed{*file, parsed->name + " " + parsed->version + ", signed with a " + std::string{key_kind_name(checked.kind)} + " key"};
}

} // namespace update::installing::detail

namespace update::installing {

std::string install_package_file(const std::string_view target, const std::span<const std::uint8_t> file,
	const std::string_view manifest, const std::string_view signature, const std::uint32_t caller_group)
{
	const auto listed = detail::listed_file(target, manifest, signature, caller_group);
	if (!listed) {
		return "refused: " + listed.error();
	}
	if (file.size() != listed->file.size || detail::sha256_hex(file) != listed->file.sha256) {
		return "refused: " + std::string{target} + " isn't the file the manifest lists (size or SHA-256)";
	}
	// QKernel keeps a library's place in the library area for the boot: a larger one is refused until a restart
	const auto old_size = fs::size(target);
	const bool is_grown_library = target.starts_with("lib/") && old_size != fs::NO_SIZE && file.size() > old_size;
	if (const auto problem = detail::written_new(file, listed->file.is_executable ? fs::EXECUTABLE : 0); !problem.empty()) {
		static_cast<void>(fs::remove(NEW_FILE));
		return "refused: " + std::string{problem};
	}
	if (!fs::rename(NEW_FILE, target)) {
		static_cast<void>(fs::remove(NEW_FILE));
		return "refused: can't rename etc/update.new to " + std::string{target} + " (its directory full, or of a lower group?)";
	}
	return std::string{protocol::INSTALLED} + " " + std::string{target} + " (" + listed->package + ")"
		+ (is_grown_library ? std::string{protocol::AFTER_RESTART} : std::string{});
}

std::string remove_package_file(const std::string_view target, const std::string_view manifest, const std::string_view signature,
	const std::uint32_t caller_group)
{
	const auto listed = detail::listed_file(target, manifest, signature, caller_group);
	if (!listed) {
		return "refused: " + listed.error();
	}
	if (!fs::exists(target)) {
		return std::string{protocol::REMOVED} + " " + std::string{target} + " (it wasn't there)";
	}
	const auto there = detail::read_whole(target);
	if (!there || there->size() != listed->file.size || detail::sha256_hex(*there) != listed->file.sha256) {
		return "refused: " + std::string{target} + " isn't the file " + listed->package + " installed (changed since?)";
	}
	if (!fs::remove(target)) {
		return "refused: " + std::string{target} + " can't be removed";
	}
	return std::string{protocol::REMOVED} + " " + std::string{target} + " (" + listed->package + ")";
}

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
