// qossign: QOS's signing keys and signed files on the build machine
// (Docs/Signing.md, the format: qos/signed_file.h)
#include "host_files.h"
#include "key_file.h"
#include "passphrase.h"

#include "qos/signed_file.h"

#include <cstdio>
#include <cstring>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace qossign::detail {

namespace signed_file = qos::signed_file;

void usage()
{
	std::cerr << "usage: qossign COMMAND ...\n"
		"\n"
		"  keygen development|release KEYFILE   make a key (release: asks a passphrase twice)\n"
		"  public KEYFILE                       its line for etc/trusted_keys\n"
		"  sign [--allow-jit] KEYFILE FILE...   sign files in place (a signature there is replaced,\n"
		"                                       with what it allowed); --allow-jit: the program may\n"
		"                                       have memory writable and executable at once\n"
		"  check [--release] KEYS FILE...       check files against a trusted key file as QKernel\n"
		"                                       does (--release: as a release image, development\n"
		"                                       keys ignored); exit 1 if one isn't validly signed\n"
		"  strip FILE...                        remove the signature\n"
		"\n"
		"Never signed with a release key: probe and probed (the module of raw disk access and\n"
		"its daemon exist only on development images).\n";
}

std::string_view kind_name(const signed_file::KeyKind kind)
{
	return kind == signed_file::KeyKind::RELEASE ? "release" : "development";
}

std::string hex(const std::span<const std::uint8_t> bytes)
{
	constexpr char DIGITS[] = "0123456789abcdef";
	std::string text;
	for (const auto byte : bytes) {
		text += DIGITS[byte >> 4];
		text += DIGITS[byte & 0xF];
	}
	return text;
}

// The content of a file: without its signature, if it has one
std::span<const std::uint8_t> content_of(const std::vector<std::uint8_t> &file)
{
	if (file.size() >= signed_file::TRAILER_BYTES) {
		if (const auto trailer = signed_file::trailer_of(std::span{file}.last(signed_file::TRAILER_BYTES), file.size())) {
			return std::span{file}.first(trailer->content_size);
		}
	}
	return file;
}

// Whether path names the module probe or its daemon probed (any
// directory, any extension: Output/x86_64/probe.prt, mods/probe)
bool is_probe(const std::string &path)
{
	const auto slash = path.rfind('/');
	std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
	if (const auto dot = name.find('.'); dot != std::string::npos) {
		name.resize(dot);
	}
	return name == "probe" || name == "probed";
}

int keygen(const std::vector<std::string> &arguments)
{
	if (arguments.size() != 2 || (arguments[0] != "development" && arguments[0] != "release")) {
		usage();
		return 2;
	}
	const auto kind = arguments[0] == "release" ? signed_file::KeyKind::RELEASE : signed_file::KeyKind::DEVELOPMENT;
	const auto &path = arguments[1];
	if (host_files::exists(path)) {
		std::cerr << "qossign: " << path << " exists already\n";
		return 1;
	}
	std::string passphrase;
	if (kind == signed_file::KeyKind::RELEASE) {
		auto first = passphrase::ask("Passphrase for the new release key: ");
		auto second = passphrase::ask("Again: ");
		if (!first || !second || first->empty() || *first != *second) {
			std::cerr << "qossign: no passphrase, or the two differ\n";
			return 1;
		}
		passphrase = *first;
		passphrase::forget(*first);
		passphrase::forget(*second);
	}
	const bool made = key_file::make(kind, path, passphrase);
	passphrase::forget(passphrase);
	if (!made) {
		std::cerr << "qossign: can't write " << path << "\n";
		return 1;
	}
	const auto key = key_file::read_public(path);
	std::cout << kind_name(kind) << " " << hex(key->key) << "\n";
	return 0;
}

int show_public(const std::vector<std::string> &arguments)
{
	if (arguments.size() != 1) {
		usage();
		return 2;
	}
	const auto key = key_file::read_public(arguments[0]);
	if (!key) {
		std::cerr << "qossign: " << arguments[0] << " is no QOS signing key\n";
		return 1;
	}
	std::cout << kind_name(key->kind) << " " << hex(key->key) << "\n";
	return 0;
}

int sign(std::vector<std::string> arguments)
{
	const bool allows_jit = !arguments.empty() && arguments[0] == "--allow-jit";
	if (allows_jit) {
		arguments.erase(arguments.begin());
	}
	if (arguments.size() < 2) {
		usage();
		return 2;
	}
	const auto &key_path = arguments[0];
	const auto shown = key_file::read_public(key_path);
	if (!shown) {
		std::cerr << "qossign: " << key_path << " is no QOS signing key\n";
		return 1;
	}
	if (shown->kind == signed_file::KeyKind::RELEASE) {
		for (std::size_t i = 1; i < arguments.size(); ++i) {
			if (is_probe(arguments[i])) {
				std::cerr << "qossign: " << arguments[i] << ": probe and probed are never signed with a release key "
					"(development images only)\n";
				return 1;
			}
		}
	}
	std::string passphrase;
	if (shown->is_encrypted) {
		auto given = passphrase::ask("Passphrase for " + key_path + ": ");
		if (!given) {
			std::cerr << "qossign: no passphrase\n";
			return 1;
		}
		passphrase = *given;
		passphrase::forget(*given);
	}
	auto key = key_file::unlock(key_path, passphrase);
	passphrase::forget(passphrase);
	if (!key) {
		std::cerr << "qossign: wrong passphrase, or " << key_path << " is damaged\n";
		return 1;
	}
	int result = 0;
	for (std::size_t i = 1; i < arguments.size(); ++i) {
		const auto &path = arguments[i];
		const auto file = host_files::read(path);
		if (!file) {
			std::cerr << "qossign: can't read " << path << "\n";
			result = 1;
			continue;
		}
		const auto content = content_of(*file);
		std::vector<std::uint8_t> table(signed_file::table_bytes(static_cast<std::uint32_t>(content.size())));
		signed_file::Trailer trailer;
		signed_file::sign(content, key->secret, table, trailer, allows_jit ? signed_file::WRITABLE_CODE : 0);
		std::vector<std::uint8_t> signed_bytes(content.begin(), content.end());
		signed_bytes.insert(signed_bytes.end(), table.begin(), table.end());
		const auto *const trailer_bytes = reinterpret_cast<const std::uint8_t *>(&trailer);
		signed_bytes.insert(signed_bytes.end(), trailer_bytes, trailer_bytes + sizeof(trailer));
		if (!host_files::replace(path, signed_bytes)) {
			std::cerr << "qossign: can't write " << path << "\n";
			result = 1;
		}
	}
	key_file::forget(*key);
	return result;
}

int check(std::vector<std::string> arguments)
{
	const bool is_release = !arguments.empty() && arguments[0] == "--release";
	if (is_release) {
		arguments.erase(arguments.begin());
	}
	if (arguments.size() < 2) {
		usage();
		return 2;
	}
	const auto text = host_files::read(arguments[0]);
	if (!text) {
		std::cerr << "qossign: can't read " << arguments[0] << "\n";
		return 1;
	}
	const std::string_view key_text{reinterpret_cast<const char *>(text->data()), text->size()};
	const auto counted = signed_file::parse_keys(key_text, {});
	std::vector<signed_file::TrustedKey> keys(counted.keys);
	static_cast<void>(signed_file::parse_keys(key_text, keys));
	if (counted.bad_lines != 0) {
		std::cerr << "qossign: " << arguments[0] << ": " << counted.bad_lines << " bad lines ignored\n";
	}
	int result = 0;
	for (std::size_t i = 1; i < arguments.size(); ++i) {
		const auto file = host_files::read(arguments[i]);
		if (!file) {
			std::cerr << "qossign: can't read " << arguments[i] << "\n";
			result = 1;
			continue;
		}
		const auto checked = signed_file::check(*file, keys, !is_release);
		if (checked.check == signed_file::Check::VALID) {
			std::cout << arguments[i] << ": signed with a " << kind_name(checked.kind) << " key"
				<< ((checked.permissions & signed_file::WRITABLE_CODE) != 0 ? ", may write code (JIT)" : "") << "\n";
		} else {
			std::cout << arguments[i] << ": " << signed_file::describe(checked.check) << "\n";
			result = 1;
		}
	}
	return result;
}

int strip(const std::vector<std::string> &arguments)
{
	if (arguments.empty()) {
		usage();
		return 2;
	}
	int result = 0;
	for (const auto &path : arguments) {
		const auto file = host_files::read(path);
		if (!file) {
			std::cerr << "qossign: can't read " << path << "\n";
			result = 1;
			continue;
		}
		const auto content = content_of(*file);
		if (content.size() != file->size() && !host_files::replace(path, content)) {
			std::cerr << "qossign: can't write " << path << "\n";
			result = 1;
		}
	}
	return result;
}

} // namespace qossign::detail

int main(const int argc, char **argv)
{
	namespace detail = qossign::detail;
	if (argc < 2) {
		detail::usage();
		return 2;
	}
	const std::string_view command = argv[1];
	const std::vector<std::string> arguments(argv + 2, argv + argc);
	if (command == "keygen") {
		return detail::keygen(arguments);
	}
	if (command == "public") {
		return detail::show_public(arguments);
	}
	if (command == "sign") {
		return detail::sign(arguments);
	}
	if (command == "check") {
		return detail::check(arguments);
	}
	if (command == "strip") {
		return detail::strip(arguments);
	}
	detail::usage();
	return 2;
}
